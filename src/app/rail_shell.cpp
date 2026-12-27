#include "rail_shell.h"

namespace snow::win {
namespace {
struct ControlScan {
  RectI bar;
  std::vector<RectI> controls;
};
BOOL CALLBACK RailControlProc(HWND hwnd, LPARAM lp) {
  if (!IsWindowVisible(hwnd)) return TRUE;
  auto& scan=*reinterpret_cast<ControlScan*>(lp);
  const auto cls=WindowClass(hwnd);
  if (cls!="Button" && cls!="Static" && cls!="ToolbarWindow32" &&
      cls!="MSTaskListWClass" && cls!="TrayClockWClass" && cls!="Start") return TRUE;
  RECT raw{};
  if (!GetWindowRect(hwnd,&raw)) return TRUE;
  RectI r{raw.left,raw.top,raw.right,raw.bottom};
  // A full-height toolbar/button is typically its click target, not actual
  // icon pixels. Do not make the train disappear behind such a host window.
  if (r.empty() || r.height()>=scan.bar.height()*0.85f || r.top<scan.bar.top ||
      r.bottom>scan.bar.bottom) return TRUE;
  r=scan.bar.intersect(r);
  if (!r.empty()) scan.controls.push_back(r.offset(-scan.bar.left,-scan.bar.top));
  return TRUE;
}
}
std::vector<RectI> RailShellControls(HWND taskbar, RectI taskbarBounds) {
  ControlScan scan{taskbarBounds,{}};
  if (taskbar && !taskbarBounds.empty()) EnumChildWindows(taskbar,RailControlProc,reinterpret_cast<LPARAM>(&scan));
  return scan.controls;
}
} // namespace snow::win
