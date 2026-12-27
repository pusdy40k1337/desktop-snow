#include "rail_crew.h"
#include "rail_placement.h"
#include <algorithm>
#include <cmath>

namespace snow {
namespace {
constexpr float kTile = 18.f;
constexpr float kClean = 2.95f;
float ramp(float v, float a, float b) {
  const float u = std::clamp((v-a)/(b-a), 0.f, 1.f);
  return u*u*(3.f-2.f*u);
}
} // namespace

void RailCrewPass::observe(const TrainState& tr, const std::vector<MonitorInfo>& monitors, float dt, bool enabled) {
  if (!enabled || monitors.empty()) {
    seen_ = false;
    after_ = -1.f;
    return;
  }
  if (tr.active && tr.monitor >= 0 && static_cast<size_t>(tr.monitor) < monitors.size()) {
    last_ = tr;
    display_ = monitors[static_cast<size_t>(tr.monitor)].id;
    after_ = -1.f;
    seen_ = true;
    return;
  }
  if (!seen_) return;
  const auto found = std::find_if(monitors.begin(), monitors.end(), [&](const MonitorInfo& m){return m.id==display_;});
  if (found==monitors.end() || (after_ < 0.f &&
      (tr.monitor != int(found-monitors.begin()) ||
       (tr.dir > 0 ? tr.x-tr.length <= found->rect.right : tr.x+tr.length >= found->rect.left)))) {
    seen_ = false;  // interrupted rather than a completed pass
    after_ = -1.f;
    return;
  }
  if (after_ < 0.f) after_ = 0.f;
  else after_ += std::max(0.f, dt);
  const auto& mon = *found;
  last_.monitor = static_cast<int>(found-monitors.begin());
  last_.scale = mon.scale;
  last_.length = 330.f * mon.scale;
  const auto route = PlaceRailway(mon.railWork.value_or(mon.work.intersect(mon.rect)), mon.scale, last_.length, mon.railBottomBar);
  last_.groundY = route.wheelY;
  last_.supportY = route.supportY;
  if (after_ >= kClean) { seen_ = false; after_ = -1.f; }
}

int RailLayout::boundary(int side, int i, const RectI& r) const {
  if (!count) return r.left;
  // Both halves include exactly the same centre, including odd physical widths.
  const int j = side > 0 ? i : 2*count-i;
  return r.left + static_cast<int>(std::lround(static_cast<double>(r.width())*j/(2*count)));
}

RailLayout RailCrewPass::layout(const RectI& rect, bool reduced) const {
  RailLayout r;
  if (!seen_ || rect.empty() || !(last_.scale > 0.f)) return r;
  // Source Dock artwork uses a 264-point consist. Match the existing native
  // train's size, not a fixed 612-point reference Dock or a rescaled train.
  r.scale = last_.length > 1.f ? last_.length/kRailArtLength : last_.scale;
  r.width = static_cast<float>(rect.width())/r.scale;
  const float half = r.width*.5f;
  r.count = std::clamp(static_cast<int>(std::lround(half/kTile)), 1, 2048);
  r.spacing = half/r.count;
  const float t = static_cast<float>(last_.t);
  const float nose = (last_.dir > 0 ? last_.x-rect.left : rect.right-last_.x)/r.scale;
  const bool clearing = after_ >= 0.f;
  // Windows starts the nose at the desktop edge at t=0. Never insert the
  // Mac's 4.35 s stationary departure. The first native wheel is 12 design
  // points behind the nose (= 10.03 railway-art points). Start genuinely
  // empty; finish the first joint during that existing free travel. Grow the
  // rest of the lead over half a second, not in one frame or by holding stock.
  const float lead = 92.f;
  const float target = std::clamp(std::max(half*ramp(t, 0.f, 3.46f), nose+lead), 0.f, half);
  const float wheelFloor = ramp(nose, 0.f, 8.f)*std::max(0.f, nose+r.spacing+2.f);
  const float install = std::min(target, std::max(wheelFloor, target*ramp(t, 0.f, .58f)));
  const float frontier = clearing ? half*(1.f-ramp(after_, .2f, 2.42f)) : install;
  r.ready = std::min(static_cast<float>(r.count), frontier/r.spacing);
  if (frontier >= half) r.ready = static_cast<float>(r.count);
  const float speed = t > .001f ? std::max(1.f, nose/t) : 96.f;
  const float done = std::max(t-3.46f, (nose+lead-half)/speed);
  const float step = frontier/r.spacing;
  for (int j = 0; j < 2; ++j) {
    auto& w = r.workers[static_cast<size_t>(j)];
    const bool start = j == 0;
    const int side = start ? last_.dir : -last_.dir;
    // Source worker pivots: 20 points behind the first joint, 30 at the centre.
    const float feet = std::max(0.f, frontier-(20.f+10.f*frontier/half));
    w.x = side > 0 ? feet : r.width-feet;
    w.facing = clearing ? -side : side;
    // The source green foreman hammers/signals; the red helper carries ties.
    const bool flag = start && !clearing && done >= -.05f;
    w.pose = !start ? CrewPose::RedCarry : clearing ? CrewPose::GreenCarry : flag ? CrewPose::Flag : CrewPose::Hammer;
    const float phase = flag ? ramp(done, -.05f, .17f)*.5f : step*.5f;
    w.frame = reduced ? (flag ? 5 : 0) : std::min(11, static_cast<int>(12.f*(phase-std::floor(phase))));
    const float opacity = clearing ? ramp(after_, 0.f, .25f)*(1.f-ramp(after_, 2.05f, 2.36f))
                                   : ramp(t, 0.f, .16f)*(1.f-ramp(done, .38f, .69f));
    const float clearance = last_.dir > 0 ? w.x-nose : r.width-w.x-nose;
    w.opacity = opacity*(clearing ? 1.f : ramp(clearance, 44.f, 60.f));
    w.sink = RailWorkerSink(w.opacity,reduced);
  }
  return r;
}
} // namespace snow
