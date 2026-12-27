#include "test.h"
#include "core/snowman_impact.h"
#include "core/frost.h"
#include <set>

using namespace snow;
namespace {
SnowmanImpact run(SnowmanVehicle kind,int dir=1,uint32_t seed=48,float speed=0) {
  SnowmanImpact s;s.sm.id=seed;s.sm.hat=2;s.sm.scarf=3;s.sm.hatColor=4;s.seed=seed;
  s.base={500,680};s.height=165;
  s.hit={kind,dir,speed>0?speed:(kind==SnowmanVehicle::Train?120.f:160.f),1.f,680,7};
  return s;
}
}
TEST(vehicle_impact_real_geometry_and_sweep) {
  for(int dir:{-1,1}) {
    TrainState tr;tr.active=true;tr.dir=dir;tr.scale=1.5f;tr.length=495;tr.groundY=800;
    tr.x=500;tr.t=1.;
    CHECK(TrainSnowmanImpact(tr,nullptr,{tr.x+dir*20.f,800},165,1).has_value());
    CHECK(!TrainSnowmanImpact(tr,nullptr,{tr.x+dir*220.f,800},165,1));
    CHECK(!TrainSnowmanImpact(tr,nullptr,{tr.x,680},165,1));
    auto prev=tr;tr.x+=dir*900.f;tr.t+=5.;
    CHECK(TrainSnowmanImpact(tr,&prev,{500.f+dir*80.f,800},165,1).has_value());
    Snowplow plow;plow.swept=true;plow.direction=dir;plow.speed=240;plow.scale=1.5f;plow.y=800;
    plow.bladeFrom=300;plow.bladeTo=500;
    CHECK(PlowSnowmanImpact(plow,{400,800},165,1).has_value());
    CHECK(!PlowSnowmanImpact(plow,{700,800},165,1));
    plow.swept=false;CHECK(!PlowSnowmanImpact(plow,{400,800},165,1));
  }
}

TEST(vehicle_leans_detaches_and_reassembles_after_clearance) {
  for(auto kind:{SnowmanVehicle::Train,SnowmanVehicle::Plow}) for(int dir:{-1,1}) {
    auto s=run(kind,dir);
    CHECK(s.sample().phase==ImpactPhase::Lean);
    s.advance(s.leanTime()*.8f);
    auto f=s.sample();
    CHECK(f.lean*dir>0);CHECK(f.standingBase.x*dir>s.base.x*dir);
    s.advance(.17f);f=s.sample();
    CHECK(f.phase==ImpactPhase::Scatter);
    bool hat=false,body=false,head=false,carrot=false,branch=false,powder=false;
    for(size_t i=0;i<f.count;++i) {
      auto& p=f.pieces[i];
      hat|=p.part==FrostSnowmanPart::HatBeanie;
      body|=p.part==FrostSnowmanPart::BottomBall && p.clump==0;
      head|=p.part==FrostSnowmanPart::HeadBall && p.clump==0;
      carrot|=p.part==FrostSnowmanPart::Carrot;
      branch|=p.part==FrostSnowmanPart::ArmLeft || p.part==FrostSnowmanPart::ArmRight;
      powder|=p.clump>0;
      CHECK(p.alpha>0 && p.alpha<=1.f);CHECK(p.pos.y<=s.hit.floor+.01f);
    }
    CHECK(hat&&body&&head&&carrot&&branch&&powder);
    s.advance(.8f);
    auto late=s.sample();CHECK(late.count>0);
    s.advance(1.f);
    int large=0;
    for(size_t i=0;i<s.sample().count;++i) {
      auto p=s.sample().pieces[i];large+=(p.clump==0 && (p.part==FrostSnowmanPart::HeadBall || p.part==FrostSnowmanPart::BottomBall));
    }
    CHECK(large==0);
    CHECK(!s.advance(12.f,false));
    const auto parked=s.sample();
    CHECK(parked.phase==ImpactPhase::AwaitClearance && parked.count>0);
    CHECK(!s.advance(0.f,true));
    CHECK(!s.advance(s.rebuildTime()*.5f,true));
    CHECK(s.sample().phase==ImpactPhase::Reassemble);
    CHECK(s.rebuildProgress>0 && s.rebuildProgress<1);
    CHECK(!s.advance(s.rebuildTime(),true));CHECK(s.sample().completePose);
    CHECK(s.advance(.05f,true));CHECK(!s.advance(1.f,true));
    CHECK(s.sample().phase==ImpactPhase::Finished);CHECK(s.sample().count==0);
  }
}

