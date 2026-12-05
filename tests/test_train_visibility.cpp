#include "core/train_visibility.h"
#include "test.h"

using namespace snow;

TEST(train_merges_overlaps_and_clips_at_monitor_edges) {
  const RectI strip(-100, 800, 100, 900);
  const RectI windows[] = {{20, 850, 50, 930}, {-140, 700, -60, 810}, {-5, 800, 30, 850},
                           {60, 799, 160, 801}, {50, 850, 55, 860}, {25, 830, 35, 840}};
  const std::vector<HorizontalInterval> expected{{-60, -5}, {55, 60}};
  CHECK(VisibleTrainIntervals(strip, windows) == expected);
}

TEST(train_ignores_rectangles_touching_strip_and_outside_monitor) {
  const RectI strip(100, 800, 200, 900);
  const RectI windows[] = {{100, 500, 200, 800}, {100, 900, 200, 920},
                           {0, 800, 100, 900}, {200, 800, 300, 900}, {125, 810, 125, 850}};
  const std::vector<HorizontalInterval> expected{{100, 200}};
  CHECK(VisibleTrainIntervals(strip, windows) == expected);
  CHECK(VisibleTrainIntervals(strip, {}) == expected);
}

TEST(train_fully_covered_by_one_window_or_multiple_adjacent_windows) {
  const RectI strip(0, 80, 100, 100);
  const RectI full[] = {{-10, 78, 110, 110}};
  const RectI adjacent[] = {{50, 99, 110, 110}, {-10, 75, 50, 81}};
  CHECK(VisibleTrainIntervals(strip, full).empty());
  CHECK(VisibleTrainIntervals(strip, adjacent).empty());
  CHECK(VisibleTrainIntervals(RectI(0, 100, 100, 100), {}).empty());
}

TEST(train_skips_only_the_specified_shell_classes_in_core) {
  CHECK(!IsTrainOccluderClass("Progman"));
  CHECK(!IsTrainOccluderClass("WorkerW"));
  CHECK(!IsTrainOccluderClass("Shell_TrayWnd"));
  CHECK(IsTrainOccluderClass("Shell_SecondaryTrayWnd"));
  CHECK(IsTrainOccluderClass("#32768"));
}
