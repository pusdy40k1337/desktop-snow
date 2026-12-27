#include "scene_windows.h"

#include <dwmapi.h>
#include <wingdi.h>
#include <winuser.h>

namespace snow::win {
namespace {
RectI Box(const RECT& r) { return {r.left, r.top, r.right, r.bottom}; }

bool Sample(HWND hwnd, SceneBody& out) {
  RECT raw{}, frame{};
  if (!GetWindowRect(hwnd, &raw) || !GetFrameBounds(hwnd, frame)) return false;
  out.raw = Box(raw);
  out.frame = Box(frame);
  if (out.raw.empty() || out.frame.empty()) return false;
  HRGN region = CreateRectRgn(0, 0, 0, 0);
  if (region) {
    const int kind = GetWindowRgn(hwnd, region);
    out.shaped = kind == NULLREGION;
    if (kind == SIMPLEREGION || kind == COMPLEXREGION) {
      const DWORD bytes = GetRegionData(region, 0, nullptr);
      // Cap untrusted geometry from third-party processes; fall back to the
      // DWM frame for pathological regions rather than stalling the renderer.
      if (bytes >= sizeof(RGNDATAHEADER) && bytes <= sizeof(RGNDATAHEADER) + 4096 * sizeof(RECT)) {
        std::vector<DWORD> buf((bytes + sizeof(DWORD) - 1) / sizeof(DWORD));
        auto* data = reinterpret_cast<RGNDATA*>(buf.data());
        if (GetRegionData(region, bytes, data) && data->rdh.iType == RDH_RECTANGLES &&
            data->rdh.nCount <= (bytes - sizeof(RGNDATAHEADER)) / sizeof(RECT)) {
          out.shaped = true;
          const auto* rects = reinterpret_cast<const RECT*>(data->Buffer);
          for (DWORD i = 0; i < data->rdh.nCount; ++i) out.region.push_back(Box(rects[i]));
        }
      }
    }
    DeleteObject(region);
  }
  const auto style = GetWindowLongW(hwnd, GWL_STYLE);
  if (!out.shaped && IsWindows11() && !IsZoomed(hwnd) && (style & (WS_CAPTION | WS_THICKFRAME))) {
    DWORD pref = 0;
    DwmGetWindowAttribute(hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &pref, sizeof(pref));
    const float scale = float(GetDpiForWindow(hwnd)) / 96.f;
    out.corner = (pref == 1 ? 0.f : pref == 3 ? 4.f : 8.f) * scale;
  }
  return true;
}
}  // namespace

bool MeasureSceneBody(HWND hwnd, DWORD ownPid, HWND settings, SceneBody& result) {
  DWORD pid = 0;
  if (!GetWindowThreadProcessId(hwnd, &pid) || (pid == ownPid && hwnd != settings) ||
      !IsWindowVisible(hwnd) || IsIconic(hwnd) || IsCloaked(hwnd)) return false;
  const LONG ex = GetWindowLongW(hwnd, GWL_EXSTYLE);
  if ((GetWindowLongW(hwnd, GWL_STYLE) & WS_CHILD) ||
      (ex & (WS_EX_LAYERED | WS_EX_TRANSPARENT)) == (WS_EX_LAYERED | WS_EX_TRANSPARENT) ||
      !DesktopBodyClass(WindowClass(hwnd))) return false;
  if (ex & WS_EX_LAYERED) {
    BYTE alpha = 255;
    DWORD flags = 0;
    if (GetLayeredWindowAttributes(hwnd, nullptr, &alpha, &flags) && (flags & LWA_ALPHA) && !alpha) return false;
  }
  SceneBody b;
  b.hwnd = hwnd;
  b.pid = pid;
  if (!Sample(hwnd, b)) return false;
  result = std::move(b);
  return true;
}

void AppendLiveSceneBody(const SceneBody& b, std::vector<MaskPart>& out) {
  DWORD pid = 0;
  RECT raw{};
  if (!GetWindowThreadProcessId(b.hwnd, &pid) || pid != b.pid || !IsWindowVisible(b.hwnd) ||
      IsIconic(b.hwnd) || IsCloaked(b.hwnd) || !GetWindowRect(b.hwnd, &raw)) return;
  const auto live = Box(raw);
  if (live.width() == b.raw.width() && live.height() == b.raw.height()) {
    AddDesktopMask(out, b.frame.offset(live.left - b.raw.left, live.top - b.raw.top), live, b.shaped, b.region, b.corner);
  } else {
    // GetWindowRgn coordinates and DWM insets can change on resize/maximize.
    // Never stretch a shell-supplied shape or keep a full-screen stale hole.
    SceneBody fresh;
    if (Sample(b.hwnd, fresh))
      AddDesktopMask(out, fresh.frame, fresh.raw, fresh.shaped, fresh.region, fresh.corner);
  }
}
void SampleDesktopMask(HWND settings,std::vector<MaskPart>& out) {
  struct Context {HWND settings;std::vector<MaskPart>& out;DWORD ownPid;} c{settings,out,GetCurrentProcessId()};
  EnumWindows([](HWND hwnd,LPARAM param)->BOOL {
    auto& c=*reinterpret_cast<Context*>(param);
    SceneBody b;
    if(MeasureSceneBody(hwnd,c.ownPid,c.settings,b))
      AddDesktopMask(c.out,b.frame,b.raw,b.shaped,b.region,b.corner);
    return TRUE;
  },reinterpret_cast<LPARAM>(&c));
}

HRGN DesktopInputRegion(RectI monitor, RectI work, std::span<const MaskPart> bodies, std::span<const RectI> foregroundUi) {
  const auto local = work.intersect(monitor).offset(-monitor.left, -monitor.top);
  HRGN dest = CreateRectRgn(local.left, local.top, local.right, local.bottom); // taskbar/tray stays interactive
  if (!dest) return nullptr;
  auto combine = [&](RectI r, float radius, int op) {
    if (!r.intersects(monitor)) return true;
    r = r.offset(-monitor.left, -monitor.top);
    const int dia = int(std::lround(radius * 2));
    HRGN part = dia > 0 ? CreateRoundRectRgn(r.left, r.top, r.right + 1, r.bottom + 1, dia, dia)
                        : CreateRectRgn(r.left, r.top, r.right, r.bottom);
    const bool ok = part && CombineRgn(dest, dest, part, op) != ERROR;
    if (part) DeleteObject(part);
    return ok;
  };
  for (const auto& b : bodies) if (!combine(b.rect, b.radius, RGN_DIFF)) { DeleteObject(dest); return nullptr; }
  for (auto r : foregroundUi) if (!combine(r.intersect(work).intersect(monitor), 0, RGN_OR)) { DeleteObject(dest); return nullptr; }
  return dest;
}
}  // namespace snow::win
