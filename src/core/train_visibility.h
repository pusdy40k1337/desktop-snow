#pragma once

#include <span>
#include <string_view>
#include <vector>

#include "geom.h"

namespace snow {

struct HorizontalInterval {
  int left, right;
  bool operator==(const HorizontalInterval&) const = default;
};

bool IsTrainOccluderClass(std::string_view className);
// Bounds are for visible, non-minimized windows, in physical screen pixels.
std::vector<HorizontalInterval> VisibleTrainIntervals(RectI strip, std::span<const RectI> windows);

}  // namespace snow