TEST(vehicle_fragments_rest_on_their_actual_rotated_silhouettes) {
  bool valid=true;
  for(int variant:{1,2,3}) for(auto kind:{SnowmanVehicle::Train,SnowmanVehicle::Plow}) {
    auto impact=run(kind);impact.sm.hat=variant;
    for(float age=impact.leanTime();age<impact.duration();age+=.013f) {
      impact.age=age;const auto frame=impact.sample();
      for(size_t i=0;i<frame.count;++i) {
        const auto& p=frame.pieces[i];
        if(!p.clump && p.part!=FrostSnowmanPart::Face)
          valid &= p.pos.y+SnowmanPartGroundReach(p.part,p.angle,p.scale)<=impact.hit.floor+.01f;
      }
    }
  }
  CHECK(valid);
  CHECK(SnowmanPartGroundReach(FrostSnowmanPart::Scarf,0,1)>35.f);
  CHECK(SnowmanPartGroundReach(FrostSnowmanPart::Hat,0,1)<20.f);
  CHECK(SnowmanPartGroundReach(FrostSnowmanPart::Hat,kPi,1)>35.f);
}

TEST(vehicle_pause_skip_speed_seed_and_reduced) {
  auto a=run(SnowmanVehicle::Train,1,123),b=a,c=run(SnowmanVehicle::Train,1,124),fast=run(SnowmanVehicle::Train,1,123,220);
  for(int i=0;i<50;++i)a.advance(.01f);
  b.advance(.5f);c.advance(.5f);fast.advance(.5f);
  auto x=a.sample(),y=b.sample(),z=c.sample(),q=fast.sample();
  CHECK(x.count==y.count);
  bool changed=false, faster=false;
  for(size_t i=0;i<std::min(x.count,y.count);++i) {
    CHECK(std::abs(x.pieces[i].pos.x-y.pieces[i].pos.x)<.05f);
    CHECK(std::abs(x.pieces[i].pos.y-y.pieces[i].pos.y)<.05f);
    if(i<z.count)changed|=std::abs(z.pieces[i].pos.x-x.pieces[i].pos.x)>.3f;
    if(i<q.count)faster|=q.pieces[i].pos.x>x.pieces[i].pos.x+8.f;
  }
  CHECK(changed);CHECK(faster);
  a.advance(0);CHECK(a.sample().pieces[0].pos.x==x.pieces[0].pos.x);
  auto reduced=b;reduced.reduced=true;
  CHECK(reduced.sample().count<b.sample().count);
}

