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

int MoveHeldSnowball(World& world, SnowballRollState& b, Vec2 pointer) {
  const float x = pointer.x, y = pointer.y;
  const Surface* s = world.surface(b.surface);
  uint64_t detached = 0;
  int fallDirection = 0;
  if (b.rolling && s && s->active) {
    const float top = static_cast<float>(s->rect.top);
    b.pointerToBottom += top - (b.y + b.radius);
    const float wantedBottom = y + b.pointerToBottom;
    if (!BallInHoldCorridor(wantedBottom, top, s->scale) && !(s->isTaskbar && wantedBottom >= top)) {
      detached = s->id;  // deliberate lift or transfer to a different edge
      b.rolling = false;
    } else if (BallOutsideEdge(x, static_cast<float>(s->rect.left), static_cast<float>(s->rect.right))) {
      // On a window, roll the last part of the stroke up to the edge before falling.
      if (s->isTaskbar) b.rolling = false;
      else fallDirection = x < s->rect.left ? -1 : 1;
    }
  } else {
    b.rolling = false;
  }

  if (!b.rolling) {
    const float previousBottom = b.y + b.radius;
    const float wantedBottom = y + b.pointerToBottom;
    b.flightX = x;
    b.y = wantedBottom - b.radius;
    const auto& order = world.drawOrder();
    s = nullptr;
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
      const Surface* candidate = *it;
      if (!candidate->active || candidate->id == detached) continue;
      const float top = static_cast<float>(candidate->rect.top);
      if (candidate->isTaskbar) {
        if (x >= candidate->rect.left && x < candidate->rect.right &&
            (wantedBottom >= top || BallInTaskbarZone(wantedBottom, b.y, top, candidate->scale))) {
          s = candidate;
        }
      } else {
        // A window catches the ball when it reaches the roof from either side.
        // A ball held well above the roof stays free for stacking.
        const bool reached = BallInHoldCorridor(wantedBottom, top, candidate->scale) ||
                             (previousBottom <= top && wantedBottom >= top);
        if (reached && BallRoofCaptures(std::min(previousBottom, wantedBottom), top, x,
                                        static_cast<float>(candidate->rect.left),
                                        static_cast<float>(candidate->rect.right), b.radius)) {
          s = candidate;
          break;
        }
      }
    }
    if (!s) return 0;
    b.surface = s->id;
    b.localX = x - static_cast<float>(s->rect.left);
    b.pointerToBottom = static_cast<float>(s->rect.top) - y;
    b.rolling = true;
  }

  const float lx = std::clamp(x - static_cast<float>(s->rect.left), 0.f, s->pile.width());
  const float dx = lx - b.localX;
  if (std::fabs(dx) > 0.01f) {
    b.radius = world.scoopSnowball(b.surface, b.localX, lx, b.radius, b.radius0, b.area);
    b.spin += dx / std::max(4.f, b.radius);
    world.pressPile(b.surface, lx, b.radius);
  }
  b.localX = lx;
  b.flightX = x;
  b.y = BallSurfaceCenterY(static_cast<float>(s->rect.top), b.radius);
  b.rolling = fallDirection == 0;
  return fallDirection;
}

}  // namespace snow
