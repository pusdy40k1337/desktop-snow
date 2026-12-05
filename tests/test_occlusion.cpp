#include "core/occlusion.h"
#include "test.h"

using namespace snow;

TEST(guests_and_taskbar_decor_use_exact_2d_window_rectangles) {
  const RectI area(0, 800, 1000, 900);  // guest/taskbar band
  const RectI windows[] = {
      {100, 400, 400, 600},   // above the band: must not clip anything
      {500, 850, 700, 1000},  // overlaps the lower half
      {0, 850, 1000, 870},    // thin full-width strip
  };
  const auto occluded = WindowBodyOccluders(area, windows);
  CHECK(occluded.size() == 2);
  CHECK(occluded[0].left == 500 && occluded[0].top == 850 && occluded[0].right == 700 &&
        occluded[0].bottom == 900);
  CHECK(occluded[1].left == 0 && occluded[1].top == 850 && occluded[1].right == 1000 &&
        occluded[1].bottom == 870);
}

TEST(falling_flake_is_hidden_inside_a_window_but_visible_above_its_top) {
  const RectI win(300, 500, 900, 900);
  // Above the top edge: visible and can land on the window.
  CHECK(!PointOccludedByWindows(500.f, 480.f, std::span<const RectI>(&win, 1)));
  CHECK(!PointOccludedByWindows(500.f, 499.f, std::span<const RectI>(&win, 1)));
  // Inside the body: hidden behind the window.
  CHECK(PointOccludedByWindows(500.f, 501.f, std::span<const RectI>(&win, 1)));
  CHECK(PointOccludedByWindows(500.f, 700.f, std::span<const RectI>(&win, 1)));
  // Outside horizontally: not occluded.
  CHECK(!PointOccludedByWindows(200.f, 700.f, std::span<const RectI>(&win, 1)));
}

TEST(background_window_snow_is_hidden_by_windows_above_it_only) {
  const OccluderRect windows[] = {
      {{0, 100, 800, 600}, 1},    // in front of a z=5 host
      {{400, 200, 900, 700}, 2},  // also in front
      {{0, 650, 800, 900}, 8},    // behind the host: must not hide it
  };
  // Snow on a z=5 host: visible above the front windows' tops.
  CHECK(SnowObjectVisibleAt(600.f, 50.f, 5, windows));
  // Hidden inside any front window body.
  CHECK(!SnowObjectVisibleAt(600.f, 300.f, 5, windows));
  CHECK(!SnowObjectVisibleAt(850.f, 300.f, 5, windows));
  // Outside the front windows' horizontal spans: visible.
  CHECK(SnowObjectVisibleAt(950.f, 300.f, 5, windows));
  // A window behind the host (z=8) never hides its snow.
  CHECK(SnowObjectVisibleAt(100.f, 700.f, 5, windows));
}