TEST(vehicle_same_scene_for_rolled_free_restored_and_frost) {
  SnowmanDecor standard;standard.hat=0;
  auto two=MakeSnowmanFromBalls(2,1.f,.3f,.23f,0.f,.16f,2,3,2);
  auto three=MakeSnowmanFromBalls(3,1.f,.4f,.20f,.15f,.12f,3,2,4);
  auto free=standard;free.free=true;free.id=4;
  DecorState d;AddFrostPreset(d);
  const FreeDecor* frost=nullptr;
  for(auto& it:d.free) if(kFrostLayout[it.frostSlot].art==FrostArt::Snowman) frost=&it;
  CHECK(frost!=nullptr);
  auto pose=PlaceFrost(*frost,{0,0,1920,1040},1.f,0.,false);
  auto preset=standard;preset.id=frost->id;preset.hat=1;
  for(auto sm:{standard,two,three,free,preset}) {
    auto s=run(SnowmanVehicle::Plow);s.sm=sm;s.dress=99;
    s.advance(.5f);
    auto f=s.sample();int bodies=0,heads=0,hats=0;
    for(size_t i=0;i<f.count;++i) {
      auto& p=f.pieces[i];
      bodies+=p.part==FrostSnowmanPart::BottomBall && p.clump==0;
      heads+=p.part==FrostSnowmanPart::HeadBall && p.clump==0;
      hats+=p.part==FrostSnowmanPart::Hat || p.part==FrostSnowmanPart::HatBeanie || p.part==FrostSnowmanPart::HatBucket;
    }
    CHECK(bodies==1 && heads==1);CHECK(hats==(sm.hat?1:0));
  }
  TrainState tr;tr.active=true;tr.dir=1;tr.length=330;tr.groundY=1040;tr.x=pose.anchor.x;
  CHECK(TrainSnowmanImpact(tr,nullptr,{pose.anchor.x,pose.anchor.y+4.f*pose.scale},165.f*pose.scale,0).has_value());
}

TEST(vehicle_rebuild_waits_for_tail_and_full_parked_footprint) {
  for(int dir:{1,-1}) {
    auto s=run(SnowmanVehicle::Train,dir);
    const auto span=s.reconstructionSpan();
    CHECK(span.x<s.base.x && span.y>s.base.x);
    TrainState tr;tr.active=true;tr.dir=dir;tr.scale=1;tr.length=330;tr.groundY=680;
    tr.x=s.base.x+dir*(tr.length-5.f);
    CHECK(TrainBlocksSnowmanRebuild(tr,s)); // nose already far ahead, carriage still here
    tr.x=dir>0?span.y+tr.length+10.f:span.x-tr.length-10.f;
    CHECK(!TrainBlocksSnowmanRebuild(tr,s));
    tr.x=dir>0?span.x-100.f:span.y+100.f;
    CHECK(TrainBlocksSnowmanRebuild(tr,s)); // approaching in the assembly interval
    tr.active=false;CHECK(!TrainBlocksSnowmanRebuild(tr,s));
    Snowplow plow;plow.active=true;plow.direction=dir;plow.speed=160;plow.scale=1;plow.y=680;
    plow.x=s.base.x;CHECK(PlowBlocksSnowmanRebuild(plow,s));
    plow.x=dir>0?span.y+50.f:span.x-50.f;
    CHECK(!PlowBlocksSnowmanRebuild(plow,s));
    plow.x=dir>0?span.x-100.f:span.y+100.f;
    CHECK(PlowBlocksSnowmanRebuild(plow,s));
  }
}

