#include "yeti_animation.h"
#include "actors.h"
#include <algorithm>
#include <cmath>

namespace snow {
int YetiPoseFrame(const YetiState& y, bool reducedMotion) {
  const float t = std::clamp(y.phaseSeconds, 0.f, 60.f);
  const int n = static_cast<int>(t * 20.f);
  if (reducedMotion) {
    constexpr int still[] = {0, 41, 54, 81, 97, 119};
    return still[std::clamp(y.phase, 0, 5)];
  }
  switch (y.phase) {
    case 0: {
      // Each complete stride is 14 source frames. Repeat only that moving
      // portion, not the slowing end of walk_in. The last 7 frames settle.
      const float s = y.scale > 0.f ? y.scale : 1.f;
      const float remaining = std::fabs(y.targetX - y.dir * 34.f * s - y.x) / (kYetiWalkDipsPerSecond * s);
      const float duration = std::clamp(t + remaining, 0.05f, 120.f);
      const int repeats = std::max(0, static_cast<int>(std::round((duration * 20.f - 34.f) / 14.f)));
      const int total = 34 + repeats * 14;
      const int tick = std::clamp(static_cast<int>(t * total / duration), 0, total-1);
      return tick < repeats*14 ? tick%14 : tick-repeats*14;
    }
    case 1: {  // native 0.8s look includes the wind-up; trim a still hold
      const int k = std::min(n, 15);
      return k < 8 ? 34 + k : 38 + k;
    }
    case 2: {  // native 0.9s arc; preserve hand changes near touchdown
      const int k = std::min(n, 17);
      return k < 13 ? 54 + k : 59 + k;
    }
    case 3: return 77;  // reserved fall
    case 4: {  // native 1.4s; do not play a landing if the target vanished
      const int k = std::min(n, 27);
      if (!y.didLand) return k < 15 ? 86 + k : 91 + k;
      if (k < 9) return 77 + k;
      if (k < 18) return 80 + k;
      return 91 + k;
    }
    case 5: return n <= 28 ? 119+n : 134+(n-29)%14;
    default: return 0;
  }
}
}  // namespace snow
