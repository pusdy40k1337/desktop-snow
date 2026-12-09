#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "geom.h"

namespace snow {

struct HorizontalInterval {
  int left, right;
  bool operator==(const HorizontalInterval&) const = default;
};

struct TrainWindow {
  RectI bounds;
  std::string className;
  bool visible = true;
  bool iconic = false;
  std::optional<bool> cloaked;
};

bool IsTrainOccluderClass(std::string_view className);
std::vector<HorizontalInterval> VisibleTrainIntervals(RectI strip, std::span<const TrainWindow> windows);
// Strict 2D occlusion: the exact intersection of the train strip with every
// visible, non-cloaked, non-iconic window rectangle. A window above the strip
// yields nothing; a window that only overlaps the top hides only that part.
std::vector<RectI> VisibleTrainRects(RectI strip, std::span<const TrainWindow> windows);

}  // namespace snow
