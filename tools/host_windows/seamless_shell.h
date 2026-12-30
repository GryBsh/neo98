// SPDX-License-Identifier: GPL-2.0-or-later
// The Win32 part of the seamless view of the Windows host
// (tools/host_windows/seamless.h): what a window of the PC's desktop that
// shows one window of Windows 98 needs beyond SDL. Compiled against the real
// Windows headers (tools/host_windows/seamless_shell.cpp); the host, which is
// compiled against the POSIX layer, sees only this header.
#pragma once
#include <string>

struct SDL_Window;

namespace SeamlessShell
{
struct Rect { int left = 0, top = 0, right = 0, bottom = 0; };
// What the person asked of a window through the PC's desktop: its button on
// the taskbar, Alt+F4, the taskbar's "Close window". The guest decides what
// becomes of it, and the window of the PC follows the guest's.
enum class Wish { Close, Minimize, Restore };
struct Event { Wish wish = Wish::Close; unsigned guest = 0; };

// The Win32 window of an SDL window, taken into the view as the picture of
// the guest window `guest`. Null without a Win32 window (the dummy driver of
// the tests): every function below takes that and does nothing.
void *Adopt(SDL_Window *window, unsigned guest);
// `listed`: a button on the taskbar and a place in Alt+Tab. `through`: the
// mouse passes through it. `back`: behind every other window (the icons of
// the desktop). Set while the window is hidden; a shown one is hidden for it.
void Style(void *window, bool listed, bool through, bool back);
// The window of the PC that owns this one (a dialog over its program), or
// null. An owned window stays in front of its owner.
void Owner(void *window, void *owner);
// Position and size in pixels of the PC's desktop, without a change of the
// stacking order or of the active window.
void Place(void *window, int x, int y, int width, int height);
// What of the window is there at all, in its own pixels.
void Shape(void *window, const Rect *rects, unsigned count);
// The picture: ARGB rows of `width`, each pixel `scale` pixels of the PC
// wide and high. The rows stay the caller's and must live until the next
// call or the window's end: the window paints from them when Windows asks.
void Paint(void *window, const unsigned *argb, int width, int height, int scale);
// Shown without becoming the active window, with its first picture already
// in it. `minimized`: as a button on the taskbar only.
void Show(void *window, bool minimized);
void Minimize(void *window, bool minimized);
bool Minimized(void *window);
// The guest holds this window minimized: a click on its taskbar button asks
// the guest (Wish::Restore) and does not restore the window of the PC itself.
void GuestMinimized(void *window, bool minimized);
// The windows from front to back: each stands in front of the next one on
// the PC's desktop, with windows of other programs between them left alone
// where the order already holds.
void Order(void *const *windows, unsigned count);
// The active window of the PC, when a window of this program already is:
// a window of the guest never takes the keyboard from another program.
// `first`: also when none is, for the first window of a view that has just
// started; Windows itself refuses that while the person works elsewhere.
bool Activate(void *window, bool first = false);
// A window of this view (or the host's own window) is the active one.
bool Active();
bool IsActive(void *window);
// The program of the guest behind the window: windows of one program share
// a button group on the taskbar, apart from those of other programs.
void Program(void *window, const char *name);
bool Next(Event &event);
// One line for a test: the place, the styles, the owner, the shape's
// bounds and rectangles, and the position in the stacking order.
std::string Describe(void *window);
}
