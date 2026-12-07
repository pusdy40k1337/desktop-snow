#include "canvas_lead.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace snow {

bool CanvasLeadOffset::zero() const { return dx == 0 && dy == 0; }

bool CanvasLeadOffset::operator==(const CanvasLeadOffset&) const = default;

CanvasLead::CanvasLead(const CanvasLeadParams& p) : p_(p) {}

void CanvasLead::Reset() {
  const CanvasLeadParams p = p_;
  *this = CanvasLead(p);
}

const CanvasLead::Step& CanvasLead::Back(std::size_t k) const {
  return steps_[(head_ + kHistory - 1 - k) % kHistory];
}

void CanvasLead::Observe(double t, int x, int y) {
  if (!initialized_) {
    initialized_ = true;
    x_ = x;
    y_ = y;
    return;
  }
  if (x == x_ && y == y_) return;
  const int dx = x - x_, dy = y - y_;
  x_ = x;
  y_ = y;
  const double gap = lastArrival_ > 0 ? t - lastArrival_ : p_.newDragGap;
  lastArrival_ = t;
  if (gap >= p_.newDragGap || gap < 0) {
    // A new drag: forget the old grid and the old direction.
    count_ = 0;
    index_ = 0;
    interval_ = 0;
    dx1_ = dy1_ = 0;
  } else if (interval_ > 0 && gap > 1.5 * interval_) {
    index_ += std::max(1LL, std::llround(gap / interval_));  // dropped steps keep the grid
  } else {
    ++index_;  // bunched events still are one step each
  }
  dx2_ = dx1_;
  dy2_ = dy1_;
  dx1_ = dx;
  dy1_ = dy;
  steps_[head_] = {index_, t, x, y};
  head_ = (head_ + 1) % kHistory;
  count_ = std::min(count_ + 1, kHistory);
  Fit(t);
}

void CanvasLead::Fit(double t) {
  interval_ = 0;
  stepTime_ = t;
  if (count_ < kMinSteps) return;
  // Least-squares step period over the history, then the earliest arrival
  // relative to that grid: event delivery only ever adds delay.
  double meanIndex = 0, meanTime = 0;
  for (std::size_t k = 0; k < count_; ++k) {
    meanIndex += static_cast<double>(Back(k).index);
    meanTime += Back(k).t;
  }
  meanIndex /= static_cast<double>(count_);
  meanTime /= static_cast<double>(count_);
  double sii = 0, sit = 0;
  for (std::size_t k = 0; k < count_; ++k) {
    const double di = static_cast<double>(Back(k).index) - meanIndex;
    sii += di * di;
    sit += di * (Back(k).t - meanTime);
  }
  if (sii <= 0) return;
  const double period = sit / sii;
  if (!(period > p_.minInterval && period < p_.maxInterval)) return;
  interval_ = period;
  double phase = std::numeric_limits<double>::infinity();
  for (std::size_t k = 0; k < count_; ++k)
    phase = std::min(phase, Back(k).t - period * static_cast<double>(Back(k).index));
  stepTime_ = std::min(t, phase + period * static_cast<double>(index_));
}

CanvasLeadOffset CanvasLead::Offset(double latch, double now) const {
  if (interval_ <= 0 || count_ < kMinSteps || latch <= now || now > SettleTime()) return {};
  const double due = std::floor((latch - stepTime_) / interval_);
  if (due < 1) return {};
  const Step& from = Back(std::min(count_, kSlopeSteps) - 1);
  const long long span = index_ - from.index;
  if (span <= 0) return {};
  const auto axis = [&](int travelled, int latest, int previous) {
    const double step = static_cast<double>(travelled) / static_cast<double>(span);
    // Both recent steps must agree with the average: a reversal or a pause
    // on this axis leads by nothing.
    if (step * latest <= 0 || step * previous <= 0) return 0;
    const long lead = std::lround(due * step);
    return static_cast<int>(std::clamp<long>(lead, -p_.maxLeadPx, p_.maxLeadPx));
  };
  return {axis(x_ - from.x, dx1_, dx2_), axis(y_ - from.y, dy1_, dy2_)};
}

double CanvasLead::SettleTime() const {
  if (interval_ <= 0) return 0;
  return lastArrival_ + interval_ + std::max(0.5 * interval_, p_.settleSlack);
}

double CanvasLead::StepInterval() const { return interval_; }

}  // namespace snow
