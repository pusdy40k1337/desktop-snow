#include "test.h"
#include "core/snowman_drop.h"
#include "core/frost.h"
#include "core/settings.h"
using namespace snow;
namespace {
std::optional<SnowmanContact> drop(Vec2 at,Vec2 impulse,float fps,float dpi,
    std::vector<WindowInput> windows={},int bottom=800) {
  SnowmanCarry c;
  c.grab(at,at+Vec2(8,-19)); c.drag(at+Vec2(8,-19)); c.release(impulse);
  MonitorInfo mon{"screen",{-500,0,1200,bottom+48},{-500,0,1200,bottom},dpi,true,{}};
  for(int i=0;i<1200;++i)
    if(auto hit=AdvanceSnowmanDrop(c,1/(4*fps),windows,{&mon,1}))return hit;
  return {};
}
}
TEST(hand_drop_and_saved_position_share_the_actual_sculpture_edge_margin) {
  auto sm=MakeSnowmanFromBalls(7,1,.003f,.20f,.15f,.10f,3,2,1);
  CHECK_NEAR(SnowmanEdgeHalfWidth(sm,25,1920),5,.0001);
  CHECK_NEAR(SnowmanEdgeHalfWidth(sm,200,9),4.5,.0001);
  CHECK_NEAR(SnowmanEdgeHalfWidth(SnowmanDecor{},100,1920),30,.0001);
}
TEST(hand_drop_height_flick_and_soft_placement_are_dpi_and_fps_independent) {
  for(float fps:{30.f,60.f,144.f}) for(float dpi:{1.f,1.25f,1.5f}) {
    for(float distance:{5.f,180.f,250.f}) {
      auto h=drop({-250,800-distance*dpi},{},fps,dpi);
      CHECK(h.has_value()); if(!h)continue;
      CHECK_NEAR(h->point.y,800,.0001);
      CHECK_NEAR(h->point.x,-250,.0001);
      CHECK_NEAR(h->speed,std::sqrt(2*kSnowmanGravity*distance),1.);
      CHECK(SnowmanShatters(h->speed)==(distance>200.1f));
    }
    auto down=drop({-100,785},{0,1250*dpi},fps,dpi);
    auto up=drop({-100,799},{50*dpi,-1200*dpi},fps,dpi);
    CHECK(down && SnowmanShatters(down->speed)); CHECK(up && SnowmanShatters(up->speed));
    CHECK(up && up->point.x>-70.f);
  }
}
TEST(hand_drop_selects_first_exposed_edge_or_real_work_floor) {
  WindowInput upper;upper.id=42;upper.rect={-80,300,150,510};upper.holdsSnow=true;upper.z=3;
  WindowInput lower=upper;lower.id=77;lower.rect={-100,302,180,560};lower.z=1;
  auto hit=drop({20,270},{0,1700},30,1,{lower,upper});
  CHECK(hit && hit->edge.id==42 && hit->point.y==300);
  // Covered edge over a window body does not catch a hidden throw.
  WindowInput cover;cover.rect={-110,220,152,710};cover.z=0;
  hit=drop({20,250},{},30,1,{upper,cover});
  CHECK(hit && hit->edge.id==0 && hit->point.y==800);
  WindowInput bar;bar.id=99;bar.rect={-500,792,1200,848};bar.isTaskbar=true;
  hit=drop({20,810},{},60,1,{bar});
  CHECK(hit && hit->edge.id==99 && hit->point.y==792 && !SnowmanShatters(hit->speed));
  hit=drop({20,780},{0,-160},60,1,{bar});
  CHECK(hit && hit->edge.id==99 && hit->speed>160);
  // Tossing through the outer side of the virtual desktop cannot lose the ID.
  hit=drop({1190,550},{1900,0},30,1);
  CHECK(hit && hit->point.x==1199 && hit->point.y==800);
}
TEST(hand_drop_persists_both_sources_and_retires_only_chosen_id) {
  AppState state;auto& d=state.decor;
  SnowmanDecor sm;sm.id=108;sm.free=true;sm.hat=3;sm.collectedSnow=25;sm.sweptSnow=75;
  d.snowmen.push_back(sm); d.nextId=109; AddFrostPreset(d);
  auto f=std::find_if(d.free.begin(),d.free.end(),IsFrostSnowman);
  CHECK(f!=d.free.end()); if(f==d.free.end())return;
  const uint32_t id=f->id; f->color=4;f->scale=1.3f;
  SnowmanUpdate u;u.landed=u.anchorChanged=true;u.relX=.32f;u.monitor="left";
  u.anchor={false,706,"paint.exe","main","drawing"};
  for(uint32_t target:{id,sm.id}){u.id=target;CHECK(ApplySnowmanUpdate(d,u));}
  AppState reload; FromJson(ToJson(state),reload);
  const auto& actual=reload.decor;
  auto restored=std::find_if(actual.free.begin(),actual.free.end(),IsFrostSnowman);
  CHECK(restored!=actual.free.end());if(restored==actual.free.end())return;
  const auto proxy=FrostCarryModel(*restored);
  CHECK(restored->id==id && restored->color==4 && restored->snowmanAttached);
  CHECK(proxy.anchor.process=="paint.exe" && proxy.anchor.className=="main" && proxy.anchor.hwnd==706);
  CHECK(proxy.monitor=="left" && !proxy.free); CHECK_NEAR(proxy.relX,.32,1e-6);
  CHECK(actual.snowmen.size()==1);CHECK(!actual.snowmen.front().free);
  CHECK(actual.snowmen.front().hat==3);CHECK(actual.snowmen.front().collectedSnow==25);
  CHECK(actual.snowmen.front().sweptSnow==75);
  const auto other=actual.free.size()-1;
  u.id=id;u.removed=true;CHECK(ApplySnowmanUpdate(reload.decor,u));CHECK(!ApplySnowmanUpdate(reload.decor,u));
  u.id=sm.id;CHECK(ApplySnowmanUpdate(reload.decor,u));CHECK(!ApplySnowmanUpdate(reload.decor,u));
  AppState again;FromJson(ToJson(reload),again);
  CHECK(again.decor.snowmen.empty()); CHECK(again.decor.free.size()==other);
  CHECK(std::none_of(again.decor.free.begin(),again.decor.free.end(),IsFrostSnowman));
}
TEST(hand_drop_tracks_actual_pointer_and_upper_monitor_floor) {
  const std::array<MonitorInfo,2> m{{{"above",{-500,-720,500,0},{-500,-720,500,0},1,true,{}},
                                    {"below",{-500,0,500,900},{-500,0,500,860},1,false,{}}}};
  SnowmanCarry carry;carry.grab({-200,-40},{-196,-70});
  DragSnowmanOnDesktop(carry,{-66,-10},m);
  CHECK_NEAR(carry.pos.x,-70,1e-4);CHECK_NEAR(carry.pos.y,0,1e-4);
  carry.release({0,1300});
  auto hit=AdvanceSnowmanDrop(carry,1.f/120,{},m);
  CHECK(hit && hit->point.y==0 && SnowmanShatters(hit->speed));CHECK(!carry.flying);
  carry.grab({-40,20},{-40,0});
  DragSnowmanOnDesktop(carry,{499,700},m); CHECK_NEAR(carry.pos.y,720,1e-4);
  carry.release({0,0});
  for(int i=0;i<120 && carry.flying;++i)hit=AdvanceSnowmanDrop(carry,1.f/120,{},m);
  CHECK(hit && hit->point.y==860 && !SnowmanShatters(hit->speed));
}
