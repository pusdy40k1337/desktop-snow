#include "test.h"
#include "../src/core/actors.h"
#include "../src/core/yeti_animation.h"
#include <algorithm>
#include <set>

using namespace snow;

TEST(yeti_authored_frames_follow_native_events_both_directions) {
  for (float scale : {1.f, 1.25f, 1.5f}) {
    for (int desired : {-1,1}) {
      MonitorInfo mon;
      mon.rect = RectI(-1500,-300,-1500 + static_cast<int>(600*scale),600);
      mon.work = mon.rect;
      mon.work.bottom = 550;
      mon.scale = scale;
      const std::vector<MonitorInfo> ms{mon};
      const std::vector<SnowmanSpot> spots{{23,Vec2(-1500.f+300.f*scale,430.f),0}};
      ActorSystem a;
      for (int seed=0; seed<256; ++seed) {
        a = ActorSystem();
        a.seed(seed);
        if (a.trigger(ActorKind::Yeti,0,ms,spots) && a.yeti().dir == desired) break;
      }
      CHECK(a.yeti().dir == desired);
      std::set<int> observed;
      int scare = 0, land = 0, entered = 0;
      for (int i=0; i<3000 && a.yeti().active; ++i) {
        a.update(i/120.,1.f/120,ms,spots);
        const auto& y = a.yeti();
        int n = YetiPoseFrame(y,false);
        CHECK(n >= 0 && n <= 147);
        CHECK(y.scale == scale);
        CHECK(y.groundY == 550.f);
        CHECK(y.phase == 2 || y.lift == 0.f);
        if (y.phase == 4) CHECK(y.didLand);
        CHECK(n >= entered || y.phase==0 || y.phase==5);
        entered = n;
        observed.insert(n);
        uint32_t target; float dir; Vec2 at;
        if (a.popSnowmanScare(target,dir)) { ++scare; CHECK(target==23); CHECK(dir==desired); }
        if (a.popLanding(at)) { ++land; CHECK(at.y==550.f); CHECK(at.x==y.x); }
      }
      CHECK(!a.yeti().active);
      CHECK(scare==1); CHECK(land==1);
      for (int required : {0, 33, 34, 47, 48, 53, 54, 76, 77, 82, 85, 97, 118, 119, 147})
        CHECK_MSG(observed.count(required)!=0,"missing pose "+std::to_string(required));
    }
  }
}
TEST(yeti_skipped_target_has_no_phantom_jump_or_landing) {
  MonitorInfo mon; mon.rect=mon.work=RectI(0,0,640,450); mon.scale=1;
  ActorSystem a;
  CHECK(!a.trigger(ActorKind::Yeti,0,{mon},{}));
  CHECK(a.trigger(ActorKind::Yeti,0,{mon},{{2,Vec2(250.f,180.f),0}}));
  a.update(0.1,0.1f,{mon},{});
  CHECK(a.yeti().phase==4 && !a.yeti().didLand);
  CHECK(YetiPoseFrame(a.yeti(),false)==86);
  Vec2 at; CHECK(!a.popLanding(at));
}
TEST(yeti_reduced_motion_uses_a_still_per_phase) {
  for (int phase=0;phase<6;++phase) {
    YetiState y; y.phase=phase;
    const int still=YetiPoseFrame(y,true);
    y.phaseSeconds=0.6f;
    CHECK(YetiPoseFrame(y,true)==still);
  }
}

TEST(yeti_reduced_motion_blocks_automatic_but_preserves_manual_visit) {
  MonitorInfo m; m.rect=m.work=RectI(0,0,800,600); m.scale=1;
  std::vector<SnowmanSpot> targets{{12,Vec2(250.f,400.f),0}};
  ActorSystem a;
  ActorSettings settings;
  settings.santa=settings.train=false; settings.reducedMotion=true;
  a.configure(settings);
  a.update(0.,0.f,{m},targets);
  a.update(200.,1.f/60,{m},targets);
  CHECK(!a.anyActive());
  CHECK(a.trigger(ActorKind::Yeti,201.,{m},targets));
  CHECK(a.yeti().active);
}
