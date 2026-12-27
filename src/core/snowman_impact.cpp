#include "snowman_impact.h"
#include "frost_snowman_contact.h"
#include "knock.h"
#include <algorithm>
#include <cmath>

namespace snow {
namespace {
using Part = FrostSnowmanPart;
float smooth(float x) { x=clampf(x,0.f,1.f); return x*x*(3.f-2.f*x); }
float ramp(float t,float a,float b) { return smooth((t-a)/(b-a)); }
float rnd(uint32_t seed,int k,float a,float b) {
  return static_cast<float>(KnockRand(seed+997u*static_cast<uint32_t>(k+1),a,b));
}
Vec2 rotate(Vec2 p,float a) {
  const float c=std::cos(a),s=std::sin(a);return {p.x*c-p.y*s,p.x*s+p.y*c};
}
// Contact with the visible bottom oval (the Frost sprite's lowest body).
Vec2 bottom(Vec2 base,float height) { return base+(FrostSnowmanPartPivot(Part::BottomBall)+Vec2(0.f,-4.f))*SnowmanFrostScale(height); }
struct Flight { Vec2 p; float a; float landedAt; };
Flight fly(Vec2 p, float vx,float vy,float spin,float a,float gravity,float radius,float floor,float t) {
  // One restitution bounce followed by an exponentially slowing slide. This
  // closed form is independent of frame rate or missing intermediate frames.
  radius=std::max(0.f,radius);
  const float bottomY=floor-radius;
  p.y=std::min(p.y,bottomY);
  float drop=std::max(0.f,bottomY-p.y);
  float land=(-vy+std::sqrt(std::max(0.f,vy*vy+2.f*gravity*drop)))/gravity;
  float vBounce=(vy+gravity*land)*.22f;
  float bounceT=2.f*vBounce/gravity;
  float u=std::max(0.f,t-land), b=std::min(u,bounceT), slide=std::max(0.f,u-bounceT);
  float motion=std::min(t,land)+.56f*b+.12f*(1.f-std::exp(-5.f*slide));
  float y=t<land?p.y+vy*t+.5f*gravity*t*t:bottomY-vBounce*b+.5f*gravity*b*b;
  return {{p.x+vx*motion,std::min(y,bottomY)},a+spin*motion,land+bounceT};
}
} // namespace

float SnowmanPartGroundReach(FrostSnowmanPart part,float angle,float scale,bool sculpted) {
  // The rolled-ball draw transform stretches in sprite-local Y *before*
  // rotation. Project the same affine transform onto the support normal.
  const float sy=FrostSnowmanStretchY(part,sculpted);
  if(sy!=1.f) {
    const float x=std::sin(angle),y=sy*std::cos(angle);
    angle=std::atan2(x,y);scale*=std::hypot(x,y);
  }
  const int p=static_cast<int>(part);
  if (p<0 || p>=static_cast<int>(FrostSnowmanPart::Count)) return 0;
  const float u=std::fmod(std::fmod(angle,2.f*kPi)+2.f*kPi,2.f*kPi)*(32.f/(2.f*kPi));
  const int i=static_cast<int>(u)%32;
  // Convex hull sampled at 32 evenly spaced orientations. Interpolate, with
  // a fraction of a DIP of conservative coverage for antialiasing and arcs.
  const float reach=.5f*lerpf(kFrostPartGroundReach[p][i],kFrostPartGroundReach[p][(i+1)%32],u-std::floor(u))+.55f;
  return reach*scale;
}

std::optional<SnowmanVehicleHit> TrainSnowmanImpact(const TrainState& tr,const TrainState* prev,
                                                    Vec2 base,float height,uint64_t surface,const SnowmanDecor& sm) {
  if (!tr.active || height<=0 || tr.scale<=0) return {};
  const float scale=SnowmanFrostScale(height);
  const Vec2 c=bottom(base,height);
  const float rx=42.f*scale, ry=39.f*scale;
  // Collision follows the *raised* wheel/body line. A very small figure
  // at the true support may now reach the bumper with its upper ball before
  // its lower oval does. Its fallen pieces still land on the actual support.
  const float bodyTop=tr.groundY-34.f*tr.length/316.f, bodyBottom=tr.groundY+3.f*tr.scale;
  const float headTop=base.y+(FrostSnowmanPartPivot(Part::HeadBall).y-4.f-29.f)*scale;
  if (!sm.sculpted() && (c.y+ry<bodyTop || std::min(c.y-ry,headTop)>bodyBottom)) return {};
  // Include the full train footprint (a snowman placed during a crossing can
  // be struck by a carriage), and the swept nose even when a frame is skipped.
  float back=tr.x-tr.dir*tr.length;
  float speed=120.f*tr.scale;
  if (prev && prev->active && prev->monitor==tr.monitor && prev->dir==tr.dir && tr.t>prev->t) {
    const float observed=tr.dir*(tr.x-prev->x)/static_cast<float>(tr.t-prev->t);
    if (observed>0.f) speed=observed;
    const float oldBack=prev->x-prev->dir*prev->length;
    back=tr.dir>0?std::min(back,oldBack):std::max(back,oldBack);
  }
  const float front=tr.x+5.f*tr.length/316.f*tr.dir;
  if(sm.sculpted()) {
    const auto body=FrostSnowmanBodyAt(sm,{});
    bool overlap=false;
    for(const auto& tier:{body.bottom,body.middle,body.head}) {
      if(tier.scale<=0)continue;
      const Vec2 mid=base+tier.center*scale;
      const float dx=mid.x-clampf(mid.x,std::min(back,front),std::max(back,front));
      const float dy=mid.y-clampf(mid.y,bodyTop,bodyBottom),r=tier.rx*scale;
      overlap|=dx*dx+dy*dy<=r*r;
    }
    if(!overlap)return {};
  } else if (c.x+rx<std::min(back,front) || c.x-rx>std::max(back,front)) return {};
  return SnowmanVehicleHit{SnowmanVehicle::Train,tr.dir,speed,tr.scale,tr.supportY.value_or(tr.groundY),surface};
}

std::optional<SnowmanVehicleHit> PlowSnowmanImpact(const Snowplow& plow,Vec2 base,float height,uint64_t surface,const SnowmanDecor& sm) {
  if (height<=0.f || !plow.swept) return {};
  const float scale=SnowmanFrostScale(height);
  if(sm.sculpted()) {
    const auto b=FrostSnowmanBodyAt(sm,{});
    bool touches=false;
    for(const auto& tier:{b.bottom,b.middle,b.head})
      if(tier.scale>0)touches|=plow.bladeHits(base+tier.center*scale,tier.rx*scale);
    if(!touches)return {};
  } else if (!plow.bladeHits(bottom(base,height),39.f*scale)) return {};
  return SnowmanVehicleHit{SnowmanVehicle::Plow,plow.direction,plow.speed,plow.scale,plow.y,surface};
}
namespace {
// Covers the original reverse-motion interval plus its final settling stage.
constexpr float kRebuildClearanceSeconds = 2.1f;
bool blocks(float left,float right,float first,float last) {
  return right>=std::min(first,last) && left<=std::max(first,last);
}
} // namespace
bool TrainBlocksSnowmanRebuild(const TrainState& tr,Vec2 base,float height) {
  if(!tr.active || height<=0.f || tr.scale<=0.f) return false;
  const float extra=std::max(height*.45f,22.f*tr.scale);
  if(base.y<tr.groundY-45.f*tr.scale || base.y>tr.groundY+height) return false;
  // Reserve the entire assembly zone for the next reverse-motion interval.
  // A departing locomotive may be far ahead while a carriage still occupies it.
  const float back=tr.x-tr.dir*tr.length;
  const float nextFront=tr.x+tr.dir*(120.f*tr.scale*kRebuildClearanceSeconds+10.f*tr.scale);
  return blocks(base.x-extra,base.x+extra,back,nextFront);
}
bool PlowBlocksSnowmanRebuild(const Snowplow& p,Vec2 base,float height) {
  if(!p.active || height<=0.f) return false;
  const float extra=std::max(height*.45f,18.f*p.scale);
  if(base.y<p.y-32.f*p.scale || base.y>p.y+height) return false;
  const float tail=p.x-p.direction*37.f*p.scale;
  const float nose=p.x+p.direction*(36.f*p.scale+p.speed*kRebuildClearanceSeconds);
  return blocks(base.x-extra,base.x+extra,tail,nose);
}
float SnowmanImpact::destructionTime() const { return hit.kind==SnowmanVehicle::Train?2.85f:3.15f; }
float SnowmanImpact::restBeat() const { return .35f; }
float SnowmanImpact::oldReverseTime() const { return reduced?1.05f:1.55f; }
float SnowmanImpact::joinProgress() const {
  // Preserve the exact approved reverse-flight trajectory until just before
  // damageAt would replace detached poses with the whole leaning sprite.
  const float wanted=1.f-(leanTime()+.085f)/destructionTime();
  float lo=0.f,hi=1.f;
  for(int i=0;i<20;++i) {
    const float m=(lo+hi)*.5f;
    if(smooth(m)<wanted)lo=m;else hi=m;
  }
  return (lo+hi)*.5f;
}
float SnowmanImpact::reverseFlightTime() const { return oldReverseTime()*joinProgress(); }
float SnowmanImpact::finalSettleTime() const { return reduced?.35f:.45f; }
float SnowmanImpact::rebuildTime() const { return reverseFlightTime()+finalSettleTime(); }
float SnowmanImpact::duration() const { return destructionTime()+restBeat()+rebuildTime()+.05f; }
float SnowmanImpact::leanTime() const { return hit.kind==SnowmanVehicle::Train?.105f:.265f; }
float SnowmanImpact::severity() const {
  const float normal=hit.kind==SnowmanVehicle::Train?120.f:160.f;
  return clampf(hit.speed/(normal*std::max(.25f,hit.scale)),.55f,1.65f);
}
bool SnowmanImpact::advance(float dt,bool clearToRebuild) {
  if(merged) return false;
  dt=std::max(0.f,dt);
  const float waitEnd=destructionTime()+restBeat();
  const float usable=std::max(0.f,dt-std::max(0.f,waitEnd-age));
  age+=dt;
  if(!clearToRebuild) {
    rebuildProgress=std::max(0.f,rebuildProgress-usable/.65f);
    terminalHold=0;
    return false;
  }
  if(rebuildProgress<1.f) {
    rebuildProgress=std::min(1.f,rebuildProgress+usable/rebuildTime());
    return false; // no timer can release a pose on the same tick it reaches it
  }
  terminalHold+=usable;
  if(terminalHold<.04f)return false; // one complete rendered pose at 30/60 Hz
  merged=true;
  return true;
}
SnowmanImpactFrame SnowmanImpact::sample() const {
  if(merged || !(height>0.f) || !drawable) return {};
  const float elapsed=rebuildProgress*rebuildTime();
  return elapsed>=reverseFlightTime()?settleAt(elapsed-reverseFlightTime()):
                                      reverseAt(elapsed/oldReverseTime());
}
SnowmanImpactFrame SnowmanImpact::reverseAt(float reverseProgress) const {
  const float progress=smooth(reverseProgress);
  const float damageAge=std::min(age,destructionTime())*(1.f-progress);
  const float visualBuild=lerpf(build,1.f,progress);
  const float visualDress=lerpf(dress,99.f,progress);
  auto f=damageAt(damageAge,visualBuild,visualDress);
  if(reverseProgress>0.f) {
    f.phase=ImpactPhase::Reassemble;
    const float scale=lerpf(1.f,returnHeight()/height,progress);
    const Vec2 target=base+(returnBase()-base)*progress;
    auto map=[&](Vec2 pos){return target+(pos-base)*scale;};
    f.height=height*scale;
    f.standingBase=map(f.standingBase);
    f.lean*=1.f-progress;
    for(size_t i=0;i<f.count;++i) {
      auto& p=f.pieces[i];p.pos=map(p.pos);p.scale*=scale;p.clump*=scale;
    }
  } else if(age>=destructionTime()) f.phase=ImpactPhase::AwaitClearance;
  return f;
}
FrostSnowmanPose SnowmanImpact::restPose() const {
  // This exact authored phase is also the first ordinary frame after handoff.
  return FrostSnowmanPoseAt(sm,returnBase(),returnHeight(),1.f,99.f,0.f,kSnowmanRestPhase,reduced);
}
namespace {
float shortestDelta(float from,float to) {return std::remainder(to-from,2.f*kPi);}
float hermite(float start,float end,float v,float seconds,float u) {
  const float z=u*u,w=z*u;
  return (2*w-3*z+1)*start+(w-2*z+u)*seconds*v+(-2*w+3*z)*end;
}
const SnowmanFragment* findPart(const SnowmanImpactFrame& f,Part kind) {
  for(size_t i=0;i<f.count;++i)
    if(f.pieces[i].clump==0.f && f.pieces[i].part==kind)return &f.pieces[i];
  return nullptr;
}
bool sourcePart(const SnowmanImpactFrame& f,Part kind,SnowmanFragment& out) {
  if(auto* p=findPart(f,kind)){out=*p;return true;}
  if(kind==Part::Face)if(const auto* blink=findPart(f,Part::FaceBlink)) {
    out=*blink;out.part=kind;return true;
  }
  // The three original scarf layers fly rigidly as one composite up to the
  // join. Split at their EXACT existing world transform, not their targets.
  if(kind==Part::ScarfBack||kind==Part::ScarfBand||kind==Part::ScarfTail) {
    if(auto* scarf=findPart(f,Part::Scarf)) {
      out=*scarf;out.part=kind;
      out.pos=out.pos+rotate((FrostSnowmanPartPivot(kind)-FrostSnowmanPartPivot(Part::Scarf))*out.scale,out.angle);
      return true;
    }
  }
  return false;
}
float partFinish(Part p) {
  switch(p) {
    case Part::BottomBall:return .78f;
    case Part::MiddleBall:return .84f;
    case Part::ButtonTop:case Part::ButtonMiddle:case Part::ButtonBottom:return .83f;
    case Part::HeadBall:case Part::Face:case Part::FaceBlink:return .88f;
    case Part::ArmLeft:case Part::ArmRight:return .94f;
    case Part::Carrot:return .95f;
    case Part::ScarfBack:case Part::ScarfBand:case Part::ScarfTail:return .98f;
    default:return 1.f; // hat finishes last
  }
}
}
SnowmanImpactFrame SnowmanImpact::settleAt(float seconds) const {
  SnowmanImpactFrame f;
  f.phase=ImpactPhase::FinalSettle;f.height=returnHeight();f.standingBase=returnBase();
  const auto target=restPose();
  const float duration=finalSettleTime();
  // Measure velocities from the exact continuous reverse flight at the join.
  // The derivative uses a short time interval, never display refresh cadence.
  constexpr float derivativeDt=.001f;
  const float join=joinProgress();
  const auto start=reverseAt(join);
  const auto prev=reverseAt(std::max(0.f,join-derivativeDt/oldReverseTime()));
  const float u=clampf(seconds/duration,0.f,1.f);
  f.completePose=u>=.999999f;
  for(size_t i=0;i<target.count;++i) {
    const auto& end=target.parts[i];
    SnowmanFragment startPart{end.part,end.pos,0.f,end.angle,1.f,end.palette,0.f},previousPart=startPart;
    const bool available=sourcePart(start,end.part,startPart);
    if(!available)startPart.pos=base;
    previousPart=startPart;
    sourcePart(prev,end.part,previousPart);
    const float d=duration*partFinish(end.part);
    const float p=f.completePose?1.f:clampf(seconds/d,0.f,1.f);
    SnowmanFragment out{end.part,end.pos,end.scale,end.angle,end.alpha,end.palette,0.f};
    if(p<1.f) {
      const Vec2 v=(startPart.pos-previousPart.pos)*(1.f/derivativeDt);
      const float spin=shortestDelta(previousPart.angle,startPart.angle)/derivativeDt;
      const float scaleV=(startPart.scale-previousPart.scale)/derivativeDt;
      out.pos={hermite(startPart.pos.x,end.pos.x,v.x,d,p),hermite(startPart.pos.y,end.pos.y,v.y,d,p)};
      // Preserve the measured angular velocity at the join but rapidly
      // damp it, rather than allowing a fast-spinning carrot/hat to overshoot
      // its shortest return arc under a long cubic tangent.
      const float arc=shortestDelta(startPart.angle,end.angle);
      const float tau=std::min(.035f,std::max(.006f,.4f*std::abs(arc)/(std::abs(spin)+.001f)));
      const float ease=smooth(p);
      const float inertia=spin*tau*(1.f-std::exp(-seconds/tau))*(1.f-ease);
      out.angle=startPart.angle+arc*ease+inertia;
      out.scale=std::max(0.f,hermite(startPart.scale,end.scale,scaleV,d,p));
      // Never sink beneath the surface. Honor both the physical landing and
      // the original standing anchor's tiny, intentional drift embedding.
      const float sourceGround=std::max(hit.floor,startPart.pos.y+SnowmanPartGroundReach(startPart.part,startPart.angle,startPart.scale,sm.sculpted()));
      const float ground=lerpf(sourceGround,std::max(returnBase().y,end.pos.y+SnowmanPartGroundReach(end.part,end.angle,end.scale,sm.sculpted())),smooth(p));
      if(end.part==Part::BottomBall)
        out.pos.y=std::min(out.pos.y,ground-SnowmanPartGroundReach(out.part,out.angle,out.scale,sm.sculpted()));
    }
    f.pieces[f.count++]=out;
  }
  // Residual powder from the same reverse flight is pulled into the rolling
  // bottom ball, shrinking to zero size; no opacity mask or new flash.
  const float powderU=clampf(seconds/(duration*.72f),0.f,1.f);
  if(powderU<1.f) {
    const Vec2 to=returnBase()+Vec2{0,-12.f*SnowmanFrostScale(returnHeight())};
    for(size_t i=0;i<start.count && f.count<f.pieces.size();++i) {
      const auto& p=start.pieces[i];if(p.clump<=0.f)continue;
      auto out=p;out.pos=p.pos+(to-p.pos)*smooth(powderU);out.clump=p.clump*(1.f-smooth(powderU));
      if(out.clump>.001f)f.pieces[f.count++]=out;
    }
  }
  return f;
}
Vec2 SnowmanImpact::reconstructionSpan() const {
  float left=std::min(base.x-height*.45f,returnBase().x-returnHeight()*.45f);
  float right=std::max(base.x+height*.45f,returnBase().x+returnHeight()*.45f);
  const auto parked=damageAt(destructionTime(),build,dress);
  for(size_t i=0;i<parked.count;++i) {
    const auto& p=parked.pieces[i];
    const float radius=p.clump>0.f?p.clump:std::max(2.f,p.scale*67.f);
    left=std::min(left,p.pos.x-radius);
    right=std::max(right,p.pos.x+radius);
  }
  return {left,right};
}
bool TrainBlocksSnowmanRebuild(const TrainState& tr,const SnowmanImpact& impact) {
  if(!tr.active || tr.scale<=0.f) return false;
  const auto span=impact.reconstructionSpan();
  const float lo=std::min(impact.base.y,impact.returnBase().y);
  const float hi=std::max(impact.base.y,impact.returnBase().y);
  if(hi<tr.groundY-45.f*tr.scale || lo>tr.groundY+impact.height) return false;
  return blocks(span.x,span.y,tr.x-tr.dir*tr.length,
                tr.x+tr.dir*(120.f*tr.scale*kRebuildClearanceSeconds+10.f*tr.scale));
}
bool PlowBlocksSnowmanRebuild(const Snowplow& p,const SnowmanImpact& impact) {
  if(!p.active) return false;
  const auto span=impact.reconstructionSpan();
  const float lo=std::min(impact.base.y,impact.returnBase().y);
  const float hi=std::max(impact.base.y,impact.returnBase().y);
  if(hi<p.y-32.f*p.scale || lo>p.y+impact.height) return false;
  return blocks(span.x,span.y,p.x-p.direction*37.f*p.scale,
                p.x+p.direction*(36.f*p.scale+p.speed*kRebuildClearanceSeconds));
}

SnowmanImpactFrame SnowmanImpact::damageAt(float damageAge,float visualBuild,float visualDress) const {
  SnowmanImpactFrame f;
  if (!(height>0.f)) return f;
  f.height=height;f.build=visualBuild;f.dress=visualDress;
  const bool train=hit.kind==SnowmanVehicle::Train;
  const float power=severity(), sc=SnowmanFrostScale(height), dpi=hit.scale;
  const float tilt=(train?.54f:1.00f)*std::min(1.f,power)*(reduced?.6f:1.f)*hit.direction;
  const float shift=(train?9.f:15.f)*sc*hit.direction*power;
  if (damageAge<leanTime()) {
    const float k=smooth(damageAge/leanTime());
    f.assembled=true;
    f.phase=ImpactPhase::Lean;
    f.standingBase={base.x+shift*k,base.y};
    f.lean=lerpf(initialLean,tilt,k);
    return f;
  }
  const float t=damageAge-leanTime(), g=850.f*std::max(.5f,dpi);
  f.phase=t<1.15f?ImpactPhase::Scatter:ImpactPhase::Settling;
  Vec2 start={base.x+shift,base.y};
  const auto growth=FrostSnowmanGrowthAt(sm,visualBuild,visualDress);
  const bool sculpted=sm.sculpted();
  // Freeze the exact same visible tier, garment, button and face transforms
  // that ended the lean. Ordinary V9 presets keep their authored trajectory.
  const auto source=sculpted?FrostSnowmanPoseAt(sm,start,height,visualBuild,visualDress,tilt,
                                                reduced?kSnowmanRestPhase:detachPoseTime,false):FrostSnowmanPose{};
  auto poseFor=[&](Part part)->const FrostSnowmanPartPose* {
    for(size_t i=0;i<source.count;++i)if(source.parts[i].part==part)return &source.parts[i];
    return nullptr;
  };
  auto anchor=[&](Part part,bool head) {
    if(const auto* p=poseFor(part))return p->pos;
    const Vec2 b=FrostSnowmanPartPivot(head?Part::HeadBall:Part::BottomBall);
    const float drop=head?78.f*(1.f-growth.bottom)+29.f*(1.f-growth.head):39.f*(1.f-growth.bottom);
    return start+rotate((b+(FrostSnowmanPartPivot(part)-b)*(head?growth.head:growth.bottom)+Vec2(0.f,drop-4.f))*sc,tilt);
  };
  auto add=[&](SnowmanFragment p){
    if(p.alpha<=0.f || f.count>=f.pieces.size())return;
    // A leaning figure can start a little embedded in the drift. Release
    // that overlap continuously, not a teleport to the ground-clamped arc.
    if(sculpted && p.clump==0 && t<.065f)if(const auto* origin=poseFor(p.part)) {
      const float u=smooth(t/.065f);
      p.pos=origin->pos+(p.pos-origin->pos)*u;
      p.angle=origin->angle+shortestDelta(origin->angle,p.angle)*u;
    }
    f.pieces[f.count++]=p;
  };
  auto launch=[&](Part part,int k,float scale,int palette,float radius,float vx,float vy,float spin) {
    float angle=tilt,alpha=1.f;
    if(sculpted) {
      const auto* p=poseFor(part);if(!p)return Flight{{},0,0};
      scale=p->scale/sc;angle=p->angle;alpha=p->alpha;
    }
    if (scale<=.0001f) return Flight{{},0,0};
    const bool head=part!=Part::ArmLeft && part!=Part::ArmRight;
    const Vec2 pivot=anchor(part,head);
    auto v=fly(pivot,hit.direction*vx*dpi*power*rnd(seed,k,.84f,1.18f),
                     vy*dpi*power*rnd(seed,k+81,.88f,1.12f),
                     spin*hit.direction*(reduced?.28f:1.f),angle,g,radius*sc*scale,hit.floor,t);
    const float contactY=hit.floor-SnowmanPartGroundReach(part,v.a,sc*scale);
    v.p.y=std::min(v.p.y,contactY);
    v.p.y=lerpf(v.p.y,contactY,ramp(t,v.landedAt,v.landedAt+.16f));
    // Clothes remain available on the snow until called back by the reverse
    // animation; they never disappear and respawn at another location.
    add({part,v.p,sc*scale,v.a,alpha,palette,0});
    return v;
  };
  // The lower ball disintegrates into chunks on its first bounce. Head flies
  // farther, then rotates along the drift and sheds smaller snow granules.
  auto body=[&](Part part,int k,float growthScale,float radius,bool head) {
    float initialAngle=tilt;
    if(sculpted) {
      const auto* p=poseFor(part);if(!p)return;
      growthScale=p->scale/sc;initialAngle=p->angle;radius=head?32.f:43.f;
    }
    if (growthScale<=.0001f) return;
    const Vec2 pivot=anchor(part,head);
    const float vx= (train ? (head?245.f:170.f) : (head?138.f:96.f))*rnd(seed,k,.84f,1.19f)*dpi*power*hit.direction;
    const float vy=-(train ? (head?270.f:155.f) : (head?130.f:70.f))*rnd(seed,k+1,.84f,1.19f)*dpi*power;
    const float spin=(head?6.6f:3.5f)*hit.direction*(reduced?.28f:1.f);
    const float r=radius*sc*growthScale;
    auto flight=fly(pivot,vx,vy,spin,initialAngle,g,r,hit.floor,t);
    const float crack=std::clamp(flight.landedAt+(head?.24f:.04f),.26f,1.35f);
    const float dissolve=ramp(t,crack,crack+.33f);
    const float size=sc*growthScale*(1.f-.12f*dissolve);
    const float contactY=hit.floor-SnowmanPartGroundReach(part,flight.a,size,sculpted);
    flight.p.y=std::min(flight.p.y,contactY);
    flight.p.y=lerpf(flight.p.y,contactY,ramp(t,flight.landedAt,flight.landedAt+.12f));
    add({part,flight.p,size,flight.a,1.f-dissolve,-1,0});
    if (head && growth.face>(sculpted?.001f:.02f)) {
      const auto face=sculpted && poseFor(Part::FaceBlink)?Part::FaceBlink:Part::Face;
      add({face,flight.p,sc*growthScale*(sculpted?1.f:growth.face),flight.a,
           (1.f-dissolve)*(1.f-ramp(t,.30f,.85f))*(sculpted?growth.face:1.f),-1,0});
    }
    if (t<crack) return;
    auto at=fly(pivot,vx,vy,spin,initialAngle,g,r,hit.floor,crack);
    const int n=reduced?3:head?6:10;
    for(int i=0;i<n;++i) {
      const int a=k*31+i*5;
      float cr=r*rnd(seed,a,.14f,.27f);
      Vec2 source=at.p+Vec2(r*rnd(seed,a+1,-.5f,.5f),r*rnd(seed,a+2,-.45f,.25f));
      auto c=fly(source,dpi*hit.direction*rnd(seed,a+3,45.f,150.f)*power,
                      -dpi*rnd(seed,a+4,35.f,105.f),spin*rnd(seed,a+5,.5f,1.5f),0,g,cr,hit.floor,t-crack);
      float u=t-crack;
      add({part,c.p,1.f,c.a,dissolve,-1,cr*(1.f-.45f*ramp(u,.4f,1.2f))});
    }
  };
  body(Part::BottomBall,2,growth.bottom,42.f,false);
  if(sculpted && sm.layers==3)body(Part::MiddleBall,31,growth.middle,43.f,false);
  body(Part::HeadBall,7,growth.head,31.f,true);
  const auto hat=sm.hat==2?Part::HatBeanie:sm.hat==3?Part::HatBucket:Part::Hat;
  if(sm.hat) launch(hat,11,growth.hat,sm.hatColor,25.f,train?235.f:135.f,-(train?350.f:215.f),11.f);
  if(sculpted) {
    for(Part scarf:{Part::ScarfBack,Part::ScarfBand,Part::ScarfTail})
      launch(scarf,12,growth.scarf,sm.scarf,19.f,train?192.f:105.f,-120.f,-5.f);
  } else launch(Part::Scarf,12,growth.scarf,sm.scarf,19.f,train?192.f:105.f,-120.f,-5.f);
  launch(Part::Carrot,13,growth.nose,-1,10.f,train?310.f:172.f,-190.f,13.f);
  launch(Part::ArmLeft,14,growth.arms,-1,25.f,train?125.f:63.f,-170.f,-8.f);
  launch(Part::ArmRight,15,growth.arms,-1,25.f,train?280.f:146.f,-140.f,9.f);
  if(growth.buttons>(sculpted?.001f:.02f)) {
    for(int i=0;i<3;++i) {
      const Part button=static_cast<Part>(static_cast<int>(Part::ButtonTop)+i);
      if(sculpted) {
        launch(button,61+i,growth.buttons,-1,4.5f,rnd(seed,61+i,110.f,255.f),-85.f,8.f);
        continue;
      }
      const Vec2 pivot=anchor(Part::Buttons,false)+rotate(Vec2(0.f,static_cast<float>(i-1)*10.f)*sc*growth.bottom,tilt);
      auto v=fly(pivot,hit.direction*dpi*rnd(seed,61+i,110.f,255.f)*power,-85.f*dpi,8.f*hit.direction,0,g,4.5f*sc,hit.floor,t);
      v.p.y=std::min(v.p.y,hit.floor-SnowmanPartGroundReach(button,v.a,sc*growth.buttons));
      add({button,v.p,sc*growth.buttons,v.a,1.f,-1,0});
    }
  }
  // Local powder at the actual contact and around the separating pieces.
  for(int i=0;i<(reduced?3:12);++i) {
    const float r=sc*rnd(seed,150+i,1.8f,4.5f);
    Vec2 p{start.x+sc*rnd(seed,200+i,-19.f,17.f),base.y-sc*rnd(seed,240+i,8.f,40.f)};
    auto v=fly(p,hit.direction*dpi*rnd(seed,270+i,55.f,215.f)*power,-dpi*rnd(seed,310+i,80.f,205.f)*power,0,0,g,r,hit.floor,t);
    add({Part::BottomBall,v.p,1.f,0,(1.f-ramp(t,.24f,.81f))*.82f,-1,r*(1.f+.6f*ramp(t,0.f,.3f))});
  }
  return f;
}
} // namespace snow
