// Companion scene only. It observes the native train; it never schedules or moves it.
#pragma once

#include "actors.h"
#include <array>

namespace snow {

enum class CrewPose : int { Hammer, RedCarry, Flag, GreenCarry };
struct RailWorker {
  CrewPose pose = CrewPose::Hammer;
  float x = 0, opacity = 0, sink = 0;   // art coordinates from left monitor edge
  int facing = 1, frame = 0;
};
struct RailLayout {
  float scale = 1, width = 0, spacing = 18, ready = 0;  // ready in sections per half
  int count = 0;
  std::array<RailWorker, 2> workers{};
  // Shared integer device-pixel boundaries prevent seams at fractional DPI.
  int boundary(int side, int i, const RectI& rect) const;
};
class RailCrewPass {
 public:
  void observe(const TrainState& tr, const std::vector<MonitorInfo>& monitors, float dt, bool enabled);
  bool visible() const { return seen_; }
  int monitor() const { return last_.monitor; }
  float groundY() const { return last_.groundY; }
  float length() const { return last_.length; }
  float cleanup() const { return after_; }  // -1 while the train owns the route
  RailLayout layout(const RectI& rect, bool reduced) const;
 private:
  bool seen_ = false;
  TrainState last_{};
  std::string display_;
  float after_ = -1.f;
};

} // namespace snow
