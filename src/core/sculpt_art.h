#pragma once
#include "geom.h"
#include "decor.h"
#include <span>
#include <optional>

namespace snow {
enum class SculptSnowArt { Loose, Body, Head, Count };
struct SculptSnowAsset {
  int width, height;  // logical full frame, including transparent padding
  Vec2 anchor;        // from full frame top left
  Vec2 radii;         // fill radii from the supplied layout.json
  Vec2 outerRadii;    // measured alpha >=128 bounds, including the ink outline
};
const SculptSnowAsset& SculptSnowAssetFor(SculptSnowArt kind);
struct SculptSnowRect { float left,top,right,bottom; };
// A rolled ball's radius is physical and circular. Map both visible outer
// axes (not the padded frame) to that radius without changing its centre.
SculptSnowRect SculptSnowArtRect(SculptSnowArt kind,float radius);
SculptSnowArt SculptSnowArtForStack(bool stackedBelow,bool stackedAbove);
// Render-only continuity between a resting ball and the persisted base.
// Keep the true contact on receipt; settle toward the usual embed smoothly.
Vec2 SculptFinishBase(Vec2 from,Vec2 to,float seconds);

struct PendingSculpt {
  uint32_t token=0;
  uint64_t surface=0;
  Vec2 localBase;
  SnowmanDecor figure;
  double created=0;
};
struct SculptResolution {uint32_t token=0,id=0;};
// Local transient art only. The UI's persisted object is the sole owner of the
// new snowman. Each acceptance/rejection consumes exactly one pending pose.
class SculptHandoffQueue {
 public:
  void add(PendingSculpt pose);
  std::optional<PendingSculpt> take(uint32_t token);
  void clear();
  void expire(double now);
  std::span<const PendingSculpt> poses() const;
 private:
  std::vector<PendingSculpt> pending_;
};
}
