#include "frost_thumbnail.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace snow {
std::optional<FrostArt> FrostToolbarArt(Tool tool) {
  switch (tool) {
    case Tool::Tree: return FrostArt::TreeBare;
    case Tool::Bauble: return FrostArt::Ball;
    case Tool::CandyCane: return FrostArt::Cane;
    case Tool::Star: return FrostArt::Star;
    case Tool::Snowman: return FrostArt::Snowman;
    case Tool::Hat: return FrostArt::Hat;
    case Tool::Scarf: return FrostArt::Scarf;
    case Tool::Gift: return FrostArt::GiftRed;
    case Tool::Wreath: return FrostArt::Wreath;
    case Tool::Stocking: return FrostArt::Sock;
    case Tool::Bell: return FrostArt::Bell;
    default: return std::nullopt;
  }
}

std::vector<unsigned char> FrostThumbnail(const unsigned char* bgra,
                                         int width,int height,int stride,int side) {
  if (!bgra || width<=0 || height<=0 || stride<width*4 || side<1 || side>256) return {};
  int l=width,t=height,r=0,b=0;
  for (int y=0;y<height;++y) for (int x=0;x<width;++x) {
    if (!bgra[static_cast<size_t>(y)*stride+x*4+3]) continue;
    l=std::min(l,x); t=std::min(t,y); r=std::max(r,x+1); b=std::max(b,y+1);
  }
  if (r<=l || b<=t) return {};
  // Source square shares the exact centre of the alpha bounds, so every
  // object's longest dimension can use the same icon size without distortion.
  const double edge=std::max(r-l,b-t), step=edge/side;
  const double ox=(l+r-edge)*.5, oy=(t+b-edge)*.5;
  std::vector<unsigned char> out(static_cast<size_t>(side)*side*4);
  for (int y=0;y<side;++y) for (int x=0;x<side;++x) {
    const double left=ox+x*step, right=left+step, top=oy+y*step, bottom=top+step;
    std::array<double,4> sum{};
    for (int j=std::max(t,static_cast<int>(std::floor(top)));j<std::min(b,static_cast<int>(std::ceil(bottom)));++j) {
      const double h=std::max(0.,std::min(bottom,j+1.)-std::max(top,double(j)));
      for (int i=std::max(l,static_cast<int>(std::floor(left)));i<std::min(r,static_cast<int>(std::ceil(right)));++i) {
        const double w=std::max(0.,std::min(right,i+1.)-std::max(left,double(i)));
        const auto* pix=bgra+static_cast<size_t>(j)*stride+i*4;
        for (int c=0;c<4;++c) sum[c]+=pix[c]*w*h;
      }
    }
    auto* dst=out.data()+(static_cast<size_t>(y)*side+x)*4;
    for (int c=0;c<4;++c)
      dst[c]=static_cast<unsigned char>(std::clamp(std::lround(sum[c]/(step*step)),0L,255L));
  }
  return out;
}
}  // namespace snow
