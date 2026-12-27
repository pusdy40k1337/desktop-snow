#include "frost_snowman.h"
#include "frost.h"
#include "snowball.h"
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
    g.middle=clampf(recovery->ballScales[1],0,1.12f);
    g.bottom=clampf(recovery->ballScales[0],0,1.12f);
    g.head=clampf(recovery->ballScales[2],0,1.12f);
    g.face=g.nose=g.buttons=g.arms=clampf(recovery->accessories,0,1);
    // Clothes already lie on the mound and slide onto the reformed snowman.
    g.hat=g.scarf=1;
  } else if(sm.sculpted()) {
    // No shrink/pop of the paid-for snow on conversion. Only dress the
    // existing tower; its body is present even on the first build tick.
    const auto d=SnowmanDressAt(dressSeconds);
    g.face=d.face;g.nose=d.nose;g.buttons=d.face;
    g.arms=d.arms;g.scarf=d.scarf;g.hat=d.hat;
  } else {
    auto stage=[build](float a,float b){float v=clampf((build-a)/(b-a),0,1);return v*v*(3-2*v);};
    g.bottom=stage(0,.38f);g.head=stage(.32f,.72f);g.face=g.buttons=stage(.66f,.83f);
    g.nose=stage(.72f,.88f);g.arms=stage(.60f,.82f);g.scarf=stage(.77f,.93f);g.hat=stage(.84f,1.f);
  }
  if(sm.hat==0)g.hat=0;
  return g;
}