TEST(vehicle_reassembly_preserves_parked_pieces_pause_home_and_interruptions) {
  auto a=run(SnowmanVehicle::Train,1,37);
  a.sm=MakeSnowmanFromBalls(37,1.2f,.41f,.23f,.16f,.12f,3,3,2);
  a.sm.hat=3;a.seed=37;a.home={650,675};a.homeHeight=150;
  CHECK(!a.advance(a.destructionTime()+a.restBeat()+12.f,false));
  const auto parked=a.sample();
  CHECK(parked.phase==ImpactPhase::AwaitClearance && parked.count>0);
  CHECK(!a.advance(120.f,false)); // an occupying train may wait indefinitely
  const auto still=a.sample();
  CHECK(still.count==parked.count);
  for(size_t i=0;i<still.count;++i) {
    CHECK(still.pieces[i].pos.x==parked.pieces[i].pos.x);
    CHECK(still.pieces[i].pos.y==parked.pieces[i].pos.y);
  }
  CHECK(!a.advance(.55f,true));const float before=a.rebuildProgress;
  CHECK(before>0 && a.sample().phase==ImpactPhase::Reassemble);
  CHECK(!a.advance(0.f,true));CHECK(a.rebuildProgress==before);
  CHECK(!a.advance(.25f,false));CHECK(a.rebuildProgress<before);
  CHECK(!a.advance(1.f,false));CHECK(a.rebuildProgress==0.f);
  CHECK(a.sample().phase==ImpactPhase::AwaitClearance);
  CHECK(!a.advance(a.rebuildTime()*.99f,true));
  const auto end=a.sample();
  CHECK(end.phase==ImpactPhase::FinalSettle && !end.assembled);
  CHECK(std::abs(end.standingBase.x-a.home.x)<.5f);
  CHECK(std::abs(end.standingBase.y-a.home.y)<.5f);
  CHECK(std::abs(end.height-a.homeHeight)<.5f);
  CHECK(std::abs(end.lean)<.01f);
  CHECK(!a.advance(.1f,true));CHECK(a.sample().completePose);
  CHECK(a.advance(.05f,true));CHECK(!a.advance(.1f,true));
  CHECK(a.sm.id==37 && a.sm.hat==3 && a.sm.scarf==2 && a.sm.hatColor==3);
  CHECK_NEAR(a.sm.rBottom,.23f,1e-6f);CHECK_NEAR(a.sm.rMiddle,.16f,1e-6f);
  CHECK_NEAR(a.sm.rTop,.12f,1e-6f);
  auto fast=run(SnowmanVehicle::Plow);fast.reduced=true;
  CHECK(!fast.advance(30.f,true));CHECK(fast.sample().completePose);
  CHECK(fast.advance(.05f,true));CHECK(fast.sample().count==0);
}

TEST(vehicle_real_train_and_plow_reassemble_same_three_ids_twice) {
  MonitorInfo m{"primary",{0,0,1280,720},{0,0,1280,680},1.f,true};
  std::vector<MonitorInfo> mons{m};
  for(int vehicle=0;vehicle<2;++vehicle) {
    ActorSystem actors;ActorSettings as;as.santa=as.train=as.yeti=false;actors.configure(as);
    World world;world.setMonitors(mons);SimSettings ss;ss.snowing=false;ss.autoSnowplow=false;world.configure(ss);
    WindowInput taskbar;taskbar.id=7;taskbar.rect={0,680,1280,720};taskbar.isTaskbar=true;taskbar.holdsSnow=true;
    taskbar.scale=1;world.update(0.,.01f,{taskbar});
    std::array<int,3> hits{},restores{};
    std::vector<SnowmanImpact> debris;
    int passes=0,finishedWait=0;TrainState prev;
    bool valid=true;
    for(int i=1;i<2500;++i) {
      const float dt=.02f;double t=dt*i;
      actors.update(t,dt,mons,{});
      const Surface* support=world.surface(7);
      const bool active=vehicle==0?actors.train().active:(support&&support->snowplow.active);
      if(!active && debris.empty() && passes<2 && ++finishedWait>12) {
        if(vehicle==0) CHECK(actors.trigger(ActorKind::Train,t,mons,{}));
        else world.triggerSnowplow();
        ++passes;finishedWait=0;
      }
      world.update(t,dt,{taskbar});support=world.surface(7);
      std::set<uint32_t> justRestored;
      for(auto& x:debris) {
        const bool clear=!TrainBlocksSnowmanRebuild(actors.train(),x) &&
                        !(support&&PlowBlocksSnowmanRebuild(support->snowplow,x));
        if(x.advance(dt,clear)) {
          valid &= clear;
          ++restores[x.sm.id-1];justRestored.insert(x.sm.id);
        }
      }
      std::erase_if(debris,[](const SnowmanImpact& x){return x.merged;});
      for(int j=0;j<3;++j) {
        const uint32_t id=j+1;
        if(justRestored.count(id) || std::any_of(debris.begin(),debris.end(),[&](const SnowmanImpact& x){return x.sm.id==id;}))continue;
        Vec2 p{200.f+350.f*j,682};
        auto hit=vehicle==0?TrainSnowmanImpact(actors.train(),&prev,p,92,7):
                       support?PlowSnowmanImpact(support->snowplow,p,92,7):std::optional<SnowmanVehicleHit>{};
        if(hit) {
          ++hits[j];
          auto x=run(hit->kind);x.base=p;x.hit=*hit;x.height=92;x.sm.id=id;x.seed=id;
          debris.push_back(x);
        }
      }
      prev=actors.train();
    }
    CHECK(valid);CHECK(passes==2);CHECK(debris.empty());
    for(int j=0;j<3;++j){CHECK(hits[j]==2);CHECK(restores[j]==2);}
  }
}

