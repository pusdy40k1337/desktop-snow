#include "test.h"
#include "core/sculpt_art.h"
#include "core/frost_snowman.h"
#include "core/snowball.h"
using namespace snow;
TEST(sculpt_art_uses_visible_ink_axes_and_full_frame_anchor_at_all_dpis) {
  for(float dpi:{1.f,1.25f,1.5f,2.f})for(float dip:{4.f,10.f,34.f})
  for(auto kind:{SculptSnowArt::Loose,SculptSnowArt::Body,SculptSnowArt::Head}) {
    const float r=dip*dpi;
    const auto& a=SculptSnowAssetFor(kind);const auto d=SculptSnowArtRect(kind,r);
    const float sfX=(d.right-d.left)/a.width,sfY=(d.bottom-d.top)/a.height;
    CHECK_NEAR(d.left+a.anchor.x*sfX,0.f,1e-4f);
    CHECK_NEAR(d.top+a.anchor.y*sfY,0.f,1e-4f);
    CHECK_NEAR(a.outerRadii.x*sfX,r,1e-4f);
    CHECK_NEAR(a.outerRadii.y*sfY,r,1e-4f);
    CHECK(d.right>r&&d.bottom>r); // transparent border still present
  }
}
TEST(sculpt_art_stack_and_first_finished_pose_share_all_snow_tiers) {
  for(float dpi:{1.f,1.25f,1.5f})for(auto r:{std::array<float,3>{12,0,8},{20,15,7},{6,0,7}}) {
    for(auto& x:r)x*=dpi;
    const Vec2 contact={100,300}; const float H=5.f*r[0];
    const int layers=r[1]>0?3:2;
    const auto s=MakeSnowmanFromBalls(20, H/(SnowmanHeightPx(1,dpi)),.3f,r[0]/H,r[1]/H,r[2]/H,layers,0,0);
    // The physical loose tower uses the same centres and radii. No growth,
    // rotation, accessory or opacity discontinuity on the first dress tick.
    const auto pose=FrostSnowmanPoseAt(s,contact,H,0,0,0,12.34,false);
    CHECK(pose.count==size_t(layers));
    float y=contact.y-r[0],lastR=r[0];
    for(size_t i=0;i<pose.count;++i) {
      const bool bottom=i==0,head=i+1==pose.count;
      const float radius=bottom?r[0]:head?r[2]:r[1];
      if(!bottom)y-=StackedSnowballDistance(lastR,radius);
      lastR=radius;
      const auto kind=SculptSnowArtForStack(!bottom,!head);
      CHECK(kind==(head?SculptSnowArt::Head:SculptSnowArt::Body));
      const auto& p=pose.parts[i];CHECK_NEAR(p.pos.x,contact.x,1e-4f);CHECK_NEAR(p.pos.y,y,1e-4f);
      CHECK_NEAR(p.scale*(head?32:43),radius,1e-4f);CHECK_NEAR(p.alpha,1,1e-4f);CHECK_NEAR(p.angle,0,1e-4f);
    }
  }
  CHECK(SculptSnowArtForStack(false,false)==SculptSnowArt::Loose);
}
TEST(sculpt_handoff_is_independent_and_clears_without_stale_pending_paint) {
  SculptHandoffQueue queue;
  PendingSculpt a,b;a.token=19;a.localBase={23,4};a.created=2;b.token=20;b.created=3;
  queue.add(a);queue.add(b);CHECK(queue.poses().size()==2);
  const auto accepted=queue.take(20);CHECK(accepted.has_value());CHECK(!queue.take(20));
  CHECK(queue.poses().size()==1);CHECK(queue.poses()[0].token==19);
  const Vec2 target{24,6};
  const auto first=SculptFinishBase(a.localBase,target,0),end=SculptFinishBase(a.localBase,target,.45f);
  CHECK_NEAR(first.x,23,1e-5f);CHECK_NEAR(first.y,4,1e-5f);
  CHECK_NEAR(end.x,target.x,1e-5f);CHECK_NEAR(end.y,target.y,1e-5f);
  const auto between=SculptFinishBase(a.localBase,target,.225f);
  CHECK_NEAR(between.x,23.5f,1e-5f);CHECK_NEAR(between.y,5,1e-5f);
  CHECK(queue.take(19));CHECK(queue.poses().empty());
  queue.add(a);queue.add(b);queue.clear();CHECK(queue.poses().empty());CHECK(!queue.take(19));
  queue.add(a);queue.add(b);queue.expire(12.1);CHECK(queue.poses().size()==1);CHECK(queue.poses()[0].token==20);
}
