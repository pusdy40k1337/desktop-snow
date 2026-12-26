#include "test.h"
#include "../src/core/frost.h"
#include "../src/core/settings.h"
#include "../src/core/actors.h"
using namespace snow;
TEST(frost_preset_is_additive_idempotent_and_round_trips_edits) {
  AppState st; FreeDecor original; original.id=st.decor.nextId++; original.nx=.74f;
  st.decor.free.push_back(original); AddFrostPreset(st.decor); CHECK(st.decor.free.size()==23);
  st.decor.free[1].frostMoved=true; st.decor.free[1].nx=.64f; st.decor.free[1].scale=1.4f;
  auto next=st.decor.nextId; AddFrostPreset(st.decor);CHECK(next==st.decor.nextId);
  AppState restored;FromJson(ToJson(st),restored);
  CHECK(restored.decor.free.size()==23);CHECK(restored.decor.free[0].id==original.id);
  CHECK(restored.decor.free[1].frostSlot==0);CHECK(restored.decor.free[1].frostMoved);
  CHECK_NEAR(restored.decor.free[1].nx,.64f,1e-5);
  CHECK(restored.decor.free[7].color==-1);
}
TEST(frost_placement_and_clock_scale_once_on_negative_monitor) {
  for(float dpi:{1.f,1.25f,1.5f}){
    RectI work{-int(1920*dpi),-20,0,int(1032*dpi)-20}; FreeDecor f; f.frostSlot=13;
    auto tree=PlaceFrost(f,work,dpi,3.08,false);
    CHECK_NEAR(tree.anchor.x,work.left+93*dpi,.001);CHECK_NEAR(tree.anchor.y,work.bottom-2*dpi,.001);
    f.frostSlot=20; auto bird=PlaceFrost(f,work,dpi,3.08,false);CHECK_NEAR(bird.anchor.x,-230*dpi,.001);
    f.frostSlot=0; auto hook=PlaceFrost(f,work,dpi,3.08,true);
    CHECK_NEAR(hook.anchor.x,work.left+144*dpi,.001);CHECK_NEAR(hook.anchor.y,work.top+51*dpi,.001);
    CHECK_NEAR(hook.sway,0,0);
  }
  CHECK(FrostFrame(0,false)==0);CHECK(FrostFrame(3.08,false)==154);CHECK(FrostFrame(7.99,false)==399);
  CHECK(FrostFrame(8,false)==0);CHECK(FrostFrame(1234,true)==154);
}
TEST(frost_visit_is_right_anchored_one_shot_and_honours_settings) {
  ActorSystem actors; ActorSettings opts; opts.yeti=opts.train=false; actors.configure(opts);
  std::vector<MonitorInfo> mons{{"secondary",{-1000,0,0,900},{-1000,0,0,850},1,false},
                                {"primary",{0,0,1920,1080},{0,0,1920,1032},1,true}};
  CHECK(actors.startFrostVisit(16,mons));CHECK(actors.santa().monitor==1);CHECK(actors.santa().fromRight);
  CHECK_NEAR(actors.santa().y,884,.0001);actors.update(19.08,.016f,mons,{});
  CHECK_NEAR(actors.santa().elapsed,3.08,.0001);actors.update(24,.016f,mons,{});CHECK(!actors.santa().active);
  actors.update(32,.016f,mons,{});CHECK(!actors.santa().active);
  opts.reducedMotion=true;actors.configure(opts);CHECK(!actors.startFrostVisit(40,mons));
  opts.reducedMotion=false;opts.santa=false;actors.configure(opts);CHECK(!actors.startFrostVisit(48,mons));
}

