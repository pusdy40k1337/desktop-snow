// Snowball rolling: where a press may start a ball (a grab zone that scales with
// the pile height) and how the ball grows from the snow it has collected.
// Portable and unit-tested; the Windows side feeds it piles and the cursor.
#pragma once
#include <algorithm>
#include <cmath>

#include "pile.h"

namespace snow {

// A snow layer thinner than this is not worth scooping.
constexpr float kSnowballMinHeight = 4.f;
// Base slack around the pile, scaled with the pile height: a tall drift is easy
// to catch, a thin dusting only grabs within a few pixels of the edge.
constexpr float kSnowballReachBase = 8.f;
constexpr float kSnowballReachPerHeight = 0.9f;

// A press over a drift must reach a notification/toast/popup that floats over
// the taskbar instead of being eaten by snowball sculpting: only foreign popup
// windows take the click, never the taskbar, the desktop or our own overlay.
inline bool SnowballPressBelongsToPopup(bool windowFound, bool sameProcess, bool shellSurface,
                                        bool popupOrTool) {
  return windowFound && !sameProcess && !shellSurface && popupOrTool;
}

// Distance from the pile surface (positive = above it) at which a press still
// catches the snow. Grows with the local height, so a tall pile reaches further.
inline float SnowballReach(float pileHeight, float dpiScale) {
  if (pileHeight < kSnowballMinHeight * dpiScale) return 0.f;
  return (kSnowballReachBase + kSnowballReachPerHeight * pileHeight) * dpiScale;
}

// `localX` is px from the left end of the edge, `above`: how far above the pile
// surface the cursor is (negative = inside the snow). A press outside the edge
// span is ignored even when the pile is tall.
inline bool SnowballGrabAt(const PileModel& pile, float localX, float above, float dpiScale) {
  if (localX < -SnowballReach(pile.heightAt(std::clamp(localX, 0.f, pile.width())), dpiScale) ||
      localX > pile.width() + SnowballReach(pile.heightAt(std::clamp(localX, 0.f, pile.width())), dpiScale))
    return false;
  const float h = pile.heightAt(std::clamp(localX, 0.f, pile.width()));
  if (h < kSnowballMinHeight * dpiScale) return false;
  const float reach = SnowballReach(h, dpiScale);
  // From `reach` px above the snow surface down to a few px into the edge.
  return above <= reach && above >= -(4.f * dpiScale);
}

// ---- rolling growth ---------------------------------------------------------
// The ball counts as rolling on the edge when its bottom is within 8 px of the
// window edge or of the local snow surface (a tall drift lifts it off the edge).
inline bool BallIsRolling(float bottomY, float surfaceTopY, float localSnowTopY, float scale = 1.f) {
  const float tol = 8.f * scale;
  return std::fabs(bottomY - surfaceTopY) <= tol || std::fabs(bottomY - localSnowTopY) <= tol;
}

inline bool BallInsideWindowSpan(float centerX, float left, float right, float radius, float marginFactor = 0.35f) {
  const float margin = radius * marginFactor;
  return centerX >= left + margin && centerX <= right - margin;
}

// While held, the window top is a solid floor as long as the pointer is not
// deliberately dragged deep inside the window (>70 px below the frame).
inline bool BallHeldRidesTop(float cursorY, float edgeTop, float radius, float scale = 1.f) {
  return cursorY >= edgeTop - radius && cursorY <= edgeTop + 70.f * scale;
}

// Rolling corridor while the button is held: a little hand tremor must not
// tear the ball off the frame.
inline bool BallInHoldCorridor(float bottomY, float edgeTopY, float scale = 1.f) {
  return bottomY >= edgeTopY - 12.f * scale && bottomY <= edgeTopY + 18.f * scale;
}

// Dragging a ball down over the Dock/taskbar hands it over to that surface.
inline bool BallInTaskbarZone(float bottomY, float centerY, float taskTopY, float scale = 1.f) {
  return bottomY >= taskTopY - 10.f * scale && centerY <= taskTopY + 16.f * scale;
}

// A stopped pointer in contact must not fling the ball: only a deliberate
// flick above 280 px/s becomes a throw.
inline float BallReleaseSpeed(float pointerSpeed, bool contact, float threshold = 280.f) {
  return (contact && std::fabs(pointerSpeed) < threshold) ? 0.f : pointerSpeed;
}

// Actual contact with the edge: the bottom is within 3 px of the top line.
// No attraction from a distance: a held ball follows the pointer until it
// really touches the surface.
inline bool BallTouchesEdge(float bottomY, float edgeTopY, float scale = 1.f, float tolPx = 3.f) {
  return std::fabs(bottomY - edgeTopY) <= tolPx * scale;
}

// The ball only rests on a window edge while its centre is inside the span
// with a radius*0.4 margin: near a corner it slides off instead of sticking.
inline bool BallOnEdgeSpan(float centerX, float left, float right, float radius) {
  const float margin = radius * 0.4f;
  return centerX >= left + margin && centerX <= right - margin;
}

// Impact squash over ~40 ms: the ball flattens (sy 1 -> 0.45, sx 1 -> 1.45)
// for 2-3 frames before it bursts.
struct BallSquash {
  float sx = 1.f, sy = 1.f;
};
inline BallSquash BallSquashScale(float age, float duration = 0.040f) {
  const float t = std::clamp(duration > 0.f ? age / duration : 1.f, 0.f, 1.f);
  const float e = t < 0.55f ? t / 0.55f : 1.f;  // ramp in, then hold
  BallSquash s;
  s.sx = 1.f + 0.45f * e;
  s.sy = 1.f - 0.55f * e;
  return s;
}

// The pointer counts as rolling along an edge while it is in this band: 45 px
// above the window/taskbar top down to 30 px below it.
inline bool BallInRollBand(float cursorY, float edgeTop, float scale = 1.f) {
  return cursorY >= edgeTop - 45.f * scale && cursorY <= edgeTop + 30.f * scale;
}

// Radius after rolling `dx` px over snow: grows with the distance travelled and
// saturates at the same cap the mass model uses.
inline float BallRollRadius(float radius, float dx, float radius0, float maxFactor = 7.5f,
                            float perPixel = 0.030f) {
  const float maxR = std::min(34.f, radius0 * maxFactor);
  return std::min(maxR, radius + std::fabs(dx) * perPixel);
}

// ---- flying, landing, bouncing and breaking -------------------------------
inline constexpr float kBallGravity = 2400.f;
inline constexpr float kBallRestitution = 0.28f;
inline constexpr float kBallRestSpeed = 220.f;    // below this the ball just rests
inline constexpr float kBallShatterSpeed = 450.f;  // hard hit: it breaks apart
inline constexpr float kBallForceShatterTaskbar = 260.f;  // falling from a window onto the Dock/taskbar
inline constexpr float kBallMaxThrow = 1400.f;

// One decorated edge a flying ball can land on. `z` follows the window order
// (0 = topmost): a lower window must never catch a ball the top one covers.
struct BallEdge {
  uint64_t id = 0;
  float left = 0, right = 0, topY = 0;
  int z = 0;
  bool active = true;
  bool taskbar = false;  // the Dock / taskbar: an unconditional floor
};

// Crossing test for a downward step: the ball's bottom passed the edge from
// above to below while its centre is inside the span. Among several crossed
// edges the topmost (smallest z) wins. Returns the index or -1.
inline int BallLandingEdge(float prevBottom, float currBottom, float centerX, const BallEdge* edges, int n) {
  int best = -1;
  int bestZ = 0;
  for (int i = 0; i < n; ++i) {
    const BallEdge& e = edges[i];
    if (!e.active) continue;
    if (centerX < e.left || centerX > e.right) continue;
    if (!(prevBottom <= e.topY && currBottom >= e.topY)) continue;
    if (best < 0 || e.z < bestZ) {
      best = i;
      bestZ = e.z;
    }
  }
  return best;
}

// The taskbar is an absolute floor: the ball may already be a couple of pixels
// into it (the drift holds it), so the crossing test cannot be used. A ball
// whose bottom reached the taskbar top is put back on top of it.
inline int BallTaskbarClamp(float currBottom, float centerX, const BallEdge* edges, int n) {
  int best = -1;
  for (int i = 0; i < n; ++i) {
    const BallEdge& e = edges[i];
    if (!e.active || !e.taskbar) continue;
    if (centerX < e.left || centerX > e.right) continue;
    if (currBottom >= e.topY) {
      if (best < 0) best = i;
    }
  }
  return best;
}

// Landing with a small tolerance: a ball released a couple of pixels into the
// line still lands instead of falling through.
inline int BallLandingEdgeTol(float prevBottom, float currBottom, float centerX, const BallEdge* edges, int n,
                              float tol) {
  int best = -1;
  int bestZ = 0;
  for (int i = 0; i < n; ++i) {
    const BallEdge& e = edges[i];
    if (!e.active) continue;
    if (centerX < e.left || centerX > e.right) continue;
    if (!(prevBottom <= e.topY + tol && currBottom >= e.topY)) continue;
    if (best < 0 || e.z < bestZ) {
      best = i;
      bestZ = e.z;
    }
  }
  return best;
}

inline bool BallShatters(float impactSpeed) { return impactSpeed >= kBallShatterSpeed; }

// Vertical speed after a bounce, or 0 when the hit is too soft to bounce.
inline float BallBounceSpeed(float impactSpeed) {
  return impactSpeed >= kBallRestSpeed ? -impactSpeed * kBallRestitution : 0.f;
}

// Throw velocity from the pointer, clamped so a flick cannot teleport the ball.
inline float BallThrowSpeed(float pointerSpeed, float scale = 1.f) {
  return std::clamp(pointerSpeed, -kBallMaxThrow * scale, kBallMaxThrow * scale);
}

// ---- three-layer burst ------------------------------------------------------
// 4..7 irregular chunks that bounce once or twice before soaking into the drift.
struct BurstChunk {
  float vx = 0, vy = 0, r = 4.f, rot = 0.f, vr = 0.f;
  float angleDeg = 0.f;  // launch angle above the surface (5..33)
};
// 30..45 cold grains with air drag; tint 0 = #FFFFFF, 1 = #EEF5FF, 2 = #DCE9FF.
struct BurstGrain {
  float vx = 0, vy = 0, r = 1.5f;
  int tint = 0;
};
inline int BallBurstChunks(float impactSpeed, float impactVx, uint32_t seed, BurstChunk* out, int maxOut) {
  if (!out || maxOut <= 0) return 0;
  uint32_t x = seed ? seed : 0x85EBCA6Bu;
  auto rnd = [&x]() {
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x;
  };
  const int count = std::min(maxOut, 6 + static_cast<int>(rnd() % 5));  // 6..10
  const float dir = impactVx >= 0.f ? 1.f : -1.f;
  for (int i = 0; i < count; ++i) {
    // A low, surface-hugging fan: 5..32 degrees above the horizon, mostly
    // forward with the throw, some sideways.
    const float deg = 5.f + static_cast<float>(rnd() % 280) * 0.1f;  // 5..33
    const float a = deg * 3.14159265f / 180.f;
    const float side = (i % 3 == 2) ? -1.f : 1.f;
    const float sp = 120.f + static_cast<float>(rnd() % 900) * 0.30f + impactSpeed * 0.05f;
    out[i].vx = impactVx * 0.55f + dir * side * std::cos(a) * sp;
    out[i].vy = -std::sin(a) * sp;
    out[i].r = 3.5f + static_cast<float>(rnd() % 300) / 100.f;  // 3.5..6.5
    out[i].rot = static_cast<float>(rnd() % 628) / 100.f;
    out[i].vr = (static_cast<float>(rnd() % 200) / 100.f - 1.f) * 9.f;
    out[i].angleDeg = deg;
  }
  return count;
}
inline int BallBurstGrains(float impactSpeed, float impactVx, uint32_t seed, BurstGrain* out, int maxOut) {
  if (!out || maxOut <= 0) return 0;
  uint32_t x = seed ? seed : 0x27D4EB2Fu;
  auto rnd = [&x]() {
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x;
  };
  const int count = std::min(maxOut, 55 + static_cast<int>(rnd() % 31));  // 55..85
  for (int i = 0; i < count; ++i) {
    const float dir = impactVx >= 0.f ? 1.f : -1.f;
    const float deg = 3.f + static_cast<float>(rnd() % 280) * 0.1f;  // 3..31 degrees
    const float a = deg * 3.14159265f / 180.f;
    const float sp = 220.f + static_cast<float>(rnd() % 900) * 0.55f + impactSpeed * 0.10f;
    out[i].vx = impactVx * 0.60f + dir * std::cos(a) * sp;
    out[i].vy = -std::sin(a) * sp;
    // Power law: many tiny crumbs, a few medium ones.
    const float u = static_cast<float>(rnd() % 1000) / 1000.f;
    out[i].r = 1.0f + u * u * u * 2.5f;  // 1.0 .. 3.5
    out[i].tint = static_cast<int>(rnd() % 3);
  }
  return count;
}

// 15..25 debris pieces for a shattered ball, deterministic per ball id.
struct ShatterPiece {
  float vx = 0, vy = 0, r = 1.f;
};
inline int BallShatterPieces(float impactSpeed, uint32_t seed, ShatterPiece* out, int maxOut) {
  if (!out || maxOut <= 0) return 0;
  uint32_t x = seed ? seed : 0x9E3779B9u;
  auto rnd = [&x]() {
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x;
  };
  const float extra = std::clamp((impactSpeed - kBallShatterSpeed) / 45.f, 0.f, 10.f);
  const int count = std::min(maxOut, 25 + static_cast<int>(extra));
  for (int i = 0; i < count; ++i) {
    // A left-right fan with lift: angles from -165° to -15° (0° = +x, y down).
    const float t = count > 1 ? static_cast<float>(i) / static_cast<float>(count - 1) : 0.5f;
    const float a = -2.88f + t * 2.62f + static_cast<float>(rnd() % 100) * 0.0006f;
    const float sp = 150.f + static_cast<float>(rnd() % 1000) * 0.28f + extra * 12.f;
    out[i].vx = std::cos(a) * sp;
    out[i].vy = std::sin(a) * sp - 120.f;
    out[i].r = 1.5f + static_cast<float>(rnd() % 300) / 100.f;  // 1.5 .. 4.5
  }
  return count;
}

// Ball radius from the snow it has collected (mass = height-px summed over the
// carved columns). Starts at `radius0`, grows quickly - ~1.5-2 s of rolling
// makes a proper big ball - then saturates so it cannot eat the whole drift.
constexpr float kSnowballGrowth = 240.f;
constexpr float kSnowballMaxRadiusFactor = 7.5f;

inline float SnowballRadius(float mass, float radius0) {
  const float r = radius0 * std::sqrt(1.f + std::max(0.f, mass) / kSnowballGrowth);
  return std::min(r, radius0 * kSnowballMaxRadiusFactor);
}

// ---- lifting and dropping a ball ------------------------------------------
// The surface is a floor, not a rail: the ball may be lifted freely and only
// cannot sink below the edge.
constexpr float kBallEmbed = 1.5f;

inline float BallFloorY(float surfaceTopY, float radius, float embed = kBallEmbed) {
  return surfaceTopY - radius + embed;
}

// Smaller y = higher on screen. A ball above the edge keeps the wanted y; one
// pushed into the surface is clamped onto it.
inline float BallClampToFloor(float wantedY, float surfaceTopY, float radius, float embed = kBallEmbed) {
  return std::min(wantedY, BallFloorY(surfaceTopY, radius, embed));
}

// Gravity fall for a released ball until it lands on the surface.
inline void BallFallStep(float& y, float& vy, float surfaceTopY, float radius, float dt, float gravity = 2400.f,
                         float embed = kBallEmbed) {
  const float floorY = BallFloorY(surfaceTopY, radius, embed);
  if (y >= floorY) {
    y = floorY;
    vy = 0.f;
    return;
  }
  vy += gravity * dt;
  y += vy * dt;
  if (y >= floorY) {
    y = floorY;
    vy = 0.f;
  }
}

// A released ball glues onto a host ball when it is above it and close enough
// horizontally; the host must not be smaller (a big ball is the base).
inline bool BallCanStack(float dropX, float dropY, float dropR, float hostX, float hostY, float hostR) {
  return std::fabs(dropX - hostX) <= (dropR + hostR) * 0.60f && dropY <= hostY - hostR * 0.40f &&
         dropR <= hostR * 1.30f;
}

// One-way window roof: while held, a window only catches the ball once the
// ball's bottom has risen above its top edge (from below the ball passes
// through freely). Later the same edge is a solid floor.
inline bool BallRoofCaptures(float ballBottom, float edgeTop, float centerX, float left, float right,
                             float radius, float marginFactor = 0.35f) {
  return ballBottom <= edgeTop + 2.f && BallInsideWindowSpan(centerX, left, right, radius, marginFactor);
}

// A flying chunk sheds 1-2 grains every 25-35 ms: a live snow trail behind it.
inline int BallChunkShedPieces(uint32_t seed) { return 1 + static_cast<int>(seed % 2u); }

inline int BallChunkShed(uint32_t seed, float vx, float vy, BurstGrain* out, int maxOut) {
  if (!out || maxOut <= 0) return 0;
  uint32_t x = seed ? seed : 0x9E3779B9u;
  auto rnd = [&x]() {
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x;
  };
  const int count = std::min(maxOut, 1 + static_cast<int>(rnd() % 2));
  for (int i = 0; i < count; ++i) {
    out[i].vx = vx * 0.22f + (static_cast<float>(rnd() % 200) - 100.f) * 0.9f;
    out[i].vy = vy * 0.18f + (static_cast<float>(rnd() % 120) - 40.f);
    out[i].r = 0.9f + static_cast<float>(rnd() % 130) / 100.f;  // 0.9..2.2
    out[i].tint = static_cast<int>(rnd() % 3);
  }
  return count;
}

// Soft fade: full alpha until the last 25 % of life, then linear to zero.
inline float ParticleFadeAlpha(float age, float life) {
  if (life <= 0.f) return 0.f;
  const float t = std::clamp(age / life, 0.f, 1.f);
  if (t < 0.75f) return 1.f;
  return 1.f - (t - 0.75f) / 0.25f;
}

// When a piece touches the drift it sinks 2-3 px while fading instead of
// vanishing in one frame.
inline float ParticleSinkOffset(float settleAge, float depth = 3.f) {
  return std::clamp(settleAge / 0.15f, 0.f, 1.f) * depth;
}

// The visible window span the ball may roll on (radius*0.35 inset).

// A soft landing still dents the drift: depth grows with the ball radius and
// the vertical impact speed, then the centre sinks ~28 % of that depth in.
inline float BallImpactDentDepth(float radius, float impactVy, float localHeight) {
  // Deep, readable dent: 10-14 px on a soft drop, 20-28 px on a hard throw,
  // never more than 75 % of the local drift height.
  const float want = radius * 0.90f + std::fabs(impactVy) / 380.f * 12.f;
  const float cap = std::max(2.f, localHeight * 0.75f);
  return std::clamp(want, std::min(10.f, cap), std::min(28.f, cap));
}
// The ball sits in its own crater: 45-55 % of the dent depth.
inline float BallSinkOffset(float dentDepth) { return std::clamp(dentDepth * 0.50f, 0.f, dentDepth * 0.55f); }

// Debris must not fall back into the fresh crater and level it out: landings
// inside the crater radius are pushed to its rim.
inline float AvoidCraterDepositX(float x, float craterCenterX, float craterRadius) {
  const float d = x - craterCenterX;
  if (std::fabs(d) >= craterRadius || craterRadius <= 0.f) return x;
  return craterCenterX + (d >= 0.f ? 1.f : -1.f) * craterRadius * 1.2f;
}

// Any snow surface (taskbar or a window top edge) accepts a sculpting click in
// this band around its top edge; thin snow still starts a ball.
inline bool SnowballClickInBand(float clickY, float surfaceTop, float snowHeight, float scale) {
  const float bandTop = surfaceTop - std::max(snowHeight, 16.f * scale) - 8.f * scale;
  return clickY >= bandTop && clickY <= surfaceTop + 12.f * scale;
}

// Taskbar clicks are only captured on real snow above the bar: never on the
// buttons/icons inside it and never on a cleaned strip.
inline bool TaskbarSculptClickAllowed(float clickY, float taskbarTop, float snowHeight) {
  return snowHeight >= 2.f && clickY <= taskbarTop + 1.f && clickY >= taskbarTop - snowHeight - 4.f;
}

// Click grab: the visual ball plus a 2 px tolerance, nothing more.
inline bool BallOutsideEdge(float centerX, float left, float right) { return centerX < left || centerX > right; }

inline bool BallHitTest(float mouseX, float mouseY, float ballX, float ballY, float radius) {
  const float dx = mouseX - ballX, dy = mouseY - ballY;
  const float r = radius + 2.f;
  return dx * dx + dy * dy <= r * r;
}

}  // namespace snow
