#include "core/drag_motion.h"
#include "test.h"

using namespace snow;

TEST(drag_lead_uses_actual_sample_intervals_and_smooths_velocity) {
  DragMotion drag;
  const RectI start(0, 0, 800, 600);
  CHECK(drag.sample(1, start, 0.0, 0.02).lead.x == 0);
  const auto first = drag.sample(1, start.offset(10, -5), 0.01, 0.02);
  CHECK_NEAR(first.lead.x, 850 * 1.85 * 0.02, 1e-9);
  CHECK_NEAR(first.lead.y, -425 * 1.85 * 0.02, 1e-9);
  const auto second = drag.sample(1, start.offset(30, 5), 0.05, 0.02);
  CHECK_NEAR(second.lead.x, (850 * 0.15 + 500 * 0.85) * 1.85 * 0.02, 1e-9);
  CHECK_NEAR(second.lead.y, (-425 * 0.15 + 250 * 0.85) * 1.85 * 0.02, 1e-9);
}

TEST(drag_lead_clamps_each_axis_and_stops_on_second_stationary_sample) {
  DragMotion drag;
  const RectI start(100, 200, 900, 800);
  const RectI fast = start.offset(500, -400);
  drag.sample(1, start, 0.0, 0.02);
  const auto clamped = drag.sample(1, fast, 0.01, 0.02);
  CHECK(clamped.lead.x == 56 && clamped.lead.y == -56);
  const auto decayed = drag.sample(1, fast, 0.02, 0.004);
  CHECK_NEAR(decayed.lead.x, 42500 * 0.15 * 1.85 * 0.004, 1e-9);
  CHECK_NEAR(decayed.lead.y, -34000 * 0.15 * 1.85 * 0.004, 1e-9);
  const auto stopped = drag.sample(1, fast, 0.03, 0.01667);
  CHECK(stopped.lead.x == 0 && stopped.lead.y == 0);
  CHECK_NEAR(drag.sample(1, fast.offset(4, 0), 0.04, 0.01667).lead.x, 400 * 0.85 * 1.85 * 0.01667, 1e-9);
}

TEST(drag_history_resets_on_resize_window_change_and_missing_bounds) {
  DragMotion drag;
  const RectI start(0, 0, 800, 600);
  const RectI resized(5, 3, 810, 603);
  drag.sample(1, start, 0.0, 0.02);
  drag.sample(1, start.offset(10, 0), 0.01, 0.02);
  const auto resize = drag.sample(1, resized, 0.02, 0.02);
  CHECK(resize.resized && resize.lead.x == 0 && resize.lead.y == 0);
  CHECK_NEAR(drag.sample(1, resized.offset(5, 0), 0.03, 0.02).lead.x, 500 * 0.85 * 1.85 * 0.02, 1e-9);
  const auto other = drag.sample(2, start, 0.04, 0.02);
  CHECK(!other.resized && other.lead.x == 0 && other.lead.y == 0);
  CHECK_NEAR(drag.sample(2, start.offset(5, 0), 0.05, 0.02).lead.x, 500 * 0.85 * 1.85 * 0.02, 1e-9);
  CHECK(drag.sample(2, std::nullopt, 0.06, 0.02).lead.x == 0);
  CHECK(drag.sample(2, start.offset(100, 0), 0.07, 0.02).lead.x == 0);
  CHECK(drag.sample(0, std::nullopt, 0.08, 0.02).lead.x == 0);
  CHECK(drag.sample(2, start, 0.09, 0.02).lead.x == 0);
}

TEST(drag_height_change_and_nonincreasing_time_reset_velocity) {
  DragMotion drag;
  const RectI start(0, 0, 800, 600);
  drag.sample(1, start, 0.0, 0.02);
  drag.sample(1, start.offset(10, 0), 0.01, 0.02);
  const RectI latest(20, 0, 820, 601);
  const auto heightChange = drag.sample(1, latest, 0.02, 0.02);
  CHECK(heightChange.resized && heightChange.lead.x == 0);
  CHECK(drag.sample(1, latest.offset(10, 0), 0.02, 0.02).lead.x == 0);
  CHECK_NEAR(drag.sample(1, latest.offset(15, 0), 0.03, 0.02).lead.x, 500 * 0.85 * 1.85 * 0.02, 1e-9);
}
