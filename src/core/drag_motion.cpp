#include "drag_motion.h"

namespace snow {

std::optional<ShadowInset> MeasuredFrameInset(RectI before, RectI visible, RectI after) {
  if (!(before == after) || visible.empty() ||
      visible.left < before.left || visible.top < before.top ||
      visible.right > before.right || visible.bottom > before.bottom) return std::nullopt;
  return ShadowInsetFrom(before, visible);
}

RectI FrameRect(RectI fallback, std::optional<RectI> raw, ShadowInset inset) {
  if (!raw) return fallback;
  const RectI visible = ApplyShadowInset(*raw, inset);
  return visible.empty() ? fallback : visible;
}

bool FrameSizeChanged(RectI previous, RectI current) {
  return previous.width() != current.width() || previous.height() != current.height();
}

std::optional<RectI> RereadFrameTranslation(RectI simulated, std::optional<RectI> raw, ShadowInset inset) {
  if (!raw) return std::nullopt;
  const RectI visible = ApplyShadowInset(*raw, inset);
  if (visible.empty() || FrameSizeChanged(simulated, visible)) return std::nullopt;
  return visible;
}

}  // namespace snow
