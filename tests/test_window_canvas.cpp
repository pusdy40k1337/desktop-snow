#include "core/window_canvas.h"
#include "test.h"

using namespace snow;

TEST(canvas_frame_cache_uses_measured_insets_for_translation) {
  const CanvasHostSample initial{{100, 200, 900, 800}, 1, 2, 96, 1};
  const RectI visible(108, 201, 893, 791);
  CanvasFrameCache cache;
  CHECK(!cache.Observe(initial, 0));
  CHECK(cache.Measure(initial, visible, initial, 0) == visible);
  CHECK(!cache.Observe(initial, 0.01));
  CHECK(cache.Measure(initial, visible, initial, 0.10) == visible);

  auto moved = initial;
  moved.raw = initial.raw.offset(33, -21);
  CHECK(cache.Observe(moved, 0.11) == visible.offset(33, -21));
  CHECK(cache.Measure(initial, visible, moved, 0.12) == visible.offset(33, -21));
  moved.raw = initial.raw.offset(-2, 5);
  CHECK(cache.Observe(moved, 0.13) == visible.offset(-2, 5));
  CHECK(cache.Observe(initial, 0.14) == visible);
}

TEST(canvas_frame_cache_invalidates_for_frame_changes) {
  const CanvasHostSample initial{{100, 200, 900, 800}, 1, 2, 96, 1};
  const RectI visible(108, 201, 893, 791);
  auto resized = initial;
  resized.raw.right -= 60;
  auto restyled = initial;
  ++restyled.style;
  auto extendedStyle = initial;
  ++extendedStyle.exStyle;
  auto differentDpi = initial;
  differentDpi.dpi = 144;
  auto differentMonitor = initial;
  ++differentMonitor.monitor;
  for (const auto& changed : {resized, restyled, extendedStyle, differentDpi, differentMonitor, CanvasHostSample{}}) {
    CanvasFrameCache cache;
    cache.Observe(initial, 0);
    CHECK(cache.Measure(initial, visible, initial, 0) == visible);
    CHECK(cache.Measure(initial, visible, initial, 0.10) == visible);
    CHECK(!cache.Observe(changed, 0.11));
    CHECK(!cache.Measure(initial, visible, changed, 0.12));
    CHECK(!cache.Observe(initial, 0.13));
    const RectI newFrame(112, 203, 890, 789);
    CHECK(cache.Measure(initial, newFrame, initial, 0.20) == newFrame);
    CHECK(!cache.Observe(initial, 0.21));
    CHECK(cache.Measure(initial, newFrame, initial, 0.30) == newFrame);
    auto moved = initial;
    moved.raw = initial.raw.offset(15, 30);
    CHECK(cache.Observe(moved, 0.31) == newFrame.offset(15, 30));
  }
}

TEST(canvas_frame_cache_confirms_idle_dwm_corrections_before_using_them) {
  const CanvasHostSample initial{{100, 200, 900, 800}, 1, 2, 96, 1};
  const RectI visible(108, 201, 893, 791);
  CanvasFrameCache cache;
  cache.Observe(initial, 0);
  CHECK(cache.Measure(initial, visible, initial, 0) == visible);
  CHECK(cache.Measure(initial, visible, initial, 0.10) == visible);

  auto moved = initial;
  moved.raw = initial.raw.offset(2, 0);
  const RectI translated = visible.offset(2, 0);
  CHECK(cache.Observe(moved, 0.11) == translated);
  CHECK(cache.Measure(moved, visible, moved, 0.20) == translated);
  CHECK(cache.Measure(moved, visible, moved, 0.21) == translated);
  CHECK(cache.Measure(moved, std::nullopt, moved, 0.25) == translated);
  CHECK(cache.Measure(moved, translated, moved, 0.26) == translated);

  const RectI newFrame(111, 202, 891, 790);
  CHECK(cache.Measure(moved, newFrame, moved, 0.30) == translated);
  CHECK(cache.Measure(moved, newFrame, moved, 0.40) == newFrame);
  CHECK(cache.Observe(initial, 0.41) == newFrame.offset(-2, 0));
}

TEST(canvas_uses_the_visible_frame_delta_on_every_move_and_stop) {
  const RectI layout(-12, -39, 412, 6);
  RectI frame(-1900, 100, -1500, 550);
  RectI canvas = CanvasScreenBounds(frame, layout);
  const RectI frames[] = {{-1850, 86, -1450, 536}, {-1835, 85, -1435, 535},
                          {-1870, 90, -1470, 540}, {-1870, 90, -1470, 540},
                          {12, -150, 612, 525}};
  for (const RectI& next : frames) {
    const RectI moved = TranslateCanvas(canvas, frame, next);
    CHECK(CanvasLocalBounds(next, moved) == layout);
    CHECK(moved.width() == canvas.width());
    CHECK(moved.height() == canvas.height());
    frame = next;
    canvas = moved;
  }
}

