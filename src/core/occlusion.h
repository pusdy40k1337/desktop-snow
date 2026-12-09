#pragma once
// Portable 2D occlusion rules for everything that lives on the desktop level:
// guests, taskbar decorations, falling flakes and z-ordered snow objects.
#include <algorithm>
#include <span>
#include <vector>

#include "geom.h"

namespace snow {

// Visible-frame rectangle of one window plus its z-order (0 = topmost).
struct OccluderRect {
  RectI rect;
  int z = 0;
};

// Exact 2D intersections of `area` with the visible window bodies.
inline std::vector<RectI> WindowBodyOccluders(RectI area, std::span<const RectI> windows) {
  std::vector<RectI> out;
  if (area.empty()) return out;
  for (const RectI& w : windows) {
    const RectI overlap = area.intersect(w);
    if (!overlap.empty()) out.push_back(overlap);
  }
  return out;
}

// Windows strictly above `hostZ` occlude an object anchored to hostZ.
inline std::vector<RectI> OccludersAbove(int hostZ, std::span<const OccluderRect> windows) {
  std::vector<RectI> out;
  for (const OccluderRect& w : windows)
    if (w.z < hostZ) out.push_back(w.rect);
  return out;
}

// A flake is visible above a window's top edge and hidden inside its body.
inline bool PointInsideWindowBody(float x, float y, const RectI& window) {
  return x >= static_cast<float>(window.left) && x < static_cast<float>(window.right) &&
         y >= static_cast<float>(window.top) && y < static_cast<float>(window.bottom);
}

inline bool PointOccludedByWindows(float x, float y, std::span<const RectI> windows) {
  for (const RectI& w : windows)
    if (PointInsideWindowBody(x, y, w)) return true;
  return false;
}

// Piles, balls and snowmen standing on top of a window stay visible over that
// window's own frame but are hidden by any window above their host.
inline bool SnowObjectVisibleAt(float x, float y, int hostZ, std::span<const OccluderRect> windows) {
  for (const OccluderRect& w : windows)
    if (w.z < hostZ && PointInsideWindowBody(x, y, w.rect)) return false;
  return true;
}

}  // namespace snow