// These are the half extents of the actual 2x cropped atlas: 172x160
// for the body and 128x120 for the head. Only rolled tiers are rounded;
// a tool/preset snowman always keeps the original painted ovals.
float FrostSnowmanStretchY(FrostSnowmanPart part,bool sculpted) {
  if(!sculpted)return 1.f;
  if(part==FrostSnowmanPart::BottomBall||part==FrostSnowmanPart::MiddleBall)return 43.f/40.f;
  return part==FrostSnowmanPart::HeadBall?32.f/30.f:1.f;
}
bool UsePackedFrostSnowman(const SnowmanDecor& sm,const FrostSnowmanGrowth& g,bool recovering) {
  return !sm.sculpted() && !recovering && sm.hat==1 && sm.hatColor==0 && sm.scarf==0 &&
    g.bottom>=.999f && g.head>=.999f && g.face>=.999f && g.nose>=.999f && g.arms>=.999f && g.scarf>=.999f && g.hat>=.999f;
}
FrostSnowmanBody FrostSnowmanBodyAt(const SnowmanDecor& sm,const FrostSnowmanGrowth& g) {
  FrostSnowmanBody b;
  if(!sm.sculpted()) {
    b.bottom={{0,-40+39*(1-g.bottom)},g.bottom,42*g.bottom,39*g.bottom};
    b.head={{2,-97+78*(1-g.bottom)+29*(1-g.head)},g.head,31*g.head,29*g.head};
    return b;
  }
  const auto p=SnowmanProportions(sm);
  const float rb=165*p.rb*g.bottom,rm=165*p.rm*g.middle,rh=165*p.rh*g.head;
  auto round=[](float y,float r,float atlasRadius) {return FrostSnowmanTier{{0,y},r/atlasRadius,r,r};};
  b.bottom=round(-rb,rb,43);
  const bool three=p.layers==3;
  if(three)b.middle=round(-rb-StackedSnowballDistance(rb,rm),rm,43);
  const auto& torso=three?b.middle:b.bottom;
  b.head=round(torso.center.y-StackedSnowballDistance(torso.ry,rh),rh,32);
  return b;
}
FrostSnowmanPose FrostSnowmanPoseAt(const SnowmanDecor& sm,Vec2 base,float height,float build,
                                   float dress,float lean,double time,bool reduced,const SnowmanRegrowth* recovery) {
  FrostSnowmanPose pose;
  using Part=FrostSnowmanPart;
  if(height<=0.f || (!sm.sculpted() && build<=.001f))return pose;
  const float k=SnowmanFrostScale(height);
  const auto g=FrostSnowmanGrowthAt(sm,build,dress,recovery);
  const float t=static_cast<float>(FrostFrame(time,reduced))/50.f;
  const float turn=std::sin(kPi*t/4), refTurn=std::sin(kPi*float(kSnowmanRestPhase)/4);
  const float headAngle=.055f*(turn-refTurn)*(sm.sculpted()?g.face:1.f);
  const float armAngle=-.13f*(std::sin(kPi*t/2)-std::sin(kPi*float(kSnowmanRestPhase)/2));
  const float scarfAngle=.06f*(turn-refTurn);
  const auto body=FrostSnowmanBodyAt(sm,g);
  const auto& torso=sm.sculpted()&&sm.layers==3?body.middle:body.bottom;
  const auto& head=body.head;
  const float leanAngle=reduced?0.f:lean;
  auto rot=[](Vec2 p,float a){return Vec2{p.x*std::cos(a)-p.y*std::sin(a),p.x*std::sin(a)+p.y*std::cos(a)};};
  auto draw=[&](Part art,Vec2 slot,float scale=1,float angle=0,int tint=-1,float alpha=1) {
    if(scale<=.0001f||alpha<=.001f)return;
    pose.parts[pose.count++]={art,base+rot(slot*k,leanAngle),scale*k,angle+leanAngle,alpha,tint};
  };
  auto anchor=[&](Part art,Part ref,const FrostSnowmanTier& tier,float angle=0.f) {
    return tier.center+rot((FrostSnowmanPartPivot(art)-FrostSnowmanPartPivot(ref))*tier.scale,angle);
  };
  auto bodyPivot=[&](Part art,const FrostSnowmanTier& tier) {return anchor(art,Part::BottomBall,tier);};
  auto headPivot=[&](Part art) {return anchor(art,Part::HeadBall,head,headAngle);};
  draw(Part::ArmRight,bodyPivot(Part::ArmRight,torso),torso.scale*g.arms,armAngle);
  draw(Part::ArmLeft,bodyPivot(Part::ArmLeft,torso),torso.scale*g.arms);
  draw(Part::BottomBall,body.bottom.center,body.bottom.scale);
  draw(Part::MiddleBall,body.middle.center,body.middle.scale);
  for(Part b:{Part::ButtonTop,Part::ButtonMiddle,Part::ButtonBottom}) {
    const auto& tier=b==Part::ButtonBottom?body.bottom:torso;
    draw(b,bodyPivot(b,tier),tier.scale,0,-1,g.buttons);
  }
  draw(Part::HeadBall,head.center,head.scale,headAngle);
  if(sm.hat!=0&&g.hat>.005f){
    const auto hat=FrostSnowmanHat(sm.hat);
    Vec2 at=headPivot(hat);at.y-=30*(1-g.hat)*(sm.sculpted()?head.scale:1.f);
    float angle=headAngle,scale=head.scale,alpha=g.hat;
    if(recovery){
      at=recovery->hat.pivot*165;
      const float u=clampf(recovery->accessories,0,1);const Vec2 to=headPivot(hat);
      const float fullScale=sm.sculpted()?165*SnowmanProportions(sm).rh/32.f:1.f;
      at=at+(to-at)*u;angle=recovery->hat.angle*(1-u)+headAngle;scale=fullScale*recovery->hat.scale;alpha=1;
    }
    draw(hat,at,scale,angle,sm.hatColor,alpha);
  }
  const bool blink=!reduced&&(std::abs(t-3.83)<.09||std::abs(t-6.1)<.075);
  const auto face=blink?Part::FaceBlink:Part::Face;
  draw(face,head.center,head.scale,headAngle,-1,g.face);
  draw(Part::Carrot,headPivot(Part::Carrot),head.scale*(.25f+.75f*g.nose),headAngle,-1,g.nose);
  if(g.scarf>.005f) {
    // The scarf wraps the lower rim of the sculpted head; its paint and split
    // tails move with that rim, never the unused preset neckline.
    const float size=sm.sculpted()?head.scale:1.f;
    const Vec2 neck=sm.sculpted()?anchor(Part::Scarf,Part::HeadBall,head):
                                Vec2{0,head.center.y+26.f};
    if(recovery){
      const float u=clampf(recovery->accessories,0,1);
      const Vec2 at=recovery->scarf.pivot*165;
      const float fullSize=sm.sculpted()?165*SnowmanProportions(sm).rh/32.f:1.f;
      draw(Part::Scarf,at+(neck-at)*u,fullSize*recovery->scarf.scale,recovery->scarf.angle*(1-u),sm.scarf);
    }else {
      for(Part part:{Part::ScarfBack,Part::ScarfBand,Part::ScarfTail})
        draw(part,neck+(FrostSnowmanPartPivot(part)-FrostSnowmanPartPivot(Part::Scarf))*size,
             size*g.scarf,part==Part::ScarfBand?0.f:scarfAngle,sm.scarf,g.scarf);
    }
  }
  return pose;
}
}
