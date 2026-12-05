// Which DWM composition the next frame targets. Portable, unit-tested.
#pragma once
#include <array>
#include <cstddef>

namespace snow {

// Advance past elapsed compositions. A frame that is late for its planned
// work start can still target the upcoming composition.
double UpcomingComposition(double estimate, double now, double period);

// next:       earliest upcoming composition (seconds)
// lastTarget: composition the previous frame targeted
// period:     composition period
// fpsCap:     frame cap for idle snowfall; ignored while `uncapped`
// uncapped:   a window is moving (or measurement mode): every composition gets a
//             fresh frame. A cap below the refresh rate makes the overlay skip every
//             other composition, and a dragged window then shows a pile one whole
//             refresh behind on those frames (measured: 50 fps on a 100 Hz display).
double ChooseFrameTarget(double next, double lastTarget, double period, int fpsCap, bool uncapped);

// Planned start of a stage targeting this composition. When that time has
// passed, start the work immediately and keep the original target.
double FrameWorkStart(double target, double now, double period, double cost, double margin);

class FrameCosts {
 public:
  void record(double work, double render);
  double work() const;
  double render() const;
  double maxWork() const;

 private:
  static constexpr std::size_t kHistory = 32;
  static double upperCost(std::array<double, kHistory> samples, std::size_t count);
  std::array<double, kHistory> work_{}, render_{};
  std::size_t next_ = 0, count_ = 0;
};

}  // namespace snow
