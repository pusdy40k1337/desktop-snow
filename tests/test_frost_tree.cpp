#include "test.h"
#include "../src/core/decor.h"
#include "../src/core/frost.h"
#include "../src/core/frost_tree.h"
#include "../src/core/settings.h"

using namespace snow;

TEST(snowday_tree_full_frame_anchor_and_rotation_at_all_dpis) {
  const auto spec=kFrostSprites[int(FrostArt::Tree)];
  CHECK_NEAR(spec.w,kTreeArtWidth,0);
  CHECK_NEAR(spec.h,kTreeArtHeight,0);
  CHECK_NEAR(spec.ax,kTreeArtAnchorX,0);
  CHECK_NEAR(spec.ay,kTreeArtAnchorY,0);
  for(float dpi:{1.f,1.25f,1.5f}) for(float scale:{.5f,1.f,1.4f,2.5f}) {
    const Vec2 base(-500.f,900.f);
    const float s=dpi*scale,h=TreeHeightPx(scale,dpi);
    const auto b=TreeBounds(base,h);
    CHECK_NEAR(h,184.f*s,.001);
    CHECK_NEAR(b.left,base.x-74.f*s,.001);
    CHECK_NEAR(b.top,base.y-179.f*s,.001);
    CHECK_NEAR(b.right,base.x+74.f*s,.001);
    CHECK_NEAR(b.bottom,base.y+5.f*s,.001);
    const Vec2 a=TreeLocalToScreen(base,h,74.f/148.f,179.f/184.f);
    CHECK_NEAR(a.x,base.x,.001);
    CHECK_NEAR(a.y,base.y,.001);
    float u=0,v=0;
    CHECK(TreeScreenToLocal(base,h,a,u,v));
    CHECK_NEAR(u,74.f/148.f,.0001);
    CHECK_NEAR(v,179.f/184.f,.0001);

    // The existing preset uses the same authored dimensions, anchor and scale
    // even under rotation. Pixel bounds round outwards.
    FrostPose pose;pose.anchor=base;pose.scale=s;pose.angle=kPi*.5f;
    const auto rotated=FrostBounds(13,pose);
    CHECK_NEAR(rotated.left,base.x-5.f*s,1.1);
    CHECK_NEAR(rotated.right,base.x+179.f*s,1.1);
    CHECK_NEAR(rotated.top,base.y-74.f*s,1.1);
    CHECK_NEAR(rotated.bottom,base.y+74.f*s,1.1);
  }
  CHECK(TreeBodyContains(74.f/148.f,173.f/184.f));
  CHECK(!TreeFoliageContains(74.f/148.f,173.f/184.f));
  CHECK(!TreeBodyContains(.03f,.2f));  // former rectangular shadow region
  CHECK(!TreeBodyContains(.2f,.15f));
  CHECK(TreeFoliageContains(74.f/148.f,105.f/184.f));
}

TEST(snowday_new_tree_uses_editable_authored_parts_and_retains_deletions) {
  AppState state;
  TreeDecor t;t.id=77;t.nx=.23f;t.ny=.82f;t.scale=1.4f;
  AddAuthoredTreeDefaults(t);
  CHECK(t.star);
  CHECK(t.ornaments.size()==6);
  CHECK(HasUnmodifiedAuthoredTreeArt(t));
  const Vec2 base(600,700);
  const float h=TreeHeightPx(t.scale,1.5f);
  for(size_t i=0;i<t.ornaments.size();++i) {
    const auto& o=t.ornaments[i];
    CHECK(o.authoredTreeBall==int(i));
    const Vec2 p=TreeLocalToScreen(base,h,o.u,o.v);
    CHECK(HitTreeAttachment(t,base,h,p)==int(i));
  }
  const auto star=base+TreeTopperPoint()*h;
  CHECK(HitTreeAttachment(t,base,h,star)==kTreeStar);
  state.decor.trees.push_back(t);
  CHECK(ErasePlacedDecor(state.decor,{77,0}));
  CHECK(ErasePlacedDecor(state.decor,{77,kTreeStar}));
  CHECK(ResizePlacedDecor(state.decor,{77,0},1.f));
  CHECK(!HasUnmodifiedAuthoredTreeArt(state.decor.trees[0]));
  CHECK(SetPlacedDecorColor(state.decor,DecorColorPart::Ornament,77,4,0));
  AppState restored;
  FromJson(ToJson(state),restored);
  CHECK(restored.decor.trees.size()==1);
  auto& r=restored.decor.trees[0];
  CHECK(r.id==77);
  CHECK_NEAR(r.nx,.23f,1e-6);
  CHECK_NEAR(r.ny,.82f,1e-6);
  CHECK_NEAR(r.scale,1.4f,1e-6);
  CHECK(!r.star);
  CHECK(r.ornaments.size()==5);
  CHECK(r.ornaments[0].authoredTreeBall==1);
  CHECK(r.ornaments[0].paletteColor==4);
  CHECK_NEAR(r.ornaments[0].scale,1.1f,1e-6);
  while(!r.ornaments.empty()) CHECK(ErasePlacedDecor(restored.decor,{77,0}));
  AppState stripped;
  FromJson(ToJson(restored),stripped);
  CHECK(stripped.decor.trees[0].ornaments.empty());
  CHECK(!stripped.decor.trees[0].star);
}

TEST(snowday_tree_migrates_only_unmodified_legacy_tree_without_changing_saved_placement) {
  json::Value legacy;
  CHECK(json::parse(R"({"decorations":{"trees":[{"id":12,"x":0.18,"y":0.9,"scale":1.6},{"id":13,"star":true,"ornaments":[{"kind":"candycane","color":1}]},{"id":14,"treeArtVersion":1,"star":false}]}})",legacy));
  AppState s;FromJson(legacy,s);
  CHECK(s.decor.trees.size()==3);
  const auto& blank=s.decor.trees[0];
  CHECK(blank.id==12);
  CHECK_NEAR(blank.nx,.18f,1e-6);
  CHECK_NEAR(blank.ny,.9f,1e-6);
  CHECK_NEAR(blank.scale,1.6f,1e-6);
  CHECK(HasUnmodifiedAuthoredTreeArt(blank));
  CHECK(s.decor.trees[1].id==13);
  CHECK(s.decor.trees[1].star);
  CHECK(s.decor.trees[1].ornaments.size()==1);
  CHECK(s.decor.trees[1].ornaments[0].kind==OrnamentKind::CandyCane);
  CHECK(s.decor.trees[1].ornaments[0].authoredTreeBall==-1);
  CHECK(!s.decor.trees[2].star);
  CHECK(s.decor.trees[2].ornaments.empty());
}

TEST(snowday_tree_straight_rgba_is_premultiplied_once) {
  const auto p=TreePbgra(200,100,50,128);
  CHECK(p[0]==25);CHECK(p[1]==50);CHECK(p[2]==100);CHECK(p[3]==128);
  const auto clear=TreePbgra(255,127,1,0);
  CHECK(clear[0]==0&&clear[1]==0&&clear[2]==0&&clear[3]==0);
  const auto opaque=TreePbgra(24,71,80,255);
  CHECK(opaque[0]==80&&opaque[1]==71&&opaque[2]==24&&opaque[3]==255);
}
