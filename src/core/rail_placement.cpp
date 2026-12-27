#include "rail_placement.h"
#include "window_canvas.h"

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

std::optional<BottomRailBar> BottomRailTaskbar(RectI monitor, RectI work, std::span<const RectI> bars) {
  if (work.empty()) return {};
  std::optional<BottomRailBar> bottom;
  for (const RectI& b : bars) {
    const RectI visible = monitor.intersect(b);
    if (visible.empty() || b.width() < b.height() ||
        visible.bottom != monitor.bottom || visible.top != work.bottom ||
        visible.top - monitor.top <= monitor.bottom - visible.bottom ||
        visible.width() < work.width()/2) continue;
    if (!bottom || visible.width() > bottom->visible.width()) bottom = BottomRailBar{visible,b.height()};
  }
  return bottom;
}

RailPlacement PlaceRailway(RectI work, float dpiScale, float trainLength,
                           std::optional<BottomRailBar> bottomBar) {
  const float dpi = dpiScale > 0 ? dpiScale : 1.f;
  const float s = trainLength > 1.f ? trainLength / kRailArtLength : 330.f * dpi / kRailArtLength;
  const float reserve = std::ceil(kRailArtBottom * s + kRailGapDips * dpi + 1.f);
  const float floor = float(work.bottom);
  RailPlacement result{work, floor - reserve, floor, s, s, kRailWorkerMaxSink, work, {}};
  if (work.empty() || !bottomBar || bottomBar->visible.empty() || bottomBar->visible.top != work.bottom)
    return result;

  const int h = bottomBar->visible.height();
  const int fullH = std::max(h,bottomBar->fullHeight);
  // Native taskbar icons normally occupy its central band. Use only a thin
  // lane inside the actual visible top edge, never a guessed horizontal icon
  // group. Leave at least four fifths of even a small bar completely clear.
  // A hidden 1-2px strip has no room; during reveal interpolate the desktop
  // track into the lane with the measured shell position, rather than popping.
  const int laneHeight = std::min({h, fullH/5, int(std::floor(6.f*dpi)),
                                  int(std::max(0.f, std::floor((fullH-16.f*dpi)*.5f)))});
  if (laneHeight < 2) return result;
  result.taskbarLane = RectI(work.left, work.bottom, work.right, work.bottom+laneHeight);
  result.clip.bottom = result.taskbarLane.bottom;
  const float wheelInset = std::min(std::max(1.f, std::floor(dpi)), float(laneHeight)-1.f);
  const float reveal = smoothstep(2.f*dpi, std::min(float(fullH),12.f*dpi), float(h));
  result.wheelY = lerpf(result.wheelY, floor + wheelInset, reveal);
  // Preserve the horizontal atlas texture, train length and speed. Fit the
  // complete track tile incl. an installing joint and the wheel/head contact
  // into this narrow vertical lane instead of hiding the bottom of the ties.
  const float room = float(result.clip.bottom)-result.wheelY-.5f;
  result.tileScaleY = std::min(s, room/kRailArtBottom);
  // Keep the original sprite scale and timing. Restrict only worker sink so
  // even a retreating or hammering worker doesn't enter the icon band.
  result.maxWorkerSink = std::min(kRailWorkerMaxSink,
      room/s-kRailWorkerFootOffset-kRailWorkerArtBottom);
  return result;
}

std::vector<RectI> RailwayVisibleRects(const RailPlacement& route, std::span<const RectI> controls) {
  std::vector<RectI> holes;
  for (const auto& control : controls) {
    // This protection is railway-only and is applied to its paint rather
    // than clearing the shared overlay or interfering with taskbar clicks.
    const RectI padded{control.left-1,control.top-1,control.right+1,control.bottom+1};
    const RectI cut=route.taskbarLane.intersect(padded);
    if (!cut.empty()) holes.push_back(cut);
  }
  return SubtractCanvasOcclusion(route.clip,holes);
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
