#include "test.h"
#include "../src/core/frost_snowman.h"
#include "../src/core/settings.h"
using namespace snow;
TEST(frost_snowman_all_paths_share_visual_growth_end_state) {
  SnowmanDecor tool;
  auto rolled=MakeSnowmanFromBalls(7,1.f,.5f,.32f,.19f,.11f,3,0,0);
  auto g=FrostSnowmanGrowthAt(tool,1.f,99.f);
  auto r=FrostSnowmanGrowthAt(rolled,1.f,99.f);
  CHECK_NEAR(g.bottom,r.bottom,1e-5);CHECK_NEAR(g.head,r.head,1e-5);
  CHECK_NEAR(g.face,r.face,1e-5);CHECK_NEAR(g.hat,r.hat,1e-5);
  AppState st;st.decor.snowmen.push_back(rolled);
  AppState loaded;FromJson(ToJson(st),loaded);
  CHECK_NEAR(loaded.decor.snowmen[0].rBottom,rolled.rBottom,1e-5);
  CHECK_NEAR(loaded.decor.snowmen[0].rMiddle,rolled.rMiddle,1e-5);
  CHECK_NEAR(loaded.decor.snowmen[0].rTop,rolled.rTop,1e-5);
  g=FrostSnowmanGrowthAt(loaded.decor.snowmen[0],1.f,99);
  CHECK_NEAR(g.bottom,1,1e-5);CHECK_NEAR(g.head,1,1e-5);
}
TEST(frost_snowman_build_and_dress_stages_show_real_parts) {
  SnowmanDecor manual;
  auto g=FrostSnowmanGrowthAt(manual,.15f,99);
  CHECK(g.bottom>0);CHECK_NEAR(g.head,0,1e-5);CHECK_NEAR(g.face,0,1e-5);
  g=FrostSnowmanGrowthAt(manual,.56f,99);
  CHECK(g.head>0);CHECK_NEAR(g.scarf,0,1e-5);CHECK_NEAR(g.hat,0,1e-5);
  g=FrostSnowmanGrowthAt(manual,.9f,99);
  CHECK(g.face>0);CHECK(g.scarf>0);CHECK(g.hat>0 && g.hat<1);
  auto rolled=MakeSnowmanFromBalls(8,1,.4,.2,0,.11,2,0,0);
  g=FrostSnowmanGrowthAt(rolled,1,.15f);CHECK(g.bottom>0 && g.head>0);CHECK_NEAR(g.hat,0,1e-5);
  g=FrostSnowmanGrowthAt(rolled,1,.75f);CHECK(g.face>.9f && g.hat>0);
}
TEST(frost_snowman_debris_preserves_hat_variants_and_frost_sizes) {
  SnowmanDecor sm;sm.hat=3;sm.hatColor=4;sm.scarf=5;
  auto parts=SpawnSnowmanProps(sm,{0,0},165,123);
  CHECK(parts.size()==10);CHECK(parts[0].hatVariant==3);CHECK(parts[0].palette==4);
  CHECK_NEAR(parts[0].size,1,1e-5);
  CHECK_NEAR(parts[0].pos.x,FrostSnowmanPartPivot(FrostSnowmanPart::HatBucket).x,1e-5);
  CHECK_NEAR(parts[0].pos.y,FrostSnowmanPartPivot(FrostSnowmanPart::HatBucket).y-4,1e-5);
  sm.hat=0;parts=SpawnSnowmanProps(sm,{0,0},165,123);
  CHECK(parts.size()==9);
  CHECK(FrostSnowmanGrowthAt(sm,1,99).hat==0);
}


TEST(rolled_ball_diameters_survive_dressing_dpi_and_a_settings_roundtrip) {
  using P=FrostSnowmanPart;
  for(auto size:{std::array<float,3>{5,0,5}, {34,7,5}, {25,28,31}, {11,10,8}})for(float dpi:{1.f,2.f}) {
    const float H=5*size[0];
    const int layers=size[1]>0?3:2;
    const auto rolled=MakeSnowmanFromBalls(8,H/(92*dpi),.5f,size[0]/H,size[1]/H,size[2]/H,layers,0,0);
    AppState saved,restored;saved.decor.snowmen.push_back(rolled);FromJson(ToJson(saved),restored);Sanitize(restored.decor);
    const auto& sm=restored.decor.snowmen[0];
    const auto h=SnowmanHeightPx(sm.scale,dpi);
    CHECK_NEAR(h,H,.001f);
    const auto g=FrostSnowmanGrowthAt(sm,1,99);
    const auto first=FrostSnowmanPoseAt(sm,{0,0},h,0,0,0,0,false);
    CHECK(first.count==size_t(layers));
    for(size_t i=0;i<first.count;++i) {
      const auto& t=first.parts[i];const int slot=t.part==P::BottomBall?0:t.part==P::MiddleBall?1:2;
      CHECK_NEAR(t.scale*(slot==2?32:43),size[slot],.0005f);
    }
    CHECK(!UsePackedFrostSnowman(sm,g,false));
    const auto pose=FrostSnowmanPoseAt(sm,{0,0},h,1,99,0,kSnowmanRestPhase,false);
    int n=0;
    for(size_t i=0;i<pose.count;++i) {
      const auto& t=pose.parts[i];
      const int slot=t.part==P::BottomBall?0:t.part==P::MiddleBall?1:t.part==P::HeadBall?2:-1;
      if(slot<0)continue;
      ++n;
      CHECK_NEAR(t.scale*(slot==2?32:43),size[slot],.0005f);
      CHECK_NEAR(t.scale*(slot==2?30:40)*FrostSnowmanStretchY(t.part,true),size[slot],.0005f);
      if(slot==0)CHECK_NEAR(t.pos.y,-size[0],.0005f);
    }
    CHECK(n==layers);
  }
  const SnowmanDecor tool;
  CHECK(UsePackedFrostSnowman(tool,FrostSnowmanGrowthAt(tool,1,99),false));
}
