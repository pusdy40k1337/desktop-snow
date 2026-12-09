#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "../src/core/canvas_lead.h"
#include "test.h"

using namespace snow;

namespace {

// Steady 1000 Hz drag: 1.8 px and 0.6 px per step, each step observed 0.2 ms late.
CanvasLead SteadyDrag() {
  CanvasLead lead;
  for (int k = 0; k < 20; ++k) lead.Observe(1.0 + k * 0.001 + 0.0002, (18 * k + 5) / 10, (6 * k + 5) / 10);
  return lead;
}

struct Lcg {
  uint64_t s;
  double next() {
    s = s * 6364136223846793005ULL + 1442695040888963407ULL;
    return static_cast<double>(s >> 11) * (1.0 / 9007199254740992.0);
  }
  double uniform(double a, double b) { return a + (b - a) * next(); }
};

struct DragStats {
  int frames = 0, off = 0, offAfterStop = 0, ahead = 0, lastError = 0, p95dx = 0, p95dy = 0;
};

struct HostStep {
  double t;
  int x, y;
};

HostStep HostAt(bool stop, double t) {
  if (!stop) return {t, static_cast<int>(std::lround(1800 * t)), static_cast<int>(std::lround(600 * t))};
  const double a = 1500 / 0.3;
  double x = 0.5 * a * 0.09 + 1500 * 0.5;
  if (t < 0.3) x = 0.5 * a * t * t;
  else if (t < 0.8) x = 0.5 * a * 0.09 + 1500 * (t - 0.3);
  return {t, static_cast<int>(std::lround(x)), 0};
}

int P95(std::vector<int> v) {
  std::sort(v.begin(), v.end());
  return v[v.size() - v.size() / 20 - 1];
}

// A mover steps the host on a jittered grid; each step reaches the tracker in
// order after a delivery delay; DWM latches host and canvas at each composition.
// The canvas is placed at the measured frame plus the lead, and re-placed when
// an applied lead settles.
DragStats SimulateDrag(double inputHz, double displayHz, bool useLead, bool stop, uint64_t seed) {
  const double base = 10.0, duration = stop ? 1.3 : 1.0, stopAt = 0.8;
  Lcg rng{seed};
  std::vector<HostStep> host;
  for (int k = 0;; ++k) {
    const double grid = k / inputHz;
    if (grid >= duration) break;
    const HostStep s = HostAt(stop, grid + rng.uniform(0, 0.0002));
    if (host.empty() || s.x != host.back().x || s.y != host.back().y) host.push_back(s);
  }
  std::vector<HostStep> handled;
  double previous = -1;
  for (const HostStep& s : host) {
    const double h = std::max(previous + 2e-5, s.t + rng.uniform(5e-5, 4e-4));
    handled.push_back({h, s.x, s.y});
    previous = h;
  }
  const double period = 1.0 / displayHz, phase = 0.0037;
  const auto nextLatch = [&](double now) {
    const double v = phase + (std::floor((now - phase) / period) + 1) * period;
    return v > now ? v : v + period;
  };
  CanvasLead lead;
  std::vector<HostStep> placed;
  double settleAt = 0;
  HostStep current{0, 0, 0};
  for (std::size_t i = 0; i < handled.size() || settleAt > 0;) {
    double now;
    if (settleAt > 0 && (i >= handled.size() || settleAt < handled[i].t)) {
      now = settleAt;
      settleAt = 0;
    } else {
      current = handled[i++];
      now = current.t;
    }
    CanvasLeadOffset offset;
    if (useLead) {
      lead.Observe(base + now, current.x, current.y);
      offset = lead.Offset(base + nextLatch(now), base + now);
      if (!offset.zero()) settleAt = lead.SettleTime() - base + 1e-4;
    }
    placed.push_back({now, current.x + offset.dx, current.y + offset.dy});
  }
  const auto lastBefore = [](const std::vector<HostStep>& v, double t) {
    auto it = std::upper_bound(v.begin(), v.end(), t, [](double a, const HostStep& s) { return a < s.t; });
    return it == v.begin() ? -1 : static_cast<int>(it - v.begin()) - 1;
  };
  DragStats r;
  std::vector<int> dxs, dys;
  for (int n = 0;; ++n) {
    const double latch = phase + n * period;
    if (latch > duration + 0.3) break;
    if (latch < 0.05) continue;
    const int h = lastBefore(host, latch), p = lastBefore(placed, latch);
    if (h < 0 || p < 0) continue;
    const int ex = placed[p].x - host[h].x, ey = placed[p].y - host[h].y;
    ++r.frames;
    dxs.push_back(std::abs(ex));
    dys.push_back(std::abs(ey));
    if (std::abs(ex) > 1 || std::abs(ey) > 1) {
      ++r.off;
      if (stop && latch >= stopAt) ++r.offAfterStop;
    }
    r.ahead = std::max(r.ahead, ex);
    r.lastError = std::max(std::abs(ex), std::abs(ey));
  }
  r.p95dx = P95(dxs);
  r.p95dy = P95(dys);
  return r;
}

}  // namespace

