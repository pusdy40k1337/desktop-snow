#include "window_canvas.h"

#include "drag_motion.h"

#include <utility>

namespace snow {
namespace {

constexpr double kFrameSettleSeconds = 0.05;

}  // namespace

bool CanvasHostSample::operator==(const CanvasHostSample&) const = default;

std::optional<RectI> CanvasFrameCache::Observe(const CanvasHostSample& sample, double now) {
  if (sample != sample_) {
    if (sample.raw.empty() || FrameSizeChanged(sample_.raw, sample.raw) ||
        sample.style != sample_.style || sample.exStyle != sample_.exStyle ||
        sample.dpi != sample_.dpi || sample.monitor != sample_.monitor) {
      inset_.reset();
    }
    sample_ = sample;
    changedAt_ = now;
    candidate_.reset();
  }
  if (!inset_) return std::nullopt;
  return ApplyShadowInset(sample.raw, *inset_);
}

bool CanvasFrameCache::Stable(double now) const {
  return !sample_.raw.empty() && now - changedAt_ >= kFrameSettleSeconds;
}

std::optional<RectI> CanvasFrameCache::Measure(const CanvasHostSample& before, std::optional<RectI> visible,
                                               const CanvasHostSample& after, double now) {
  const auto current = Observe(after, now);
  const auto measured = visible && before == after ? MeasuredFrameInset(before.raw, *visible, after.raw)
                                                   : std::nullopt;
  if (!measured) {
    candidate_.reset();
    return current;
  }
  // A lagging DWM frame can still fit inside the invisible borders. Require
  // a repeated measurement at a stationary host before caching its insets.
  if (current == visible) {
    candidate_.reset();
    return current;
  }
  if (candidate_ != visible) {
    candidate_ = visible;
    candidateAt_ = now;
  }
  if (Stable(now) && now - candidateAt_ >= kFrameSettleSeconds) {
    inset_ = measured;
    candidate_.reset();
    return visible;
  }
  // A cache miss can still use the bracketed DWM frame for live resize.
  return current ? current : visible;
}

RectI CanvasLocalBounds(RectI frame, RectI screenBounds) {
  return screenBounds.offset(-frame.left, -frame.top);
}

RectI CanvasScreenBounds(RectI frame, RectI localBounds) {
  return localBounds.offset(frame.left, frame.top);
}

RectI TranslateCanvas(RectI canvas, RectI previousFrame, RectI currentFrame) {
  return canvas.offset(currentFrame.left - previousFrame.left, currentFrame.top - previousFrame.top);
}

RectI ClipCanvasToShrunkFrame(RectI canvas, RectI frame, int paintedPileWidth) {
  if (paintedPileWidth <= frame.width()) return canvas;
  canvas.left = std::max(canvas.left, frame.left);
  canvas.right = std::min(canvas.right, frame.right);
  return canvas;
}

RectI UnionCanvasBounds(RectI a, RectI b) {
  if (a.empty()) return b;
  if (b.empty()) return a;
  return {std::min(a.left, b.left), std::min(a.top, b.top),
          std::max(a.right, b.right), std::max(a.bottom, b.bottom)};
}

RectI CanvasObjectBounds(float x, float y, float halfWidth, float above, float below) {
  return {static_cast<int>(std::floor(x - halfWidth)), static_cast<int>(std::floor(y - above)),
          static_cast<int>(std::ceil(x + halfWidth)), static_cast<int>(std::ceil(y + below))};
}

std::vector<RectI> SubtractCanvasOcclusion(RectI bounds, std::span<const RectI> occluders) {
  if (bounds.empty()) return {};
  std::vector<RectI> visible{bounds};
  for (const RectI& occluder : occluders) {
    std::vector<RectI> next;
    for (const RectI& r : visible) {
      const RectI cut = r.intersect(occluder);
      if (cut.empty()) {
        next.push_back(r);
        continue;
      }
      const RectI bands[] = {{r.left, r.top, r.right, cut.top}, {r.left, cut.bottom, r.right, r.bottom},
                             {r.left, cut.top, cut.left, cut.bottom}, {cut.right, cut.top, r.right, cut.bottom}};
      for (const RectI& band : bands)
        if (!band.empty()) next.push_back(band);
    }
    visible = std::move(next);
  }
  return visible;
}

CanvasZOrder PlaceCanvas(bool adjacent, bool canvasTopmost, bool hostTopmost,
                         bool hasPredecessor, bool predecessorTopmost) {
  if (canvasTopmost != hostTopmost)
    return hostTopmost ? CanvasZOrder::Promote : CanvasZOrder::Demote;
  if (adjacent) return CanvasZOrder::Keep;
  if (hasPredecessor && predecessorTopmost == hostTopmost) return CanvasZOrder::AfterPredecessor;
  return CanvasZOrder::TopOfBand;
}

bool CanvasPileHit(Vec2 point, float width, float cornerRadius, float step, std::span<const float> heights) {
  if (point.x < 0.f || point.x >= width || point.y >= 0.f || step <= 0.f || heights.empty()) return false;
  const float column = std::clamp(point.x / step - 0.5f, 0.f, static_cast<float>(heights.size() - 1));
  const auto left = static_cast<size_t>(column);
  const float height = lerpf(heights[left], heights[std::min(left + 1, heights.size() - 1)], column - left);
  const float base = cornerDrop(std::min(point.x, width - point.x), cornerRadius);
  return height >= 2.f && point.y >= base - height;
}

}  // namespace snow