namespace {
const SnowmanFragment* find(const SnowmanImpactFrame& f,FrostSnowmanPart part) {
  for(size_t i=0;i<f.count;++i)
    if(f.pieces[i].part==part && f.pieces[i].clump==0.f)return &f.pieces[i];
  return nullptr;
}
float angleDiff(float a,float b){return std::abs(std::remainder(a-b,2.f*kPi));}
}
TEST(vehicle_final_settle_continuity_and_exact_shared_idle_pose) {
  bool joins=true,grounded=true,aligned=true,adjacent=true,finished=true;
  for(auto vehicle:{SnowmanVehicle::Train,SnowmanVehicle::Plow})
  for(int dir:{1,-1}) for(int hat:{0,1,2,3}) for(float dpi:{1.f,1.25f,1.5f}) {
    auto impact=run(vehicle,dir,41+hat);
    impact.sm.hat=hat;impact.sm.rBottom=.23f;impact.sm.rMiddle=.15f;impact.sm.rTop=.13f;
    impact.height=165*dpi;impact.hit.scale=dpi;impact.hit.speed*=dpi;impact.initialLean=.1f*dir;
    impact.age=impact.destructionTime()+impact.restBeat();
    const auto reference=impact.restPose();
    const float join=impact.reverseFlightTime();
    impact.rebuildProgress=(join-.0001f)/impact.rebuildTime();
    const auto before=impact.sample();
    impact.rebuildProgress=(join+.0001f)/impact.rebuildTime();
    const auto joined=impact.sample();
    joins &= before.phase==ImpactPhase::Reassemble && joined.phase==ImpactPhase::FinalSettle &&
             !joined.assembled && !joined.completePose;
    for(size_t i=0;i<reference.count;++i) {
      const auto& expected=reference.parts[i];
      const auto* old=find(before,expected.part);
      const auto* next=find(joined,expected.part);
      if(old&&next) joins &= std::abs(next->pos.x-old->pos.x)<.4f*dpi &&
                            std::abs(next->pos.y-old->pos.y)<.4f*dpi &&
                            angleDiff(next->angle,old->angle)<.015f;
    }
    for(float fps:{30.f,60.f}) {
      auto s=impact;s.rebuildProgress=join/s.rebuildTime();
      SnowmanImpactFrame prev=s.sample();
      bool gotComplete=false;
      for(int frame=0;frame<60;++frame) {
        if(s.advance(1.f/fps,true)) {finished&=gotComplete;break;}
        auto f=s.sample();
        for(size_t i=0;i<reference.count;++i) {
          const auto& t=reference.parts[i];const auto* q=find(f,t.part);const auto* old=find(prev,t.part);
          if(!q){aligned=false;continue;}
          if(old) {
            adjacent &= std::hypot(q->pos.x-old->pos.x,q->pos.y-old->pos.y)<22.f*dpi;
            adjacent &= angleDiff(q->angle,old->angle)<.70f;
          }
          if(t.part==FrostSnowmanPart::BottomBall)
            grounded &= q->pos.y+SnowmanPartGroundReach(q->part,q->angle,q->scale)<=s.returnBase().y+2.f*dpi;
          if(f.completePose)
            aligned &= q->pos.x==t.pos.x && q->pos.y==t.pos.y && q->scale==t.scale &&
                       q->angle==t.angle && q->palette==t.palette && q->alpha==t.alpha;
        }
        if(f.completePose){gotComplete=true;aligned &= f.count==reference.count;}
        prev=f;
      }
      finished &= s.merged && gotComplete;
    }
  }
  CHECK(joins);CHECK(grounded);CHECK(aligned);CHECK(adjacent);CHECK(finished);
  CHECK(FrostFrame(kSnowmanRestPhase,false)==154);
}
TEST(vehicle_terminal_settle_pause_and_no_early_handoff) {
  auto s=run(SnowmanVehicle::Plow);
  s.advance(s.destructionTime()+s.restBeat()+s.reverseFlightTime()+.15f,true);
  CHECK(s.sample().phase==ImpactPhase::FinalSettle);
  const auto before=s.sample();
  CHECK(!s.advance(0.f,true));
  const auto after=s.sample();
  CHECK(before.count==after.count);
  for(size_t i=0;i<before.count;++i) {
    CHECK(before.pieces[i].pos.x==after.pieces[i].pos.x);
    CHECK(before.pieces[i].pos.y==after.pieces[i].pos.y);
    CHECK(before.pieces[i].angle==after.pieces[i].angle);
  }
  CHECK(!s.advance(12.f,true)); // skipped frames still land on a completed render
  CHECK(s.sample().completePose);CHECK(!s.merged);
  CHECK(!s.advance(0.f,true));
  CHECK(!s.advance(.01f,true));CHECK(s.sample().completePose);
  CHECK(s.advance(.05f,true));CHECK(s.merged);
}

