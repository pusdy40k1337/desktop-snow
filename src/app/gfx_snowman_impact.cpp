#include "gfx_snowman_impact.h"
#include <algorithm>
namespace snow::gfx {
bool DrawSnowmanImpact(DecorRenderer& r,const DecorFrame& frame,const SnowmanImpact& impact) {
  const auto pose=impact.sample();
  if(pose.phase==ImpactPhase::Finished) return false;
  if(pose.completePose) {
    // No sprite switch until ALL actual part transforms have reached their
    // standing targets. This exact packaged reference frame is then retained
    // for the first idle draw; custom variants use the same shared poses.
    DecorFrame ready=frame;ready.time=kSnowmanRestPhase;
    if(impact.frostPreset) {
      const float k=SnowmanFrostScale(pose.height);
      if(r.frost.draw(FrostArt::Snowman,kSnowmanRestPhase,ready.reducedMotion,
                      pose.standingBase.x,pose.standingBase.y-4.f*k,k,0,false,false,impact.presetTint))
        return true;
    }
    r.DrawSnowman(ready,impact.sm,D2D1::Point2F(pose.standingBase.x,pose.standingBase.y),
                  pose.height,1.f,0.f,false,99.f);
    return true;
  }
  if(pose.assembled) {
    DecorFrame leanFrame=frame;
    leanFrame.time=std::max(0.,frame.time-impact.sourceIdleEpoch);
    if(impact.reduced)leanFrame.time=kSnowmanRestPhase;
    leanFrame.reducedMotion=false; // apply the already reduced/amplified, physical lean
    r.DrawSnowman(leanFrame,impact.sm,D2D1::Point2F(pose.standingBase.x,pose.standingBase.y),
                  pose.height,pose.build,pose.lean,false,pose.dress);
    return true;
  }
  for(size_t i=0;i<pose.count;++i) {
    const auto& p=pose.pieces[i];
    if(p.clump>0) {
      const auto pos=D2D1::Point2F(p.pos.x,p.pos.y);
      if(p.clump<3.5f*impact.hit.scale) r.DrawSnowMist(frame,pos,p.clump*1.7f,p.alpha*.65f);
      else r.DrawSnowChunk(frame,pos,p.clump,p.angle,0xe6f3ffu,p.alpha);
    }
    else r.DrawFrostSnowmanPart(p.part,p.pos,p.scale,p.angle,p.palette,p.alpha,impact.sm.sculpted());
  }
  return pose.count>0;
}
} // namespace snow::gfx
