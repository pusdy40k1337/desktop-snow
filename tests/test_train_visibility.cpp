#include "core/train_visibility.h"
#include "core/actors.h"
#include "test.h"

using namespace snow;

TEST(train_merges_overlaps_and_clips_at_monitor_edges) {
  const RectI strip(-100, 800, 100, 900);
  const TrainWindow windows[] = {{{20, 850, 50, 930}, "App", true, false, false}, {{-140, 700, -60, 810}, "App", true, false, false}, {{-5, 800, 30, 850}, "App", true, false, false},
                           {{60, 799, 160, 801}, "App", true, false, false}, {{50, 850, 55, 860}, "App", true, false, false}, {{25, 830, 35, 840}, "App", true, false, false}};
  const std::vector<HorizontalInterval> expected{{-60, -5}, {55, 60}};
  CHECK(VisibleTrainIntervals(strip, windows) == expected);
}

TEST(train_ignores_rectangles_touching_strip_and_outside_monitor) {
  const RectI strip(100, 800, 200, 900);
  const TrainWindow windows[] = {{{100, 500, 200, 800}, "App", true, false, false}, {{100, 900, 200, 920}, "App", true, false, false},
                           {{0, 800, 100, 900}, "App", true, false, false}, {{200, 800, 300, 900}, "App", true, false, false}, {{125, 810, 125, 850}, "App", true, false, false}};
  const std::vector<HorizontalInterval> expected{{100, 200}};
  CHECK(VisibleTrainIntervals(strip, windows) == expected);
  CHECK(VisibleTrainIntervals(strip, {}) == expected);
}

TEST(train_fully_covered_by_one_window_or_multiple_adjacent_windows) {
  const RectI strip(0, 80, 100, 100);
  const TrainWindow full[] = {{{-10, 78, 110, 110}, "App", true, false, false}};
  const TrainWindow adjacent[] = {{{50, 99, 110, 110}, "App", true, false, false}, {{-10, 75, 50, 81}, "App", true, false, false}};
  CHECK(VisibleTrainIntervals(strip, full).empty());
  CHECK(VisibleTrainIntervals(strip, adjacent).empty());
  CHECK(VisibleTrainIntervals(RectI(0, 100, 100, 100), {}).empty());
}

TEST(train_computes_segments_after_filtering_shell_and_cloaked_windows) {
  const RectI strip(-100, 80, 100, 100);
  const TrainWindow windows[] = {
      {{-60, 75, 0, 90}, "App", true, false, false},
      {{-100, 80, 100, 100}, "Cloaked", true, false, true},
      {{-100, 80, 100, 100}, "Unknown", true, false, std::nullopt},
      {{-100, 80, 100, 100}, "tAsKlIsTtHuMbNaIlWnD", true, false, false},
      {{-100, 80, 100, 100}, "ToolTips_Class32", true, false, false},
      {{-100, 80, 100, 100}, "PROGMAN", true, false, false},
      {{-100, 80, 100, 100}, "workerw", true, false, false},
      {{-100, 80, 100, 100}, "Shell_TrayWnd", true, false, false},
      {{-100, 80, 100, 100}, "SHELL_SECONDARYTRAYWND", true, false, false},
      {{-100, 80, 100, 100}, "DesktopSnowOverlay.main", true, false, false},
      {{-100, 80, 100, 100}, "Hidden", false, false, false},
      {{-100, 80, 100, 100}, "Minimized", true, true, false},
  };
  const std::vector<HorizontalInterval> expected{{-100, -60}, {0, 100}};
  CHECK(VisibleTrainIntervals(strip, windows) == expected);
}

TEST(train_advances_while_fully_occluded_and_finishes_its_route) {
  ActorSystem actors;
  const std::vector<MonitorInfo> monitors = {{"left", {-400, 0, 0, 100}, {-400, 0, 0, 90}, 1.f, true}};
  CHECK(actors.trigger(ActorKind::Train, 0.0, monitors, {}));
  const RectI strip(-400, 20, 0, 90);
  const TrainWindow windows[] = {{strip, "App", true, false, false}};
  const float initialX = actors.train().x;
  CHECK(VisibleTrainIntervals(strip, windows).empty());
  actors.update(0.1, 0.1f, monitors, {});
  CHECK(actors.train().active);
  CHECK(actors.train().x != initialX);
  CHECK(actors.train().wheel != 0.f);
  CHECK(!VisibleTrainIntervals(strip, {}).empty());
  for (int frame = 2; frame <= 200 && actors.train().active; ++frame)
    actors.update(frame * 0.1, 0.1f, monitors, {});
  CHECK(!actors.train().active);
}

TEST(train_2d_occlusion_keeps_parts_not_covered_by_windows) {
  const RectI strip(0, 800, 400, 900);
  // A window entirely above the train never clips it (old 1D logic cut the strip).
  const TrainWindow above[] = {{{50, 500, 200, 700}, "App", true, false, false}};
  CHECK(VisibleTrainRects(strip, above).empty());
  // A window overlapping only the upper half hides exactly that 2D area.
  const TrainWindow top[] = {{{50, 780, 200, 820}, "App", true, false, false}};
  const auto topRects = VisibleTrainRects(strip, top);
  CHECK(topRects.size() == 1);
  CHECK(topRects[0].left == 50 && topRects[0].top == 800 && topRects[0].right == 200 &&
        topRects[0].bottom == 820);
  // One window covering the whole strip height hides only its x range.
  const TrainWindow full[] = {{{100, 750, 300, 950}, "App", true, false, false}};
  const auto fullRects = VisibleTrainRects(strip, full);
  CHECK(fullRects.size() == 1);
  CHECK(fullRects[0].left == 100 && fullRects[0].right == 300 && fullRects[0].top == 800 &&
        fullRects[0].bottom == 900);
  // Cloaked/iconic/invisible/shell windows are not occluders.
  const TrainWindow ignored[] = {
      {{0, 800, 400, 900}, "Cloaked", true, false, true},
      {{0, 800, 400, 900}, "Minimized", true, true, false},
      {{0, 800, 400, 900}, "Hidden", false, false, false},
      {{0, 800, 400, 900}, "Shell_TrayWnd", true, false, false},
  };
  CHECK(VisibleTrainRects(strip, ignored).empty());
}
