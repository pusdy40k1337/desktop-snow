#include "core/spring.h"
#include "test.h"

using namespace snow;

TEST(spring_lags_opposite_the_window_and_clamps_its_amplitude) {
  SpringOffset s;
  s.impulse(-100.f, 100.f);  // window moved left/up
  CHECK(s.offsetX > 0.f);
  CHECK(s.offsetY < 0.f);
  CHECK(s.offsetX <= SpringOffset::kMaxX + 1e-4f);
  CHECK(s.offsetY >= SpringOffset::kMinY - 1e-4f);
  s.impulse(-100.f, 100.f);
  CHECK_NEAR(s.offsetX, SpringOffset::kMaxX, 1e-4f);
  CHECK_NEAR(s.offsetY, SpringOffset::kMinY, 1e-4f);
  s.impulse(200.f, -200.f);
  CHECK_NEAR(s.offsetX, SpringOffset::kMinX, 1e-4f);
  CHECK_NEAR(s.offsetY, SpringOffset::kMaxY, 1e-4f);
}

TEST(spring_returns_to_zero_smoothly_after_the_window_stops) {
  SpringOffset s;
  s.impulse(-60.f, 40.f);
  CHECK(s.offsetX > 1.f);
  float previous = std::fabs(s.offsetY);
  for (int i = 0; i < 24; ++i) {  // ~0.4 s at 60 Hz
    s.step(1.f / 60.f);
    CHECK(std::fabs(s.offsetY) <= previous + 0.2f);  // no wild overshoot
    previous = std::fabs(s.offsetY);
  }
  CHECK(std::fabs(s.offsetX) < 0.5f);
  CHECK(std::fabs(s.offsetY) < 0.5f);
  for (int i = 0; i < 30; ++i) s.step(1.f / 60.f);
  CHECK(s.settled());
}
