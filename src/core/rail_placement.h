#pragma once

#include "geom.h"
#include <span>

namespace snow {

// Original rail atlas dimensions / anchor, in half-resolution art units.
constexpr float kRailArtLength = 264.f;
constexpr float kRailTileHeight = 15.f;
constexpr float kRailTileGroundTop = -2.5f;
constexpr float kRailTileBuildOffset = 4.f; // downward offset of a not-yet-seated joint
constexpr float kRailWorkerFootOffset = -.5f;
constexpr float kRailWorkerArtBottom = 4.f;
constexpr float kRailArtBottom = kRailTileGroundTop + kRailTileBuildOffset + kRailTileHeight;
constexpr float kRailWorkerMaxSink = kRailArtBottom - kRailWorkerFootOffset - kRailWorkerArtBottom;
constexpr float kRailGapDips = 3.f;

struct RailPlacement {
  RectI work;
  float wheelY = 0;    // shared contact line for train, wheel, rail head and crew
  float supportY = 0;  // physical desktop/taskbar edge for landed snow
  float artScale = 1;
};

// Combine actual monitor/work bounds and the currently visible native taskbar
// bands. A hidden (offscreen) autohide bar occupies no pixels; the exposed
// sliver and a temporarily revealed full bar both reserve their real area.
RectI RailWorkArea(RectI monitor, RectI work, std::span<const RectI> bars);
RailPlacement PlaceRailway(RectI work, float dpiScale, float trainLength);
float RailTileTop(float installedOpacity, bool reducedMotion);
float RailWorkerSink(float opacity, bool reducedMotion);

} // namespace snow
