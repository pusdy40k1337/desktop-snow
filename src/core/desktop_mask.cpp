#include "desktop_mask.h"

namespace snow {

bool DesktopBodyClass(std::string_view cls) {
  // The shell wallpaper, taskbars and our rendering/input HWNDs are not app
  // bodies. Other app windows need not have a caption, an owner or a snow edge.
  if (cls.starts_with("DesktopSnowOverlay.") || cls.starts_with("DesktopSnowDecorate.") ||
      cls.starts_with("DesktopSnowControl.")) return false;
  constexpr std::string_view ignored[] = {"WorkerW", "Progman", "Shell_TrayWnd", "Shell_SecondaryTrayWnd",
      "DesktopSnowCanvas", "SysShadow", "IME", "MSCTFIME UI", "ForegroundStaging",
      "Shell_LightDismissOverlay", "ApplicationManager_DesktopShellWindow"};
  for (auto skip : ignored) if (cls == skip) return false;
  return !cls.empty();
}

void AddDesktopMask(std::vector<MaskPart>& out, RectI frame, RectI raw,
                    bool shaped, std::span<const RectI> localRegion, float corner) {
  if (frame.empty()) return;
  if (!shaped) {
    out.push_back({frame, std::clamp(corner, 0.f, 0.5f * std::min(frame.width(), frame.height()))});
    return;
  }
  // An explicitly empty window region is not the default rectangular window.
  for (auto local : localRegion) {
    const auto r = frame.intersect(local.offset(raw.left, raw.top));
    if (!r.empty()) out.push_back({r, 0});
  }
}

bool InsideDesktopBody(std::span<const MaskPart> parts, int x, int y) {
  for (const auto& p : parts) {
    const auto& r = p.rect;
    if (!r.contains(x, y)) continue;
    if (p.radius <= 0.f) return true;
    const float px = float(x) + .5f, py = float(y) + .5f;
    const float dx = px - std::clamp(px, r.left + p.radius, r.right - p.radius);
    const float dy = py - std::clamp(py, r.top + p.radius, r.bottom - p.radius);
    if (dx * dx + dy * dy <= p.radius * p.radius) return true;
  }
  return false;
}

}  // namespace snow
