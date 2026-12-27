#pragma once
#include "decor.h"
#include <array>
namespace snow {
enum class FrostSnowmanPart : int { BottomBall, HeadBall, Hat, Scarf, ArmLeft, ArmRight, Carrot, Coal, Face, Buttons, MiddleBall, HatBeanie, HatBucket, FaceBlink, ScarfBack, ScarfBand, ScarfTail, ButtonTop, ButtonMiddle, ButtonBottom, Count };
Vec2 FrostSnowmanPartPivot(FrostSnowmanPart part);
inline constexpr float SnowmanFrostScale(float height) { return height/165.f; }
struct FrostSnowmanGrowth { float bottom=1,middle=1,head=1,face=1,nose=1,buttons=1,arms=1,scarf=1,hat=1; };
FrostSnowmanGrowth FrostSnowmanGrowthAt(const SnowmanDecor& sm,float build,float dressSeconds,
                                       const SnowmanRegrowth* recovery=nullptr);
// All positions are relative to the standing base in the 165-unit V9 space.
struct FrostSnowmanTier { Vec2 center; float scale=0, rx=0, ry=0; };
struct FrostSnowmanBody { FrostSnowmanTier bottom,middle,head; };
FrostSnowmanBody FrostSnowmanBodyAt(const SnowmanDecor& sm,const FrostSnowmanGrowth& growth);
float FrostSnowmanStretchY(FrostSnowmanPart part,bool sculpted);
bool UsePackedFrostSnowman(const SnowmanDecor& sm,const FrostSnowmanGrowth& g,bool recovering);
FrostSnowmanPart FrostSnowmanHat(int variant);
// Reference phase of the authored separated V9 layers and complete packed frame.
inline constexpr double kSnowmanRestPhase = 3.08;
struct FrostSnowmanPartPose {
  FrostSnowmanPart part;
  Vec2 pos;
  float scale=1,angle=0,alpha=1;
  int palette=-1;
};
struct FrostSnowmanPose { std::array<FrostSnowmanPartPose,16> parts{}; size_t count=0; };
FrostSnowmanPose FrostSnowmanPoseAt(const SnowmanDecor& sm,Vec2 base,float height,float build,
                                   float dress,float lean,double time,bool reduced,
                                   const SnowmanRegrowth* recovery=nullptr);
}

