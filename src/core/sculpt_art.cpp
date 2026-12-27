#include "sculpt_art.h"
#include <array>
namespace snow {
const SculptSnowAsset& SculptSnowAssetFor(SculptSnowArt kind) {
  static const std::array<SculptSnowAsset,3> assets{{
    {68,68,{34,34},{32,32},{33,33}},
    {88,82,{44,41},{42,39},{43,40}},
    {66,62,{33,31},{31,29},{32,30}}
  }};
  return assets[static_cast<size_t>(kind)];
}
SculptSnowRect SculptSnowArtRect(SculptSnowArt kind,float radius) {
  const auto& a=SculptSnowAssetFor(kind);
  const float x=radius/a.outerRadii.x,y=radius/a.outerRadii.y;
  return {-a.anchor.x*x,-a.anchor.y*y,(a.width-a.anchor.x)*x,(a.height-a.anchor.y)*y};
}
SculptSnowArt SculptSnowArtForStack(bool stackedBelow,bool stackedAbove) {
  return stackedAbove?SculptSnowArt::Body:stackedBelow?SculptSnowArt::Head:SculptSnowArt::Loose;
}
Vec2 SculptFinishBase(Vec2 from,Vec2 to,float seconds) {
  const float u=clampf(seconds/.45f,0.f,1.f);
  return from+(to-from)*(u*u*(3.f-2.f*u));
}
void SculptHandoffQueue::add(PendingSculpt pose) {
  pending_.push_back(std::move(pose));
}
std::optional<PendingSculpt> SculptHandoffQueue::take(uint32_t token) {
  const auto it=std::find_if(pending_.begin(),pending_.end(),[&](const auto& p){return p.token==token;});
  if(it==pending_.end())return {};
  PendingSculpt pose=std::move(*it);pending_.erase(it);return pose;
}
void SculptHandoffQueue::clear() {pending_.clear();}
void SculptHandoffQueue::expire(double now) {
  std::erase_if(pending_,[&](const auto& pose){return now-pose.created>10.;});
}
std::span<const PendingSculpt> SculptHandoffQueue::poses() const {return pending_;}
}
