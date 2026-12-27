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

namespace {
json::Value OldAutoTree(int id,int version=1) {
  auto tree=json::Value::object();
  tree.set("treeArtVersion",version);
  tree.set("id",id);
  tree.set("monitor","display");
  tree.set("x",.23f);
  tree.set("y",.82f);
  tree.set("scale",1.4f);
  tree.set("star",true);
  tree.set("starColor",-1);
  tree.set("starScale",1.f);
  constexpr float x[]={50,80,111,51,87,82};
  constexpr float y[]={147,153,141,104,107,72};
  constexpr int color[]={0,2,8,2,0,2};
  auto ornaments=json::Value::array();
  for(int i=0;i<6;++i) {
    auto o=json::Value::object();
    o.set("kind","bauble");
    o.set("u",x[i]/148.f);
    o.set("v",y[i]/184.f);
    o.set("scale",1.f);
    o.set("color",color[i]);
    o.set("paletteColor",-1);
    o.set("authoredTreeBall",i);
    ornaments.push(o);
  }
  tree.set("ornaments",ornaments);
  return tree;
}

json::Value SavedTrees(std::initializer_list<json::Value> ts) {
  auto trees=json::Value::array();
  for(const auto& item:ts) trees.push(item);
  auto decor=json::Value::object();
  decor.set("trees",trees);
  auto root=json::Value::object();
  root.set("decorations",decor);
  return root;
}
}

TEST(snowday_new_tree_is_bare_and_manual_bauble_and_star_survive_reload) {
  AppState state;
  TreeDecor t;t.id=77;t.nx=.23f;t.ny=.82f;t.scale=1.4f;
  CHECK(!t.star);
  CHECK(t.ornaments.empty());
  state.decor.trees.push_back(t);
  AppState blank;
  FromJson(ToJson(state),blank);
  CHECK(blank.decor.trees[0].ornaments.empty());
  CHECK(!blank.decor.trees[0].star);

  const Vec2 base(600,700);
  const float h=TreeHeightPx(t.scale,1.5f);
  // The existing Bauble tool gets its UV from the placed tree's full-frame
  // transform and tests the actual bare foliage before creating an ornament.
  const Vec2 clicked=TreeLocalToScreen(base,h,.45f,.65f);
  float u=0,v=0;
  CHECK(TreeScreenToLocal(base,h,clicked,u,v));
  CHECK(TreeFoliageContains(u,v));
  Ornament manual;manual.u=u;manual.v=v;manual.color=2;
  auto& decorated=blank.decor.trees[0];
  decorated.ornaments.push_back(manual);
  decorated.star=true;
  CHECK(decorated.ornaments[0].authoredTreeBall==-1);
  CHECK(HitTreeAttachment(decorated,base,h,clicked)==0);
  CHECK(HitTreeAttachment(decorated,base,h,base+TreeTopperPoint()*h)==kTreeStar);
  CHECK(ResizePlacedDecor(blank.decor,{77,0},1.f));
  CHECK(SetPlacedDecorColor(blank.decor,DecorColorPart::Ornament,77,4,0));

  AppState restored;
  FromJson(ToJson(blank),restored);
  CHECK(restored.decor.trees.size()==1);
  const auto& r=restored.decor.trees[0];
  CHECK(r.id==77);
  CHECK_NEAR(r.nx,.23f,1e-6);
  CHECK_NEAR(r.ny,.82f,1e-6);
  CHECK_NEAR(r.scale,1.4f,1e-6);
  CHECK(r.star);
  CHECK(r.ornaments.size()==1);
  CHECK(r.ornaments[0].authoredTreeBall==-1);
  CHECK(r.ornaments[0].paletteColor==4);
  CHECK_NEAR(r.ornaments[0].scale,1.1f,1e-6);
  CHECK(ErasePlacedDecor(restored.decor,{77,0}));
  CHECK(ErasePlacedDecor(restored.decor,{77,kTreeStar}));
  AppState stripped;
  FromJson(ToJson(restored),stripped);
  CHECK(stripped.decor.trees[0].ornaments.empty());
  CHECK(!stripped.decor.trees[0].star);
}

TEST(snowday_old_unmodified_auto_tree_is_stripped_once_without_moving_tree) {
  const auto old=OldAutoTree(12);
  AppState restored;FromJson(SavedTrees({old}),restored);
  CHECK(restored.decor.trees.size()==1);
  const auto& t=restored.decor.trees[0];
  CHECK(t.id==12);
  CHECK(t.monitor=="display");
  CHECK_NEAR(t.nx,.23f,1e-6);
  CHECK_NEAR(t.ny,.82f,1e-6);
  CHECK_NEAR(t.scale,1.4f,1e-6);
  CHECK(t.ornaments.empty());
  CHECK(!t.star);
  const auto saved=ToJson(restored);
  CHECK(saved["decorations"]["trees"].at(0)["treeArtVersion"].asInt()==2);
  AppState reloaded;FromJson(saved,reloaded);
  CHECK(reloaded.decor.trees[0].ornaments.empty());
  CHECK(!reloaded.decor.trees[0].star);
}

