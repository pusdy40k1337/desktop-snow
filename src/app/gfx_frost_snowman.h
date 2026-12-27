#pragma once
#include "gfx_common.h"
#include "../core/frost_snowman.h"
#include "../core/sculpt_art.h"
#include <array>
namespace snow::gfx {
class FrostSnowmanArt {
 public:
  void reset(ID2D1DeviceContext* dc);
  bool drawSculpt(SculptSnowArt kind,Vec2 center,float radius,float angle=0,float alpha=1);
  bool draw(FrostSnowmanPart part, Vec2 pivot, float scale,float angle,int palette,float alpha,bool sculpted);
 private:
  using Bitmap=ComPtr<ID2D1Bitmap1>;
  std::array<std::array<Bitmap, kDecorColorCount+1>, size_t(FrostSnowmanPart::Count)> images_{};
  std::array<Bitmap, size_t(SculptSnowArt::Count)> sculptImages_{};
  bool prepareSculpt(SculptSnowArt kind,Bitmap& image);
  ID2D1DeviceContext* dc_=nullptr;
  bool prepare(FrostSnowmanPart part,int palette, Bitmap& image);
};
}

