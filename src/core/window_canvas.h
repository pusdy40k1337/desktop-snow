#pragma once

#include "geom.h"
#include "resize.h"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace snow {

struct CanvasHostSample {
  RectI raw;
  uint32_t style = 0, exStyle = 0, dpi = 0;
  uintptr_t monitor = 0;
  bool operator==(const CanvasHostSample&) const;
};

class CanvasFrameCache {
 public:
  std::optional<RectI> Observe(const CanvasHostSample& sample, double now);
  bool Stable(double now) const;
  std::optional<RectI> Measure(const CanvasHostSample& before, std::optional<RectI> visible,
                               const CanvasHostSample& after, double now);

 private:
  CanvasHostSample sample_;
  double changedAt_ = 0;
  std::optional<ShadowInset> inset_;
  std::optional<RectI> candidate_;
  double candidateAt_ = 0;
};

// Canvas coordinates are relative to the measured visible frame's top-left.
RectI CanvasLocalBounds(RectI frame, RectI screenBounds);
RectI CanvasScreenBounds(RectI frame, RectI localBounds);
RectI TranslateCanvas(RectI canvas, RectI previousFrame, RectI currentFrame);
RectI ClipCanvasToShrunkFrame(RectI canvas, RectI frame, int paintedPileWidth);
RectI UnionCanvasBounds(RectI a, RectI b);
RectI CanvasObjectBounds(float x, float y, float halfWidth, float above, float below);
std::vector<RectI> SubtractCanvasOcclusion(RectI bounds, std::span<const RectI> occluders);

enum class CanvasZOrder { Keep, Promote, Demote, AfterPredecessor, TopOfBand };
CanvasZOrder PlaceCanvas(bool adjacent, bool canvasTopmost, bool hostTopmost,
                         bool hasPredecessor, bool predecessorTopmost);

// Pile click coordinates are frame-local. Caption pixels stay available to the host.
bool CanvasPileHit(Vec2 point, float width, float cornerRadius, float step, std::span<const float> heights);

}  // namespace snow