TEST(snowday_migration_keeps_manual_or_changed_balls_and_ambiguous_star) {
  auto old=OldAutoTree(13);
  auto updated=json::Value::array();
  for(int i=0;i<6;++i) {
    auto o=old["ornaments"].at(i);
    if(i==0) o.set("paletteColor",4);
    if(i==1) o.set("scale",1.5f);
    if(i==2) o.set("v",.72f);
    updated.push(o);
  }
  auto manual=json::Value::object();
  manual.set("kind","bauble");
  manual.set("u",.45f);manual.set("v",.64f);manual.set("color",3);
  updated.push(manual);
  old.set("ornaments",updated);
  // It's ambiguous whether this default-looking star was manually added back.
  AppState restored;FromJson(SavedTrees({old}),restored);
  const auto& t=restored.decor.trees[0];
  CHECK(t.star);
  CHECK(t.ornaments.size()==4);
  CHECK(t.ornaments[0].authoredTreeBall==0);
  CHECK(t.ornaments[0].paletteColor==4);
  CHECK(t.ornaments[1].authoredTreeBall==1);
  CHECK_NEAR(t.ornaments[1].scale,1.5,1e-6);
  CHECK(t.ornaments[2].authoredTreeBall==2);
  CHECK_NEAR(t.ornaments[2].v,.72,1e-6);
  CHECK(t.ornaments[3].authoredTreeBall==-1);
  CHECK(t.ornaments[3].color==3);
  AppState roundTrip;FromJson(ToJson(restored),roundTrip);
  CHECK(roundTrip.decor.trees[0].star);
  CHECK(roundTrip.decor.trees[0].ornaments.size()==4);
}

TEST(snowday_migration_ignores_legacy_bare_manual_and_already_migrated_trees) {
  json::Value legacy;
  CHECK(json::parse(R"({"decorations":{"trees":[{"id":21,"x":0.18,"y":0.9,"scale":1.6},{"id":22,"star":true,"ornaments":[{"kind":"candycane","color":1}]},{"id":23,"treeArtVersion":1,"star":false}]}})",legacy));
  AppState s;FromJson(legacy,s);
  CHECK(s.decor.trees.size()==3);
  const auto& blank=s.decor.trees[0];
  CHECK(blank.id==21);
  CHECK_NEAR(blank.nx,.18f,1e-6);
  CHECK_NEAR(blank.ny,.9f,1e-6);
  CHECK_NEAR(blank.scale,1.6f,1e-6);
  CHECK(!blank.star);
  CHECK(blank.ornaments.empty());
  CHECK(s.decor.trees[1].id==22);
  CHECK(s.decor.trees[1].star);
  CHECK(s.decor.trees[1].ornaments.size()==1);
  CHECK(s.decor.trees[1].ornaments[0].kind==OrnamentKind::CandyCane);
  CHECK(s.decor.trees[1].ornaments[0].authoredTreeBall==-1);
  CHECK(!s.decor.trees[2].star);
  CHECK(s.decor.trees[2].ornaments.empty());

  // Previously preserved edited pieces are no longer treated as auto-seeded
  // again, even if the user later restores them to their original appearance.
  AppState already;FromJson(SavedTrees({OldAutoTree(24,2)}),already);
  CHECK(already.decor.trees[0].star);
  CHECK(already.decor.trees[0].ornaments.size()==6);
}

TEST(snowday_migration_keeps_edited_star_even_with_complete_auto_baubles) {
  auto old=OldAutoTree(25);
  old.set("starColor",3);
  old.set("starScale",1.5f);
  AppState restored;FromJson(SavedTrees({old}),restored);
  CHECK(restored.decor.trees[0].star);
  CHECK(restored.decor.trees[0].starColor==3);
  CHECK_NEAR(restored.decor.trees[0].starScale,1.5f,1e-6);
  CHECK(restored.decor.trees[0].ornaments.empty());
  // The Frost preset tree is a deliberately separate curated free object.
  CHECK(kFrostLayout[13].art==FrostArt::Tree);
}

TEST(snowday_tree_straight_rgba_is_premultiplied_once) {
  const auto p=TreePbgra(200,100,50,128);
  CHECK(p[0]==25);CHECK(p[1]==50);CHECK(p[2]==100);CHECK(p[3]==128);
  const auto clear=TreePbgra(255,127,1,0);
  CHECK(clear[0]==0&&clear[1]==0&&clear[2]==0&&clear[3]==0);
  const auto opaque=TreePbgra(24,71,80,255);
  CHECK(opaque[0]==80&&opaque[1]==71&&opaque[2]==24&&opaque[3]==255);
}