TEST(sculpted_tiers_keep_their_shapes_at_vehicle_detachment_and_return) {
  using P=FrostSnowmanPart;
  for(auto vehicle:{SnowmanVehicle::Train,SnowmanVehicle::Plow})
  for(int layers:{2,3}) for(float dress:{.21f,99.f}) {
    auto impact=run(vehicle);impact.sm=MakeSnowmanFromBalls(15,1,.4f,.20f,.10f,.04f,layers,0,0);
    impact.dress=dress;impact.detachPoseTime=3.82;impact.initialLean=.1f;
    impact.age=impact.leanTime()-.000001f;
    const auto lean=impact.sample();
    const auto last=FrostSnowmanPoseAt(impact.sm,lean.standingBase,impact.height,1,dress,
                                       lean.lean,impact.detachPoseTime,false);
    impact.age=impact.leanTime();
    const auto split=impact.sample();
    for(size_t i=0;i<last.count;++i) {
      const auto& p=last.parts[i];
      const auto* q=find(split,p.part);CHECK(q!=nullptr);
      if(!q)continue;
      CHECK_NEAR(q->scale,p.scale,1e-4f);CHECK_NEAR(q->pos.x,p.pos.x,.005f);
      CHECK_NEAR(q->pos.y,p.pos.y,.005f);CHECK_NEAR(q->angle,p.angle,.001f);
      CHECK_NEAR(q->alpha,p.alpha,.002f);
    }
    CHECK((find(split,P::MiddleBall)!=nullptr)==(layers==3));
    impact.age=impact.destructionTime()+impact.restBeat();
    impact.rebuildProgress=1;const auto assembled=impact.sample();
    const auto original=impact.restPose();CHECK(assembled.completePose);
    for(size_t i=0;i<original.count;++i) {
      const auto& p=original.parts[i];const auto* q=find(assembled,p.part);CHECK(q!=nullptr);
      if(q){CHECK(q->scale==p.scale);CHECK(q->pos.x==p.pos.x);CHECK(q->pos.y==p.pos.y);}
    }
  }
}
