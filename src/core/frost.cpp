#include "frost.h"
#include <algorithm>
#include <cmath>
namespace snow {
bool IsFrostSlot(int i) { return i>=0 && i<kFrostCount; }
int FrostFrame(double t, bool still) {
  if(still) return 154;
  return int(std::floor(std::fmod(std::max(t,0.),8.)*50.+1e-6))%400;
}
void AddFrostPreset(DecorState& d) {
  for(int i=0;i<kFrostCount;++i) {
    if(std::any_of(d.free.begin(),d.free.end(),[i](auto& f){return f.frostSlot==i;})) continue;
    FreeDecor f; f.id=d.nextId++; f.frostSlot=i; f.color=-1;
    switch(kFrostLayout[i].art) {
      case FrostArt::Star:f.kind=FreeKind::Star;break;
      case FrostArt::Cane:f.kind=FreeKind::CandyCane;break;
      case FrostArt::Wreath:f.kind=FreeKind::Wreath;break;
      case FrostArt::Sock:f.kind=FreeKind::Stocking;break;
      case FrostArt::Bell:f.kind=FreeKind::Bell;break;
      case FrostArt::Ball:case FrostArt::Jade:case FrostArt::Goldball:f.kind=FreeKind::Bauble;break;
      default:f.kind=FreeKind::Gift;
    }
    d.free.push_back(f);
  }
}
FrostPose PlaceFrost(const FreeDecor& f, RectI w, float dpi, double t, bool still) {
  const auto& p=kFrostLayout[f.frostSlot]; FrostPose r;
  r.scale=p.scale*f.scale*dpi; r.angle=p.angle;
  if (p.hook) {
    r.sway=still ? 0.f : float((std::sin(3*t*3.141592653589793/4+1.6*f.frostSlot)*.032+
                   std::sin(2*t*3.141592653589793/4-.62*f.frostSlot)*.014)*std::sqrt(70./p.distance));
    r.angle+=1.2f*r.sway;
    r.hook={w.left+w.width()*p.x/1920.f,float(w.top)};
    r.anchor={r.hook.x-std::sin(r.sway)*p.distance*dpi,r.hook.y+std::cos(r.sway)*p.distance*dpi};
  } else {
    float x=p.x<960 ? w.left+p.x*dpi : w.right-(1920-p.x)*dpi;
    r.anchor={std::clamp(x,float(w.left),float(w.right)),w.bottom-p.distance*dpi};
  }
  if(f.frostMoved) {
    const Vec2 target{w.left+f.nx*w.width(),w.top+f.ny*w.height()};
    if(p.hook) { r.hook={target.x,target.y-p.distance*dpi}; r.anchor={r.hook.x-std::sin(r.sway)*p.distance*dpi,r.hook.y+std::cos(r.sway)*p.distance*dpi}; }
    else r.anchor=target;
  }
  return r;
}
RectI FrostBounds(int i,const FrostPose& p) {
  auto s=kFrostSprites[int(kFrostLayout[i].art)]; float loX=p.anchor.x,hiX=loX,loY=p.anchor.y,hiY=loY;
  for(float x:{-s.ax,s.w-s.ax}) for(float y:{-s.ay,s.h-s.ay}) {
    float xx=p.anchor.x+p.scale*(x*std::cos(p.angle)-y*std::sin(p.angle));
    float yy=p.anchor.y+p.scale*(x*std::sin(p.angle)+y*std::cos(p.angle));
    loX=std::min(loX,xx);hiX=std::max(hiX,xx);loY=std::min(loY,yy);hiY=std::max(hiY,yy);
  }
  return {int(std::floor(loX)),int(std::floor(loY)),int(std::ceil(hiX)),int(std::ceil(hiY))};
}
} // namespace snow

