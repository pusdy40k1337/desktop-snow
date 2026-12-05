#pragma once

#include <optional>

#include "geom.h"

namespace snow {

struct DragSample {
  Vec2d lead;
  bool resized = false;
};

class DragMotion {
 public:
  // Call with no bounds on a missed sample or when the drag ends.
  // Time and refresh period are in seconds, bounds and lead in physical pixels.
  DragSample sample(uint64_t window, std::optional<RectI> bounds, double now, double period);

 private:
  uint64_t window_ = 0;
  std::optional<RectI> previous_;
  double previousTime_ = 0;
  Vec2d velocity_;
  bool stationary_ = false;
};

}  // namespace snow
