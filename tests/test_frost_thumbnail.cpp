#include "test.h"
#include "../src/core/frost_thumbnail.h"
#include <set>
#include <array>
using namespace snow;

TEST(frost_toolbar_maps_every_decoration_without_changing_control_tools) {
  const std::array<std::pair<Tool,FrostArt>,11> map{{
    {Tool::Tree,FrostArt::TreeBare},{Tool::Bauble,FrostArt::Ball},{Tool::CandyCane,FrostArt::Cane},
    {Tool::Star,FrostArt::Star},{Tool::Snowman,FrostArt::Snowman},{Tool::Hat,FrostArt::Hat},
    {Tool::Scarf,FrostArt::Scarf},{Tool::Gift,FrostArt::GiftRed},{Tool::Wreath,FrostArt::Wreath},
    {Tool::Stocking,FrostArt::Sock},{Tool::Bell,FrostArt::Bell}
  }};
  std::set<FrostArt> distinct;
  for (const auto& p:map) {
    CHECK(FrostToolbarArt(p.first)==p.second);
    distinct.insert(p.second);
  }
  CHECK(distinct.size()==11);
  for (Tool control:{Tool::Lights,Tool::Erase,Tool::Done,Tool::Count})
    CHECK(!FrostToolbarArt(control));
}
TEST(frost_thumbnail_uses_silhouette_not_canvas_and_preserves_aspect) {
  const int w=84,h=120,stride=w*4+4;
  std::vector<unsigned char> art(stride*h,0);
  // Actual shape: 24×72; it is intentionally not centred in the input.
  for (int y=10;y<82;++y) for (int x=1;x<25;++x) {
    auto* p=art.data()+y*stride+x*4;
    p[0]=97;p[1]=181;p[2]=250;p[3]=255;
  }
  for (int size:{30,38,45}) {
    auto thumb=FrostThumbnail(art.data(),w,h,stride,size);
    CHECK(thumb.size()==static_cast<size_t>(size*size*4));
    int l=size,r=-1,t=size,b=-1; unsigned sum=0;
    for(int y=0;y<size;++y)for(int x=0;x<size;++x){
      const auto* p=thumb.data()+(y*size+x)*4;
      if(p[3]) {l=std::min(l,x); r=std::max(r,x);t=std::min(t,y);b=std::max(b,y);}
      CHECK(p[0]<=p[3] && p[1]<=p[3] && p[2]<=p[3]);
      sum+=p[3];
    }
    CHECK(t==0 && b==size-1);
    CHECK(l+r==size-1);
    CHECK(std::abs((r-l+1)-size/3.f)<=2);
    CHECK_NEAR(sum/255.,size*size/3.,size/255.*2);
  }
}
TEST(frost_thumbnail_antialiases_premultiplied_edges_without_halation) {
  const unsigned char art[]={
    0,0,0,0,   0,0,255,255,
    0,0,255,255,   0,0,0,0
  };
  auto px=FrostThumbnail(art,2,2,8,1);
  CHECK(px.size()==4);
  CHECK(px[0]==0 && px[1]==0 && px[2]==128 && px[3]==128);
  CHECK(FrostThumbnail(nullptr,2,2,8,1).empty());
  CHECK(FrostThumbnail(art,2,2,7,1).empty());
  const unsigned char empty[4]{};
  CHECK(FrostThumbnail(empty,1,1,4,32).empty());
}
