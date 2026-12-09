#include "pile.h"

#include <algorithm>
#include <cmath>

#include "geom.h"

namespace snow {

namespace {
constexpr float kDepositKernel[] = {0.1f, 0.2f, 0.4f, 0.2f, 0.1f};
}

void PileModel::reset(float width, const PileParams& p) {
  p_ = p;
  if (p_.columnStep < 1.f) p_.columnStep = 1.f;
  width_ = std::max(0.f, width);
  int n = std::max(1, static_cast<int>(std::ceil(width_ / p_.columnStep)));
  h_.assign(static_cast<size_t>(n), 0.f);
  ++version_;
}

void PileModel::setParams(const PileParams& p) {
  float oldStep = p_.columnStep;
  p_ = p;
  if (p_.columnStep < 1.f) p_.columnStep = 1.f;
  if (std::fabs(oldStep - p_.columnStep) > 1e-3f && !h_.empty()) {
    std::vector<float> old = h_;
    int n = std::max(1, static_cast<int>(std::ceil(width_ / p_.columnStep)));
    h_.assign(static_cast<size_t>(n), 0.f);
    int on = static_cast<int>(old.size());
    for (int i = 0; i < n; ++i) {
      float src = ((i + 0.5f) * p_.columnStep) / oldStep - 0.5f;
      int i0 = static_cast<int>(std::floor(src));
      float t = src - static_cast<float>(i0);
      int a = std::clamp(i0, 0, on - 1), b = std::clamp(i0 + 1, 0, on - 1);
      h_[static_cast<size_t>(i)] = old[static_cast<size_t>(a)] * (1.f - t) + old[static_cast<size_t>(b)] * t;
    }
  }
  // Lowering the "pile height" slider must shrink what is already lying on the
  // windows/taskbar, not just future snowfall.
  if (p_.maxHeight > 0.f) {
    for (float& v : h_)
      if (v > p_.maxHeight) v = p_.maxHeight;
  }
  recap();
  ++version_;
}

int PileModel::columnAt(float localX) const {
  int i = static_cast<int>(std::floor(localX / p_.columnStep));
  return std::clamp(i, 0, columns() - 1);
}

float PileModel::heightAt(float localX) const {
  if (h_.empty() || localX < 0.f || localX > width_) return 0.f;
  float u = localX / p_.columnStep - 0.5f;
  int i0 = static_cast<int>(std::floor(u));
  float t = u - static_cast<float>(i0);
  int n = columns();
  float a = h_[static_cast<size_t>(std::clamp(i0, 0, n - 1))];
  float b = h_[static_cast<size_t>(std::clamp(i0 + 1, 0, n - 1))];
  return a * (1.f - t) + b * t;
}

float PileModel::capAt(int i) const {
  float cap = p_.maxHeight;
  if (p_.cornerRadius > 0.f) {
    float c = columnCenter(i);
    float dx = std::min(c, width_ - c);
    if (dx < p_.cornerRadius) cap *= 0.25f + 0.75f * smoothstep(0.f, p_.cornerRadius, dx);
  }
  return std::max(0.f, cap);
}

float PileModel::mass() const {
  float m = 0;
  for (float v : h_) m += v;
  return m;
}

float PileModel::volume() const { return mass() * p_.columnStep; }

float PileModel::peak() const {
  float m = 0;
  for (float v : h_) m = std::max(m, v);
  return m;
}

float PileModel::deposit(float localX, float massIn, const std::vector<uint8_t>* exposed) {
  if (h_.empty() || massIn <= 0.f) return massIn;
  int c = columnAt(localX);
  int n = columns();
  float overflow = 0.f;
  for (int k = -2; k <= 2; ++k) {
    float part = massIn * kDepositKernel[k + 2];
    int i = c + k;
    if (i < 0 || i >= n || (exposed && i < static_cast<int>(exposed->size()) && !(*exposed)[static_cast<size_t>(i)])) {
      overflow += part;
      continue;
    }
    float cap = capAt(i);
    float& h = h_[static_cast<size_t>(i)];
    float next = h + part;
    if (next > cap) {
      overflow += next - cap;
      next = cap;
    }
    h = std::max(h, next);
  }
  ++version_;
  return overflow;
}

float PileModel::depositVolume(float localX, float volume, const std::vector<uint8_t>* exposed) {
  if (p_.columnStep <= 0.f) return volume;
  return deposit(localX, volume / p_.columnStep, exposed) * p_.columnStep;
}

float PileModel::depositAvailable(float localX, float mass, const std::vector<uint8_t>& exposed) {
  if (h_.empty() || mass <= 0.f) return mass;
  const int c = columnAt(localX);
  bool changed = false;
  auto add = [&](int i, float amount) {
    if (i < 0 || i >= columns() ||
        (i < static_cast<int>(exposed.size()) && !exposed[static_cast<size_t>(i)])) return 0.f;
    float& height = h_[i];
    const float next = std::clamp(height + amount, height, std::max(height, capAt(i)));
    const float placed = next - height;
    height = next;
    changed = changed || placed > 0.f;
    return placed;
  };
  float remaining = mass;
  for (int k = -2; k <= 2; ++k)
    remaining = std::max(0.f, remaining - add(c + k, std::min(remaining, mass * kDepositKernel[k + 2])));
  // No global fallback: a landing packet can only fill the 1-2 columns under
  // the impact. Overflow at their caps is returned, never smeared across the edge.
  if (changed) ++version_;
  return remaining;
}

float PileModel::settle(float heightPerSecond, float dt, const std::vector<uint8_t>* exposed,
                        const std::vector<uint8_t>* frozen) {
  if (h_.empty() || heightPerSecond <= 0.f || dt <= 0.f) return 0.f;
  float add = heightPerSecond * dt, added = 0.f;
  int n = columns();
  for (int i = 0; i < n; ++i) {
    if (exposed && i < static_cast<int>(exposed->size()) && !(*exposed)[static_cast<size_t>(i)]) continue;
    if (frozen && i < static_cast<int>(frozen->size()) && (*frozen)[static_cast<size_t>(i)]) continue;
    float cap = capAt(i);
    float& h = h_[static_cast<size_t>(i)];
    if (h >= cap) continue;
    float next = std::min(cap, h + add);
    added += next - h;
    h = next;
  }
  if (added > 0.f) ++version_;
  return added;
}

void PileModel::clampHeightsToCaps() {
  if (h_.empty()) return;
  bool changed = false;
  for (int i = 0; i < columns(); ++i) {
    float& h = h_[static_cast<size_t>(i)];
    const float cap = capAt(i);
    if (h > cap) {
      h = cap;
      changed = true;
    }
  }
  if (changed) {
    recap();
    ++version_;
  }
}

float PileModel::relax(float dt, const std::vector<uint8_t>* frozen) {
  int n = columns();
  if (n == 0 || dt <= 0.f) return 0.f;
  const float k = std::min(1.f, p_.relaxRate * dt);
  const float maxDiff = p_.maxSlope * p_.columnStep;
  float spilled = 0.f, maxDelta = 0.f;

  tmp_ = h_;
  for (int pass = 0; pass < 2; ++pass) {
    if (pass == 0) {
      for (int i = 0; i + 1 < n; ++i) {
        if (frozen && i + 1 < static_cast<int>(frozen->size()) &&
            ((*frozen)[static_cast<size_t>(i)] || (*frozen)[static_cast<size_t>(i + 1)]))
          continue;
        float& a = h_[static_cast<size_t>(i)];
        float& b = h_[static_cast<size_t>(i + 1)];
        float d = a - b;
        if (d > maxDiff) {
          float t = 0.5f * (d - maxDiff) * k;
          a -= t;
          b += t;
        } else if (d < -maxDiff) {
          float t = 0.5f * (-d - maxDiff) * k;
          b -= t;
          a += t;
        }
      }
    } else {
      for (int i = n - 2; i >= 0; --i) {
        if (frozen && i + 1 < static_cast<int>(frozen->size()) &&
            ((*frozen)[static_cast<size_t>(i)] || (*frozen)[static_cast<size_t>(i + 1)]))
          continue;
        float& a = h_[static_cast<size_t>(i)];
        float& b = h_[static_cast<size_t>(i + 1)];
        float d = a - b;
        if (d > maxDiff) {
          float t = 0.5f * (d - maxDiff) * k;
          a -= t;
          b += t;
        } else if (d < -maxDiff) {
          float t = 0.5f * (-d - maxDiff) * k;
          b -= t;
          a += t;
        }
      }
    }
    // Open ends: virtual empty neighbours, so snow slides off the edges.
    float& first = h_.front();
    if (first > maxDiff && !(frozen && !frozen->empty() && (*frozen)[0])) {
      float t = (first - maxDiff) * k * 0.5f;
      first -= t;
      spilled += t;
    }
    float& last = h_.back();
    if (last > maxDiff && !(frozen && n > 0 && n - 1 < static_cast<int>(frozen->size()) &&
                            (*frozen)[static_cast<size_t>(n - 1)])) {
      float t = (last - maxDiff) * k * 0.5f;
      last -= t;
      spilled += t;
    }
  }

  // Gentle diffusion with reflecting boundaries (mass conserving).
  if (p_.diffusion > 0.f && n > 2) {
    float alpha = std::clamp(p_.diffusion * dt / (p_.columnStep * p_.columnStep), 0.f, 0.2f);
    std::vector<float> src = h_;
    for (int i = 0; i < n; ++i) {
      if (frozen && i < static_cast<int>(frozen->size()) && (*frozen)[static_cast<size_t>(i)]) continue;
      float c = src[static_cast<size_t>(i)];
      float l = i > 0 ? src[static_cast<size_t>(i - 1)] : c;
      float r = i + 1 < n ? src[static_cast<size_t>(i + 1)] : c;
      h_[static_cast<size_t>(i)] = c + alpha * (l - 2.f * c + r);
    }
  }

  for (int i = 0; i < n; ++i) {
    float& h = h_[static_cast<size_t>(i)];
    if (h < 0.f) h = 0.f;
    float cap = capAt(i);
    if (h > cap) {
      spilled += h - cap;
      h = cap;
    }
    maxDelta = std::max(maxDelta, std::fabs(h - tmp_[static_cast<size_t>(i)]));
  }
  if (maxDelta > 0.01f) ++version_;
  return spilled;
}

float PileModel::resize(float oldLeft, float oldRight, float newLeft, float newRight) {
  float newW = newRight - newLeft;
  if (newW <= 0.f) {
    float m = mass();
    width_ = 0.f;
    h_.assign(1, 0.f);
    ++version_;
    return m;
  }
  int n = columns();
  int nNew = std::max(1, static_cast<int>(std::ceil(newW / p_.columnStep)));
  bool leftSame = std::fabs(newLeft - oldLeft) < 0.5f;
  bool rightSame = std::fabs(newRight - oldRight) < 0.5f;
  // Sub-pixel drags only move the span; no resample and no geometry rebuild.
  if (nNew == n && std::fabs(newW - width_) < 1.0f) {
    width_ = newW;
    return 0.f;
  }
  // The scratch buffer is reused across resizes: dragging an edge must not
  // allocate a fresh heightmap on every mouse move.
  tmp_.assign(static_cast<size_t>(nNew), 0.f);
  std::vector<float>& next = tmp_;
  float spilled = 0.f;
  if (leftSame) {
    for (int i = 0; i < n; ++i) {
      if (i < nNew) next[static_cast<size_t>(i)] = h_[static_cast<size_t>(i)];
      else spilled += h_[static_cast<size_t>(i)];
    }
  } else if (rightSame) {
    for (int k = 0; k < n; ++k) {
      int io = n - 1 - k, in = nNew - 1 - k;
      if (in >= 0) next[static_cast<size_t>(in)] = h_[static_cast<size_t>(io)];
      else spilled += h_[static_cast<size_t>(io)];
    }
  } else {
    // Both ends moved (maximise/restore, snap, DPI change): stretch the profile.
    for (int i = 0; i < nNew; ++i) {
      float src = ((i + 0.5f) / static_cast<float>(nNew)) * static_cast<float>(n) - 0.5f;
      int i0 = static_cast<int>(std::floor(src));
      float t = src - static_cast<float>(i0);
      int a = std::clamp(i0, 0, n - 1), b = std::clamp(i0 + 1, 0, n - 1);
      next[static_cast<size_t>(i)] = h_[static_cast<size_t>(a)] * (1.f - t) + h_[static_cast<size_t>(b)] * t;
    }
  }
  h_.swap(next);
  width_ = newW;
  for (int i = 0; i < nNew; ++i) {
    float cap = capAt(i);
    float& h = h_[static_cast<size_t>(i)];
    if (h > cap) {
      spilled += h - cap;
      h = cap;
    }
  }
  ++version_;
  return spilled;
}

void PileModel::scaleHeights(float s) {
  if (s <= 0.f) return;
  for (float& h : h_) h *= s;
  recap();
  clampHeightsToCaps();
  ++version_;
}

static float removeColumns(std::vector<float>& h, int i0, int i1, float fraction, float centre, float half,
                           float step, float massPerParticle, int maxDebris, std::vector<PileDebris>& out) {
  // First pass: total removal so that particle mass is uniform and the debris
  // count is proportional to the removed mass.
  auto weightAt = [&](int i) {
    if (half <= 0.f) return fraction;
    float c = (i + 0.5f) * step;
    float d = std::fabs(c - centre) / half;
    return d >= 1.f ? 0.f : fraction * (1.f - d * d);
  };
  float total = 0.f;
  for (int i = i0; i < i1; ++i) total += h[static_cast<size_t>(i)] * weightAt(i);
  if (total <= 1e-5f) return 0.f;
  int count = massPerParticle > 0.f ? static_cast<int>(std::floor(total / massPerParticle)) : 0;
  if (count == 0 && massPerParticle > 0.f && total >= 0.35f * massPerParticle) count = 1;
  count = std::min(count, std::max(0, maxDebris));
  float per = count > 0 ? total / static_cast<float>(count) : 0.f;
  float acc = 0.f, removed = 0.f;
  int emitted = 0;
  int lastWithSnow = i0;
  float lastHeight = 0.f;
  for (int i = i0; i < i1; ++i) {
    float before = h[static_cast<size_t>(i)];
    float r = before * weightAt(i);
    if (r <= 0.f) continue;
    h[static_cast<size_t>(i)] = before - r;
    removed += r;
    acc += r;
    lastWithSnow = i;
    lastHeight = before;
    while (emitted < count && acc >= per * 0.999f) {
      out.push_back({(i + 0.5f) * step, before, per});
      acc -= per;
      ++emitted;
    }
  }
  while (emitted < count) {  // float round-off
    out.push_back({(lastWithSnow + 0.5f) * step, lastHeight, per});
    ++emitted;
  }
  return removed;
}

float PileModel::scatter(float fraction, float massPerParticle, int maxDebris, std::vector<PileDebris>& out) {
  fraction = clampf(fraction, 0.f, 1.f);
  if (fraction <= 0.f || peak() < 1.5f || maxDebris <= 0 || massPerParticle <= 0.f) return 0.f;
  const double total = static_cast<double>(mass()) * fraction;
  const int count = static_cast<int>(std::clamp(total / massPerParticle, 1.0, static_cast<double>(maxDebris)));
  const int snowyColumns = static_cast<int>(std::count_if(h_.begin(), h_.end(), [](float h) { return h > 0.f; }));
  // Give every snowy column a particle when possible. Use cumulative mass to
  // distribute the remaining budget across the profile.
  const int guaranteed = count >= snowyColumns ? 1 : 0;
  const int distributed = count - guaranteed * snowyColumns;
  double cumulative = 0;
  int allocated = 0;
  float removed = 0.f;
  for (int i = 0; i < columns(); ++i) {
    float& height = h_[static_cast<size_t>(i)];
    if (height <= 0.f) continue;
    const float after = height * (1.f - fraction);
    const float debit = height - after;
    cumulative += debit;
    const int next = static_cast<int>(std::clamp(std::round(cumulative / total * distributed),
                                                0.0, static_cast<double>(distributed)));
    const int pieces = guaranteed + next - allocated;
    allocated = next;
    if (pieces == 0 || debit <= 0.f) continue;
    const float left = i * p_.columnStep;
    const float center = left + 0.5f * std::min(p_.columnStep, width_ - left);
    for (int j = 0; j < pieces; ++j) out.push_back({center, height, debit / pieces});
    height = after;
    removed += debit;
  }
  if (removed > 0.f) ++version_;
  return removed;
}

float PileModel::blowSnow(float speed, float dt, float massPerParticle, int maxDebris,
                         std::vector<PileDebris>& out) {
  if (speed <= 0.f || dt <= 0.f || maxDebris <= 0 || massPerParticle <= 0.f) return 0.f;
  // Each additional pixel travelled exposes the same fraction of the snow.
  constexpr float kErosionDistance = 480.f;
  const float fraction = -std::expm1(-speed * dt / kErosionDistance);
  tmp_.resize(h_.size());
  float removed = 0.f;
  for (int i = 0; i < columns(); ++i) {
    tmp_[i] = h_[i] * (1.f - fraction);
    removed += h_[i] - tmp_[i];
  }
  if (removed <= 0.f) return 0.f;

  const int count = static_cast<int>(std::clamp(removed / massPerParticle, 1.f, static_cast<float>(maxDebris)));
  const float mass = removed / count;
  float cumulative = 0.f;
  int emitted = 0;
  for (int i = 0; i < columns() && emitted < count; ++i) {
    const float cut = h_[i] - tmp_[i];
    if (cut <= 0.f) continue;
    cumulative += cut;
    while (emitted < count && cumulative >= (emitted + 0.5f) * mass) {
      const float left = i * p_.columnStep;
      const float x = left + 0.5f * std::min(p_.columnStep, width_ - left);
      out.push_back({x, h_[i], mass});
      ++emitted;
    }
  }
  h_.swap(tmp_);
  ++version_;
  return removed;
}

float PileModel::removeRange(float x0, float x1, float fraction, float massPerParticle, int maxDebris,
                             std::vector<PileDebris>& out) {
  fraction = clampf(fraction, 0.f, 1.f);
  if (fraction <= 0.f || h_.empty() || x1 <= x0) return 0.f;
  int i0 = std::max(0, static_cast<int>(std::floor(x0 / p_.columnStep)));
  int i1 = std::min(columns(), static_cast<int>(std::ceil(x1 / p_.columnStep)));
  if (i1 <= i0) return 0.f;
  float centre = 0.5f * (x0 + x1), half = 0.5f * (x1 - x0) + p_.columnStep;
  float removed = removeColumns(h_, i0, i1, fraction, centre, half, p_.columnStep, massPerParticle, maxDebris, out);
  if (removed > 0.f) ++version_;
  return removed;
}

int PileModel::plowRange(float left, float right, float residual, float sprayHeight) {
  if (left > right || right < 0.f || left >= width_ || h_.empty()) return 0;
  const int first = columnAt(left), last = columnAt(right);
  int spray = 0;
  bool changed = false;
  for (int i = first; i <= last; ++i) {
    if (h_[i] <= residual) continue;
    spray += h_[i] > sprayHeight;
    h_[i] = residual;
    changed = true;
  }
  if (changed) ++version_;
  return spray;
}

float PileModel::carveRange(float x0, float x1) {
  if (h_.empty() || x1 <= x0) return 0.f;
  int i0 = std::max(0, static_cast<int>(std::floor(x0 / p_.columnStep)));
  int i1 = std::min(columns(), static_cast<int>(std::ceil(x1 / p_.columnStep)));
  if (i1 <= i0) return 0.f;
  float removed = 0.f;
  for (int i = i0; i < i1; ++i) {
    removed += h_[static_cast<size_t>(i)];
    h_[static_cast<size_t>(i)] = 0.f;
  }
  if (removed > 0.f) ++version_;
  return removed;
}

double PileModel::carveBall(float centerX, float radius, float smoothPx) {
  if (h_.empty() || radius <= 0.5f) return 0.f;
  smoothPx = std::max(2.f, smoothPx);
  const int c0 = columnAt(centerX - radius - smoothPx);
  const int c1 = columnAt(centerX + radius + smoothPx);
  double removed = 0.f;
  for (int i = c0; i <= c1; ++i) {
    const float dx = columnCenter(i) - centerX;
    const float d = std::fabs(dx);
    float want = 0.f;
    if (d < radius) {
      // Hemisphere profile: deepest in the centre, zero at the rim, so the
      // drift gets a round bowl instead of vertical walls under the ball.
      want = std::sqrt(std::max(0.f, radius * radius - dx * dx));
    } else if (d < radius + smoothPx) {
      // Soft shoulder 4-6 px past the rim: no vertical walls, no gaps.
      const float u = 1.f - (d - radius) / smoothPx;
      want = radius * 0.22f * u * u * (3.f - 2.f * u);
    }
    if (want <= 0.f) continue;
    float& h = h_[static_cast<size_t>(i)];
    const float take = std::min(h, want);
    const float before = h;
    h -= take;
    removed += static_cast<double>(before) - h;
  }
  if (removed > 0.f) ++version_;
  return removed;
}

void PileModel::impact(float x, float speed, double budget, const std::vector<uint8_t>& exposed, float ballRadius) {
  if (h_.empty()) return;
  // One pixel per 65 px/s, limited only by the available snow. The depth
  // depends on impact speed alone - the ball's mass and size never deepen it.
  const double depth = std::max(0.f, speed) / 65.0;
  const int center = columnAt(x);
  // The dent is as wide as the ball that made it (with a floor so even a
  // flicked crumb leaves a visible bowl), so the hole matches the throw
  // instead of punching a fixed-width needle slot.
  const double half = std::max(13.f, ballRadius * 1.35f);
  auto distance = [&](int i) { return std::abs(i - center) * static_cast<double>(step()); };
  auto visible = [&](int i) { return i >= static_cast<int>(exposed.size()) || exposed[i]; };
  // Round hemispheric bowl instead of a linear slope: the crater stays wide
  // and round from rim to rim, without a narrow V cut through the drift.
  auto bowl = [](double u) { return std::abs(u) < 1 ? std::sqrt(std::max(0.0, 1.0 - u * u)) : 0.0; };
  double displaced = 0;
  for (int i = columnAt(x - half); i <= columnAt(x + half); ++i) {
    if (!visible(i)) continue;
    const double old = h_[i];
    h_[i] = static_cast<float>(std::max(0.0, old - depth * bowl(distance(i) / half)));
    displaced += old - h_[i];
  }
  // Fill smooth shoulders first with displaced snow. Broaden them where
  // nearby columns are full or masked. Never refill the centre or create a spike.
  const int extent = static_cast<int>(std::ceil(8 * half / step()));
  const int first = std::max(0, center - extent), last = std::min(columns() - 1, center + extent);
  std::vector<double> room(last - first + 1);
  for (int i = first; i <= last; ++i)
    room[i - first] = visible(i) ? std::clamp<double>(capAt(i) - h_[i], 0, 10) : 0;
  bool changed = displaced > 0;
  auto bell = [](double u) { return std::abs(u) < 1 ? 0.5 + 0.5 * std::cos(kPi * u) : 0.0; };
  // Spreads `remaining` into a bell centred `width` past the rim. Columns whose
  // head-room is spent drop out of the sum, so `peak` reflects the space that
  // is actually left and the snow conserves across passes.
  auto spread = [&](double& remaining, double width, double maxRise) {
    if (remaining <= 0) return;
    auto weight = [&](int i) {
      const double u = (distance(i) - half) / width;
      return bell(u - 1);
    };
    double sum = 0;
    for (int i = first; i <= last; ++i)
      if (room[i - first] > 1e-6) sum += weight(i);
    if (sum <= 0) return;
    const double peak = std::min(maxRise, remaining / sum);
    for (int i = first; i <= last && remaining > 0; ++i) {
      double& space = room[i - first];
      const double old = h_[i];
      const double target = old + std::min({remaining, space, peak * weight(i)});
      float next = static_cast<float>(target);
      if (next > target) next = std::nextafter(next, h_[i]);
      if (next <= old) continue;
      space -= next - old;
      remaining -= next - old;
      h_[i] = next;
      changed = true;
    }
  };
  // Displaced snow plus the ball's collected snow land in a smooth apron over
  // the rim band [dentRadius, 1.65*dentRadius]; the wider passes only catch
  // what does not fit there (full or masked columns).
  for (double width : {0.325 * half, 1.3 * half, 2.6 * half, 5.2 * half})
    spread(displaced, width, 10);
  spread(budget, 0.325 * half, std::min(5.f, ballRadius * 0.45f));
  if (changed) ++version_;
}

float PileModel::indent(float centerX, float ballRadius) {
  if (h_.empty() || ballRadius <= 0.5f) return 0.f;
  const float half = ballRadius * 0.85f;
  const int c0 = columnAt(centerX - half);
  const int c1 = columnAt(centerX + half);
  // Shoulder: the highest snow just outside the contact patch.
  float rim = 0.f;
  for (int i = std::max(0, c0 - 3); i < c0; ++i) rim = std::max(rim, h_[i]);
  for (int i = c1 + 1; i <= std::min(columns() - 1, c1 + 3); ++i) rim = std::max(rim, h_[i]);
  const float contact = rim - ballRadius * 0.55f;
  if (contact <= 0.f) return 0.f;  // too thin to hold a dent
  float removed = 0.f;
  for (int i = c0; i <= c1; ++i) {
    const float u = (columnCenter(i) - centerX) / half;
    if (std::fabs(u) >= 1.f) continue;
    const float profile = std::sqrt(std::max(0.f, 1.f - u * u));
    const float want = contact * profile;
    if (h_[i] > want) {
      removed += (h_[i] - want) * p_.columnStep;
      h_[i] = want;
    }
  }
  if (removed > 0.f) {
    for (int side = -1; side <= 1; side += 2) {
      const int rimCol = columnAt(centerX + static_cast<float>(side) * (half + p_.columnStep * 2.f));
      h_[rimCol] = std::min(p_.maxHeight, h_[rimCol] + removed * 0.45f / p_.columnStep);
    }
    ++version_;
  }
  return removed;
}

float PileModel::crater(float centerX, float halfWidth, float depth, int dir) {
  if (h_.empty() || halfWidth <= 0.5f || depth <= 0.f) return 0.f;
  const int c0 = columnAt(centerX - halfWidth);
  const int c1 = columnAt(centerX + halfWidth);
  float removed = 0.f;
  for (int i = c0; i <= c1; ++i) {
    const float u = (columnCenter(i) - centerX) / halfWidth;
    if (std::fabs(u) >= 1.f) continue;
    const float bite = depth * (1.f - u * u);
    const float want = std::max(0.f, h_[i] - bite);
    removed += (h_[i] - want) * p_.columnStep;
    h_[i] = want;
  }
  if (removed > 0.f) {
    // The rim is lopsided: most of the displaced snow is thrown forward.
    const int side = dir >= 0 ? 1 : -1;
    const int rimFwd = columnAt(centerX + static_cast<float>(side) * (halfWidth + p_.columnStep * 2.f));
    const int rimBack = columnAt(centerX - static_cast<float>(side) * (halfWidth + p_.columnStep * 2.f));
    // Pronounced ridges: 40 % of the displaced snow forward, 30 % backward.
    h_[rimFwd] = std::min(p_.maxHeight, h_[rimFwd] + removed * 0.40f / p_.columnStep);
    h_[rimBack] = std::min(p_.maxHeight, h_[rimBack] + removed * 0.30f / p_.columnStep);
    ++version_;
  }
  return removed;
}

void PileModel::melt(float pxPerSecond, float dt) {
  if (pxPerSecond <= 0.f || dt <= 0.f) return;
  float d = pxPerSecond * dt;
  bool any = false;
  for (float& h : h_) {
    if (h > 0.f) {
      h = std::max(0.f, h - d);
      any = true;
    }
  }
  if (any) ++version_;
}

void PileModel::clear() {
  std::fill(h_.begin(), h_.end(), 0.f);
  ++version_;
}

void PileModel::recap() {
  for (int i = 0; i < columns(); ++i) h_[static_cast<size_t>(i)] = std::min(h_[static_cast<size_t>(i)], capAt(i));
}

}  // namespace snow
