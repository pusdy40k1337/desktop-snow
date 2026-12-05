#include "drag_motion.h"

namespace snow {

DragSample DragMotion::sample(uint64_t window, std::optional<RectI> bounds, double now, double period) {
  if (bounds && (bounds->empty() || !std::isfinite(now))) bounds.reset();
  const auto previous = window == window_ ? previous_ : std::nullopt;
  const double dt = now - previousTime_;
  window_ = window;
  previous_ = bounds;
  previousTime_ = now;

  const bool resized = previous && bounds &&
      (bounds->width() != previous->width() || bounds->height() != previous->height());
  if (!previous || !bounds || resized || !std::isfinite(dt) || dt <= 0) {
    velocity_ = {};
    stationary_ = false;
    return {{}, resized};
  }
  const Vec2d displacement(static_cast<double>(bounds->left) - previous->left,
                           static_cast<double>(bounds->top) - previous->top);
  if (displacement.x == 0 && displacement.y == 0) {
    velocity_ = stationary_ ? Vec2d{} : velocity_ * 0.15;
    stationary_ = true;
  } else {
    constexpr double alpha = 0.85;
    velocity_ = velocity_ * (1 - alpha) + displacement * (alpha / dt);
    stationary_ = false;
  }
  const Vec2d lead = velocity_ * (1.85 * period);
  return {{std::clamp(lead.x, -56.0, 56.0), std::clamp(lead.y, -56.0, 56.0)}, false};
}

}  // namespace snow
