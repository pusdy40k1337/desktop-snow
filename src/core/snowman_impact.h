// Time-based destruction, clearance and reverse assembly for the actual train or blade.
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
                                                    Vec2 base, float height, uint64_t surface,const SnowmanDecor& sm={});
std::optional<SnowmanVehicleHit> PlowSnowmanImpact(const Snowplow& plow, Vec2 base, float height, uint64_t surface,const SnowmanDecor& sm={});

bool TrainBlocksSnowmanRebuild(const TrainState& train,Vec2 base,float height);
bool PlowBlocksSnowmanRebuild(const Snowplow& plow,Vec2 base,float height);
enum class ImpactPhase { Lean, Scatter, Settling, AwaitClearance, Reassemble, Finished, FinalSettle };
float SnowmanPartGroundReach(FrostSnowmanPart part,float angle,float scale,bool sculpted=false);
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
  float lean = 0, height=0, build=1, dress=99;
  bool assembled = false; // only the original forward lean
  bool completePose = false; // every final part is aligned, exact normal render is now safe
  std::array<SnowmanFragment, 64> pieces{};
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
  bool merged = false; // transient cycle is finished, original logical snowman remains
  float rebuildProgress = 0;
  float terminalHold = 0; // ensure the completed pose is actually shown before release
  double sourceIdleEpoch = 0;
  double detachPoseTime = kSnowmanRestPhase;
  bool frostPreset = false;
  int presetTint = -1;
  Vec2 home;                 // current resolved logical anchor, if it moved during the scene
  float homeHeight = 0;      // zero means the original height/base
  bool drawable = true;
  int monitor = -1;
  float duration() const;   // ideal total length, additional wait is unbounded
  float destructionTime() const;
  float restBeat() const;
  float rebuildTime() const;
  float reverseFlightTime() const;
  float finalSettleTime() const;
  FrostSnowmanPose restPose() const;
  Vec2 returnBase() const { return homeHeight>0?home:base; }
  float returnHeight() const { return homeHeight>0?homeHeight:height; }
  float leanTime() const;
  float severity() const;
  SnowmanImpactFrame sample() const;
  // The entire parked-fragment footprint through the original and current
  // home. Captured from actual part poses, not a guessed fixed-size rectangle.
  Vec2 reconstructionSpan() const;
  // Returns true once, only after reverse assembly has reached the original.
  // If another vehicle approaches while rebuilding, unwind to resting pieces
  // and wait rather than snapping the figure together in its path.
  bool advance(float dt,bool clearToRebuild=true);
 private:
  SnowmanImpactFrame damageAt(float damageAge,float visualBuild,float visualDress) const;
  SnowmanImpactFrame reverseAt(float reverseProgress) const;
  SnowmanImpactFrame settleAt(float seconds) const;
  float joinProgress() const;
  float oldReverseTime() const;
};
bool TrainBlocksSnowmanRebuild(const TrainState& train,const SnowmanImpact& impact);
bool PlowBlocksSnowmanRebuild(const Snowplow& plow,const SnowmanImpact& impact);
} // namespace snow
