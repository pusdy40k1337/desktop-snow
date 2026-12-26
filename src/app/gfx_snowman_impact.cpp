#include "gfx_snowman_impact.h"
namespace snow::gfx {
bool DrawSnowmanImpact(DecorRenderer& r,const DecorFrame& frame,const SnowmanImpact& impact) {
  const auto pose=impact.sample();
  if(pose.phase==ImpactPhase::Finished) return false;
  if(pose.phase==ImpactPhase::Lean) {
    DecorFrame leanFrame=frame;
    if(impact.reduced)leanFrame.time=3.08;
    leanFrame.reducedMotion=false; // apply the already reduced/amplified, physical lean
    r.DrawSnowman(leanFrame,impact.sm,D2D1::Point2F(pose.standingBase.x,pose.standingBase.y),
                  impact.height,impact.build,pose.lean,false,impact.dress);
    return true;
  }
  for(size_t i=0;i<pose.count;++i) {
    const auto& p=pose.pieces[i];
    if(p.clump>0) {
      const auto pos=D2D1::Point2F(p.pos.x,p.pos.y);
      if(p.clump<3.5f*impact.hit.scale) r.DrawSnowMist(frame,pos,p.clump*1.7f,p.alpha*.65f);
      else r.DrawSnowChunk(frame,pos,p.clump,p.angle,0xe6f3ffu,p.alpha);
    }
    else r.DrawFrostSnowmanPart(p.part,p.pos,p.scale,p.angle,p.palette,p.alpha);
  }
  return pose.count>0;
}
} // namespace snow::gfx
