// 1D snow heightmap that sits on a horizontal edge (window top, taskbar top).
// Units: local x in physical px from the left end of the edge, heights in px.
// "Mass" is height-px summed over columns (height * 1 column).
#pragma once
#include <cmath>
#include <cstdint>
#include <vector>

namespace snow {

struct PileParams {
  float columnStep = 3.0f;   // px between columns
  float maxHeight = 34.0f;   // hard cap, px
  float maxSlope = 0.9f;     // max |dh| per px of horizontal distance (angle of repose)
  float relaxRate = 10.0f;   // 1/s, how quickly over-steep slopes flow
  float diffusion = 8.0f;    // px^2/s, gentle softening of the silhouette
  float cornerRadius = 0.f;  // window corner radius: snow thins over rounded corners
};

struct PileDebris {
  float localX = 0;   // px from left end
  float height = 0;   // pile height at that column before removal
  float mass = 0;     // mass represented by this debris particle
};

class PileModel {
 public:
  PileModel() = default;
  PileModel(float width, const PileParams& p) { reset(width, p); }

  void reset(float width, const PileParams& p);
  void setParams(const PileParams& p);  // keeps heights (re-caps them)
  const PileParams& params() const { return p_; }

  float width() const { return width_; }
  int columns() const { return static_cast<int>(h_.size()); }
  float step() const { return p_.columnStep; }
  float height(int i) const { return (i >= 0 && i < columns()) ? h_[i] : 0.f; }
  const std::vector<float>& heights() const { return h_; }
  float columnCenter(int i) const { return (i + 0.5f) * p_.columnStep; }
  int columnAt(float localX) const;          // clamped index
  float heightAt(float localX) const;        // linear interpolation, 0 outside
  float capAt(int i) const;                  // max height allowed at column i
  float mass() const;   // sum of column heights (height units)
  float volume() const;  // physical snow volume: sum(height * columnStep)
  size_t capacity() const { return h_.capacity(); }  // reusable buffer, no per-resize alloc
  float peak() const;
  bool empty() const { return peak() < 0.25f; }
  uint32_t version() const { return version_; }  // bumps whenever the shape changes

  // Adds `mass` around localX (small kernel). Returns mass that did not fit.
  float deposit(float localX, float mass, const std::vector<uint8_t>* exposed = nullptr);
  // Volume-aware deposit for falling debris: `volume` is spread with the same
  // normalised kernel and converted to height per column width, so
  // sum(deltaHeight * columnStep) <= volume. Returns overflow volume.
  float depositVolume(float localX, float volume, const std::vector<uint8_t>* exposed = nullptr);
  // Settles a landing packet, using nearby exposed columns for kernel overflow.
  float depositAvailable(float localX, float mass, const std::vector<uint8_t>& exposed);
  // Adds `heightPerSecond * dt` to every exposed column (ambient settling).
  float settle(float heightPerSecond, float dt, const std::vector<uint8_t>* exposed = nullptr,
               const std::vector<uint8_t>* frozen = nullptr);
  // Mass-conserving slope relaxation + diffusion. Open ends: mass flowing past
  // either end leaves the pile and is returned (caller spawns falling particles).
  float relax(float dt, const std::vector<uint8_t>* frozen = nullptr);
  // Re-maps the profile for a new edge span [newLeft,newRight] (absolute px).
  // Left edge unchanged -> anchored left; right unchanged -> anchored right;
  // otherwise proportional resample. Returns the mass that no longer fits.
  float resize(float oldLeft, float oldRight, float newLeft, float newRight);
  // Uniform height scale (DPI change).
  void scaleHeights(float s);
  // Shake loose snow from a pile with at least a 1.5 px peak. Each particle
  // carries snow from its source column. Columns without a particle keep their
  // snow when the debris budget is limited. Returns the mass actually removed.
  float scatter(float fraction, float massPerParticle, int maxDebris, std::vector<PileDebris>& out);
  // Wind erosion proportional to speed. Remove only mass carried by emitted debris.
  float blowSnow(float speed, float dt, float massPerParticle, int maxDebris, std::vector<PileDebris>& out);
  // Same, restricted to [x0, x1) local px, fraction can taper towards the range ends.
  float removeRange(float x0, float x1, float fraction, float massPerParticle, int maxDebris,
                    std::vector<PileDebris>& out);
  // A snowball resting/rolling on the drift presses it down along a circular
  // arc: the contact columns drop to a cosine profile, the displaced snow is
  // pushed into the rim just outside the contact. Idempotent (calling it every
  // frame converges instead of digging forever). Returns the displaced mass.
  float indent(float centerX, float ballRadius);
  // Impact crater: a round dent plus a lopsided snow rim pushed towards `dir`
  // (+1 = right, -1 = left), i.e. the direction the ball was thrown.
  float crater(float centerX, float halfWidth, float depth, int dir);

  // Slow uniform melting, px per second.
  void melt(float pxPerSecond, float dt);
  // Snowball rolling: takes ALL snow in [x0, x1) local px (a ball scoops the
  // snow it rolls over). Returns the collected mass (height-px summed).
  float carveRange(float x0, float x1);
  // Scoops the drift with the round underside of a ball across its full width
  // [centerX-radius, centerX+radius], tapering smoothly `smoothPx` past the rim.
  double carveBall(float centerX, float radius, float smoothPx = 5.f);
  // Trim the blade's swept span without adding snow to shallow columns.
  // Returns the number of cut columns that originally exceeded sprayHeight.
  int plowRange(float left, float right, float residual, float sprayHeight);
  // Impact crater from a breaking snowball: a round bowl as wide as the ball
  // (`ballRadius`, floor 13 px), depth follows the impact speed only. The
  // displaced snow plus the ball's collected volume are spread into a smooth
  // apron over [dentRadius, 1.65*dentRadius]. Columns outside `exposed` and
  // the centre are never touched.
  void impact(float x, float speed, double budget, const std::vector<uint8_t>& exposed, float ballRadius = 5.f);
  void clear();
  // Hard clamp every column to its visible cap (no invisible stock above the
  // rendered ceiling after relax/resize/DPI scale).
  void clampHeightsToCaps();

 private:
  void recap();
  PileParams p_;
  float width_ = 0;
  std::vector<float> h_;
  std::vector<float> tmp_;
  uint32_t version_ = 0;
};

// The renderer shows a smoothed copy of the heightmap: the simulation keeps its
// exact target heights (mass, snowballs, melt), while `visual` approaches them
// with an exponential ease so a mouse stroke never makes the drift jump.
// Returns true when anything moved (the caller then rebuilds the geometry).
inline bool SmoothHeights(std::vector<float>& visual, const std::vector<float>& target, float k,
                          float downAlpha = -1.f) {
  if (visual.size() != target.size()) {
    visual = target;
    return true;
  }
  bool changed = false;
  for (size_t i = 0; i < target.size(); ++i) {
    const float d = target[i] - visual[i];
    if (std::fabs(d) < 0.02f) {
      if (visual[i] != target[i]) {
        visual[i] = target[i];
        changed = true;
      }
      continue;
    }
    // Removal uses its own fast exponential ease (about 60-80 ms to settle):
    // immediate enough to feel responsive, but never a one-frame hard snap.
    if (d < 0.f) visual[i] += d * (downAlpha >= 0.f ? downAlpha : k);
    else visual[i] += d * k;
    changed = true;
  }
  return changed;
}

}  // namespace snow
