#include "frost_snowman.h"
#include "frost.h"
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
    case FrostSnowmanPart::ButtonTop:return {14,-50};
    case FrostSnowmanPart::ButtonMiddle:return {17,-32};
    case FrostSnowmanPart::ButtonBottom:return {14,-14};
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

FrostSnowmanPose FrostSnowmanPoseAt(const SnowmanDecor& sm,Vec2 base,float height,float build,
                                   float dress,float lean,double time,bool reduced,const SnowmanRegrowth* recovery) {
  FrostSnowmanPose pose;
  using Part=FrostSnowmanPart;
  if(height<=0.f || build<=.001f)return pose;
  const float k=SnowmanFrostScale(height);
  const auto g=FrostSnowmanGrowthAt(sm,build,dress,recovery);
  const float t=static_cast<float>(FrostFrame(time,reduced))/50.f;
  const float turn=std::sin(kPi*t/4), refTurn=std::sin(kPi*float(kSnowmanRestPhase)/4);
  const float headAngle=.055f*(turn-refTurn);
  const float armAngle=-.13f*(std::sin(kPi*t/2)-std::sin(kPi*float(kSnowmanRestPhase)/2));
  const float scarfAngle=.06f*(turn-refTurn);
  const float bodyDrop=39*(1-g.bottom),headDrop=78*(1-g.bottom)+29*(1-g.head);
  const float leanAngle=reduced?0.f:lean;
  auto rot=[](Vec2 p,float a){return Vec2{p.x*std::cos(a)-p.y*std::sin(a),p.x*std::sin(a)+p.y*std::cos(a)};};
  auto draw=[&](Part art,Vec2 slot,float scale=1,float angle=0,int tint=-1,float alpha=1) {
    if(scale<=.0001f||alpha<=.001f)return;
    pose.parts[pose.count++]={art,base+rot({slot.x*k,(slot.y-4.f)*k},leanAngle),scale*k,angle+leanAngle,alpha,tint};
  };
  auto canonical=[](Part art){return FrostSnowmanPartPivot(art);};
  auto bodyPivot=[&](Part part){
    const Vec2 b=canonical(Part::BottomBall);
    return b+(canonical(part)-b)*g.bottom+Vec2{0,bodyDrop};
  };
  auto headPivot=[&](Part part){
    const Vec2 h=canonical(Part::HeadBall);
    return h+rot((canonical(part)-h)*g.head,headAngle)+Vec2{0,headDrop};
  };
  draw(Part::ArmRight,bodyPivot(Part::ArmRight),g.bottom*g.arms,armAngle);
  draw(Part::ArmLeft,bodyPivot(Part::ArmLeft),g.bottom*g.arms);
  draw(Part::BottomBall,bodyPivot(Part::BottomBall),g.bottom);
  // Original button bitmap split into its three exact non-overlapping crops.
  for(Part b:{Part::ButtonTop,Part::ButtonMiddle,Part::ButtonBottom})
    draw(b,bodyPivot(b),g.bottom,0,-1,g.buttons);
  draw(Part::HeadBall,headPivot(Part::HeadBall),g.head,headAngle);
  if(sm.hat!=0&&g.hat>.005f){
    const auto hat=FrostSnowmanHat(sm.hat);
    Vec2 at=headPivot(hat);at.y-=30*(1-g.hat);float angle=headAngle,scale=g.head,alpha=g.hat;
    if(recovery){
      at={recovery->hat.pivot.x*165,recovery->hat.pivot.y*165+4};
      const float u=clampf(recovery->accessories,0,1);const Vec2 to=headPivot(hat);
      at=at+(to-at)*u;angle=recovery->hat.angle*(1-u)+headAngle;scale=recovery->hat.scale;alpha=1;
    }
    draw(hat,at,scale,angle,sm.hatColor,alpha);
  }
  const bool blink=!reduced&&(std::abs(t-3.83)<.09||std::abs(t-6.1)<.075);
  const auto face=blink?Part::FaceBlink:Part::Face;
  draw(face,headPivot(face),g.head,headAngle,-1,g.face);
  draw(Part::Carrot,headPivot(Part::Carrot),g.head*(.25f+.75f*g.nose),headAngle,-1,g.nose);
  if(g.scarf>.005f) {
    if(recovery){
      const float u=clampf(recovery->accessories,0,1);
      const Vec2 at{recovery->scarf.pivot.x*165,recovery->scarf.pivot.y*165+4},to=canonical(Part::Scarf);
      draw(Part::Scarf,at+(to-at)*u,recovery->scarf.scale,recovery->scarf.angle*(1-u),sm.scarf);
    }else {
      auto neck=[&](Part a){Vec2 q=canonical(a);q.y+=headDrop;return q;};
      draw(Part::ScarfBack,neck(Part::ScarfBack),g.scarf,scarfAngle,sm.scarf,g.scarf);
      draw(Part::ScarfBand,neck(Part::ScarfBand),g.scarf,0,sm.scarf,g.scarf);
      draw(Part::ScarfTail,neck(Part::ScarfTail),g.scarf,scarfAngle,sm.scarf,g.scarf);
    }
  }
  return pose;
}
}
