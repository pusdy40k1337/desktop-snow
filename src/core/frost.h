#pragma once
#include "decor.h"
#include "frost_layout.h"
namespace snow {
constexpr int kFrostCount = int(sizeof(kFrostLayout)/sizeof(kFrostLayout[0]));
struct FrostPose { Vec2 anchor, hook; float angle=0, sway=0, scale=1; };
bool IsFrostSlot(int i);
void AddFrostPreset(DecorState& d);
FrostPose PlaceFrost(const FreeDecor& item, RectI work, float dpi, double t, bool still);
RectI FrostBounds(int slot, const FrostPose& pose);
int FrostFrame(double t, bool still);
} // namespace snow

