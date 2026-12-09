#include "pacing.h"

#include <algorithm>
#include <cmath>

namespace snow {

double UpcomingComposition(double estimate, double now, double period) {
  if (estimate > now) return estimate;
  const double periods = std::floor((now - estimate) / period) + 1.0;
  const double next = estimate + periods * period;
  return next > now ? next : next + period;
}

double ChooseFrameTarget(double next, double lastTarget, double period, int fpsCap, bool uncapped) {
  double minGap = period * 0.5;  // never target the same composition twice
  if (!uncapped && fpsCap > 0) minGap = std::max(minGap, 1.0 / fpsCap - period * 0.5);
  while (next - lastTarget < minGap) next += period;
  return next;
}

double FrameWorkStart(double target, double now, double period, double cost, double margin) {
  return std::max(now, target - std::min(period, cost + margin));
}

void FrameCosts::record(double work, double render) {
  work_[next_] = work;
  render_[next_] = render;
  next_ = (next_ + 1) % kHistory;
  count_ = std::min(count_ + 1, kHistory);
}

double FrameCosts::upperCost(std::array<double, kHistory> samples, std::size_t count) {
  if (count == 0) return 0;
  const std::size_t p95 = count - count / 20 - 1;  // nearest rank
  std::nth_element(samples.begin(), samples.begin() + p95, samples.begin() + count);
  return samples[p95];
}

double FrameCosts::work() const { return upperCost(work_, count_); }
double FrameCosts::render() const { return upperCost(render_, count_); }
double FrameCosts::maxWork() const { return *std::max_element(work_.begin(), work_.end()); }

}  // namespace snow
