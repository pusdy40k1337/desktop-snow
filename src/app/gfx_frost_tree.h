#pragma once
#include "gfx_common.h"
#include "../core/frost_layout.h"
#include "../core/decor.h"
#include "../core/frost_tree_parts.h"
#include <array>
#include <vector>

namespace snow::gfx {

// Full authored PNG for the separate Frost preset; bare body for toolbar and ordinary trees.
// Pixels remain straight RGBA until a cached Direct2D PBGRA bitmap is made.
class FrostTreeArtwork {
 public:
  void reset(ID2D1DeviceContext* dc);
  bool draw(FrostArt art, float x, float y, float scale, float angle, bool mirror, bool centre, int tint);
  bool drawPart(int part, float x, float y, float scale, int tint = -1);
  std::vector<unsigned char> thumbnailPixels(FrostArt art,int size) const;
 private:
  using Bitmap = ComPtr<ID2D1Bitmap1>;
  // Parts 0..7 are the body, six authored baubles, and topper; 8 is the full sprite.
  bool prepare(int part, int tint, Bitmap& bitmap);
  ID2D1DeviceContext* dc_ = nullptr;
  std::array<std::array<Bitmap,kDecorColorCount+1>,9> cache_{};
};

}  // namespace snow::gfx
