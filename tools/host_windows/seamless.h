// SPDX-License-Identifier: GPL-2.0-or-later
// The seamless view of the Windows host: every top-level window of Windows
// 98 as a window of its own on the PC's desktop, in the shape USER publishes
// for it (tools/host_seamless.h). It follows the X11 host
// (tools/host_seamless_linux.h): SDL makes one borderless window for each
// item and reads its keyboard and mouse; the Win32 calls SDL has none for are
// in tools/host_windows/seamless_shell.cpp.
//
// The guest's desktop is the work area of the PC's monitor divided by the
// scale of the view, and a pixel of the guest is `scale` pixels of the PC.
#pragma once
#include "../host_seamless.h"
#include "seamless_shell.h"
#include <SDL.h>
#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace WindowsHost
{
// What the person chose for the view (the options of tools/linux_session.h).
struct SeamlessChoice
{
    bool taskbar = false; // the taskbar of Windows 98 is shown too
    bool icons = false;   // the icons of its desktop
    bool windows = true;  // a window for each guest window; off: one for all
    bool listed = true;   // buttons on the PC's taskbar
};

class Seamless
{
    struct Native
    {
        SDL_Window *window = nullptr;
        void *handle = nullptr; // the Win32 window; null under the dummy driver
        HostSeamless::Item item;
        std::vector<unsigned> pixels;
        std::vector<HostSeamless::Rect> shape;
        bool listed = false, minimized = false;
        int x = 0, y = 0, width = 0, height = 0, scale = 0;
        unsigned owner = 0;
        unsigned identity_checked = 0;
        std::string program;
        std::vector<unsigned> icon;
        int icon_width = 0, icon_height = 0;
        unsigned long long picture = 0;
        ~Native()
        {
            if (window) SDL_DestroyWindow(window);
        }
    };
    std::map<unsigned, std::unique_ptr<Native>> windows;
    HostSeamless::Mask mask;
    std::vector<HostSeamless::Item> items;
    SDL_Rect area = {};
    int scale = 1;
    SDL_Cursor *cursor = nullptr;
    std::vector<unsigned> cursor_pixels;
    unsigned cursor_handle = 0;
    int cursor_scale = 0;
    bool active = false;
    unsigned long long updates = 0;
    // The guest's foreground window whose window here was last made the
    // active one, and whether a window of the view ever was.
    unsigned foreground = 0;
    bool claimed = false;
    std::vector<void *> ordered;
    unsigned order_checked = 0, order_held = 0;

    static unsigned long long Hash(const std::vector<unsigned> &pixels)
    {
        unsigned long long hash = 1469598103934665603ull;
        for (const unsigned pixel : pixels) hash = (hash ^ pixel) * 1099511628211ull;
        return hash;
    }
    void Shape(Native &native)
    {
        std::vector<SeamlessShell::Rect> bounds;
        for (const auto &rect : native.item.rects)
        {
            const auto clipped = HostSeamless::Clipped(rect, mask.width, mask.height);
            if (!clipped.Empty())
                bounds.push_back({(clipped.left - native.item.frame.left) * scale, (clipped.top - native.item.frame.top) * scale,
                                  (clipped.right - native.item.frame.left) * scale, (clipped.bottom - native.item.frame.top) * scale});
        }
        SeamlessShell::Shape(native.handle, bounds.data(), unsigned(bounds.size()));
    }
    // The program behind the window, for its group on the taskbar, and the
    // window's icon.
    void Identity(Native &native)
    {
        unsigned process = 0;
        char program[256] = {};
        int w = 0, h = 0;
        static unsigned picture[128 * 128];
        if (native.item.id >= 0xffff0000u) return;
        X86::Application::HostWindowProgram(native.item.id, process, program, sizeof program, w, h, picture, 128 * 128);
        if (program[0] && native.program != program)
        {
            native.program = program;
            SeamlessShell::Program(native.handle, program);
        }
        if (w > 0 && h > 0 && w <= 128 && h <= 128 &&
            (w != native.icon_width || h != native.icon_height || native.icon.size() != size_t(w) * h ||
             !std::equal(native.icon.begin(), native.icon.end(), picture)))
        {
            if (SDL_Surface *icon = SDL_CreateRGBSurfaceWithFormatFrom(picture, w, h, 32, w * 4, SDL_PIXELFORMAT_ARGB8888))
            {
                SDL_SetWindowIcon(native.window, icon);
                SDL_FreeSurface(icon);
                native.icon_width = w; native.icon_height = h;
                native.icon.assign(picture, picture + size_t(w) * h);
            }
        }
    }
    void Pointer()
    {
        unsigned identifier = 0, handle = 0;
        static unsigned argb[128 * 128];
        int w = 0, h = 0, hot_x = 0, hot_y = 0;
        const bool shown = X86::Application::HostPointer(identifier, handle, w, h, hot_x, hot_y, argb, 128 * 128);
        SDL_ShowCursor(shown ? SDL_ENABLE : SDL_DISABLE);
        if (!shown || w <= 0 || h <= 0 || w > 128 || h > 128) return;
        std::vector<unsigned> picture(argb, argb + w * h);
        if (handle == cursor_handle && scale == cursor_scale && picture == cursor_pixels) return;
        // As large as the guest's pixels are here.
        std::vector<unsigned> large(size_t(w) * scale * h * scale);
        for (int y = 0; y < h * scale; ++y)
            for (int x = 0; x < w * scale; ++x) large[size_t(y) * w * scale + x] = picture[size_t(y / scale) * w + x / scale];
        SDL_Surface *surface =
            SDL_CreateRGBSurfaceWithFormatFrom(large.data(), w * scale, h * scale, 32, w * scale * 4, SDL_PIXELFORMAT_ARGB8888);
        SDL_Cursor *made = surface ? SDL_CreateColorCursor(surface, std::clamp(hot_x, 0, w - 1) * scale,
                                                           std::clamp(hot_y, 0, h - 1) * scale) : nullptr;
        if (surface) SDL_FreeSurface(surface);
        if (!made) return;
        SDL_SetCursor(made);
        if (cursor) SDL_FreeCursor(cursor);
        cursor = made;
        cursor_handle = handle;
        cursor_scale = scale;
        cursor_pixels = std::move(picture);
    }
    void Collect(const SeamlessChoice &choice, const unsigned char *pixels)
    {
        HostSeamless::View view;
        view.taskbar = choice.taskbar;
        view.icons = choice.icons;
        view.pixels = pixels;
        view.now = SDL_GetTicks();
        if (view.icons)
        {
            int width = 0, height = 0, depth = 0;
            User::ScreenMode(width, height, depth);
            view.icon_mask = X86::Application::HostDesktopIconMask(view.now, width, height);
        }
        view.trace = getenv("NEO98_SEAMLESS_TRACE") != nullptr;
        if (const char *grace = getenv("NEO98_SEAMLESS_GRACE")) view.grace = unsigned(strtoul(grace, nullptr, 10));
        HostSeamless::Collect(mask, view);
        HostSeamless::Plan(mask, items);
    }
    void Disown(unsigned owner)
    {
        for (auto &entry : windows)
            if (entry.second && entry.second->owner == owner)
            {
                SeamlessShell::Owner(entry.second->handle, nullptr);
                entry.second->owner = 0;
            }
    }

  public:
    ~Seamless()
    {
        Close();
        if (cursor) SDL_FreeCursor(cursor);
    }
    // The work area of the monitor the host's window is on, in pixels of the
    // PC. NEO98_HOST_SCREEN=WxH names another size, as for the window.
    SDL_Rect Area(SDL_Window *anchor, int with_scale)
    {
        const int display = anchor ? SDL_GetWindowDisplayIndex(anchor) : 0;
        if (SDL_GetDisplayUsableBounds(std::max(0, display), &area)) SDL_GetDisplayBounds(0, &area);
        if (const char *screen = getenv("NEO98_HOST_SCREEN"); screen && *screen) sscanf(screen, "%dx%d", &area.w, &area.h);
        scale = std::clamp(with_scale, 1, 4);
        return area;
    }
    // The desktop of the guest that fills it.
    static void Desktop(const SDL_Rect &area, int scale, int &width, int &height)
    {
        scale = std::clamp(scale, 1, 4);
        width = area.w / scale; height = area.h / scale;
    }
    void Close()
    {
        // Windows ends an owned window with its owner.
        for (auto &entry : windows)
            if (entry.second && entry.second->owner)
            {
                SeamlessShell::Owner(entry.second->handle, nullptr);
                entry.second->owner = 0;
            }
        windows.clear();
        items.clear();
        ordered.clear();
        mask = {};
        active = false;
        foreground = 0;
        claimed = false;
        SDL_SetCursor(SDL_GetDefaultCursor());
        SDL_ShowCursor(SDL_ENABLE);
    }
    bool Active() const { return active; }
    bool Contains(unsigned sdl_id) const
    {
        for (const auto &entry : windows)
            if (entry.second && SDL_GetWindowID(entry.second->window) == sdl_id) return true;
        return false;
    }
    // A point of a window of the view as a point of the guest's screen.
    bool Translate(unsigned sdl_id, int &x, int &y, unsigned &guest) const
    {
        for (const auto &entry : windows)
            if (entry.second && SDL_GetWindowID(entry.second->window) == sdl_id)
            {
                x = (x >= 0 ? x / scale : -((-x + scale - 1) / scale)) + entry.second->item.frame.left;
                y = (y >= 0 ? y / scale : -((-y + scale - 1) / scale)) + entry.second->item.frame.top;
                guest = entry.second->item.id;
                return true;
            }
        return false;
    }
    // The window of the view that has a point of the work area (pixels of
    // the PC), from the front, and where that window stands in the area.
    bool At(int x, int y, unsigned &sdl_id, int &left, int &top) const
    {
        const int guest_x = x / scale, guest_y = y / scale;
        for (const auto &item : items)
        {
            const auto found = windows.find(item.id);
            if (found == windows.end() || found->second->minimized || item.through) continue;
            for (const auto &rect : found->second->item.rects)
                if (rect.Holds(guest_x, guest_y))
                {
                    sdl_id = SDL_GetWindowID(found->second->window);
                    left = found->second->item.frame.left * scale; top = found->second->item.frame.top * scale;
                    return true;
                }
        }
        return false;
    }
    unsigned Guest(unsigned sdl_id) const
    {
        int x = 0, y = 0;
        unsigned guest = 0;
        Translate(sdl_id, x, y, guest);
        return guest;
    }
    bool HasFocus() const
    {
        SDL_Window *window = SDL_GetKeyboardFocus();
        return window && Contains(SDL_GetWindowID(window));
    }
    void Warp(int x, int y)
    {
        if (active && HasFocus()) SDL_WarpMouseGlobal(area.x + x * scale, area.y + y * scale);
    }
    // The host made a window of the view the active one: the guest gets a
    // moment to bring its own forward before the order is compared.
    void Activated() { order_held = SDL_GetTicks(); }
    bool WriteMask(const std::string &path, const SeamlessChoice &choice, const unsigned char *pixels)
    {
        Collect(choice, pixels);
        if (!pixels || !mask.width || !mask.height) return false;
        std::vector<unsigned> picture;
        HostSeamless::Compose(mask, pixels, picture);
        return HostSeamless::WriteAlpha(path.c_str(), picture, mask.width, mask.height);
    }
    void Present(SDL_Window *anchor, int with_scale, const SeamlessChoice &choice, const unsigned char *pixels, bool changed)
    {
        active = true;
        Collect(choice, pixels);
        if (!choice.windows)
        {
            HostSeamless::Item layer;
            layer.id = 0xfffffff0u;
            layer.title = "Neo98";
            layer.frame = {0, 0, mask.width, mask.height};
            layer.rects = mask.rects;
            layer.listed = true;
            items = {std::move(layer)};
        }
        Area(anchor, with_scale);
        const unsigned now = SDL_GetTicks();
        std::set<unsigned> present;
        std::vector<Native *> fresh_ones;
        for (auto item : items)
        {
            if (item.id == HostSeamless::PointerItem) continue;
            if (!item.minimized) item.frame = HostSeamless::Clipped(item.frame, mask.width, mask.height);
            if (!item.minimized && (item.frame.Empty() || item.rects.empty())) continue;
            const bool listed = item.listed && choice.listed;
            // A minimized window is its button on the taskbar and nothing else.
            if (item.minimized && !listed) continue;
            auto &pointer = windows[item.id];
            const bool fresh = !pointer;
            if (fresh)
            {
                pointer = std::make_unique<Native>();
                const int w = item.minimized ? 160 : (item.frame.right - item.frame.left) * scale;
                const int h = item.minimized ? 28 : (item.frame.bottom - item.frame.top) * scale;
                pointer->window = SDL_CreateWindow(item.title.empty() ? "Neo98" : item.title.c_str(),
                                                   area.x + item.frame.left * scale, area.y + item.frame.top * scale, w, h,
                                                   SDL_WINDOW_BORDERLESS | SDL_WINDOW_HIDDEN);
                if (!pointer->window)
                {
                    windows.erase(item.id);
                    continue;
                }
                pointer->handle = SeamlessShell::Adopt(pointer->window, item.id);
                SeamlessShell::Style(pointer->handle, listed, item.through, item.desktop);
                pointer->listed = listed;
                fprintf(stderr, "NEO98 seamless create hwnd=%x native=%u title=%s\n", item.id, SDL_GetWindowID(pointer->window),
                        item.title.c_str());
            }
            present.insert(item.id);
            Native &native = *pointer;
            if (native.listed != listed)
            {
                SeamlessShell::Style(native.handle, listed, item.through, item.desktop);
                native.listed = listed;
            }
            const bool title_changed = fresh || native.item.title != item.title;
            if (title_changed && !fresh) SDL_SetWindowTitle(native.window, item.title.empty() ? "Neo98" : item.title.c_str());
            SeamlessShell::GuestMinimized(native.handle, item.minimized);
            if (item.minimized)
            {
                native.item.id = item.id;
                native.item.title = item.title;
                native.item.listed = item.listed;
                if (fresh || title_changed || now - native.identity_checked >= 1000)
                {
                    Identity(native);
                    native.identity_checked = now;
                }
                if (fresh)
                {
                    SeamlessShell::Show(native.handle, true);
                    if (!native.handle) SDL_MinimizeWindow(native.window);
                }
                else if (!native.minimized)
                {
                    SeamlessShell::Minimize(native.handle, true);
                    if (!native.handle) SDL_MinimizeWindow(native.window);
                }
                native.minimized = true;
                continue;
            }
            const int w = item.frame.right - item.frame.left, h = item.frame.bottom - item.frame.top;
            const int x = area.x + item.frame.left * scale, y = area.y + item.frame.top * scale;
            const bool restored = native.minimized;
            const bool moved = fresh || restored || native.x != x || native.y != y;
            const bool resized = fresh || restored || w != native.width || h != native.height || scale != native.scale;
            const bool shape_changed = fresh || native.shape.size() != item.rects.size() ||
                                       (!item.rects.empty() && memcmp(native.shape.data(), item.rects.data(),
                                                                      item.rects.size() * sizeof(HostSeamless::Rect)));
            native.item = item;
            if (restored)
            {
                SeamlessShell::Minimize(native.handle, false);
                if (!native.handle) SDL_RestoreWindow(native.window);
                native.minimized = false;
            }
            if (moved || resized)
            {
                if (native.handle) SeamlessShell::Place(native.handle, x, y, w * scale, h * scale);
                else
                {
                    SDL_SetWindowPosition(native.window, x, y);
                    SDL_SetWindowSize(native.window, w * scale, h * scale);
                }
                native.x = x; native.y = y; native.width = w; native.height = h; native.scale = scale;
            }
            if (fresh || title_changed || now - native.identity_checked >= 1000)
            {
                Identity(native);
                native.identity_checked = now;
            }
            if (shape_changed || moved || resized)
            {
                Shape(native);
                native.shape = item.rects;
            }
            if (pixels && (changed || fresh || shape_changed || resized))
            {
                HostSeamless::ComposeItem(item, pixels, mask.width, mask.height, native.pixels);
                const unsigned long long picture = Hash(native.pixels);
                if (picture != native.picture || fresh || shape_changed || resized)
                {
                    SeamlessShell::Paint(native.handle, native.pixels.data(), w, h, scale);
                    native.picture = picture;
                    ++updates;
                }
            }
            if (fresh) fresh_ones.push_back(&native);
        }
        for (auto it = windows.begin(); it != windows.end();)
            if (!present.count(it->first))
            {
                fprintf(stderr, "NEO98 seamless close hwnd=%x\n", it->first);
                Disown(it->first);
                it = windows.erase(it);
            }
            else ++it;
        // A dialog of the guest stays in front of the window it belongs to.
        for (auto &entry : windows)
        {
            Native &native = *entry.second;
            if (native.item.id >= 0xffff0000u || native.item.desktop) continue;
            unsigned owner = User::Owner(native.item.id);
            const auto found = owner ? windows.find(owner) : windows.end();
            if (found == windows.end() || !found->second->handle || found->second->minimized) owner = 0;
            if (owner == native.owner) continue;
            SeamlessShell::Owner(native.handle, owner ? found->second->handle : nullptr);
            native.owner = owner;
        }
        // The order of the guest holds among its windows.
        std::vector<void *> order;
        for (const auto &item : items)
        {
            const auto found = windows.find(item.id);
            if (found == windows.end() || !found->second->handle || found->second->minimized || item.desktop || item.minimized) continue;
            order.push_back(found->second->handle);
        }
        const bool held = order_held && now - order_held < 150;
        if (!held && (order != ordered || !fresh_ones.empty() || now - order_checked >= 250))
        {
            SeamlessShell::Order(order.data(), unsigned(order.size()));
            ordered = order;
            order_checked = now;
        }
        for (Native *native : fresh_ones)
        {
            SeamlessShell::Show(native->handle, false);
            if (!native->handle) SDL_ShowWindow(native->window);
        }
        // The active window follows the guest's foreground window, once it
        // has a window here.
        claimed |= SeamlessShell::Active();
        if (const unsigned selected = User::GetForegroundWindow(); selected != foreground)
            if (const auto found = windows.find(selected); found != windows.end() && !found->second->minimized)
            {
                foreground = selected;
                SeamlessShell::Activate(found->second->handle, !claimed);
                claimed = true;
            }
        if (HasFocus()) Pointer();
        else
        {
            SDL_SetCursor(SDL_GetDefaultCursor());
            SDL_ShowCursor(SDL_ENABLE);
        }
    }
    // The window of the guest's foreground window becomes the active one of
    // the PC, when this program has the keyboard already.
    bool Raise(unsigned guest = 0)
    {
        if (!guest) guest = User::GetForegroundWindow();
        const auto found = windows.find(guest);
        if (found == windows.end() || found->second->minimized) return false;
        return SeamlessShell::Activate(found->second->handle);
    }
    unsigned Windows() const { return unsigned(windows.size()); }
    // The windows of the view, one line each, for a test.
    void Print(FILE *file) const
    {
        fprintf(file, "view seamless=%d windows=%zu updates=%llu area=%d,%d,%d,%d scale=%d desktop=%dx%d\n", active, windows.size(),
                updates, area.x, area.y, area.w, area.h, scale, mask.width, mask.height);
        for (const auto &entry : windows)
        {
            if (!entry.second) continue;
            const auto &native = *entry.second;
            int x = 0, y = 0;
            SDL_GetWindowPosition(native.window, &x, &y);
            fprintf(file, "window hwnd=%x native=%u x=%d y=%d width=%d height=%d listed=%d minimized=%d through=%d owner=%x "
                          "program=%s %s title=%s\n",
                    entry.first, SDL_GetWindowID(native.window), x, y, native.width * native.scale, native.height * native.scale,
                    native.listed, native.minimized, native.item.through, native.owner,
                    native.program.empty() ? "-" : native.program.c_str(), SeamlessShell::Describe(native.handle).c_str(),
                    native.item.title.c_str());
        }
    }
    void Describe(const char *path) const
    {
        // Written whole or not at all: a test reads it while the host runs.
        const std::string temporary = std::string(path) + ".part";
        FILE *file = fopen(temporary.c_str(), "w");
        if (!file) return;
        Print(file);
        fclose(file);
        remove(path);
        rename(temporary.c_str(), path);
    }
};
} // namespace WindowsHost
