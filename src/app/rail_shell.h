#pragma once
#include "platform.h"
namespace snow::win {
// Read physical bounds of visible inset taskbar controls only, relative to
// the taskbar HWND. Full-height containers and XAML host surfaces expose no
// trustworthy icon geometry: use the conservative lane for those instead.
std::vector<RectI> RailShellControls(HWND taskbar, RectI taskbarBounds);
} // namespace snow::win
