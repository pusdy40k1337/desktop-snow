#include "test.h"
#include "core/rail_crew.h"
#include "core/rail_placement.h"
#include <cmath>

using namespace snow;

namespace {
TrainState visit(const MonitorInfo& m, int dir, float t) {
  TrainState tr;
  tr.active = true;
  tr.scale = m.scale;
  tr.length = 330.f*m.scale;
  const auto route = PlaceRailway(m.railWork.value_or(m.work),m.scale,tr.length);
  tr.groundY = route.wheelY;
  tr.supportY = route.supportY;
  tr.dir = dir;
  tr.t = t;
  tr.x = static_cast<float>(dir > 0 ? m.rect.left : m.rect.right) + dir*120.f*m.scale*t;
  return tr;
}
bool supported(float x, const RailLayout& l, const RectI& rect) {
  if (x<rect.left || x>=rect.right) return true;
  const int whole = static_cast<int>(l.ready);
  return x <= l.boundary(1,whole,rect) || x >= l.boundary(-1,whole,rect);
}
} // namespace

TEST(crew_native_contact_frame_skips_and_direction) {
  for (float dpi : {1.f,1.25f,1.5f}) for (int dir : {-1,1}) for (int width : {513,1921,3840}) {
    std::vector<MonitorInfo> mons{{"side",{-2031,-120,-2031+width,960},{-2031,-120,-2031+width,920},dpi}};
    const auto& m=mons[0];
    RailCrewPass pass;
    const float end=(width+330.f*dpi)/(120.f*dpi);
    bool valid=true, sawWork=false, sawSignal=false;
    float prevReady=0;
    for (float t=0; t<=end; t+=.027f) {
      auto tr=visit(m,dir,t);
      pass.observe(tr,mons,.027f,true);
      const auto l=pass.layout(m.rect,false);
      const auto still=pass.layout(m.rect,true);
      valid &= pass.visible() && pass.cleanup()<0 && pass.groundY()==tr.groundY && l.ready>=prevReady-.0001f;
      valid &= l.boundary(1,0,m.rect)==m.rect.left && l.boundary(-1,0,m.rect)==m.rect.right &&
               l.boundary(1,l.count,m.rect)==l.boundary(-1,l.count,m.rect);
      // Contact centres from the unmodified native train renderer, including both rear wheels.
      for (float ax : {-12.f,-30.f,-62.f,-96.f,-144.f,-198.f,-242.f,-296.f})
        valid &= supported(tr.x+dir*ax*(tr.length/316.f),l,m.rect);
      for (const auto& w:l.workers) {
        valid &= w.frame>=0 && w.frame<12 && w.opacity>=0.f && w.opacity<=1.f;
        if (w.opacity>0.f) {
          valid &= dir*(m.rect.left+w.x*l.scale-tr.x)>43.f*l.scale;
          sawWork=true;
          sawSignal |= w.pose==CrewPose::Flag;
        }
      }
      valid &= still.ready==l.ready && still.workers[0].frame==(still.workers[0].pose==CrewPose::Flag?5:0);
      // A fresh observer must land on the same construction frame immediately after a seek.
      RailCrewPass seek;
      seek.observe(tr,mons,1.8f,true);
      auto b=seek.layout(m.rect,false);
      valid &= b.ready==l.ready && b.workers[0].frame==l.workers[0].frame;
      pass.observe(tr,mons,0.f,true);
      valid &= pass.layout(m.rect,false).ready==l.ready;
      prevReady=l.ready;
    }
    CHECK(valid);
    CHECK(sawWork);
    CHECK(sawSignal);
  }
}

TEST(crew_cleanup_after_tail_and_two_consecutive_passes) {
  std::vector<MonitorInfo> mons{{"left",{-1439,0,0,900},{-1439,0,0,851},1.25f}};
  const auto& m=mons[0];
  RailCrewPass pass;
  for (int dir : {1,-1}) {
    auto first=visit(m,dir,0.f);
    pass.observe(first,mons,.1f,true);
    auto l=pass.layout(m.rect,false);
    CHECK(l.ready==0.f);
    const auto partial=visit(m,dir,.025f);
    pass.observe(partial,mons,.025f,true);
    l=pass.layout(m.rect,false);
    CHECK(l.ready>0.f && l.ready<1.f);
    const auto firstRail=visit(m,dir,.084f);
    pass.observe(firstRail,mons,.059f,true);
    l=pass.layout(m.rect,false);
    CHECK(l.ready>=1.f && l.ready<l.count);
    const float axle=firstRail.x-dir*12.f*firstRail.length/316.f;
    CHECK(dir>0 ? axle<m.rect.left : axle>m.rect.right);
    auto tr=visit(m,dir,(m.rect.width()+330.f*m.scale-1.f)/(120.f*m.scale));
    pass.observe(tr,mons,1.6f,true);
    l=pass.layout(m.rect,false);
    CHECK(l.ready==l.count);
    CHECK(pass.cleanup()<0.f);
    CHECK(l.workers[0].opacity==0.f && l.workers[1].opacity==0.f);
    tr.x+=dir*2.f;
    tr.active=false;
    pass.observe(tr,mons,.02f,true);
    CHECK(pass.cleanup()==0.f && pass.layout(m.rect,false).ready==l.count);
    pass.observe(tr,mons,1.34f,true);
    const auto c=pass.layout(m.rect,false);
    CHECK(c.ready>0.f && c.ready<l.count && c.workers[0].pose==CrewPose::GreenCarry);
    CHECK(c.workers[0].facing==-dir);
    pass.observe(tr,mons,0,true);
    CHECK(pass.layout(m.rect,false).ready==c.ready);
    pass.observe(tr,mons,2.f,true);
    CHECK(!pass.visible() && pass.layout(m.rect,false).count==0);
  }
}

TEST(crew_cancellation_monitor_change_and_disable_clear) {
  std::vector<MonitorInfo> mons{{"primary",{0,0,1920,1080},{0,0,1920,1040},1.f}};
  auto tr=visit(mons.front(),1,1.f);
  RailCrewPass pass;
  pass.observe(tr,mons,.1f,true);
  CHECK(pass.visible());
  pass.observe(tr,mons,.1f,false);
  CHECK(!pass.visible());
  pass.observe(tr,mons,.1f,true);
  pass.observe(tr,{},.1f,true);
  CHECK(!pass.visible());
  pass.observe(tr,mons,.1f,true);
  tr.active=false;
  pass.observe(tr,mons,.1f,true);
  CHECK(!pass.visible());
  tr=visit(mons.front(),1,19.f);
  pass.observe(tr,mons,.1f,true);
  tr.active=false; tr.x=2500;
  mons[0].id="replacement";
  pass.observe(tr,mons,.1f,true);
  CHECK(!pass.visible());
}
