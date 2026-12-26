#include "test.h"
#include "core/actors.h"
#include "core/rail_crew.h"
#include "core/rail_placement.h"
#include "core/snowman_impact.h"
#include "core/knock.h"

using namespace snow;

TEST(rail_live_work_bottom_and_auto_hide_are_physical_pixels) {
  const RectI mon{-1921,-120,0,960};
  const std::array standard{RectI{-1921,909,0,960}};
  const std::array revealed{RectI{-1921,886,0,978}};
  const std::array hidden{RectI{-1921,960,0,1014}};
  const std::array sliver{RectI{-1921,958,0,1014}};
  const std::array left{RectI{-1921,-120,-1850,960}};
  const std::array top{RectI{-1921,-120,0,-60}};
  const std::array otherMonitor{RectI{0,900,1920,960}};
  CHECK(RailWorkArea(mon,{-1921,-120,0,912},standard)==RectI(-1921,-120,0,909));
  CHECK(RailWorkArea(mon,mon,revealed)==RectI(-1921,-120,0,886));
  CHECK(RailWorkArea(mon,mon,hidden)==mon);
  CHECK(RailWorkArea(mon,mon,sliver)==RectI(-1921,-120,0,958));
  CHECK(RailWorkArea(mon,mon,left)==RectI(-1850,-120,0,960));
  CHECK(RailWorkArea(mon,mon,top)==RectI(-1921,-60,0,960));
  CHECK(RailWorkArea(mon,mon,otherMonitor)==mon);
  CHECK(RailWorkArea(mon,{-1930,-150,15,963},{})==mon);
  const std::array thickerWork{RectI{-1921,935,0,960}};
  // Other appbars/work-area reservations remain in force.
  CHECK(RailWorkArea(mon,{-1921,-120,0,900},thickerWork).bottom==900);
}

TEST(rail_all_phases_have_uncropped_bottom_gap_and_wheel_contact) {
  for (float dpi : {1.f,1.25f,1.5f}) for (bool reduced : {false,true}) for (int dir : {-1,1}) {
    const RectI screen{-1921,-120,0,960};
    const auto work = RectI(screen.left, screen.top, screen.right, screen.bottom-int(42*dpi));
    const auto placement = PlaceRailway(work,dpi,330*dpi);
    std::vector<MonitorInfo> mons{{"a",screen,work,dpi,false}};
    CHECK(placement.wheelY < placement.supportY);
    CHECK(placement.supportY==work.bottom);
    const auto heightBound = placement.wheelY+kRailArtBottom*placement.artScale;
    CHECK(heightBound <= work.bottom-kRailGapDips*dpi-1.f+.0001f);
    CHECK_NEAR(placement.wheelY + (RailTileTop(1.f,reduced)+2.5f)*placement.artScale,
               placement.wheelY,.001f); // rail head at atlas y=5 / 2
    RailCrewPass crew;
    bool valid = true, sawPartial=false, sawFull=false, sawWorkers=false, sawCleanup=false;
    const float finish=(screen.width()+330.f*dpi)/(120.f*dpi);
    const float dt=1.f/60.f;
    TrainState tr;
    tr.active=true; tr.scale=dpi; tr.length=330*dpi; tr.dir=dir;tr.groundY=placement.wheelY;tr.supportY=placement.supportY;
    const int steps=int((finish+4.f)/dt);
    for (int j=0;j<steps;++j) {
      const float t=j*dt;
      tr.t=t;
      tr.x=(dir>0?screen.left:screen.right)+dir*120*dpi*t;
      tr.active=t<=finish;
      crew.observe(tr,mons,dt,true);
      if (!crew.visible())continue;
      const auto lay=crew.layout(screen,reduced);
      valid &= crew.groundY()==placement.wheelY && lay.count>0;
      if (lay.ready>=1) {
        const float bottom=crew.groundY()+(RailTileTop(1,reduced)+kRailTileHeight)*lay.scale;
        valid &= bottom<=heightBound+.001f;
        sawFull |= lay.ready==lay.count;
      }
      if (lay.ready>0 && lay.ready<lay.count && std::floor(lay.ready)<lay.ready) {
        sawPartial=true;
        const float u=lay.ready-std::floor(lay.ready), opacity=u*u*(3-2*u);
        const float bottom=crew.groundY()+(RailTileTop(opacity,reduced)+kRailTileHeight)*lay.scale;
        valid &= bottom<=heightBound+.001f;
      }
      for (const auto& worker:lay.workers) if(worker.opacity>0) {
        sawWorkers=true;
        const float bottom=crew.groundY()+(kRailWorkerFootOffset+worker.sink+kRailWorkerArtBottom)*lay.scale;
        valid &= bottom<=heightBound+.001f;
      }
      sawCleanup |= crew.cleanup()>=0;
    }
    CHECK(valid && sawPartial && sawFull && sawWorkers && sawCleanup);
    CHECK(!crew.visible()); // all tiles and workers have left
  }
}

