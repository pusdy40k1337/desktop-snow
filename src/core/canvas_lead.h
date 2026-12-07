// Composition-aligned lead for per-window canvases. Portable, unit-tested.
//
// DWM latches the host's and the canvas's new positions at the same
// composition. The tracker reacts to each host step a little later, so a step
// that lands just before the latch reaches the screen without its canvas move.
// CanvasLead counts the input steps due before the next latch on the host's
// own step grid and leads the canvas by exactly those steps. It is not a
// spring: no velocity is carried between drags, and once a due step fails to
// arrive the offset is zero, so a stopped canvas sits on the measured frame.
#pragma once
#include <array>
#include <cstddef>

namespace snow {

struct CanvasLeadOffset {
  int dx = 0, dy = 0;
  bool zero() const;
  bool operator==(const CanvasLeadOffset&) const;
};

struct CanvasLeadParams {
  int maxLeadPx = 48;          // hard cap per axis
  double newDragGap = 0.1;     // s without a step starts a new drag
  double minInterval = 0.0003; // s, plausible input step periods
  double maxInterval = 0.1;
  double settleSlack = 0.001;  // s a late step may take before the host counts as stopped
};

class CanvasLead {
 public:
  CanvasLead() = default;
  explicit CanvasLead(const CanvasLeadParams& p);
  void Reset();
  // Measured visible-frame origin at time t (seconds, monotonic, > 0).
  // Repeated origins are ignored: only position changes are input steps.
  void Observe(double t, int x, int y);
  // Offset for the composition that latches window positions at `latch`.
  // Zero while the host is still, after it stopped or reversed, and until a
  // drag has shown a regular step grid.
  CanvasLeadOffset Offset(double latch, double now) const;
  // After this time without a new step Offset() is zero. 0 without a grid.
  double SettleTime() const;
  double StepInterval() const;

 private:
  struct Step {
    long long index = 0;
    double t = 0;
    int x = 0, y = 0;
  };
  static constexpr std::size_t kHistory = 16;   // steps used for the grid fit
  static constexpr std::size_t kSlopeSteps = 8; // steps used for the step size
  static constexpr std::size_t kMinSteps = 4;
  const Step& Back(std::size_t k) const;  // k = 0 is the newest step
  void Fit(double t);

  CanvasLeadParams p_{};
  std::array<Step, kHistory> steps_{};
  std::size_t head_ = 0, count_ = 0;
  bool initialized_ = false;
  int x_ = 0, y_ = 0;
  int dx1_ = 0, dy1_ = 0, dx2_ = 0, dy2_ = 0;  // latest and previous step deltas
  long long index_ = 0;
  double lastArrival_ = 0, interval_ = 0, stepTime_ = 0;
};

}  // namespace snow
