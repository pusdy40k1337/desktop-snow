#pragma once

#include "geom.h"

#include <span>
#include <vector>

namespace snow {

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
