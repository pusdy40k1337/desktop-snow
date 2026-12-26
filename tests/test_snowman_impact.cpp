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

TEST(vehicle_leans_then_detaches_lands_and_disappears) {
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
    CHECK(s.advance(2.f));CHECK(!s.advance(1.f));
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

TEST(vehicle_real_train_and_plow_retire_three_distinct_snowmen_each) {
  MonitorInfo m{"primary",{0,0,1280,720},{0,0,1280,680},1.f,true};
  std::vector<MonitorInfo> mons{m};
  for(int pass=0;pass<2;++pass) {
    ActorSystem actors;ActorSettings as;as.santa=as.train=as.yeti=false;actors.configure(as);
    if(pass==0) CHECK(actors.trigger(ActorKind::Train,0.,mons,{}));
    World world;world.setMonitors(mons);SimSettings ss;ss.snowing=false;ss.autoSnowplow=false;world.configure(ss);
    WindowInput taskbar; taskbar.id=7;taskbar.rect={0,680,1280,720};taskbar.isTaskbar=true;taskbar.holdsSnow=true;
    taskbar.scale=1;
    world.update(0.,.01f,{taskbar});if(pass==1)world.triggerSnowplow();
    std::set<int> retired;
    std::vector<SnowmanImpact> debris;
    int merged=0;TrainState prev;
    for(int i=1;i<850;++i) {
      const float dt=.02f;double t=dt*i;
      actors.update(t,dt,mons,{});
      world.update(t,dt,{taskbar});
      const auto* s=world.surface(7);
      for(int j=0;j<3;++j) {
        if(retired.count(j))continue;
        Vec2 p{200.f+350.f*j,682};
        auto hit=pass==0?TrainSnowmanImpact(actors.train(),&prev,p,92,7):
                       s?PlowSnowmanImpact(s->snowplow,p,92,7):std::optional<SnowmanVehicleHit>{};
        if(hit) {
          retired.insert(j);
          auto x=run(hit->kind);x.base=p;x.hit=*hit;x.height=92;x.seed=j+1;
          debris.push_back(x);
        }
      }
      prev=actors.train();
      for(auto& x:debris)merged+=x.advance(dt);
      std::erase_if(debris,[](const SnowmanImpact& x){return x.merged;});
    }
    CHECK(retired.size()==3);CHECK(merged==3);CHECK(debris.empty());
  }
}
