#pragma once
#include "gfx_common.h"
#include "gfx_frost_tree.h"
#include "../core/frost.h"
#include <array>
#include <vector>
namespace snow::gfx {
// Native frames are assembled from shared, already-premultiplied tiles;
// two GPU slots per animated object: current frame and one-frame lookahead.
class FrostRenderer {
 public:
  void reset(ID2D1DeviceContext* dc);
  bool draw(FrostArt art, double time, bool still, float x,float y,float scale,float angle=0,bool mirror=false,
            bool centre=false, int tint=-1);
  bool thumbnail(FrostArt art, float cx, float cy, float size);
  // Exact authored tree baubles/topper, with individual editable pivots.
  bool treePart(int part,float x,float y,float scale,int tint=-1) { return tree_.drawPart(part,x,y,scale,tint); }
  void piece(const FreeDecor& f,RectI work,float dpi,double time,bool still,bool highlight=false);
 private:
  struct Slot { int frame=-1, tint=-1; ComPtr<ID2D1Bitmap1> image; };
  bool prepare(FrostArt art,int frame,int tint,Slot& slot);
  std::array<std::array<Slot,2>,19> cache_{};
  std::array<std::array<Slot, 1+kDecorColorCount>,19> static_{};
  // Cache the same static artwork at up to four physical icon sizes per art.
  struct IconSlot { int size = 0; ComPtr<ID2D1Bitmap1> image; };
  std::array<std::array<IconSlot,4>,19> icons_{};
  std::vector<unsigned char> staging_;
  ID2D1DeviceContext* dc_=nullptr;
  SolidBrush brush_;
  FrostTreeArtwork tree_;
};
}

