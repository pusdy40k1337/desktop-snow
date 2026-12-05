#include "snowball.h"

#include "world.h"

namespace snow {

float BallSurfaceCenterY(float surfaceTop, float radius) {
  return surfaceTop - radius;
}

float GrowSnowball(float& area, float eatenMass, float minRadius) {
  constexpr float growthFactor = 1.f;  // ball area in px² per height-px collected
  const float maxRadius = std::max(minRadius, std::min(34.f, minRadius * 7.5f));
  const float minArea = kPi * minRadius * minRadius;
  const float maxArea = kPi * maxRadius * maxRadius;
  area = std::min(maxArea, std::max(area, minArea) + eatenMass * growthFactor);
  return std::clamp(std::sqrt(area / kPi), minRadius, maxRadius);
}

bool SnowballSurfaceHit(RectI edge, float clickX, float clickY, float pileWidth,
                        float columnStep, std::span<const float> heights) {
  const float localX = clickX - static_cast<float>(edge.left);
  if (localX < 0.f || localX >= pileWidth || clickX >= edge.right || heights.empty()) return false;
  const auto column = std::min(static_cast<size_t>(localX / columnStep), heights.size() - 1);
  const float localSnowHeight = heights[column];
  const float top = static_cast<float>(edge.top);
  return localSnowHeight >= 2.f && clickY >= top - localSnowHeight - 2.f && clickY <= top + 1.f;
}

SnowballRoll MoveHeldSnowball(World& world, SnowballRollState& b, std::optional<Vec2> pointer) {
  const Surface* s = world.surface(b.surface);
  if (!s || !s->active) return SnowballRoll::SupportLost;

  const float left = static_cast<float>(s->rect.left);
  const float right = static_cast<float>(s->rect.right);
  const float top = static_cast<float>(s->rect.top);
  const float x = pointer ? pointer->x + b.grabOffsetX : left + b.localX;
  const float desiredY = pointer ? pointer->y + b.grabOffsetY : b.y;
  if (!b.lifted && pointer && desiredY + b.radius < top - 14.f) b.lifted = true;
  if (b.lifted && pointer) {
    const bool backOnSurface = desiredY + b.radius >= top - 14.f && x >= left && x <= right;
    if (!backOnSurface) {
      // Airborne hold: the ball follows the cursor exactly, no surface snapping.
      b.flightX = x;
      b.y = desiredY;
      b.localX = std::clamp(x - left, 0.f, s->pile.width());
      return SnowballRoll::Held;
    }
    b.lifted = false;  // lowered back onto the edge: resume rolling
  }
  const float lx = std::clamp(x - left, 0.f, s->pile.width());
  const float dx = lx - b.localX;
  if (std::fabs(dx) > 0.01f) {
    b.radius = world.scoopSnowball(b.surface, b.localX, lx, b.radius, b.radius0, b.area);
    b.spin += dx / std::max(4.f, b.radius);
  }
  b.localX = lx;
  b.flightX = std::clamp(x, left, right);
  b.y = BallSurfaceCenterY(top, b.radius);
  if (x < left) return SnowballRoll::FellLeft;
  if (x > right) return SnowballRoll::FellRight;
  return SnowballRoll::Held;
}

const SnowballSphere* SnowballAt(std::span<const SnowballSphere> balls, Vec2 point) {
  for (auto it = balls.rbegin(); it != balls.rend(); ++it) {
    if (BallHitTest(point.x, point.y, it->center.x, it->center.y, it->radius)) return &*it;
  }
  return nullptr;
}

void SnowballButton::capture(uint32_t time) {
  pressedAt_ = time;
  captured_ = true;
}

bool SnowballButton::release(uint32_t time) {
  // Both Win32 timestamps are millisecond tick counts with 32-bit wraparound.
  if (!captured_ || time - pressedAt_ > UINT32_MAX / 2) return false;
  captured_ = false;
  return true;
}

}  // namespace snow
