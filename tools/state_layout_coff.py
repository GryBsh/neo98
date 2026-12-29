# SPDX-License-Identifier: GPL-2.0-or-later
"""COFF objects and the PE program of Windows for the shared state layout writer.

The Windows host is built with clang and libstdc++ in MSYS2, as the Linux
host is with clang and libstdc++: the containers, the manifest of the linked
objects and the rules of tools/state_layout_elf.py hold here unchanged. This
file replaces what reads the file format.

  * A COFF symbol has no size and a PE program no file symbols, so nothing in
    the program says which object a static belongs to. The linker's map does
    (lld's -map, <program>.map beside the program): every symbol with its
    address and its object, the statics too.
  * A variable without a linkage name (a static of a function, a global of C)
    is named by the relocation of its entry in .debug_addr, which is why the
    objects of the state are compiled with DWARF 5 (tools/native_app.py).
  * An address of the table is relative to the start of the program in
    memory; Windows loads the program somewhere else on every start.
  * The identity of a build is the GUID of its debug directory (--build-id).
"""
from functools import lru_cache
from pathlib import Path
import os
import re
import shutil
import struct
import subprocess


def read_program(path):
    """(preferred base, [(name, address, bytes, writable)], identity) of a PE program."""
    data = Path(path).read_bytes()
    pe = struct.unpack_from('<I', data, 0x3c)[0]
    if data[:2] != b'MZ' or data[pe:pe + 4] != b'PE\0\0':
        raise SystemExit(f'state layout: not a Windows program: {path}')
    count, optional_bytes = struct.unpack_from('<H', data, pe + 6)[0], struct.unpack_from('<H', data, pe + 20)[0]
    optional = pe + 24
    if struct.unpack_from('<H', data, optional)[0] != 0x20b:
        raise SystemExit(f'state layout: not a 64-bit Windows program: {path}')
    base = struct.unpack_from('<Q', data, optional + 24)[0]
    sections = []
    for i in range(count):
        at = optional + optional_bytes + i * 40
        name = data[at:at + 8].split(b'\0')[0].decode('latin-1')
        size, address, _, offset = struct.unpack_from('<IIII', data, at + 8)
        flags = struct.unpack_from('<I', data, at + 36)[0]
        sections.append((name, address, size, bool(flags & 0x80000000), offset))
    identity = None
    directory, directory_bytes = struct.unpack_from('<II', data, optional + 112 + 6 * 8)
    for name, address, size, _, offset in sections:
        if not address <= directory < address + max(size, 1):
            continue
        for entry in range(offset + directory - address, offset + directory - address + directory_bytes, 28):
            kind, _, _, raw = struct.unpack_from('<IIII', data, entry + 12)
            if kind == 2 and data[raw:raw + 4] == b'RSDS':
                identity = data[raw + 4:raw + 20]
    return base, [(name, address, size, writable) for name, address, size, writable, _ in sections], identity


