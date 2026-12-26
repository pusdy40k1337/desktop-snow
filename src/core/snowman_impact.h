// A single-use, time-based destruction scene for the actual train or blade.
#pragma once
#include "actors.h"
#include "decor.h"
#include "frost_snowman.h"
#include <array>
#include <optional>

namespace snow {
enum class SnowmanVehicle { Train, Plow };
struct SnowmanVehicleHit {
  SnowmanVehicle kind = SnowmanVehicle::Train;
  int direction = 1;
  float speed = 120, scale = 1, floor = 0;
  uint64_t surface = 0;  // snow support for the final settling clumps
};
std::optional<SnowmanVehicleHit> TrainSnowmanImpact(const TrainState& train, const TrainState* previous,
                                                    Vec2 base, float height, uint64_t surface);
std::optional<SnowmanVehicleHit> PlowSnowmanImpact(const Snowplow& plow, Vec2 base, float height, uint64_t surface);

enum class ImpactPhase { Lean, Scatter, Settling, Finished };
float SnowmanPartGroundReach(FrostSnowmanPart part,float angle,float scale);
struct SnowmanFragment {
  FrostSnowmanPart part = FrostSnowmanPart::BottomBall;
  Vec2 pos;
  float scale = 1, angle = 0, alpha = 1;
  int palette = -1;
  // Positive radius means a real snow clump (not an accessory).
  float clump = 0;
};
struct SnowmanImpactFrame {
  ImpactPhase phase = ImpactPhase::Finished;
  Vec2 standingBase;
  float lean = 0;
  std::array<SnowmanFragment, 48> pieces{};
  size_t count = 0;
};
struct SnowmanImpact {
  SnowmanDecor sm;
  SnowmanVehicleHit hit;
  Vec2 base;
  float height = 0, build = 1, dress = 99, initialLean = 0;
  uint32_t seed = 1;
  float age = 0;
  bool reduced = false;
  bool merged = false;
  int monitor = -1;
  float duration() const;
  float leanTime() const;
  float severity() const;
  SnowmanImpactFrame sample() const;
  // Returns true once, after all debris has landed/faded.
  bool advance(float dt);
  float settleX() const;
};
} // namespace snow
