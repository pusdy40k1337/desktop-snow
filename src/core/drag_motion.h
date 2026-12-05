#pragma once

#include <optional>

#include "resize.h"

namespace snow {

// A DWM inset is usable only when both raw reads bracket the same frame.
std::optional<ShadowInset> MeasuredFrameInset(RectI before, RectI visible, RectI after);

// Keep the last measured frame if a read is skipped or temporarily fails.
RectI FrameRect(RectI fallback, std::optional<RectI> raw, ShadowInset inset);

bool FrameSizeChanged(RectI previous, RectI current);

// A late translation can move already simulated content. Resizing needs the
// next simulation update to trim the pile and update contacts.
std::optional<RectI> RereadFrameTranslation(RectI simulated, std::optional<RectI> raw, ShadowInset inset);

}  // namespace snow