TEST(canvas_lead_still_host_has_no_offset) {
  CanvasLead lead;
  for (int i = 0; i < 120; ++i) lead.Observe(1.0 + i / 60.0, 100, 200);
  CHECK(lead.Offset(3.01, 3.0).zero());
  CHECK(lead.SettleTime() == 0);
}

TEST(canvas_lead_single_jump_has_no_offset) {
  // The integration gate moves its window once by (32, 16): no grid, no lead.
  CanvasLead lead;
  lead.Observe(1.0, 0, 0);
  lead.Observe(1.2, 32, 16);
  CHECK(lead.Offset(1.205, 1.2001).zero());
}

TEST(canvas_lead_counts_steps_due_before_the_latch) {
  const CanvasLead lead = SteadyDrag();
  const double now = 1.0 + 19 * 0.001 + 0.0002, last = 1.0 + 19 * 0.001;
  CHECK_NEAR(lead.StepInterval(), 0.001, 1e-9);
  CHECK(lead.Offset(last + 0.0005, now).zero());  // next step is due after the latch
  CHECK(lead.Offset(last + 0.0015, now) == (CanvasLeadOffset{2, 0}));
  CHECK(lead.Offset(last + 0.0025, now) == (CanvasLeadOffset{3, 0}));
  CHECK(lead.Offset(last + 0.0065, now) == (CanvasLeadOffset{10, 0}));
  CHECK(lead.Offset(now, now).zero());  // a latch that has passed
}

TEST(canvas_lead_returns_to_the_frame_once_a_due_step_is_missing) {
  const CanvasLead lead = SteadyDrag();
  const double settle = lead.SettleTime();
  CHECK(settle > 1.0 + 19 * 0.001 + 0.0002);
  CHECK(lead.Offset(settle + 0.0005, settle - 1e-5) == (CanvasLeadOffset{3, 0}));
  CHECK(lead.Offset(settle + 0.003, settle + 1e-4).zero());
}

TEST(canvas_lead_stops_at_a_reversal) {
  CanvasLead lead;
  for (int k = 0; k < 10; ++k) lead.Observe(1.0 + k * 0.01, 10 * k, 0);
  CHECK(lead.Offset(1.102, 1.0901) == (CanvasLeadOffset{10, 0}));
  lead.Observe(1.1, 80, 0);
  CHECK(lead.Offset(1.112, 1.1001).zero());
}

TEST(canvas_lead_is_capped) {
  CanvasLead lead;
  for (int k = 0; k < 10; ++k) lead.Observe(1.0 + k * 0.001, 200 * k, 0);
  CHECK(lead.Offset(1.0139, 1.0091) == (CanvasLeadOffset{48, 0}));
}

TEST(canvas_lead_relearns_the_grid_after_a_pause) {
  CanvasLead lead;
  for (int k = 0; k < 20; ++k) lead.Observe(1.0 + k * 0.001, 2 * k, 0);
  lead.Observe(1.3, 100, 0);
  CHECK(lead.Offset(1.305, 1.3001).zero());
  CHECK(lead.SettleTime() == 0);
  lead.Reset();
  CHECK(lead.StepInterval() == 0);
}

TEST(canvas_lead_cuts_late_frames_of_a_fast_1000hz_drag) {
  for (uint64_t seed : {1u, 2u, 3u}) {
    const DragStats none = SimulateDrag(1000, 144, false, false, seed);
    const DragStats lead = SimulateDrag(1000, 144, true, false, seed);
    CHECK(none.frames == lead.frames);
    CHECK_MSG(none.p95dx >= 2, "the model must reproduce the residual lag");
    CHECK_MSG(lead.off * 2 <= none.off, "the lead must halve the frames off by more than 1 px");
    CHECK(lead.p95dx <= 1);
    CHECK(lead.p95dy <= 1);
    CHECK(lead.ahead <= 3);
  }
}

TEST(canvas_lead_sits_exactly_on_the_frame_after_a_stop) {
  for (uint64_t seed : {1u, 2u, 3u}) {
    for (double inputHz : {144.0, 1000.0}) {
      const DragStats lead = SimulateDrag(inputHz, inputHz == 144.0 ? 60 : 144, true, true, seed);
      CHECK(lead.offAfterStop <= 2);
      CHECK(lead.lastError == 0);
    }
  }
}
