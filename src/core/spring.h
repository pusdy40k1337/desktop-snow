#pragma once
// Portable damped spring used by the overlay's snow cap. It lags behind a
// moving window by a small amount and springs back without overshooting the
// desktop edge or the window's title controls.
#include <algorithm>
#include <cmath>

namespace snow {

struct SpringOffset {
  float offsetX = 0.f;
  float offsetY = 0.f;
  float velX = 0.f;
  float velY = 0.f;

  static constexpr float kOmega = 18.0f;
  static constexpr float kZeta = 0.78f;
  static constexpr float kMinX = -28.0f;
  static constexpr float kMaxX = 28.0f;
  static constexpr float kMinY = -14.0f;
  static constexpr float kMaxY = 4.0f;

  void clampNow() {
    offsetX = std::clamp(offsetX, kMinX, kMaxX);
    offsetY = std::clamp(offsetY, kMinY, kMaxY);
  }

  // A window moving by (dx, dy) leaves the snow behind it.
  void impulse(float dx, float dy) {
    offsetX -= dx * 0.40f;
    offsetY -= dy * 0.22f;
    clampNow();
  }

  // Semi-implicit damped spring, stable for dt up to a few frames.
  void step(float dt) {
    if (dt <= 0.f) return;
    dt = std::min(dt, 0.1f);
    const float ax = -kOmega * kOmega * offsetX - 2.f * kZeta * kOmega * velX;
    const float ay = -kOmega * kOmega * offsetY - 2.f * kZeta * kOmega * velY;
    velX += ax * dt;
    velY += ay * dt;
    offsetX += velX * dt;
    offsetY += velY * dt;
    // A hard stop at the amplitude rail must not accumulate inward velocity.
    if (offsetX <= kMinX || offsetX >= kMaxX) velX = 0.f;
    if (offsetY <= kMinY || offsetY >= kMaxY) velY = 0.f;
    clampNow();
    if (std::fabs(offsetX) < 0.01f && std::fabs(velX) < 0.05f) {
      offsetX = 0.f;
      velX = 0.f;
    }
    if (std::fabs(offsetY) < 0.01f && std::fabs(velY) < 0.05f) {
      offsetY = 0.f;
      velY = 0.f;
    }
  }

  bool settled() const { return offsetX == 0.f && offsetY == 0.f && velX == 0.f && velY == 0.f; }
};

}  // namespace snow