TEST(rail_reanchors_active_train_and_cleanup_without_new_visit) {
  ActorSystem actors;
  ActorSettings settings;settings.santa=settings.train=settings.yeti=false;actors.configure(settings);
  const RectI a{-1920,-200,0,880};
  std::vector<MonitorInfo> mons{{"left",a,{-1920,-200,0,832},1.25f,false}};
  CHECK(actors.trigger(ActorKind::Train,0,mons,{}));
  actors.update(.25,.25f,mons,{});
  auto tr = actors.train();
  const float x=tr.x, t=float(tr.t), wheel=tr.wheel;
  RailCrewPass pass;
  pass.observe(tr,mons,.25f,true);
  mons.front().railWork=RailWorkArea(a,a,std::array{RectI{-1920,795,0,880}});
  actors.update(.25,0.f,mons,{});
  tr=actors.train();pass.observe(tr,mons,0,true);
  CHECK(tr.x==x && tr.t==t && tr.wheel==wheel);
  CHECK(tr.groundY==pass.groundY() && tr.supportY==795.f);
  CHECK(tr.groundY==PlaceRailway(*mons.front().railWork,1.25f,tr.length).wheelY);

  // Configuration swap: monitor order, origin and DPI all change while moving.
  const float travel=tr.dir*(x-float(tr.dir>0?a.left:a.right))/1.25f;
  std::vector<MonitorInfo> moved{{"primary",{0,0,1600,960},{0,0,1600,912},1,true},
                                 {"left",{-2600,-300,-200,1300},{-2600,-300,-200,1240},1.5f,false}};
  actors.update(.25,0,moved,{});
  tr=actors.train();pass.observe(tr,moved,0,true);
  CHECK(tr.monitor==1 && pass.monitor()==1 && tr.scale==1.5f);
  CHECK_NEAR(tr.dir*(tr.x-(tr.dir>0?moved[1].rect.left:moved[1].rect.right))/1.5f,travel,.001f);
  CHECK(tr.t==t && tr.wheel==wheel);
  CHECK(tr.groundY==pass.groundY());
  actors.update(.35,.1f,moved,{});
  CHECK_NEAR(std::abs(actors.train().x-tr.x),120.f*1.5f*.1f,.001f);
  for(int i=0;i<400 && actors.train().active;++i) {
    actors.update(.45+i*.1,.1f,moved,{});
    pass.observe(actors.train(),moved,.1f,true);
  }
  CHECK(!actors.train().active && pass.visible() && pass.cleanup()>=0);
  const float cleanup=pass.cleanup();
  moved[1].railWork=RectI(-2600,-300,-200,1175);
  pass.observe(actors.train(),moved,0,true);
  CHECK(pass.cleanup()==cleanup);
  CHECK(pass.groundY()==PlaceRailway(*moved[1].railWork,1.5f,495).wheelY);
  std::swap(moved[0],moved[1]);
  pass.observe(actors.train(),moved,0,true);
  CHECK(pass.monitor()==0 && pass.cleanup()==cleanup);
}

TEST(rail_raised_train_still_hits_true_floor_and_waits_for_last_car) {
  for(float dpi : {1.f,1.25f,1.5f}) for(int dir : {-1,1}) {
    auto route=PlaceRailway({-1920,-120,0,900},dpi,330.f*dpi);
    TrainState tr;tr.active=true;tr.dir=dir;tr.scale=dpi;tr.length=330.f*dpi;
    tr.groundY=route.wheelY;tr.supportY=route.supportY; tr.x=-900.f+dir*80.f*dpi;
    for(float size : {46.f,92.f,165.f,230.f}) {
      const Vec2 base{-900.f,route.supportY+2.5f*dpi};
      auto hit=TrainSnowmanImpact(tr,nullptr,base,size*dpi,7);
      CHECK(hit.has_value());
      if(hit) CHECK(hit->floor==route.supportY && hit->surface==7);
      CHECK(TrainBlocksSnowmanRebuild(tr,base,size*dpi));
      CHECK(!TrainSnowmanImpact(tr,nullptr,{base.x,route.wheelY-260.f*dpi},size*dpi,0));
      CHECK(!TrainBlocksSnowmanRebuild(tr,{base.x,route.wheelY-260.f*dpi},size*dpi));
    }
    CHECK(TrainHitsSnowman({tr.x,tr.length,tr.dir,tr.groundY,dpi},-900.f,route.supportY));
    tr.x=-900.f+dir*(tr.length+600.f*dpi);
    CHECK(!TrainBlocksSnowmanRebuild(tr,{-900.f,route.supportY},92.f*dpi));
  }
}
