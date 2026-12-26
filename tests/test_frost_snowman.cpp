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