TEST(canvas_rendered_bounds_can_change_with_dpi_and_relative_content) {
  const RectI sample(-800, -90, -400, 250);
  const RectI later(-820, -120, -220, 390);
  const RectI ball = CanvasObjectBounds(-798.5f, -106.25f, 16.f, 16.f, 16.f);
  const RectI pile(-800, -102, -400, -85);
  const RectI bounds = UnionCanvasBounds(pile, ball);
  CHECK(bounds == RectI(-815, -123, -400, -85));
  const RectI moved = CanvasScreenBounds(later, CanvasLocalBounds(sample, bounds));
  CHECK(moved == RectI(-835, -153, -420, -115));
  CHECK(CanvasScreenBounds(later, {-22, -50, 600, 9}) == RectI(-842, -170, -220, -111));
  CHECK(UnionCanvasBounds({}, ball) == ball);
  CHECK(UnionCanvasBounds(pile, {}) == pile);
}

TEST(pile_canvas_clips_immediately_at_either_shrinking_window_edge) {
  const RectI initial(20, 200, 620, 550);
  const RectI painted(20, 175, 620, 205);
  const RectI rightCut(20, 200, 560, 550), leftCut(80, 200, 620, 550);
  CHECK(ClipCanvasToShrunkFrame(TranslateCanvas(painted, initial, rightCut), rightCut, 600) ==
        RectI(20, 175, 560, 205));
  CHECK(ClipCanvasToShrunkFrame(TranslateCanvas(painted, initial, leftCut), leftCut, 600) ==
        RectI(80, 175, 620, 205));
  CHECK(ClipCanvasToShrunkFrame(painted, rightCut, 0) == painted);
}

TEST(canvas_inserts_directly_before_its_host_in_the_correct_z_band) {
  using Z = CanvasZOrder;
  CHECK(PlaceCanvas(true, false, false, true, true) == Z::Keep);
  CHECK(PlaceCanvas(true, true, true, true, true) == Z::Keep);
  CHECK(PlaceCanvas(false, false, false, true, false) == Z::AfterPredecessor);
  CHECK(PlaceCanvas(false, true, true, true, true) == Z::AfterPredecessor);
  CHECK(PlaceCanvas(false, false, false, true, true) == Z::TopOfBand);
  CHECK(PlaceCanvas(false, false, false, false, false) == Z::TopOfBand);
  CHECK(PlaceCanvas(false, true, true, true, false) == Z::TopOfBand);
  CHECK(PlaceCanvas(false, true, true, false, false) == Z::TopOfBand);
}

TEST(canvas_changes_band_before_using_the_hosts_predecessor) {
  using Z = CanvasZOrder;
  CHECK(PlaceCanvas(false, false, true, true, true) == Z::Promote);
  CHECK(PlaceCanvas(false, false, true, false, false) == Z::Promote);
  CHECK(PlaceCanvas(true, false, true, true, false) == Z::Promote);
  CHECK(PlaceCanvas(false, true, false, true, false) == Z::Demote);
  CHECK(PlaceCanvas(false, true, false, false, false) == Z::Demote);
  CHECK(PlaceCanvas(true, true, false, true, true) == Z::Demote);
}

TEST(canvas_occlusion_subtracts_the_union_without_duplicate_or_missing_pixels) {
  const RectI bounds(-20, -8, 24, 8);
  const RectI occluders[] = {{-24, -2, -5, 1}, {-13, -4, 6, 2}, {3, 0, 9, 20}, {20, 10, 25, 16}};
  const auto visible = SubtractCanvasOcclusion(bounds, occluders);
  for (int y = bounds.top; y < bounds.bottom; ++y) {
    for (int x = bounds.left; x < bounds.right; ++x) {
      const auto count = std::count_if(visible.begin(), visible.end(), [&](RectI r) { return r.contains(x, y); });
      const auto hidden = std::any_of(std::begin(occluders), std::end(occluders),
                                      [&](RectI r) { return r.contains(x, y); });
      CHECK(count == (hidden ? 0 : 1));
    }
  }
  CHECK(SubtractCanvasOcclusion(bounds, std::span(&bounds, 1)).empty());
}

TEST(canvas_pile_hit_preserves_the_caption_and_transparent_drift_edges) {
  const float heights[] = {7.f, 8.f, 2.f, 0.f};
  CHECK(CanvasPileHit({6.f, -4.f}, 16.f, 0.f, 4.f, heights));
  CHECK(!CanvasPileHit({6.f, -9.f}, 16.f, 0.f, 4.f, heights));
  CHECK(!CanvasPileHit({6.f, 0.f}, 16.f, 0.f, 4.f, heights));
  CHECK(!CanvasPileHit({6.f, 1.f}, 16.f, 0.f, 4.f, heights));
  CHECK(!CanvasPileHit({0.f, -1.f}, 16.f, 8.f, 4.f, heights));
  CHECK(!CanvasPileHit({15.f, -1.f}, 16.f, 0.f, 4.f, heights));
  CHECK(!CanvasPileHit({16.f, -1.f}, 16.f, 0.f, 4.f, heights));
  CHECK(!CanvasPileHit({-1.f, -1.f}, 16.f, 0.f, 4.f, heights));
  CHECK(!CanvasPileHit({6.f, -4.f}, 16.f, 0.f, 4.f, {}));
}
