#include "world.h"
#include "decor.h"

#include <algorithm>
#include <cmath>

#include "snowball.h"

namespace snow {

namespace {
struct LayerSpec {
  float size, speed, alpha, sway, wind;
};
constexpr LayerSpec kLayers[3] = {
    {0.55f, 0.55f, 0.45f, 0.6f, 0.6f},  // far
    {0.80f, 0.80f, 0.72f, 0.8f, 0.8f},  // mid
    {1.15f, 1.10f, 0.95f, 1.0f, 1.0f},  // near
};
constexpr float kDebrisGravity = 1500.f;  // DIP/s^2
}  // namespace

World::World() : rng_(0x5eed1234ULL) {}

void World::configure(const SimSettings& s) {
  bool pileChange = s.pileMaxHeight != s_.pileMaxHeight || s.taskbarMaxHeight != s_.taskbarMaxHeight ||
                    s.cornerRadiusOverride != s_.cornerRadiusOverride;
  bool kindChange = s.confetti != s_.confetti || s.snowing != s_.snowing;
  s_ = s;
  for (auto& [id, surf] : surfaces_) {
    surf.scatter.setParams(s_.scatter);
    if (pileChange) surf.pile.setParams(pileParamsFor(surf));
  }
  if (kindChange) {
    particles_.erase(std::remove_if(particles_.begin(), particles_.end(),
                                    [](const Particle& p) { return p.kind != ParticleKind::Debris; }),
                     particles_.end());
  }
  if (!s_.piles) {
    for (auto& [id, surf] : surfaces_) surf.pile.clear();
  }
}

void World::setMonitors(const std::vector<MonitorInfo>& monitors) {
  bool same = monitors.size() == monitors_.size();
  for (size_t i = 0; same && i < monitors.size(); ++i)
    same = monitors[i].rect == monitors_[i].rect && monitors[i].scale == monitors_[i].scale;
  monitors_ = monitors;
  if (!same) {
    // Flakes belong to a monitor; regenerate them for the new layout.
    particles_.erase(std::remove_if(particles_.begin(), particles_.end(),
                                    [](const Particle& p) { return p.kind != ParticleKind::Debris; }),
                     particles_.end());
  }
}

void World::setCursor(Vec2 p, bool valid) {
  cursorPrev_ = cursor_;
  cursorPrevValid_ = cursorValid_;
  cursor_ = p;
  cursorValid_ = valid;
}

const Surface* World::surface(uint64_t id) const {
  auto it = surfaces_.find(id);
  return it == surfaces_.end() ? nullptr : &it->second;
}

float World::BaseY(const Surface& s, float absX) {
  float dx = std::min(absX - static_cast<float>(s.rect.left), static_cast<float>(s.rect.right) - absX);
  return static_cast<float>(s.rect.top) + cornerDrop(dx, s.cornerRadius);
}

float World::SurfaceY(const Surface& s, float absX) {
  return BaseY(s, absX) - s.pile.heightAt(absX - static_cast<float>(s.rect.left));
}

int World::MonitorIndexAt(const std::vector<MonitorInfo>& mons, float x, float y) {
  for (size_t i = 0; i < mons.size(); ++i)
    if (mons[i].rect.containsF(x, y)) return static_cast<int>(i);
  return -1;
}

PileParams World::pileParamsFor(const Surface& s) const {
  PileParams p;
  p.columnStep = std::max(2.f, std::round(3.f * s.scale));
  p.maxHeight = (s.isTaskbar ? s_.taskbarMaxHeight : s_.pileMaxHeight) * s.scale;
  p.maxSlope = 0.9f;
  p.relaxRate = 10.f;
  p.diffusion = 6.f * s.scale * s.scale;
  p.cornerRadius = s.cornerRadius;
  return p;
}

void World::computeExposure(Surface& s, const std::vector<WindowInput>& windows) {
  int n = s.pile.columns();
  s.exposed.assign(static_cast<size_t>(n), 1);
  int y = s.rect.top - 1;  // the row the snow rests on
  float step = s.pile.step();
  for (const auto& w : windows) {
    if (w.z >= s.z || w.id == s.id) continue;
    if (y < w.rect.top || y >= w.rect.bottom) continue;
    if (w.rect.right <= s.rect.left || w.rect.left >= s.rect.right) continue;
    for (int i = 0; i < n; ++i) {
      float cx = static_cast<float>(s.rect.left) + (i + 0.5f) * step;
      if (cx >= w.rect.left && cx < w.rect.right) s.exposed[static_cast<size_t>(i)] = 0;
    }
  }
  // Columns with no monitor right above the edge (window top at a screen edge) cannot hold snow.
  if (!monitors_.empty()) {
    for (int i = 0; i < n; ++i) {
      float cx = static_cast<float>(s.rect.left) + (i + 0.5f) * step;
      if (MonitorIndexAt(monitors_, cx, static_cast<float>(y)) < 0) s.exposed[static_cast<size_t>(i)] = 0;
    }
  }
}

void World::spawnDebris(const Surface& s, const std::vector<PileDebris>& debris, Vec2 baseVel, float spread,
                        bool gentle, bool carryColumnMass) {
  float scale = s.scale;
  float mpp = 2.2f * scale * scale;
  for (const auto& d : debris) {
    if (static_cast<int>(particles_.size()) >= s_.maxParticles) break;
    Particle p;
    p.kind = ParticleKind::Debris;
    p.x = static_cast<float>(s.rect.left) + d.localX;
    // Every debris packet carries exactly the snow volume taken from its
    // column; landing uses depositVolume, so no default flake weight is invented.
    p.snowMass = d.mass * std::max(0.01f, s.pile.step());
    p.sourceStep = s.pile.step();
    if (!carryColumnMass) p.x += rng_.range(-0.5f, 0.5f) * s.pile.step();
    p.y = BaseY(s, p.x) - d.height * rng_.range(0.15f, 1.0f);
    p.prevY = p.y;
    if (gentle) p.gravity = 420.f * scale;  // slow, soft waterfall from a cut edge
    float k = std::sqrt(std::max(0.2f, d.mass / mpp));
    p.size = std::min(10.f * scale, (1.8f + 1.8f * rng_.uniform()) * scale * k);
    if (s_.reducedMotion) {
      p.vx = rng_.range(-15.f, 15.f) * scale;
      p.vy = rng_.range(10.f, 40.f) * scale;
      p.maxLife = rng_.range(0.4f, 0.7f);
    } else {
      p.vx = baseVel.x + rng_.range(-1.f, 1.f) * spread;
      p.vy = baseVel.y * 0.6f + rng_.range(-1.f, 0.25f) * spread - 60.f * scale;
      p.maxLife = rng_.range(1.1f, 2.0f);
    }
    p.life = p.maxLife;
    p.alpha = 0.95f;
    p.layer = 2;
    p.monitor = 0;
    particles_.push_back(p);
  }
}

void World::blowWindowSnow(Surface& s, float dt) {
  debrisTmp_.clear();
  const int budget = std::min(s_.reducedMotion ? 6 : 16, s_.maxParticles - static_cast<int>(particles_.size()));
  const float mpp = 2.2f * s.scale * s.scale;
  s.pile.blowSnow(s.smoothedSpeed, dt, mpp, budget, debrisTmp_);
  const float wind = -s.velocity.x * s_.inherit;
  for (const auto& d : debrisTmp_) {
    Particle p;
    p.kind = ParticleKind::Debris;
    p.x = static_cast<float>(s.rect.left) + d.localX;
    p.y = BaseY(s, p.x) - d.height * rng_.range(0.65f, 1.f);
    p.prevY = p.y;
    p.vx = wind + rng_.range(-22.f, 22.f) * s.scale;
    p.vy = rng_.range(-105.f, -55.f) * s.scale;
    p.snowChunk = d.mass >= mpp && rng_.chance(0.5f);
    p.size = (p.snowChunk ? rng_.range(4.5f, 7.f) : rng_.range(2.5f, 4.f)) * s.scale;
    p.gravity = kDebrisGravity * s.scale;
    p.angle = rng_.range(0.f, 2.f * kPi);
    p.spin = rng_.range(-4.f, 4.f);
    p.snowMass = d.mass * std::max(0.01f, s.pile.step());
    p.sourceStep = s.pile.step();
    p.sourceSurface = s.id;
    p.sourceTop = static_cast<float>(s.rect.top);
    p.layer = 2;
    particles_.push_back(p);
  }
}

void World::collapseSurface(Surface& s) {
  const float top = static_cast<float>(s.rect.top);
  const float left = static_cast<float>(s.rect.left);
  const float step = std::max(1.f, s.pile.step());
  float peak = 0.f;
  for (float lx = 0.f; lx <= s.pile.width(); lx += step)
    peak = std::max(peak, s.pile.heightAt(std::min(lx, s.pile.width())));
  if (peak < 1.0f) {
    s.pile.clear();
    return;
  }
  const float removedVolume = s.pile.volume();
  const size_t firstParticle = particles_.size();
  int spawned = 0;
  for (float lx = 0.f; lx <= s.pile.width(); lx += step) {
    const float h = s.pile.heightAt(std::min(lx, s.pile.width()));
    if (h < 0.6f) continue;
    const int n = std::clamp(static_cast<int>(h / 3.5f), 1, 5);
    for (int k = 0; k < n && static_cast<int>(particles_.size()) < s_.maxParticles; ++k) {
      Particle p;
      p.kind = ParticleKind::Debris;
      p.x = left + lx + rng_.range(-step * 0.5f, step * 0.5f);
      p.y = top - h * rng_.range(0.05f, 1.f);
      p.prevY = p.y;
      p.vy = rng_.range(10.f, 40.f) * s.scale;
      p.vx = rng_.range(-18.f, 18.f) * s.scale;
      p.size = rng_.range(1.4f, 4.2f) * s.scale;
      p.gravity = 220.f * s.scale;
      p.terminalVy = rng_.range(160.f, 280.f) * s.scale;
      p.flutterAmp = rng_.range(6.f, 14.f) * s.scale;
      p.flutterPhase = rng_.range(0.f, 6.28f);
      p.flutterFreq = rng_.range(1.4f, 3.2f);
      p.maxLife = rng_.range(4.f, 7.f);
      p.life = p.maxLife;
      p.colorIndex = static_cast<uint8_t>(spawned % 3);
      particles_.push_back(p);
      ++spawned;
    }
    if (h > 10.f) {
      for (int k = 0; k < 2 && static_cast<int>(particles_.size()) < s_.maxParticles; ++k) {
        Particle c;
        c.kind = ParticleKind::Debris;
        c.x = left + lx + static_cast<float>(k) * 1.6f * s.scale;
        c.y = top - h * rng_.range(0.2f, 0.9f);
        c.prevY = c.y;
        c.vx = rng_.range(-12.f, 12.f) * s.scale;
        c.vy = rng_.range(20.f, 50.f) * s.scale;
        c.size = rng_.range(4.5f, 7.5f) * s.scale;
        c.gravity = 360.f * s.scale;
        c.terminalVy = rng_.range(340.f, 440.f) * s.scale;
        c.flutterAmp = rng_.range(3.f, 7.f) * s.scale;
        c.flutterPhase = rng_.range(0.f, 6.28f);
        c.flutterFreq = rng_.range(0.8f, 1.8f);
        c.maxLife = rng_.range(3.f, 5.f);
        c.life = c.maxLife;
        c.colorIndex = static_cast<uint8_t>((spawned + 1) % 3);
        particles_.push_back(c);
        ++spawned;
      }
    }
  }
  const int particleCount = static_cast<int>(particles_.size() - firstParticle);
  if (removedVolume > 0.f && particleCount > 0) {
    const float per = removedVolume / static_cast<float>(particleCount);
    for (size_t i = firstParticle; i < particles_.size(); ++i) {
      particles_[i].snowMass = per;  // sum == removedVolume, no multiplier
      particles_[i].sourceStep = s.pile.step();
      particles_[i].sourceSurface = s.id;
      particles_[i].sourceTop = top;
    }
  }
  s.pile.clear();
}

void World::applyPendingDents(float dt) {
  for (auto& d : pendingDents_) d.delay -= dt;
  pendingDents_.erase(std::remove_if(pendingDents_.begin(), pendingDents_.end(),
                                     [&](const PendingDent& d) {
                                       if (d.delay > 0.f) return false;
                                       for (auto& [id, s] : surfaces_) {
                                         if (!s.isTaskbar) continue;
                                         const float cx = 0.5f * (d.left + d.right);
                                         const float half = 0.5f * (d.right - d.left);
                                         s.pile.crater(cx - static_cast<float>(s.rect.left), half, d.depth, 0);
                                         debrisTmp_.clear();
                                         for (int k = 0; k < 10; ++k) {
                                           const float t = (k + 0.5f) / 10.f;
                                           debrisTmp_.push_back({static_cast<float>(s.rect.left) + d.left +
                                                                     (d.right - d.left) * t,
                                                                 2.f, 1.2f});
                                         }
                                         spawnDebris(s, debrisTmp_, Vec2(0, 20.f * s.scale), 30.f * s.scale, true);
                                         break;
                                       }
                                       return true;
                                     }),
                      pendingDents_.end());
}

void World::syncSurfaces(const std::vector<WindowInput>& windows, float dt) {
  active_.clear();
  for (auto& [id, s] : surfaces_) s.active = false;

  for (const auto& w : windows) {
    bool eligible = s_.piles && (w.isTaskbar ? s_.taskbarPile : w.holdsSnow) && w.rect.width() >= 40;
    if (!eligible) continue;
    float radius = w.isTaskbar ? 0.f : (s_.cornerRadiusOverride >= 0 ? s_.cornerRadiusOverride * w.scale : w.cornerRadius);
    auto it = surfaces_.find(w.id);
    if (it == surfaces_.end()) {
      Surface s;
      s.id = w.id;
      s.rect = w.rect;
      s.z = w.z;
      s.isTaskbar = w.isTaskbar;
      s.scale = w.scale;
      s.cornerRadius = radius;
      s.pile.reset(static_cast<float>(w.rect.width()), pileParamsFor(s));
      s.scatter.setParams(s_.scatter);
      s.lastSeen = now_;
      if (firstFrame_ && s_.initialDusting > 0.f) {
        // Windows that exist when the app starts get a light dusting at once.
        for (int i = 0; i < s.pile.columns(); ++i) {
          float cap = s.pile.capAt(i);
          float target = cap * s_.initialDusting * (0.75f + 0.5f * rng_.uniform());
          s.pile.deposit(s.pile.columnCenter(i), target);
        }
        for (int k = 0; k < 4; ++k) s.pile.relax(0.05f);
      }
      it = surfaces_.emplace(w.id, std::move(s)).first;
    }
    Surface& s = it->second;
    if (std::fabs(w.scale - s.scale) > 0.01f) {
      float ratio = w.scale / s.scale;
      s.scale = w.scale;
      s.pile.setParams(pileParamsFor(s));
      s.pile.scaleHeights(ratio);
    }
    if (std::fabs(radius - s.cornerRadius) > 0.01f) {
      s.cornerRadius = radius;
      s.pile.setParams(pileParamsFor(s));
    }
    // While the user drags an edge the cached drift is only stretched on the
    // GPU. The heightmap is resampled once, 150 ms after the width stopped
    // changing (or right after MOVESIZEEND plus the same debounce).
    const float targetW = static_cast<float>(w.rect.width());
    const bool wasResizing = s.resizing;
    const float delta = targetW - s.pile.width();
    // A 1-2 px width jitter while moving a window is pointer noise, not a
    // resize; it must not cut the drift or emit spill particles.
    const bool dragJitter = w.dragging && std::fabs(delta) <= 2.f;
    const bool widthChanged = std::fabs(delta) > 0.5f && !dragJitter;
    auto doResize = [&]() {
      const float oldLeft = static_cast<float>(s.rect.left);
      const float oldW = s.pile.width();
      const float cut = std::fabs(targetW - oldW);
      const bool leftSame = std::fabs(static_cast<float>(w.rect.left) - oldLeft) < 0.5f;
      const float spilled = s.pile.resize(oldLeft, oldLeft + oldW, static_cast<float>(w.rect.left),
                                          static_cast<float>(w.rect.right));
      // The cut mass goes straight into carryColumnMass particles below. Do not
      // also queue it in spillAcc: that later emitted a second set of particles
      // from the same snow (double taskbar mass during fast resizes/shakes).
      if (spilled > 0.5f) {
        // Spread the shed snow across the whole cut span, not one narrow spot.
        const int bits = std::clamp(static_cast<int>(spilled / 2.f), 1, 24);
        const float outward = leftSame ? 1.f : -1.f;
        debrisTmp_.clear();
        for (int k = 0; k < bits; ++k) {
          const float t = (static_cast<float>(k) + 0.5f) / static_cast<float>(bits);
          const float lx = leftSame ? targetW + t * std::max(1.f, cut) : -t * std::max(1.f, cut);
          debrisTmp_.push_back({lx, 7.f, spilled / static_cast<float>(bits)});
        }
        spawnDebris(s, debrisTmp_, Vec2(outward * 30.f * s.scale, 36.f * s.scale), 55.f * s.scale, true, true);
      }
    };
    // Trim on every changed pixel: the drift never sticks out past either edge.
    bool resizedNow = false;
    if (widthChanged) {
      doResize();
      resizedNow = true;
      s.resizing = true;
    }
    if (w.moveSize) {
      s.resizing = true;
    } else {
      if (!dragJitter && std::fabs(targetW - s.pile.width()) > 0.5f) {
        doResize();
        resizedNow = true;
      }
      s.resizing = false;
      if (resizedNow || widthChanged || wasResizing) s.resizeDirty = true;
    }
    s.rect = w.rect;
    s.z = w.z;
    s.active = true;
    s.lastSeen = now_;
    s.velocity = w.velocity;
    s.speed = w.velocity.length();
    if (dt > 0.f) {
      const float alpha = 1.f - std::exp(-dt / 0.06f);
      s.smoothedSpeed += (s.speed - s.smoothedSpeed) * alpha;
    }

    computeExposure(s, windows);

    ScatterEvent ev;
    if (w.dragging && !s.isTaskbar) {
      // Keep tracking the regrowth delay while the continuous trail handles the drag.
      s.scatter.update(now_, dt, std::min(s.speed, static_cast<float>(s_.scatter.stillSpeed)), 0);
      const bool anyMove = s.smoothedSpeed > 5.f;
      const bool allowed = s_.scatter.speedOn <= 0.f ? anyMove : s.smoothedSpeed >= s_.scatter.speedOn;
      if (!s.resizing && allowed) blowWindowSnow(s, dt);
    } else {
      if (s.speed > static_cast<float>(s_.scatter.joltMinSpeed)) s.lastFastVel = w.velocity;
      ev = s.scatter.update(now_, dt, s.speed, w.accel);
    }
    if (ev.fraction > 0.f) {
      debrisTmp_.clear();
      float mpp = 2.2f * s.scale * s.scale;
      int maxD = std::min(ev.burst ? 420 : 60, s_.maxParticles - static_cast<int>(particles_.size()));
      const float removed = s.pile.scatter(ev.fraction, mpp, maxD, debrisTmp_);
      if (removed > 0.f) {
        ++s.shakeRevision;
        Vec2 vel = ev.fromJolt ? s.lastFastVel : s.velocity;
        Vec2 baseVel = vel * s_.inherit;
        float spread = (80.f + 0.12f * vel.length()) * s.scale;
        spawnDebris(s, debrisTmp_, baseVel, spread, false, true);
        if (ev.burst) {
          const float meanBefore = (s.pile.mass() + removed) / std::max(1, s.pile.columns());
          s.regrowTarget = std::max(s.regrowTarget, meanBefore);
          float dir = vel.x >= 0 ? -1.f : 1.f;
          s.wobbleVel += dir * std::min(6.f, 1.5f + vel.length() / 600.f);
          ++bursts_;
        }
      }
    }
    active_.push_back(&s);
  }

  // Minimised / hidden / destroyed windows shed their whole drift instead of
  // silently losing it. The taskbar itself is kept (explorer hiccups).
  for (auto it = surfaces_.begin(); it != surfaces_.end();) {
    if (!it->second.active && !it->second.isTaskbar) {
      collapseSurface(it->second);
      it = surfaces_.erase(it);
    } else {
      ++it;
    }
  }

  drawOrder_.clear();
  for (Surface* s : active_) drawOrder_.push_back(s);
  std::sort(drawOrder_.begin(), drawOrder_.end(), [](const Surface* a, const Surface* b) { return a->z > b->z; });
}

void World::windowMinimised(uint64_t id) {
  auto it = surfaces_.find(id);
  if (it == surfaces_.end()) return;
  collapseSurface(it->second);  // s.rect is the last valid visible frame
  surfaces_.erase(it);
}

void World::windowDestroyed(uint64_t id) { windowMinimised(id); }

void World::clearSnow() {
  retainedWindowSnow_.clear();
  for (auto& [id, s] : surfaces_) {
    s.pile.clear();
    s.regrowTarget = 0;
    s.spillAcc = 0;
  }
  particles_.erase(std::remove_if(particles_.begin(), particles_.end(),
                                  [](const Particle& p) { return p.kind == ParticleKind::Debris; }),
                   particles_.end());
  sparkles_.clear();
}

void World::kick(uint64_t surfaceId, float impulse) {
  auto it = surfaces_.find(surfaceId);
  if (it != surfaces_.end()) it->second.wobbleVel += impulse;
}

float World::pressPile(uint64_t surfaceId, float localX, float ballRadius) {
  auto it = surfaces_.find(surfaceId);
  if (it == surfaces_.end()) return 0.f;
  if (!it->second.active || !it->second.pile.width()) return 0.f;
  return it->second.pile.indent(localX, ballRadius);
}

float World::depositPile(uint64_t surfaceId, float localX, float mass) {
  auto it = surfaces_.find(surfaceId);
  if (it == surfaces_.end() || !it->second.pile.width()) return 0.f;
  return it->second.pile.deposit(localX, mass);
}

float World::craterPile(uint64_t surfaceId, float localX, float halfWidth, float depth, int dir) {
  auto it = surfaces_.find(surfaceId);
  if (it == surfaces_.end() || !it->second.pile.width()) return 0.f;
  return it->second.pile.crater(localX, halfWidth, depth, dir);
}

void World::scoopSnowball(SnowballRollState& ball, float from, float to) {
  auto it = surfaces_.find(ball.surface);
  if (it == surfaces_.end() || !it->second.active) return;
  const float radius = ball.radius, minRadius = ball.radius0;
  PileModel& pile = it->second.pile;
  // Carve the whole swept path, not one circle: the ball eats its full width
  // along the way, so rolling back through cleared snow collects nothing.
  const float smooth = 5.f * static_cast<float>(it->second.scale);
  const float dir = to >= from ? 1.f : -1.f;
  const float step = std::max(2.f, minRadius * 0.5f);  // stable grid across passes
  double eatenMass = 0;
  for (float x = from;; x += dir * step) {
    const bool last = (dir > 0.f && x >= to) || (dir < 0.f && x <= to);
    eatenMass += pile.carveBall(last ? to : x, radius, smooth);
    if (last) break;
  }
  ball.collectedVolume += eatenMass;
  ball.sweptVolume += eatenMass * pile.step();
  ball.radius = GrowSnowball(ball.area, static_cast<float>(eatenMass), minRadius);
}

void World::breakSnowball(SnowballRollState& ball, Vec2 impact, Vec2 velocity, uint32_t seed,
                          std::vector<BallDebris>& debris, bool leaveCrater) {
  auto it = surfaces_.find(ball.surface);
  if (leaveCrater && it != surfaces_.end() && it->second.active) {
    auto& s = it->second;
    const double budget = std::min(ball.collectedVolume, ball.sweptVolume / s.pile.step());
    s.pile.impact(impact.x - s.rect.left, std::hypot(velocity.x, velocity.y), budget, s.exposed, ball.radius);
  }
  ball.collectedVolume = ball.sweptVolume = 0;

  Rng rng(seed);
  const int chunks = rng.rangeInt(16, 24), clouds = rng.rangeInt(10, 16);
  const size_t keep = kBallDebrisLimit - chunks - clouds;
  if (debris.size() > keep) debris.erase(debris.begin(), debris.end() - keep);
  // Powder first so the sharper pieces remain visible in front of the cloud.
  for (int i = -clouds; i < chunks; ++i) {
    BallDebris d;
    d.host = ball.surface;
    d.x = impact.x;
    d.y = impact.y - rng.range(4.f, 6.f);
    if (i < 0) {
      d.kind = 2;
      d.r = rng.range(3.f, 8.f);
      d.vx = rng.range(-115.f, 115.f);
      d.vy = rng.range(-155.f, -55.f);
      d.maxLife = rng.range(0.35f, 0.60f);
      d.initialAlpha = rng.range(0.55f, 0.80f);
    } else {
      // Stratify across the fan so even a small burst always reaches both sides.
      const float u = (i + rng.uniform()) / chunks;
      d.vx = 760.f * u - 380.f;
      d.vy = -rng.range(100.f, 340.f);
      d.r = rng.range(1.5f, 4.f);
      d.rot = rng.range(0.f, 2.f * kPi);
      d.vr = (i % 2 ? 1.f : -1.f) * rng.range(4.f, 13.f);
      d.maxLife = rng.range(0.45f, 0.80f);
      d.initialAlpha = rng.range(0.85f, 1.f);
      d.tint = i % 3 ? 0xFFFFFF : 0xDCE9FF;
    }
    d.alpha = d.initialAlpha;
    debris.push_back(d);
  }
}

void World::puff(Vec2 at, int count, float scale) {
  for (int i = 0; i < count && static_cast<int>(particles_.size()) < s_.maxParticles; ++i) {
    Particle p;
    p.kind = ParticleKind::Debris;
    p.x = at.x + rng_.range(-10.f, 10.f) * scale;
    p.y = at.y - rng_.range(0.f, 6.f) * scale;
    p.prevY = p.y;
    p.vx = rng_.range(-140.f, 140.f) * scale;
    p.vy = rng_.range(-260.f, -60.f) * scale;
    p.size = rng_.range(2.f, 4.5f) * scale;
    p.maxLife = p.life = rng_.range(0.7f, 1.3f);
    p.alpha = 0.9f;
    p.layer = 2;
    particles_.push_back(p);
  }
}

void World::spawnFlake(Particle& p, uint16_t monitor, bool anywhere) {
  const MonitorInfo& m = monitors_[monitor];
  p = Particle();
  p.kind = s_.confetti ? ParticleKind::Confetti : ParticleKind::Flake;
  p.monitor = monitor;
  float r = rng_.uniform();
  p.layer = r < 0.40f ? 0 : (r < 0.77f ? 1 : 2);
  p.r1 = rng_.uniform();
  p.r2 = rng_.uniform();
  p.phase = rng_.range(0.f, 2.f * kPi);
  p.sway = rng_.range(0.7f, 1.5f);  // sway angular frequency, rad/s
  p.x = static_cast<float>(m.rect.left) + rng_.uniform() * static_cast<float>(m.rect.width());
  p.y = anywhere ? static_cast<float>(m.rect.top) + rng_.uniform() * static_cast<float>(m.rect.height())
                 : static_cast<float>(m.rect.top) - rng_.range(4.f, 40.f) * m.scale;
  p.prevY = p.y;
  p.alpha = kLayers[p.layer].alpha;
  p.colorIndex = static_cast<uint8_t>(rng_.rangeInt(0, 5));
  p.spin = rng_.range(-4.f, 4.f);
  p.angle = rng_.range(0.f, 2.f * kPi);
}

void World::ensureFlakes() {
  size_t mcount = monitors_.size();
  flakeTarget_.assign(mcount, 0);
  if (s_.snowing || s_.confetti) {
    for (size_t i = 0; i < mcount; ++i) {
      const MonitorInfo& m = monitors_[i];
      float areaDip = (m.rect.width() / m.scale) * (m.rect.height() / m.scale);
      float count = areaDip / 9000.f * (s_.density / 45.f) * s_.intensity;
      if (s_.reducedMotion) count *= 0.5f;
      if (s_.confetti) count *= 0.6f;
      flakeTarget_[i] = std::max(0, static_cast<int>(count));
    }
    int total = 0;
    for (int c : flakeTarget_) total += c;
    int cap = s_.maxParticles * 7 / 10;
    if (total > cap && total > 0)
      for (int& c : flakeTarget_) c = c * cap / total;
  }
  std::vector<int> have(mcount, 0);
  for (auto& p : particles_) {
    if (p.kind == ParticleKind::Debris) continue;
    if (p.monitor >= mcount) {
      p.maxLife = -1;  // mark dead
      continue;
    }
    if (monitorPaused(p.monitor)) continue;  // frozen, kept for the resume
    if (have[p.monitor] >= flakeTarget_[p.monitor]) {
      p.maxLife = -1;
      continue;
    }
    ++have[p.monitor];
  }
  particles_.erase(std::remove_if(particles_.begin(), particles_.end(),
                                  [](const Particle& p) { return p.maxLife < 0; }),
                   particles_.end());
  for (size_t i = 0; i < mcount; ++i) {
    if (monitorPaused(i)) continue;
    // Grow gradually (no sudden wall of snow), except on the very first frame.
    int missing = flakeTarget_[i] - have[i];
    int add = firstFrame_ ? missing : std::min(missing, std::max(4, flakeTarget_[i] / 40));
    for (int k = 0; k < add; ++k) {
      Particle p;
      spawnFlake(p, static_cast<uint16_t>(i), firstFrame_);
      particles_.push_back(p);
    }
  }
}

void World::updateGusts(float dt) {
  (void)dt;
  float base = s_.windSpeed;
  if (!s_.windGusts || s_.reducedMotion) {
    gustEnv_ = 0;
    gustDur_ = 0;
    windNow_ = base;
    return;
  }
  if (gustDur_ <= 0 && now_ >= nextGust_) {
    gustStart_ = now_;
    gustDur_ = rng_.range(3.f, 6.f);
    gustStrength_ = rng_.range(40.f, 110.f);
    gustDir_ = std::fabs(base) > 2.f ? (base > 0 ? 1.f : -1.f) : (rng_.chance(0.5f) ? 1.f : -1.f);
  }
  if (gustDur_ > 0) {
    double u = (now_ - gustStart_) / gustDur_;
    if (u >= 1.0) {
      gustDur_ = 0;
      gustEnv_ = 0;
      nextGust_ = now_ + rng_.range(25.f, 70.f);
    } else {
      float sv = std::sin(kPi * static_cast<float>(u));
      gustEnv_ = sv * sv;
    }
  }
  windNow_ = base + gustDir_ * gustStrength_ * gustEnv_;

  if (gustEnv_ > 0.35f) {
    for (Surface* s : active_) {
      if (s->isTaskbar || s->pile.empty()) continue;
      float w = s->pile.width();
      float x0 = gustDir_ > 0 ? w * 0.88f : 0.f;
      float x1 = gustDir_ > 0 ? w : w * 0.12f;
      debrisTmp_.clear();
      s->pile.removeRange(x0, x1, 0.5f * gustEnv_ * dt, 2.2f * s->scale * s->scale, 12, debrisTmp_);
      if (!debrisTmp_.empty())
        spawnDebris(*s, debrisTmp_, Vec2(gustDir_ * rng_.range(60.f, 160.f) * s->scale, -40.f * s->scale),
                    30.f * s->scale);
    }
  }
}

void World::updateCursor(float dt) {
  if (!cursorValid_ || !cursorPrevValid_ || dt <= 0.f) {
    cursorVel_ = Vec2();
    return;
  }
  Vec2 v = (cursor_ - cursorPrev_) * (1.f / dt);
  cursorVel_ = v;
  const float speed = v.length();

  // A fast cursor is a breeze for the falling flakes: they drift away from the
  // pointer instead of passing straight through it. Works even with reduced
  // motion (weaker), because the user explicitly expects the reaction.
  if (speed > 25.f && !particles_.empty()) {
    const float R = 125.f;
    const float R2 = R * R;
    const float strength = std::min(1.f, (speed - 60.f) / 900.f) * (s_.reducedMotion ? 0.45f : 1.f);
    for (auto& p : particles_) {
      if (p.kind != ParticleKind::Flake) continue;
      const float dx = p.x - cursor_.x, dy = p.y - cursor_.y;
      const float d2 = dx * dx + dy * dy;
      if (d2 > R2 || d2 < 1e-3f) continue;
      const float falloff = 1.f - std::sqrt(d2) / R;
      const float f = falloff * falloff * strength;
      // The user-facing amount scales the whole draught; 0 % means the mouse
      // never touches the falling snow at all.
      const float amount = s_.cursorBreeze;
      if (amount <= 0.001f) continue;
      // Gentle velocity kick per frame (about a third of the old force at
      // 100 %), clamped so a flick can never shoot a flake off the screen.
      const float bx = (v.x * 0.11f + dx * 0.70f - dy * 0.20f) * f * amount;
      const float by = (v.y * 0.11f + dy * 0.70f + dx * 0.20f) * f * amount;
      p.breezeX = clampf(p.breezeX + bx, -260.f, 260.f);
      p.breezeY = clampf(p.breezeY + by, -220.f, 220.f);
    }
  }
  if (s_.reducedMotion) return;

  if (!s_.cursorSweep || !sweepEnabled_) return;
  // Sweep the whole segment travelled this frame, not one circle at the new
  // cursor position. A sample is active only when the 7 px pointer tip really
  // touches that column's snow; flying above the drift does nothing.
  const Vec2 seg = cursor_ - cursorPrev_;
  const float move = seg.length();
  if (move < 0.5f) return;
  const int steps = std::max(1, static_cast<int>(std::ceil(move / 3.f)));
  int budget = 12;
  for (Surface* s : active_) {
    const float scale = s->scale;
    const float radius = 7.f * scale;
    for (int i = 1; i <= steps; ++i) {
      const Vec2 pt = cursorPrev_ + seg * (static_cast<float>(i) / static_cast<float>(steps));
      const float lx = pt.x - static_cast<float>(s->rect.left);
      if (lx < 0.f || lx > s->pile.width()) continue;
      const float h = s->pile.heightAt(lx);
      if (h < 0.75f) continue;
      const float base = BaseY(*s, pt.x);
      // Pointer tip tolerance 2 px: above this band the drift is untouchable.
      if (pt.y < base - h - 2.f * scale || pt.y > base + 2.f * scale) continue;
      const int col = s->pile.columnAt(lx);
      if (col < static_cast<int>(s->exposed.size()) && !s->exposed[static_cast<size_t>(col)]) continue;
      debrisTmp_.clear();
      const float stepLen = move / static_cast<float>(steps);
      // Small per-sample debit proportional to the distance travelled; a fast
      // stroke takes more samples, not one 30-90 % jump per frame.
      const float frac = clampf(0.06f + (stepLen / (2.f * radius)) * 1.00f, 0.06f, 0.30f);
      const int maxDebris = std::min(4, std::max(0, budget));
      const float removed = s->pile.removeRange(lx - radius, lx + radius, frac, 2.2f * scale * scale, maxDebris,
                                                debrisTmp_);
      if (s->swept.size() != static_cast<size_t>(s->pile.columns()))
        s->swept.assign(static_cast<size_t>(s->pile.columns()), 0);
      const int ci0 = std::clamp(s->pile.columnAt(lx - radius), 0, std::max(0, s->pile.columns() - 1));
      const int ci1 = std::clamp(s->pile.columnAt(lx + radius), 0, std::max(0, s->pile.columns() - 1));
      for (int c = ci0; c <= ci1; ++c) s->swept[static_cast<size_t>(c)] = 1;
      s->sweptAny = true;
      if (removed > 0.f && !debrisTmp_.empty() && budget > 0) {
        budget -= static_cast<int>(debrisTmp_.size());
        spawnDebris(*s, debrisTmp_, cursorVel_ * 0.35f + Vec2(0, -80.f * scale), 60.f * scale);
      }
    }
  }
}

bool Snowplow::bladeHits(Vec2 centre, float radius) const {
  if (!swept) return false;
  const float x = std::clamp(centre.x, std::min(bladeFrom, bladeTo) - 3.f * scale,
                                      std::max(bladeFrom, bladeTo) + 3.f * scale);
  const float yy = std::clamp(centre.y, y - 17.f * scale, y);
  const float dx = centre.x - x, dy = centre.y - yy;
  return dx * dx + dy * dy <= radius * radius;
}

void World::emitSnowplowSpray(const Snowplow& plow, int count) {
  const float scale = plow.scale;
  for (int i = 0; i < count && static_cast<int>(particles_.size()) < s_.maxParticles; ++i) {
    Particle p;
    p.kind = ParticleKind::Debris;
    p.x = lerpf(plow.bladeFrom, plow.bladeTo, rng_.uniform()) + 3.f * plow.direction * scale;
    p.y = p.prevY = plow.y - rng_.range(2.f, 6.f) * scale;
    p.vx = plow.direction * rng_.range(55.f, 170.f) * scale;
    p.vy = rng_.range(-180.f, -95.f) * scale;
    p.gravity = 465.f * scale;
    p.size = rng_.range(1.5f, 3.5f) * scale;
    p.maxLife = p.life = rng_.range(0.35f, 0.85f);
    p.layer = 2;
    particles_.push_back(p); // Cosmetic: the removed snow does not fill the lane again.
  }
}

bool World::checkSnowplowSnowman(uint64_t surfaceId, const SnowmanDecor& sm, Vec2 base, float height,
                                 SnowmanRecovery& recovery) {
  const Surface* support = surface(surfaceId);
  if (!support || !support->active || !support->isTaskbar || sm.free || height <= 0.f) return false;
  const auto& plow = support->snowplow;
  const SnowmanParts parts = SnowmanProportions(sm);
  // Test the bottom ball against the swept front of the blade, not the
  // plow body. Keep this same footprint while it regrows for repeat passes.
  const Vec2 centre(base.x, base.y + height * parts.cbY);
  if (!plow.bladeHits(centre, height * parts.rb) || !recovery.hit(now_)) return false;
  const float size = plow.scale;
  const int count = s_.reducedMotion ? 8 : 30;
  for (int i = 0; i < count && static_cast<int>(particles_.size()) < s_.maxParticles; ++i) {
    const bool chunk = i < (s_.reducedMotion ? 3 : 4);
    Particle p;
    p.kind = ParticleKind::Debris;
    p.x = base.x + rng_.range(-0.45f, 0.45f) * height * parts.rb;
    p.y = p.prevY = base.y - rng_.range(0.10f, 0.42f) * height;
    p.vx = plow.direction * rng_.range(65.f, 210.f) * size;
    p.vy = rng_.range(-235.f, -85.f) * size;
    p.gravity = 510.f * size;
    p.snowChunk = chunk;
    p.size = (chunk ? rng_.range(11.f, 16.f) : rng_.range(1.25f, 4.f)) * size;
    if (chunk) {
      const float u = static_cast<float>(i) / 3.f;
      p.vx = plow.direction * lerpf(80.f, 145.f, u) * size;
      p.vy = -lerpf(100.f, 160.f, u) * size;
      p.gravity = 720.f * size;
      p.y = p.prevY = std::min(p.y, plow.y - p.size * 0.5f);
      p.chunkTaskbar = surfaceId;
    }
    p.angle = chunk ? rng_.range(0.f, 2.f * kPi) : 0.f;
    p.spin = chunk ? plow.direction * rng_.range(3.f, 8.f) : 0.f;
    p.maxLife = p.life = chunk ? 1.65f : rng_.range(0.42f, 0.85f);
    p.layer = 2;
    particles_.push_back(p);
  }
  return true;
}

void World::updateSnowplows(float dt) {
  const bool requested = snowplowRequested_;
  if (dt > 0.f) snowplowRequested_ = false;
  for (auto& [id, s] : surfaces_) {
    if (!s.isTaskbar) continue;
    auto& plow = s.snowplow;
    plow.swept = false;
    // Vertical taskbars cannot support a horizontal run along a full-width edge.
    if (!s.active || s.rect.width() <= s.rect.height() || s.rect.width() < 64.f * s.scale) {
      plow.active = false;
      continue;
    }
    const int monitor = MonitorIndexAt(monitors_, s.rect.left + s.rect.width() * 0.5f,
                                      s.rect.top + s.rect.height() * 0.5f);
    if (monitor < 0 || monitorPaused(static_cast<size_t>(monitor)) || dt <= 0.f) continue;
    if (!plow.active && (requested || (s_.autoSnowplow && s_.snowing && now_ >= s.nextAutoPlow &&
        s.pile.params().maxHeight > 1.5f && s.pile.peak() >= 0.8f * s.pile.params().maxHeight))) {
      plow.direction = s.nextAutoPlow == 0 ? 1 : -plow.direction;
      plow.scale = s.scale;
      plow.speed = 160.f * s.scale;
      const float start = plow.direction > 0 ? s.rect.left : s.rect.right;
      plow.x = start - 70.f * s.scale * plow.direction;
      plow.wheelPhase = plow.lightTime = 0;
      plow.active = true;
    }
    if (!plow.active) continue;
    plow.y = static_cast<float>(s.rect.top);
    const float dx = plow.speed * dt * plow.direction;
    plow.bladeFrom = plow.x + 29.f * plow.scale * plow.direction;
    plow.x += dx;
    plow.bladeTo = plow.bladeFrom + dx;
    plow.swept = dt > 0.f;
    plow.wheelPhase = std::fmod(plow.wheelPhase + plow.speed * dt / (7.f * plow.scale), 2.f * kPi);
    plow.lightTime += dt;
    const float left = std::min(plow.bladeFrom, plow.bladeTo) - s.rect.left - 3.f * plow.scale;
    const float right = std::max(plow.bladeFrom, plow.bladeTo) - s.rect.left + 3.f * plow.scale;
    const int high = s.pile.plowRange(left, right, 1.5f, 3.f);
    if (high > 0) emitSnowplowSpray(plow, std::min(s_.reducedMotion ? 2 : 10, 2 * high));
    if ((plow.direction > 0 && plow.x >= s.rect.right + 70.f * plow.scale) ||
        (plow.direction < 0 && plow.x <= s.rect.left - 70.f * plow.scale)) {
      plow.active = false;
      s.nextAutoPlow = now_ + 45.0;
    }
  }
}

void World::updatePiles(float dt) {
  for (Surface* s : active_) {
    if (s->resizing) continue;  // frozen profile: zero CPU work during a drag
    const std::vector<uint8_t>* frozen = s->sweptAny ? &s->swept : nullptr;
    float spilled = s->pile.relax(dt, frozen);
    s->spillAcc += spilled;
    float mpp = 2.2f * s->scale * s->scale;
    if (s->spillAcc >= mpp) {
      // Snow sliding off the ends of the edge falls down as small clumps.
      int count = std::min(6, static_cast<int>(s->spillAcc / mpp));
      s->spillAcc -= count * mpp;
      debrisTmp_.clear();
      for (int k = 0; k < count; ++k) {
        bool left = rng_.chance(0.5f);
        debrisTmp_.push_back({left ? s->pile.step() * 0.5f : s->pile.width() - s->pile.step() * 0.5f,
                              s->pile.step(), mpp});
      }
      spawnDebris(*s, debrisTmp_, Vec2(0, 30.f * s->scale), 25.f * s->scale);
    }
    if (s->spillAcc > 50.f * mpp) s->spillAcc = 0;

    if ((s_.snowing) && s->scatter.canGrow(now_)) {
      float cap = s->pile.params().maxHeight;
      float rate = 0.035f * s->scale * s_.growth * s_.intensity;
      float mean = s->pile.mass() / static_cast<float>(std::max(1, s->pile.columns()));
      float target = std::max(s->regrowTarget, 0.3f * cap);
      float boost = 1.f;
      if (s->regrowTarget > 0.f) {
        if (mean < target) boost = 1.f + 6.f * (1.f - mean / target);
        else s->regrowTarget = 0.f;
      }
      s->pile.settle(rate * boost, dt, &s->exposed, frozen);
    }
    if (s_.melt) s->pile.melt(0.02f * s->scale, dt);

    // Snowman wobble: damped spring.
    float k = 60.f, c = 7.f;
    s->wobbleVel += (-k * s->wobble - c * s->wobbleVel) * dt;
    s->wobble += s->wobbleVel * dt;
    s->wobble = clampf(s->wobble, -0.6f, 0.6f);
  }
}

void World::retainWindowSnow(float x, float y, float mass) {
  if (mass <= 0.f) return;
  const MonitorInfo* nearest = nullptr;
  float distance = 0.f;
  for (const auto& m : monitors_) {
    const float dx = x - std::clamp(x, static_cast<float>(m.rect.left), static_cast<float>(m.rect.right));
    const float dy = y - std::clamp(y, static_cast<float>(m.rect.top), static_cast<float>(m.rect.bottom));
    const float d = dx * dx + dy * dy;
    if (!nearest || d < distance) {
      nearest = &m;
      distance = d;
    }
  }
  auto& pending = retainedWindowSnow_[nearest ? nearest->id : std::string{}];
  pending.point = pending.point + (Vec2(x, y) - pending.point) * (mass / (pending.mass + mass));
  pending.mass += mass;
}

void World::settleRetainedWindowSnow() {
  for (auto it = retainedWindowSnow_.begin(); it != retainedWindowSnow_.end();) {
    auto& pending = it->second;
    Surface* nearest = nullptr;
    float distance = 0.f;
    for (Surface* s : active_) {
      if (!s->isTaskbar || s->resizing) continue;
      const float x = std::clamp(pending.point.x, static_cast<float>(s->rect.left), static_cast<float>(s->rect.right));
      const float dx = pending.point.x - x;
      const float dy = pending.point.y - s->rect.top;
      const float d = dx * dx + dy * dy;
      if (!nearest || d < distance) {
        nearest = s;
        distance = d;
      }
    }
    if (nearest) {
      const auto& pile = nearest->pile;
      // Use the nearest interior landing point when the arc missed the span.
      const float margin = std::min(pile.width() * 0.5f, 2.5f * pile.step());
      const float lx = std::clamp(pending.point.x - nearest->rect.left, margin, pile.width() - margin);
      pending.mass = nearest->pile.depositAvailable(lx, pending.mass, nearest->exposed);
    }
    if (pending.mass <= 0.f) it = retainedWindowSnow_.erase(it);
    else ++it;
  }
}

void World::updateWindowSnow(Particle& p, float dt, float desktopBottom) {
  if (p.settleT >= 0.f) {
    p.settleT += dt;
    p.y += 12.f * dt;
    p.alpha = std::max(0.f, 1.f - p.settleT / 0.12f);
    if (p.settleT >= 0.12f) p.maxLife = -1.f;
    return;
  }
  if (dt <= 0.f) return;
  // A flake blown past the left/right edge of every monitor disappears; it is
  // never teleported back into a taskbar pile.
  float minLeft = 1e9f, maxRight = -1e9f;
  for (const auto& m : monitors_) {
    minLeft = std::min(minLeft, static_cast<float>(m.rect.left));
    maxRight = std::max(maxRight, static_cast<float>(m.rect.right));
  }
  if (p.x < minLeft - 2.f || p.x > maxRight + 2.f) {
    p.maxLife = -1.f;
    return;
  }

  const auto xAt = [&](float t) { return p.x + p.vx * t; };
  const auto yAt = [&](float t) { return p.y + (p.vy + 0.5f * p.gravity * t) * t; };
  const float descent = std::max(0.f, -p.vy / p.gravity);
  float hitAt = dt;
  Surface* landing = nullptr;
  for (Surface* s : active_) {
    if (s->id == p.sourceSurface || s->rect.top <= p.sourceTop || s->resizing || descent > hitAt) continue;
    float from = descent, to = hitAt;
    const float left = static_cast<float>(s->rect.left);
    const float right = static_cast<float>(s->rect.right);
    if (p.vx == 0.f) {
      if (p.x < left || p.x >= right) continue;
    } else {
      const float a = (left - p.x) / p.vx;
      const float b = (right - p.x) / p.vx;
      from = std::max(from, std::min(a, b));
      to = std::min(to, std::max(a, b));
    }
    if (from > to || yAt(to) < s->rect.top - s->pile.params().maxHeight) continue;
    const auto separation = [&](float t) {
      return yAt(t) - SurfaceY(*s, std::clamp(xAt(t), left, right));
    };
    if (separation(from) > 0.f) continue;  // entered the window from the side
    const auto segments = std::max(1, static_cast<int>(std::ceil(std::fabs(p.vx) * (to - from) / s->pile.step())));
    const float step = (to - from) / segments;
    int segment = 1;
    while (segment <= segments && separation(from + step * segment) < 0.f) ++segment;
    if (segment > segments) continue;
    // Refine the first descending crossing, including at a narrow ledge.
    to = from + step * segment;
    from = to - step;
    while (to - from > 0.0001f) {
      const float mid = (from + to) * 0.5f;
      if (separation(mid) < 0.f) from = mid;
      else to = mid;
    }
    const int col = s->pile.columnAt(xAt(to) - left);
    if (col < static_cast<int>(s->exposed.size()) && !s->exposed[col]) continue;
    if (!landing || to < hitAt) {
      hitAt = to;
      landing = s;
    }
  }

  p.prevY = p.y;
  const float y = yAt(hitAt);
  p.x = xAt(hitAt);
  p.y = y;
  p.vy += p.gravity * hitAt;
  p.angle += p.spin * hitAt;
  if (landing) {
    p.y = SurfaceY(*landing, p.x) - 1.f;
    p.settleT = 0.f;
    // p.snowMass is volume (height * columnStep); convert before the height map.
    // Strictly local landing: the volume goes into the 1-2 columns under the
    // impact point. Overflow at the cap is dropped, never smeared across the edge.
    landing->pile.depositVolume(p.x - landing->rect.left, p.snowMass, &landing->exposed);
    p.snowMass = 0.f;
  } else if (p.y >= desktopBottom) {
    // Past the desktop edge: keep the volume for a later landing, converted
    // back to the height units used by the retained queue.
    retainWindowSnow(p.x, p.y, p.snowMass / std::max(0.01f, p.sourceStep));
    p.maxLife = -1.f;
  }
}

void World::emitChunkDust(const Particle& chunk) {
  const float scale = chunk.gravity / 720.f;
  for (int i = 0, n = s_.reducedMotion ? 3 : 7; i < n && static_cast<int>(particles_.size()) < s_.maxParticles; ++i) {
    Particle dust;
    dust.kind = ParticleKind::Debris;
    dust.x = chunk.x + rng_.range(-2.5f, 2.5f) * scale;
    dust.y = dust.prevY = chunk.y;
    dust.vx = chunk.vx * 0.45f + rng_.range(-28.f, 28.f) * scale;
    dust.vy = rng_.range(-65.f, -24.f) * scale;
    dust.gravity = 440.f * scale;
    dust.size = rng_.range(1.5f, 3.2f) * scale;
    dust.maxLife = dust.life = rng_.range(0.24f, 0.48f);
    dust.debrisAlpha = dust.alpha = 0.8f;
    dust.layer = 2;
    particles_.push_back(dust);
  }
}

void World::updateParticles(float dt) {
  brokenChunks_.clear();
  float bottomAll = -1e9f;
  for (const auto& m : monitors_) bottomAll = std::max(bottomAll, static_cast<float>(m.rect.bottom));
  const float t = static_cast<float>(now_);
  for (auto& p : particles_) {
    if (p.kind == ParticleKind::Debris) {
      if (p.sourceSurface) {
        updateWindowSnow(p, dt, bottomAll);
        continue;
      }
      p.life -= dt;
      if (p.life <= 0.f) {
        p.maxLife = -1;
        continue;
      }
      {
        float minLeft = 1e9f, maxRight = -1e9f;
        for (const auto& m : monitors_) {
          minLeft = std::min(minLeft, static_cast<float>(m.rect.left));
          maxRight = std::max(maxRight, static_cast<float>(m.rect.right));
        }
        if (p.x < minLeft - 2.f || p.x > maxRight + 2.f) {
          p.maxLife = -1;
          continue;
        }
      }
      int mi = MonitorIndexAt(monitors_, p.x, p.y);
      float scale = mi >= 0 ? monitors_[static_cast<size_t>(mi)].scale : 1.f;
      if (p.settleT >= 0.f) {
        p.settleT += dt;  // 0.12 s absorb: sink 2-3 px, alpha -> 0
        p.y += 12.f * dt;
        p.alpha = std::max(0.f, 1.f - p.settleT / 0.12f);
        if (p.settleT >= 0.12f) p.maxLife = -1;
        continue;
      }
      if (p.snowChunk) p.angle += p.spin * dt;
      p.vy += (p.gravity > 0.f ? p.gravity : kDebrisGravity * scale) * dt;
      if (p.terminalVy > 0.f) p.vy = std::min(p.vy, p.terminalVy);
      float drag = std::max(0.f, 1.f - 0.9f * dt);
      p.vx *= drag;
      p.x += p.vx * dt;
      if (p.flutterAmp > 0.f) p.x += std::sin(t * p.flutterFreq + p.flutterPhase) * p.flutterAmp * dt;
      p.prevY = p.y;
      p.y += p.vy * dt;
      if (p.chunkTaskbar) {
        // Bounce from the solid taskbar without refilling its snow drift.
        const Surface* taskbar = surface(p.chunkTaskbar);
        if (taskbar && taskbar->active && p.x >= taskbar->rect.left && p.x < taskbar->rect.right) {
          const float floor = static_cast<float>(taskbar->rect.top) - p.size * 0.5f;
          if (p.y >= floor && p.vy >= 0.f) {
            p.y = floor;
            if (p.chunkBounces >= 2 || p.vy < p.gravity * 0.025f) {
              brokenChunks_.push_back(p);
              p.maxLife = -1;
              continue;
            }
            ++p.chunkBounces;
            p.vx *= 0.62f;
            p.vy *= -0.44f;
            p.spin *= 0.72f;
          }
        }
      } else {
        bool absorbed = false;
        for (auto& [sid, sf] : surfaces_) {
          if (sf.resizing || sf.pile.width() <= 0.f) continue;
          if (p.x < static_cast<float>(sf.rect.left) || p.x >= static_cast<float>(sf.rect.right)) continue;
          const float sy = SurfaceY(sf, p.x);
          if (p.prevY <= sy && p.y >= sy) {
            const float lx = std::clamp(p.x - static_cast<float>(sf.rect.left), 0.f, sf.pile.width());
            // Only tracked snow volume is deposited; untracked debris adds nothing.
            if (p.snowMass > 0.f) sf.pile.depositVolume(lx, p.snowMass, &sf.exposed);
            p.y = sy - 1.f;
            p.settleT = 0.f;
            p.alpha = p.debrisAlpha;
            absorbed = true;
            break;
          }
        }
        if (absorbed) continue;
      }
      float lifeFrac = p.life / p.maxLife;
      p.alpha = p.debrisAlpha * std::min(1.f, lifeFrac / 0.4f);
      if (p.y > bottomAll + 60.f) p.maxLife = -1;
      continue;
    }
    if (p.monitor >= monitors_.size()) {
      p.maxLife = -1;
      continue;
    }
    if (monitorPaused(p.monitor)) continue;
    const MonitorInfo& m = monitors_[p.monitor];
    const LayerSpec& L = kLayers[p.layer];
    float scale = m.scale;
    float speedMul = s_.reducedMotion ? 0.6f : 1.f;
    float swayAmp = s_.reducedMotion ? 0.f : s_.sway * 0.6f * L.sway * scale;
    float vy = s_.fallSpeed * L.speed * (0.75f + 0.5f * p.r2) * scale * speedMul;
    if (p.kind == ParticleKind::Confetti) vy *= 0.8f;
    float vx = windNow_ * L.wind * scale + std::sin(t * p.sway + p.phase) * swayAmp;
    // A cursor draught is a persistent offset on top of the wind, fading out.
    const float breezeDecay = std::exp(-2.2f * dt);
    p.breezeX *= breezeDecay;
    p.breezeY *= breezeDecay;
    p.vx = vx + p.breezeX;
    p.vy = vy + p.breezeY;
    p.size = lerpf(s_.flakeMin, s_.flakeMax, p.r1) * L.size * scale;
    p.prevY = p.y;
    // Move with the full velocity: the cursor draught (breezeX/Y) must actually
    // push the flake, not just sit in the velocity field.
    p.x += p.vx * dt;
    p.y += p.vy * dt;
    if (p.kind == ParticleKind::Confetti) p.angle += p.spin * dt;

    if (p.kind == ParticleKind::Flake && s_.piles && p.layer >= 1) {
      bool landed = false;
      for (Surface* s : active_) {
        if (s->resizing) continue;  // frozen drift: no height changes mid-drag
        if (p.x < s->rect.left || p.x >= s->rect.right) continue;
        float sy = SurfaceY(*s, p.x);
        if (p.prevY <= sy && p.y >= sy) {
          int col = s->pile.columnAt(p.x - static_cast<float>(s->rect.left));
          if (col < static_cast<int>(s->exposed.size()) && !s->exposed[static_cast<size_t>(col)]) continue;
          if (s->scatter.detached()) continue;  // a flying pile does not catch flakes
          // Sky flakes use a linear size law: 3 px -> 3.3 height px, 16 px ->
          // 10.45 px (3.16x), instead of the old exploding sizeDip^2 (46 px at 16).
          // Shed debris keeps its exact p.snowMass path above and never uses this.
          const float sizeDip = p.size / scale;
          const float flakeMass = (0.55f * sizeDip + 1.65f) * scale * s_.growth;
          s->pile.deposit(p.x - static_cast<float>(s->rect.left), flakeMass, &s->exposed);
          landed = true;
          break;
        }
      }
      if (landed) {
        spawnFlake(p, p.monitor, false);
        continue;
      }
    }
    if (p.y > static_cast<float>(m.rect.bottom) + 20.f * scale) {
      spawnFlake(p, p.monitor, false);
      continue;
    }
    float left = static_cast<float>(m.rect.left), right = static_cast<float>(m.rect.right);
    if (p.x < left - 30.f * scale) p.x = right + 20.f * scale;
    else if (p.x > right + 30.f * scale) p.x = left - 20.f * scale;
  }
  particles_.erase(std::remove_if(particles_.begin(), particles_.end(),
                                  [](const Particle& p) { return p.maxLife < 0; }),
                   particles_.end());
  // Spawning while iterating particles_ could invalidate its references.
  for (const auto& chunk : brokenChunks_) emitChunkDust(chunk);
}

void World::updateSparkles() {
  sparkles_.erase(std::remove_if(sparkles_.begin(), sparkles_.end(),
                                 [&](const Sparkle& s) { return now_ - s.t0 > s.dur; }),
                  sparkles_.end());
  if (!s_.sparkle || s_.reducedMotion) {
    sparkles_.clear();
    return;
  }
  // At most ~2.5 new glints per second in total, each fading in and out over
  // ~1 s: far below the 3 flashes/s photosensitivity limit.
  if (now_ >= nextSparkle_ && !active_.empty() && sparkles_.size() < 8) {
    nextSparkle_ = now_ + rng_.range(0.4f, 1.2f);
    Surface* s = active_[static_cast<size_t>(rng_.rangeInt(0, static_cast<int>(active_.size()) - 1))];
    if (!s->pile.empty()) {
      int col = rng_.rangeInt(0, s->pile.columns() - 1);
      if (s->pile.height(col) > 3.f * s->scale &&
          (col >= static_cast<int>(s->exposed.size()) || s->exposed[static_cast<size_t>(col)])) {
        Sparkle sp;
        sp.surface = s->id;
        sp.localX = s->pile.columnCenter(col);
        sp.size = rng_.range(3.f, 6.f) * s->scale;
        sp.t0 = now_;
        sp.dur = rng_.range(0.9f, 1.4f);
        sparkles_.push_back(sp);
      }
    }
  }
  for (auto& sp : sparkles_) {
    auto it = surfaces_.find(sp.surface);
    if (it == surfaces_.end()) {
      sp.dur = 0;
      continue;
    }
    const Surface& s = it->second;
    sp.x = static_cast<float>(s.rect.left) + sp.localX;
    sp.y = SurfaceY(s, sp.x) + 1.f * s.scale;
  }
}

void World::update(double now, float dt, const std::vector<WindowInput>& windows) {
  now_ = now;
  dt = clampf(dt, 0.f, 0.1f);
  if (monitors_.empty()) return;
  syncSurfaces(windows, dt);
  for (Surface* s : active_) {
    if (!s->sweptAny) continue;
    if (s->swept.size() != static_cast<size_t>(s->pile.columns()))
      s->swept.assign(static_cast<size_t>(s->pile.columns()), 0);
    else
      std::fill(s->swept.begin(), s->swept.end(), 0);
    s->sweptAny = false;
  }
  updateGusts(dt);
  updateCursor(dt);
  updatePiles(dt);
  ensureFlakes();
  updateParticles(dt);
  settleRetainedWindowSnow();
  applyPendingDents(dt);
  updateSnowplows(dt);
  updateSparkles();
  firstFrame_ = false;
}

WorldStats World::stats() const {
  WorldStats st;
  st.surfaces = static_cast<int>(surfaces_.size());
  st.activeSurfaces = static_cast<int>(active_.size());
  for (const auto& p : particles_) {
    if (p.kind == ParticleKind::Debris) ++st.debris;
    else ++st.flakes;
  }
  for (const auto& [id, s] : surfaces_) st.totalMass += s.pile.mass();
  st.bursts = bursts_;
  return st;
}

}  // namespace snow