def install(layout):
    import state_layout_elf
    state_layout_elf.install(layout)
    layout.CACHE = layout.CACHE / ('coff-' + __import__('hashlib').sha256(Path(__file__).read_bytes()).hexdigest()[:12])
    candidates = [os.environ.get('NEO98_READOBJ'),
                  str(Path(os.environ['NEO98_LLVM_BIN']) / 'llvm-readobj') if os.environ.get('NEO98_LLVM_BIN') else None,
                  str(Path(layout.DWARFDUMP).parent / 'llvm-readobj'), shutil.which('llvm-readobj')]
    readobj = next((path for path in candidates if path and (Path(path).is_file() or Path(path + '.exe').is_file())), None)
    if not readobj:
        raise RuntimeError('llvm-readobj is missing. In MSYS2 UCRT64: pacman -S mingw-w64-ucrt-x86_64-llvm')

    @lru_cache(maxsize=1024)
    def object_symbols(path):
        """(value, name, section) of the symbols an object defines."""
        text = subprocess.check_output([readobj, '--symbols', str(path)], text=True, errors='replace')
        found = []
        for match in re.finditer(r'Name: (\S+)\n\s+Value: (\d+)\n\s+Section: (\S+) \((-?\d+)\)\n(?:.*\n)*?\s+StorageClass: (\w+)', text):
            name, value, section, number, storage = match.groups()
            if int(number) > 0 and storage in ('External', 'Static') and not name.startswith('.'):
                found.append((int(value), '_' + name, section))
        return found

    def writable(section):
        return section == '.data' or section == '.bss' or section.startswith(('.data$', '.bss$'))

    def data_symbols(obj):
        return {name for value, name, section in object_symbols(obj) if writable(section)}

    @lru_cache(maxsize=1024)
    def address_symbols(path):
        """index in .debug_addr -> the symbol its relocation names."""
        rows = {}
        inside = False
        for line in subprocess.check_output([readobj, '-r', str(path)], text=True, errors='replace').splitlines():
            if line.lstrip().startswith('Section ('):
                inside = line.rstrip().endswith('.debug_addr {')
                continue
            match = re.match(r'\s+0x([0-9A-Fa-f]+) IMAGE_REL_AMD64_ADDR64 (\S+) \(\d+\)', line) if inside else None
            if match:
                rows[(int(match[1], 16) - 8) // 8] = match[2]
        return rows

    def variable(unit, die):
        location = die.attributes.get('DW_AT_location')
        if not location or not location.startswith(('DW_OP_addr ', 'DW_OP_addrx ')):
            return
        declaration = unit.dies.get(die.reference('DW_AT_specification') or die.reference('DW_AT_abstract_origin'), die)
        kind = declaration.reference('DW_AT_type') or die.reference('DW_AT_type')
        link = declaration.text('DW_AT_linkage_name') or die.text('DW_AT_linkage_name')
        symbol = '_' + link if link else None
        match = re.match(r'DW_OP_addrx (0x[0-9a-f]+)$', location)
        if not symbol and match:
            # A relocation against a section is an unnamed constant.
            target = address_symbols(unit.obj).get(int(match[1], 16))
            if target and not target.startswith('.'):
                symbol = '_' + target
        if symbol and kind is not None and symbol in unit.elf_data:
            name = variable_name(symbol) if symbol.startswith('__ZZ') else layout.qualified(declaration, unit.dies)
            unit.variables.append((name, symbol, kind))

    @lru_cache(maxsize=16384)
    def variable_name(symbol):
        # A static of a function by the name of its function, without the
        # parameters (as state_layout_elf.py names it).
        name = subprocess.check_output(['c++filt', symbol[1:]], text=True).strip()
        stop = name.rfind(')::')
        if stop >= 0:
            depth = 1
            at = stop - 1
            while at >= 0 and depth:
                depth += (name[at] == ')') - (name[at] == '(')
                at -= 1
            if not depth:
                name = name[:at + 1] + '()' + name[stop + 1:]
        return name

    @lru_cache(maxsize=4)
    def program(binary):
        """The symbols of the linked program: (address, name, object, static,
        writable), an address relative to the start of the program."""
        base, sections, identity = read_program(binary)
        candidates = [Path(str(binary) + '.map'), Path(binary).with_suffix('.map')]
        listing = next((path for path in candidates if path.is_file()), None)
        if listing is None:
            raise SystemExit(f'state layout: the map of the linker is missing: {candidates[0]}')
        rows, static = [], False
        for line in listing.read_text(encoding='utf-8', errors='replace').splitlines():
            if line.strip() == 'Static symbols':
                static = True
                continue
            match = re.match(r'^ ([0-9a-f]{4}):[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{16})\s+(\S.*)$', line)
            if not match or match[1] == '0000' or match[2].startswith('.'):
                continue
            address = int(match[3], 16) - base
            section = next((s for s in sections if s[1] <= address < s[1] + max(s[2], 1)), None)
            if section is None:
                continue
            # "library:member.o" for an object of an archive.
            obj = match[4].strip().rsplit(':', 1)[-1]
            rows.append((address, '_' + match[2], Path(obj).name, static, section[3] and section[0] != '.tls'))
        if not rows:
            raise SystemExit(f'state layout: the map of the linker names no symbol: {listing}')
        return rows

    def linked_addresses(binary):
        linked = {obj.name for obj in layout.source_objects(binary).values()}
        by_object, by_name, sections, guards = {}, {}, {}, {}
        for address, name, obj, static, data in program(binary):
            sections[address, name] = '__DATA,__data' if data else '__TEXT,__const'
            if static and obj in linked:
                by_object[obj, name] = address
            by_name.setdefault(name, address)
            if name.startswith('__ZGV'):
                guards.setdefault(name, []).append(address)
        return by_object, by_name, sections, guards

    def program_symbols(binary):
        sources = layout.object_names()
        for address, name, obj, static, data in program(binary):
            if address:
                yield address, name, sources.get(obj, obj) if static else ''

    def build_identity(binary):
        identity = read_program(binary)[2]
        if not identity:
            raise SystemExit(f'state layout: the program has no build identity (link it with --build-id): {binary}')
        return identity

    layout.data_symbols = data_symbols
    layout.sanitizer_global_sizes = lambda binary: {}
    layout.Unit.variable = variable
    layout.linked_addresses, layout.program_symbols = linked_addresses, program_symbols
    layout.build_identity = build_identity
