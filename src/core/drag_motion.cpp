#include "drag_motion.h"

namespace snow {

DragSample DragMotion::sample(uint64_t window, std::optional<RectI> bounds, double now, double period) {
  const auto previous = window == window_ ? previous_ : std::nullopt;
  const double dt = now - previousTime_;
  window_ = window;
  previous_ = bounds;
  previousTime_ = now;

  if (!previous || !bounds) {
    velocity_ = {};
    return {};
  }
  const bool resized = bounds->width() != previous->width() || bounds->height() != previous->height();
  const Vec2d displacement(static_cast<double>(bounds->left) - previous->left,
                           static_cast<double>(bounds->top) - previous->top);
  if (resized || dt <= 0 || (displacement.x == 0 && displacement.y == 0)) {
    velocity_ = {};
    return {{}, resized};
  }
  constexpr double alpha = 0.6;
  velocity_ = velocity_ * (1 - alpha) + displacement * (alpha / dt);
  const Vec2d lead = velocity_ * (0.5 * period);
  return {{std::clamp(lead.x, -20.0, 20.0), std::clamp(lead.y, -20.0, 20.0)}, false};
}

}  // namespace snow
