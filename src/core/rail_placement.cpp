#include "rail_placement.h"

namespace snow {

RectI RailWorkArea(RectI monitor, RectI work, std::span<const RectI> bars) {
  RectI area = monitor.intersect(work.empty() ? monitor : work);
  for (const RectI& b : bars) {
    const auto visible = monitor.intersect(b);
    if (visible.empty()) continue;
    if (b.width() >= b.height()) {
      // Shell taskbars can slide partly offscreen (including an auto-hidden
      // 1–2 pixel edge), or have rounded/inset frames. Choose the nearer edge,
      // after intersecting in absolute physical pixels, not local coordinates.
      if (visible.top - monitor.top <= monitor.bottom - visible.bottom)
        area.top = std::max(area.top, visible.bottom);
      else
        area.bottom = std::min(area.bottom, visible.top);
    } else {
      if (visible.left - monitor.left <= monitor.right - visible.right)
        area.left = std::max(area.left, visible.right);
      else
        area.right = std::min(area.right, visible.left);
    }
  }
  return area.empty() ? RectI{} : area;
}

RailPlacement PlaceRailway(RectI work, float dpiScale, float trainLength) {
  const float dpi = dpiScale > 0 ? dpiScale : 1.f;
  const float s = trainLength > 1.f ? trainLength / kRailArtLength : 330.f * dpi / kRailArtLength;
  // Reserve the full, *unclipped* construction envelope. One pixel of
  // antialias/filter slack is in addition to the requested visual gap.
  const float reserve = std::ceil(kRailArtBottom * s + kRailGapDips * dpi + 1.f);
  const float floor = float(work.bottom);
  return {work, floor - reserve, floor, s};
}

float RailTileTop(float u, bool reduced) {
  return kRailTileGroundTop + (reduced ? 0.f : kRailTileBuildOffset * (1.f - clampf(u,0.f,1.f)));
}

float RailWorkerSink(float opacity, bool reduced) {
  // Workers still emerge, carry and retreat with their original alpha and
  // timing. Previously a 65-unit sink was abruptly cropped at +12.5. Keep
  // the entire worker frame inside the same envelope as a moving tie.
  return reduced ? 0.f : kRailWorkerMaxSink * (1.f - clampf(opacity,0.f,1.f));
}

} // namespace snow
