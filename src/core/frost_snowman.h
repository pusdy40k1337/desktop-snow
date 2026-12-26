#pragma once
#include "decor.h"
namespace snow {
enum class FrostSnowmanPart : int { BottomBall, HeadBall, Hat, Scarf, ArmLeft, ArmRight, Carrot, Coal, Face, Buttons, MiddleBall, HatBeanie, HatBucket, FaceBlink, ScarfBack, ScarfBand, ScarfTail, Count };
Vec2 FrostSnowmanPartPivot(FrostSnowmanPart part);
inline constexpr float SnowmanFrostScale(float height) { return height/165.f; }
struct FrostSnowmanGrowth { float bottom=1,head=1,face=1,nose=1,buttons=1,arms=1,scarf=1,hat=1; };
FrostSnowmanGrowth FrostSnowmanGrowthAt(const SnowmanDecor& sm,float build,float dressSeconds,
                                       const SnowmanRegrowth* recovery=nullptr);
FrostSnowmanPart FrostSnowmanHat(int variant);
}

