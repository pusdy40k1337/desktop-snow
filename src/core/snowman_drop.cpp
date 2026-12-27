#include "snowman_drop.h"
#include "frost.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace snow {
float SnowmanEdgeHalfWidth(const SnowmanDecor& sm,float height,float width) {
  const auto p=SnowmanProportions(sm);
  return std::min(.5f*width,height*(sm.sculpted()?std::max({p.rb,p.rm,p.rh}):.3f));
}
bool IsFrostSnowman(const FreeDecor& f) {
  return IsFrostSlot(f.frostSlot) && kFrostLayout[f.frostSlot].art==FrostArt::Snowman;
}
SnowmanDecor FrostCarryModel(const FreeDecor& f) {
  SnowmanDecor s;
  s.id=f.id;s.hat=1;s.scarf=s.hatColor=std::max(0,f.color);s.free=!f.snowmanAttached;
  s.anchor=f.snowmanAnchor;s.relX=f.snowmanRelX;s.monitor=f.monitor;
  s.scale=165.f*kFrostLayout[f.frostSlot].scale*f.scale/SnowmanHeightPx(1.f,1.f);
  return s;
}
bool ApplySnowmanUpdate(DecorState& d,const SnowmanUpdate& up) {
  const auto sm=std::find_if(d.snowmen.begin(),d.snowmen.end(),[&](const auto& s){return s.id==up.id;});
  const auto fd=std::find_if(d.free.begin(),d.free.end(),[&](const auto& f){return f.id==up.id && IsFrostSnowman(f);});
  if(sm==d.snowmen.end() && fd==d.free.end())return false;
  if(up.removed) {
    if(sm!=d.snowmen.end())d.snowmen.erase(sm);
    if(fd!=d.free.end())d.free.erase(fd);
    return true;
  }
  float& rel=sm!=d.snowmen.end()?sm->relX:fd->snowmanRelX;
  WindowAnchor& a=sm!=d.snowmen.end()?sm->anchor:fd->snowmanAnchor;
  bool changed=std::fabs(rel-up.relX)>1e-4f;
  rel=up.relX;
  if(up.anchorChanged && (a.hwnd!=up.anchor.hwnd || a.taskbar!=up.anchor.taskbar ||
                         a.process!=up.anchor.process || a.className!=up.anchor.className || a.title!=up.anchor.title)) {
    a=up.anchor;changed=true;
  }
  if(up.landed) {
    if(sm!=d.snowmen.end()) {sm->free=false;sm->monitor=up.monitor;}
    else {fd->snowmanAttached=true;fd->monitor=up.monitor;}
    changed=true;
  }
  return changed;
}

namespace {
const MonitorInfo* nearest(Vec2 p,std::span<const MonitorInfo> monitors) {
  const MonitorInfo* chosen=nullptr;
  float best=std::numeric_limits<float>::max();
  for(const auto& m:monitors) {
    if(m.work.empty())continue;
    const float dx=p.x-clampf(p.x,float(m.rect.left),float(m.rect.right-1));
    const float dy=p.y-clampf(p.y,float(m.rect.top),float(m.rect.bottom-1));
    const float d=dx*dx+dy*dy;
    if(d<best){best=d;chosen=&m;}
  }
  return chosen;
}
}
void DragSnowmanOnDesktop(SnowmanCarry& c,Vec2 p,std::span<const MonitorInfo> monitors) {
  if(!c.held)return;
  c.drag(p);
  if(const auto* m=nearest(p,monitors)) {
    c.pos.x=clampf(c.pos.x,float(m->work.left),float(m->work.right-1));
    c.pos.y=std::min(c.pos.y,float(m->work.bottom));
  }
}
std::optional<SnowmanContact> AdvanceSnowmanDrop(SnowmanCarry& c,float dt,
    std::span<const WindowInput> windows,std::span<const MonitorInfo> monitors) {
  const auto* m=nearest({c.pos.x,c.pos.y-1},monitors);
  if(!c.flying || !m || dt<=0)return {};
  const Vec2 a=c.pos;
  const float oldVy=c.vy, gravity=kSnowmanGravity*m->scale;
  c.step(dt,m->scale);
  // Keep this screen's floor when one frame crosses into a screen directly
  // beneath it. Horizontal transfers still follow the destination monitor.
  if(c.pos.x<m->rect.left || c.pos.x>=m->rect.right || c.pos.y<m->rect.top)
    m=nearest({c.pos.x,c.pos.y-1},monitors);
  // Don't lose a figure when a flick points out of the virtual desktop.
  const float x=clampf(c.pos.x,float(m->work.left),float(m->work.right-1));
  if(x!=c.pos.x) {c.pos.x=x;c.vx=0;}
  if(c.vy<0 || c.pos.y<a.y)return {};
  std::optional<SnowmanContact> found;
  float earliest=2.f;
  auto cross=[&](const WindowInput& w,bool floor) {
    const float top=float(w.rect.top);
    if(c.pos.y<top || (!floor && a.y>top+3.f*w.scale))return;
    const float u=clampf((top-a.y)/std::max(.0001f,c.pos.y-a.y),0.f,1.f);
    const float at=lerpf(a.x,c.pos.x,u);
    if((at<w.rect.left || at>=w.rect.right) && (!floor || w.id!=0))return;
    const float hitX=clampf(at,float(w.rect.left),float(w.rect.right-1));
    if(!floor && !w.isTaskbar && std::any_of(windows.begin(),windows.end(),[&](const auto& other){
      return other.id!=w.id && other.z<w.z && other.rect.containsF(hitX,top-.5f);
    }))return;
    if(found && (u>earliest || (u==earliest && w.z>=found->edge.z)))return;
    earliest=u;
    found=SnowmanContact{w,{hitX,top},std::max(0.f,oldVy+gravity*dt*u)/std::max(.25f,w.scale)};
  };
  for(const auto& w:windows) {
    if(w.rect.empty() || (!w.holdsSnow && !w.isTaskbar))continue;
    // Only a bottom taskbar forms a floor. Side and top bars are already
    // excluded from the physical work area, and must not catch from below.
    if(w.isTaskbar && (w.rect.width()<w.rect.height() || w.rect.top<m->rect.top+m->rect.height()/2))continue;
    cross(w,w.isTaskbar && w.rect.left<=c.pos.x && c.pos.x<w.rect.right &&
            w.rect.intersects(m->rect));
  }
  WindowInput floor;
  floor.rect={m->work.left,m->work.bottom,m->work.right,m->work.bottom+1};
  floor.isTaskbar=true;floor.scale=m->scale;floor.z=std::numeric_limits<int>::max();
  cross(floor,true);
  if(found){c.pos=found->point;c.flying=false;}
  return found;
}
} // namespace snow
