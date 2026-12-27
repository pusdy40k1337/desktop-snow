#pragma once
#include "decor.h"
#include "world.h"
#include <span>

namespace snow {
// The render thread only sends a change; the UI owns the persisted roster.
struct SnowmanUpdate {
  uint32_t id = 0;
  float relX = .5f;
  bool anchorChanged = false;
  WindowAnchor anchor;
  bool removed = false, landed = false;
  std::string monitor;
};
bool ApplySnowmanUpdate(DecorState& decor, const SnowmanUpdate& change);
bool IsFrostSnowman(const FreeDecor& item);
SnowmanDecor FrostCarryModel(const FreeDecor& item);

void DragSnowmanOnDesktop(SnowmanCarry& carry, Vec2 pointer,std::span<const MonitorInfo> monitors);

float SnowmanEdgeHalfWidth(const SnowmanDecor& sm,float height,float supportWidth);
struct SnowmanContact {
  WindowInput edge;
  Vec2 point;
  float speed = 0; // normal impact speed, in DIPs per second
};
// A single fixed-size substep. Impacts use a swept crossing, not just the
// final cursor X. Uncovered work-area floor exists even without a pile/HWND.
std::optional<SnowmanContact> AdvanceSnowmanDrop(SnowmanCarry& carry, float dt,
    std::span<const WindowInput> windows, std::span<const MonitorInfo> monitors);
} // namespace snow
