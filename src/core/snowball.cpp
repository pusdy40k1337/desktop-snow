#include "snowball.h"

#include "world.h"
#include "window_canvas.h"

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
    world.scoopSnowball(b, b.localX, lx);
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

namespace snow {

void ThrowHistory::start(Vec2 p, uint32_t ms) {
  count_ = next_ = 0;
  sample(p, ms);
}

void ThrowHistory::sample(Vec2 p, uint32_t ms) {
  if (count_) {
    auto& last = ring_[(next_ - 1u) % ring_.size()];
    if (ms - last.ms > UINT32_MAX / 2) return;
    if (last.p.x == p.x && last.p.y == p.y) return;
    if (last.ms == ms) {
      last.p = p;
      return;
    }
    // A fresh stroke after a long hold needs a nearby stationary baseline.
    if (ms - last.ms > 60) {
      count_ = 1;
      last.ms = ms - 16;
    }
  }
  ring_[next_++ % ring_.size()] = {p, ms};
  if (count_ < ring_.size()) ++count_;
}

Vec2 ThrowHistory::velocity(uint32_t ms) const {
  if (count_ < 2) return {};
  const auto& end = ring_[(next_ - 1u) % ring_.size()];
  if (ms - end.ms > 60) return {};
  Vec2 v{};
  for (unsigned i = 2; i <= count_; ++i) {
    const auto& a = ring_[(next_ - i) % ring_.size()];
    const auto age = end.ms - a.ms;
    if (age > 90) break;
    v = (end.p - a.p) * (1000.f / static_cast<float>(age));
    if (age >= 45) break;
  }
  const float speed = v.length();
  return speed > kBallMaxThrow ? v * (kBallMaxThrow / speed) : v;
}

uint64_t BallLayer(uint64_t support, bool lifted, bool flying) {
  return lifted || flying ? 0 : support;
}

void AdvanceBall(Vec2& p, Vec2& v, float& spin, float r, RectI bounds, float dt) {
  const Vec2 old = v;
  v = (v + Vec2(0, kBallGravity * dt)) * std::exp(-0.23f * dt);
  const Vec2 delta = (old + v) * (0.5f * dt);
  p = p + delta;
  spin += delta.x / std::max(1.f, r);
  if (p.x < bounds.left + r) {
    p.x = bounds.left + r;
    v.x = std::fabs(v.x) * 0.72f;
  } else if (p.x > bounds.right - r) {
    p.x = bounds.right - r;
    v.x = -std::fabs(v.x) * 0.72f;
  }
  if (p.y < bounds.top + r) {
    p.y = bounds.top + r;
    v.y = std::fabs(v.y) * 0.68f;
  }
}

BallContact FindBallContact(const World& world, std::span<const WindowInput> windows,
                            Vec2 a, Vec2 b, float r) {
  BallContact hit;
  int z = 0;
  for (const Surface* s : world.drawOrder()) {
    if (!s->active || (hit.id && s->z >= z)) continue;
    const RectI box = s->rect;
    const bool left = a.x + r <= box.left && b.x + r >= box.left && b.x > a.x;
    const bool right = a.x - r >= box.right && b.x - r <= box.right && b.x < a.x;
    const bool side = !s->isTaskbar && (left || right) && b.y >= box.top && b.y < box.bottom;
    const float x = side ? static_cast<float>(left ? box.left : box.right - 1) : b.x;
    if (x < box.left || x >= box.right) continue;
    const float top = World::SurfaceY(*s, x);
    if (!side) {
      if (b.y < a.y || b.y + r < top) continue;
      if (!s->isTaskbar && (!BallOnEdgeSpan(x, box.left, box.right, r) ||
          a.y + r > World::SurfaceY(*s, a.x) + 2.5f)) continue;
    }
    const float y = side ? b.y : top;
    if (std::any_of(windows.begin(), windows.end(), [&](const WindowInput& w) {
          return w.id != s->id && w.z < s->z && w.rect.containsF(x, y);
        })) continue;
    hit = {s->id, side, top};
    z = s->z;
  }
  return hit;
}

BallResponse ResolveContact(Vec2& v, bool side) {
  const float normal = std::fabs(side ? v.x : v.y);
  if (BallShatters(normal)) return BallResponse::Break;
  if (side) {
    v.x *= -0.48f;
    return BallResponse::Bounce;
  }
  v.x *= 0.8f;
  v.y = BallBounceSpeed(normal);
  return v.y < 0.f ? BallResponse::Bounce : BallResponse::Roll;
}

std::vector<RectI> BurstVisibleBands(RectI bounds, uint64_t host, std::span<const WindowInput> windows,
                                    std::span<const RectI> menus) {
  const auto owner = std::find_if(windows.begin(), windows.end(), [host](const auto& w) { return w.id == host; });
  std::vector<RectI> masks(menus.begin(), menus.end());
  for (const auto& w : windows) {
    if (w.id != host && (owner == windows.end() || w.z < owner->z) && w.rect.intersects(bounds))
      masks.push_back(w.rect);
  }
  return SubtractCanvasOcclusion(bounds, masks);
}

void AdvanceDebris(BallDebris& d, float dt) {
  d.life += dt;
  const float t = std::min(1.f, d.life / d.maxLife);
  const bool dust = d.kind == 2, chunk = d.kind == 0;
  d.alpha = d.initialAlpha * (chunk ? 1.f - smoothstep(0.6f, 1.f, t) : 1.f - t * t);
  if (dust) d.r += 24.f * dt;
  const float drag = std::exp(-(chunk ? 0.65f : 5.f) * dt);
  const float gravity = dust ? 70.f : chunk ? 850.f : 520.f;
  d.x += d.vx * dt;
  d.y += (d.vy + 0.5f * gravity * dt) * dt;
  d.vx *= drag;
  d.vy = d.vy * drag + gravity * dt;
  d.rot += d.vr * dt;
}

int SprayCount(float& carry, float distance, float radius) {
  carry += distance * (0.13f + 0.006f * radius);
  const int n = static_cast<int>(carry);
  carry -= static_cast<float>(n);
  return std::min(n, 24);
}

Spray MakeSpray(Vec2 v, float radius, bool rolling, uint32_t seed) {
  auto random = [&]() {
    seed = seed * 1664525u + 1013904223u;
    return static_cast<float>(seed >> 8) / 16777216.f;
  };
  const float spread = 22.f + radius * 2.f + v.length() * 0.055f;
  Vec2 speed = v * 0.19f + Vec2(random() - 0.5f, random() - 0.5f) * spread;
  if (rolling) speed = {-std::copysign(25.f + random() * spread, v.x), -45.f - random() * 145.f};
  return {speed, 0.65f + random() * 1.65f, 0.19f + random() * 0.32f};
}

}  // namespace snow
