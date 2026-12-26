#include "frost_snowman.h"
#include <algorithm>
#include <cmath>
namespace snow {
Vec2 FrostSnowmanPartPivot(FrostSnowmanPart p) {
  switch(p) {
    case FrostSnowmanPart::BottomBall: case FrostSnowmanPart::MiddleBall: case FrostSnowmanPart::Buttons:return {0,-36};
    case FrostSnowmanPart::HeadBall: case FrostSnowmanPart::Face: case FrostSnowmanPart::FaceBlink:return {2,-93};
    case FrostSnowmanPart::Hat:case FrostSnowmanPart::HatBeanie:case FrostSnowmanPart::HatBucket:return {-6,-117};
    case FrostSnowmanPart::Scarf:case FrostSnowmanPart::ScarfBand:return {0,-67};
    case FrostSnowmanPart::ScarfBack:return {-19,-65};
    case FrostSnowmanPart::ScarfTail:return {-20,-65};
    case FrostSnowmanPart::ArmLeft:return {-26,-55};
    case FrostSnowmanPart::ArmRight:return {26,-55};
    case FrostSnowmanPart::Carrot:return {12,-93};
    default:return {0,0};
  }
}
FrostSnowmanPart FrostSnowmanHat(int variant) {
  return variant==2?FrostSnowmanPart::HatBeanie:variant==3?FrostSnowmanPart::HatBucket:FrostSnowmanPart::Hat;
}
FrostSnowmanGrowth FrostSnowmanGrowthAt(const SnowmanDecor& sm,float build,float dressSeconds,const SnowmanRegrowth* recovery) {
  FrostSnowmanGrowth g;
  if(recovery) {
    // Three stored physical balls replenish the same two painted V9 tiers.
    g.bottom=clampf(recovery->ballScales[0],0,1.12f);
    g.head=clampf(recovery->ballScales[2],0,1.12f);
    g.face=g.nose=g.buttons=g.arms=clampf(recovery->accessories,0,1);
    // Clothes already lie on the mound and slide onto the reformed snowman.
    g.hat=g.scarf=1;
  } else if(sm.rBottom>0.01f) {
    const auto d=SnowmanDressAt(dressSeconds); const auto scale=SnowmanRolledBallScales(d.settle);
    g.bottom=scale[0];g.head=scale[2];g.face=d.face;g.nose=d.nose;g.buttons=d.face;
    g.arms=d.arms;g.scarf=d.scarf;g.hat=d.hat;
  } else {
    auto stage=[build](float a,float b){float v=clampf((build-a)/(b-a),0,1);return v*v*(3-2*v);};
    g.bottom=stage(0,.38f);g.head=stage(.32f,.72f);g.face=g.buttons=stage(.66f,.83f);
    g.nose=stage(.72f,.88f);g.arms=stage(.60f,.82f);g.scarf=stage(.77f,.93f);g.hat=stage(.84f,1.f);
  }
  if(sm.hat==0)g.hat=0;
  return g;
}
}

