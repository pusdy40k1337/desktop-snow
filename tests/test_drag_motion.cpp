#include "core/drag_motion.h"
#include "test.h"

using namespace snow;

TEST(drag_frame_uses_latest_measured_position_through_pause_reversal_and_release) {
  const RectI raw(100, 200, 900, 800);
  const RectI visible(108, 200, 892, 792);
  const auto inset = MeasuredFrameInset(raw, visible, raw);
  CHECK(inset.has_value());
  RectI frame = visible;
  for (const RectI& next : {raw.offset(20, 10), raw.offset(70, 50), raw.offset(70, 50),
                            raw.offset(-10, -20), raw.offset(7, 5)}) {
    const RectI moved = FrameRect(frame, next, *inset);
    CHECK(moved == visible.offset(next.left - raw.left, next.top - raw.top));
    CHECK(!FrameSizeChanged(frame, moved));
    CHECK(FrameRect(moved, std::nullopt, *inset) == moved);
    frame = moved;
  }
  const RectI smaller(200, 250, 800, 700);
  CHECK(FrameSizeChanged(frame, FrameRect(frame, smaller, *inset)));
}

TEST(drag_frame_rejects_an_inset_measured_across_different_window_positions) {
  const RectI raw(100, 200, 900, 800);
  const RectI visible(108, 200, 892, 792);
  CHECK(!MeasuredFrameInset(raw, visible.offset(60, 0), raw.offset(60, 0)));
  CHECK(!MeasuredFrameInset(raw, visible.offset(-60, 0), raw));
  CHECK(!MeasuredFrameInset(raw, RectI{}, raw));
}

TEST(drag_late_read_uses_latest_translation_and_leaves_resizes_to_simulation) {
  const RectI simulated(108, 200, 892, 792);
  const RectI raw(100, 200, 900, 800);
  const auto inset = MeasuredFrameInset(raw, simulated, raw);
  CHECK(inset.has_value());
  const auto late = RereadFrameTranslation(simulated, raw.offset(32, -40), *inset);
  CHECK(late == simulated.offset(32, -40));
  CHECK(FrameRect(*late, std::nullopt, *inset) == *late);
  CHECK(RereadFrameTranslation(simulated, raw.offset(-10, 5), *inset) == simulated.offset(-10, 5));
  CHECK(!RereadFrameTranslation(simulated, std::nullopt, *inset));
  CHECK(!RereadFrameTranslation(simulated, RectI(100, 200, 880, 800), *inset));
}
