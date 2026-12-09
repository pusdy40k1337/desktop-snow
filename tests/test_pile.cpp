#include <cmath>
#include <vector>

#include "../src/core/pile.h"
#include "test.h"

using namespace snow;

static PileParams Params() {
  PileParams p;
  p.columnStep = 3;
  p.maxHeight = 30;
  p.maxSlope = 0.9f;
  p.relaxRate = 10;
  p.diffusion = 6;
  return p;
}

TEST(pile_reset_column_count) {
  PileModel m(300, Params());
  CHECK(m.columns() == 100);
  CHECK(m.mass() == 0.f);
  PileModel odd(301, Params());
  CHECK(odd.columns() == 101);
}

TEST(pile_deposit_conserves_mass_and_caps) {
  PileModel m(300, Params());
  float overflow = m.deposit(150, 10);
  CHECK_NEAR(overflow, 0, 1e-5);
  CHECK_NEAR(m.mass(), 10, 1e-4);
  // Fill far beyond the cap: heights never exceed it and the excess is reported.
  float lost = 0;
  for (int i = 0; i < 200; ++i) lost += m.deposit(150, 10);
  CHECK(m.peak() <= 30.f + 1e-4f);
  CHECK_NEAR(m.mass() + lost, 2010, 1e-2);
}

TEST(pile_deposit_respects_exposure_mask) {
  PileModel m(300, Params());
  std::vector<uint8_t> exposed(static_cast<size_t>(m.columns()), 1);
  for (int i = 40; i < 60; ++i) exposed[static_cast<size_t>(i)] = 0;
  m.deposit(150, 10, &exposed);  // column 50: hidden under a higher window
  CHECK_NEAR(m.mass(), 0, 1e-6);
  m.settle(1.0f, 1.0f, &exposed);
  CHECK(m.height(50) == 0.f);
  CHECK(m.height(10) > 0.9f);
}

TEST(pile_relax_limits_slope_and_conserves_mass_inside) {
  PileModel m(300, Params());
  for (int i = 0; i < 20; ++i) m.deposit(150, 20);
  float before = m.mass();
  float spilled = 0;
  for (int i = 0; i < 400; ++i) spilled += m.relax(1.f / 60.f);
  CHECK_NEAR(m.mass() + spilled, before, 0.05);
  float maxDiff = 0;
  for (int i = 0; i + 1 < m.columns(); ++i) maxDiff = std::max(maxDiff, std::fabs(m.height(i) - m.height(i + 1)));
  CHECK_MSG(maxDiff <= 0.9f * 3.f + 0.3f, "slope must settle near the angle of repose");
}

TEST(pile_open_ends_spill) {
  PileModel m(30, Params());  // 10 columns
  m.settle(30, 1, nullptr);   // brick of snow at max height
  float spilled = 0;
  for (int i = 0; i < 600; ++i) spilled += m.relax(1.f / 60.f);
  CHECK(spilled > 1.f);
  CHECK(m.height(0) <= 0.9f * 3.f + 0.5f);  // ends taper
}

TEST(pile_resize_anchors_left_edge) {
  PileModel m(300, Params());
  for (int i = 0; i < m.columns(); ++i) m.deposit(m.columnCenter(i), static_cast<float>(i % 7));
  std::vector<float> before = m.heights();
  // Right edge dragged inward by 60 px: left part stays put, cut part spills.
  float spilled = m.resize(100, 400, 100, 340);
  CHECK(m.columns() == 80);
  for (int i = 0; i < 80; ++i) CHECK_NEAR(m.height(i), before[static_cast<size_t>(i)], 1e-5);
  float cut = 0;
  for (int i = 80; i < 100; ++i) cut += before[static_cast<size_t>(i)];
  CHECK_NEAR(spilled, cut, 1e-3);
}

TEST(pile_resize_anchors_right_edge) {
  PileModel m(300, Params());
  m.deposit(m.columnCenter(99), 10);  // snow near the right end
  std::vector<float> before = m.heights();
  float spilled = m.resize(100, 400, 40, 400);  // left edge dragged outward
  CHECK(m.columns() == 120);
  CHECK_NEAR(spilled, 0, 1e-6);
  for (int k = 0; k < 100; ++k) CHECK_NEAR(m.height(119 - k), before[static_cast<size_t>(99 - k)], 1e-5);
}

TEST(pile_resize_both_edges_resamples_not_resets) {
  PileModel m(300, Params());
  m.settle(12, 1, nullptr);
  float spilled = m.resize(100, 400, 0, 600);  // e.g. restore from snapped
  CHECK(m.columns() == 200);
  CHECK_NEAR(spilled, 0, 1e-6);
  CHECK_NEAR(m.height(100), 12, 1e-4);
  CHECK(m.mass() > 1000.f);  // not reset
}

TEST(pile_scatter_debris_proportional_to_mass) {
  PileModel small(300, Params()), big(300, Params());
  small.settle(4, 1, nullptr);
  big.settle(16, 1, nullptr);
  std::vector<PileDebris> a, b;
  float ra = small.scatter(0.5f, 2.0f, 10000, a);
  float rb = big.scatter(0.5f, 2.0f, 10000, b);
  CHECK_NEAR(ra, 0.5f * 4 * 100, 1e-2);
  CHECK_NEAR(rb, 0.5f * 16 * 100, 1e-2);
  CHECK(!a.empty() && !b.empty());
  float ratio = static_cast<float>(b.size()) / static_cast<float>(a.size());
  CHECK_NEAR(ratio, 4.0, 0.1);
  float sum = 0;
  for (auto& d : b) sum += d.mass;
  CHECK_NEAR(sum, rb, 0.05);
  CHECK_NEAR(big.mass(), 0.5f * 16 * 100, 1e-2);
}

TEST(pile_scatter_cap_keeps_total_mass) {
  PileModel m(300, Params());
  m.settle(20, 1, nullptr);
  std::vector<PileDebris> out;
  const float before = m.mass();
  const auto heights = m.heights();
  float removed = m.scatter(1.0f, 1.0f, 50, out);
  CHECK(out.size() == 50);
  float sum = 0;
  for (auto& d : out) sum += d.mass;
  CHECK_NEAR(sum, removed, 0.05);
  CHECK_NEAR(m.mass(), before - removed, 0.05);
  std::vector<float> emitted(heights.size());
  for (const auto& d : out) emitted[m.columnAt(d.localX)] += d.mass;
  for (int i = 0; i < m.columns(); ++i)
    CHECK_NEAR(heights[i] - m.height(i), emitted[i], 1e-5);
}

TEST(pile_shake_ignores_empty_and_subthreshold_snow) {
  PileModel pile(90, Params());
  std::vector<PileDebris> out;
  CHECK(pile.scatter(1.f, 2.f, 20, out) == 0.f);
  CHECK(out.empty());
  pile.settle(1.49f, 1.f);
  const float before = pile.mass();
  CHECK(pile.scatter(1.f, 2.f, 20, out) == 0.f);
  CHECK(pile.mass() == before && out.empty());
  pile.settle(0.01f, 1.f);
  CHECK_NEAR(pile.peak(), 1.5f, 1e-6);
  CHECK(pile.scatter(0.5f, 0.5f, pile.columns(), out) > 0.f);
  CHECK(pile.peak() < 1.5f && !out.empty());
}

TEST(pile_wind_thins_every_column_even_with_one_particle) {
  PileModel pile(90.f, PileParams{});
  pile.settle(10.f, 1.f);
  std::vector<PileDebris> debris;
  constexpr float dt = 1.f / 60.f;
  const float before = pile.mass();
  CHECK(pile.blowSnow(0.f, dt, 2.f, 1, debris) == 0.f);
  CHECK(pile.blowSnow(660.f, dt, 2.f, 0, debris) == 0.f);
  CHECK(debris.empty() && pile.mass() == before);
  const float removed = pile.blowSnow(660.f, dt, 2.f, 1, debris);
  CHECK(removed > 0.f);
  CHECK_NEAR(removed, before - pile.mass(), 1e-4);
  CHECK(debris.size() == 1u);
  CHECK_NEAR(debris.front().mass, removed, 1e-5);
  for (float height : pile.heights()) CHECK_NEAR(height, 10.f * std::exp(-660.f * dt / 480.f), 1e-5);
}

TEST(pile_wind_scales_with_speed_even_on_a_thin_drift_and_across_frame_rates) {
  PileModel slow(90.f, PileParams{}), fast(90.f, PileParams{}), stepped(90.f, PileParams{});
  for (auto* pile : {&slow, &fast, &stepped}) pile->settle(0.75f, 1.f);
  std::vector<PileDebris> debris;
  const float lower = slow.blowSnow(30.f, 0.02f, 2.f, 16, debris);
  const float higher = fast.blowSnow(60.f, 0.02f, 2.f, 16, debris);
  CHECK(lower > 0.f);
  CHECK_NEAR(higher / lower, 2.f, 0.004f);
  for (int i = 0; i < 4; ++i) stepped.blowSnow(60.f, 0.005f, 2.f, 16, debris);
  CHECK_NEAR(fast.mass(), stepped.mass(), 1e-5f);
}

TEST(pile_remove_range_is_local) {
  PileModel m(300, Params());
  m.settle(10, 1, nullptr);
  std::vector<PileDebris> out;
  m.removeRange(140, 160, 1.0f, 2.f, 100, out);
  CHECK(m.height(50) < 5.f);
  CHECK_NEAR(m.height(10), 10, 1e-4);
  CHECK_NEAR(m.height(90), 10, 1e-4);
}

TEST(pile_corner_radius_caps_ends) {
  PileParams p = Params();
  p.cornerRadius = 12;
  PileModel m(300, p);
  m.settle(30, 1, nullptr);
  CHECK(m.height(0) < 15.f);
  CHECK_NEAR(m.height(50), 30, 1e-4);
}

TEST(pile_dpi_change_resamples_columns) {
  PileModel m(300, Params());
  m.settle(10, 1, nullptr);
  PileParams p = Params();
  p.columnStep = 4.5f;
  p.maxHeight = 45;
  m.setParams(p);
  m.scaleHeights(1.5f);
  CHECK(m.columns() == 67);
  CHECK_NEAR(m.height(30), 15, 1e-3);
}

TEST(pile_version_changes_only_on_shape_change) {
  PileModel m(300, Params());
  uint32_t v0 = m.version();
  m.relax(1.f / 60.f);  // empty: nothing moves
  CHECK(m.version() == v0);
  m.deposit(10, 1);
  CHECK(m.version() != v0);
}

TEST(pile_visual_heights_ease_towards_the_target) {
  std::vector<float> target = {0.f, 10.f, 4.f};
  std::vector<float> visual = {8.f, 0.f, 4.f};
  CHECK(SmoothHeights(visual, target, 0.5f, 0.2f));  // something moved
  CHECK_NEAR(visual[0], 6.4, 1e-4);  // fast ease, not a one-frame snap
  CHECK_NEAR(visual[1], 5.0, 1e-4);  // growth still eases
  // Converges without overshooting.
  for (int i = 0; i < 40; ++i) SmoothHeights(visual, target, 0.5f, 0.2f);
  CHECK_NEAR(visual[0], 0.0, 0.05);
  CHECK_NEAR(visual[1], 10.0, 0.05);
  CHECK_NEAR(visual[2], 4.0, 0.05);
  // A resize copies the target at once instead of easing from stale sizes.
  std::vector<float> small = {1.f};
  CHECK(SmoothHeights(small, target, 0.2f));
  CHECK(small.size() == 3 && small[1] == 10.f);
  CHECK(!SmoothHeights(small, target, 0.2f));  // already settled
}

TEST(pile_height_slider_clamps_existing_snow) {
  PileModel m;
  PileParams p;
  p.columnStep = 2.f;
  p.maxHeight = 40.f;
  m.reset(400.f, p);
  for (int i = 0; i < 200; ++i) m.deposit(200.f, 20.f, nullptr);
  CHECK(m.peak() > 20.f);
  PileParams low = p;
  low.maxHeight = 8.f;
  const uint32_t before = m.version();
  m.setParams(low);
  CHECK(m.version() != before);
  CHECK(m.peak() <= 8.f + 1e-3f);
  // Raising the cap again does not restore what was cut, but allows growth.
  PileParams high = p;
  high.maxHeight = 40.f;
  m.setParams(high);
  CHECK(m.peak() <= 8.f + 1e-3f);
  for (int i = 0; i < 100; ++i) m.deposit(200.f, 20.f, nullptr);
  CHECK(m.peak() > 8.f);
}

TEST(pile_heights_never_exceed_the_visible_cap_or_lag_removal) {
  PileParams p;
  p.columnStep = 3.f;
  p.maxHeight = 34.f;
  PileModel pile(120.f, p);
  for (int i = 0; i < 200; ++i) pile.deposit(60.f, 20.f);
  CHECK(pile.peak() <= p.maxHeight + 0.001f);
  pile.relax(1.f / 60.f);
  CHECK(pile.peak() <= p.maxHeight + 0.001f);
  pile.scaleHeights(3.f);  // DPI change must not create invisible stock
  CHECK(pile.peak() <= p.maxHeight + 0.001f);

  const float before = pile.heightAt(60.f);
  std::vector<PileDebris> debris;
  const float removed = pile.removeRange(42.f, 78.f, 0.25f, 0.f, 0, debris);
  CHECK(removed > 0.f);
  CHECK(debris.empty());  // no particles, but the snow is gone now
  CHECK(pile.heightAt(60.f) < before - 0.5f);

  std::vector<float> visual = {20.f, 5.f};
  const std::vector<float> target = {5.f, 5.f};
  const float dt = 1.f / 60.f;
  const float down = 1.f - std::exp(-dt * 32.f);
  SmoothHeights(visual, target, 0.2f, down);
  CHECK(visual[0] < 20.f && visual[0] > 5.f);  // fast, but not a hard snap
  for (int i = 0; i < 5; ++i) SmoothHeights(visual, target, 0.2f, down);
  CHECK(visual[0] < 6.5f);  // essentially settled within ~80 ms
  std::vector<float> grow = {5.f};
  const std::vector<float> up = {20.f};
  SmoothHeights(grow, up, 0.2f);
  CHECK(grow[0] > 5.f && grow[0] < 20.f);
}

TEST(pile_volume_deposit_never_exceeds_the_carried_volume) {
  PileParams p;
  p.columnStep = 4.f;
  p.maxHeight = 100.f;
  PileModel pile(120.f, p);
  const float before = pile.volume();
  const float overflow = pile.depositVolume(60.f, 23.5f);
  CHECK_NEAR(overflow, 0.0, 1e-4);
  const float delta = pile.volume() - before;
  CHECK(delta <= 23.5f + 1e-3f);
  CHECK_NEAR(delta, 23.5, 1e-3);
  // Cap overflow is reported in volume units, not silently stored.
  for (int i = 0; i < 100; ++i) pile.depositVolume(60.f, 100.f);
  CHECK(pile.peak() <= p.maxHeight + 1e-3f);
  const float capOverflow = pile.depositVolume(60.f, 10.f);
  CHECK(capOverflow >= 0.f);
}

TEST(pile_volume_landing_stays_under_the_impact_point) {
  PileParams p;
  p.columnStep = 3.f;
  p.maxHeight = 80.f;
  PileModel pile(300.f, p);
  const float beforeLeft = pile.volume();
  pile.depositVolume(150.f, 12.f);
  CHECK(pile.heightAt(0.f) == 0.f);
  CHECK(pile.heightAt(60.f) == 0.f);
  CHECK(pile.heightAt(150.f) > 0.f);
  CHECK(pile.volume() - beforeLeft <= 12.f + 1e-3f);
}

TEST(visual_removal_eases_fast_but_is_not_a_one_frame_snap) {
  std::vector<float> visual = {20.f};
  const std::vector<float> target = {5.f};
  const float dt = 1.f / 60.f;
  const float alpha = 1.f - std::exp(-dt * 32.f);
  SmoothHeights(visual, target, 0.2f, alpha);
  CHECK(visual[0] > 5.f);       // no hard 0 ms snap
  CHECK(visual[0] < 20.f);      // but it moves immediately
  for (int i = 0; i < 4; ++i) SmoothHeights(visual, target, 0.2f, alpha);
  CHECK(visual[0] < 6.5f);      // ~60-80 ms to settle, no 1-2 s lag
}

TEST(impact_bowl_is_round_and_as_wide_as_the_snowball) {
  PileParams p;
  p.columnStep = 3.f;
  p.maxHeight = 80.f;
  const float x = (60 + 0.5f) * 3.f;  // columnCenter(60)
  auto carve = [&](float radius) {
    PileModel pile(400.f, p);
    const std::vector<uint8_t> exposed(pile.columns(), 1);
    for (int i = 30; i <= 90; ++i) pile.deposit(pile.columnCenter(i), 12.f);
    const std::vector<float> pre = pile.heights();
    pile.impact(x, 650.f, 0.0, exposed, radius);
    std::vector<float> cut(pre.size());
    for (size_t i = 0; i < pre.size(); ++i) cut[i] = pre[i] - pile.height(static_cast<int>(i));
    return cut;
  };
  const std::vector<float> small = carve(5.f), big = carve(34.f);
  const auto span = [](const std::vector<float>& cut) {
    int first = -1, last = -1;
    for (size_t i = 0; i < cut.size(); ++i)
      if (cut[i] > 0.01f) {
        if (first < 0) first = static_cast<int>(i);
        last = static_cast<int>(i);
      }
    return last - first + 1;
  };
  // The dent width follows the ball: dentRadius = max(13, radius*1.35), so the
  // small ball carves 2*floor(13/3)+1 = 9 columns, the big one 31.
  CHECK(span(small) == 9);
  CHECK(span(big) == 31);
  // Depth follows the impact speed alone (650/65 = 10 px) - a heavy, wide
  // ball with 50000 collected snow cuts exactly as deep as a small one.
  CHECK_NEAR(small[60], 10.f, 0.001);
  CHECK_NEAR(big[60], 10.f, 0.001);
  // Round hemispheric bowl, not a V: the cut at half the dent radius keeps
  // ~87 % of the centre depth (a linear slope would keep exactly 50 %), and
  // the profile falls monotonically to the rim.
  CHECK(small[62] >= 0.8f * small[60] && small[58] >= 0.8f * small[60]);
  CHECK(big[67] >= 0.85f * big[60] && big[53] >= 0.85f * big[60]);
  for (int k = 1; k <= 14; ++k) CHECK(big[60 + k] <= big[60 + k - 1] + 0.001f);
  // Outside the dent radius nothing is carved - the shoulder only adds snow.
  CHECK(small[65] <= 0.001f && small[55] <= 0.001f);
  CHECK(big[76] <= 0.001f && big[44] <= 0.001f);
  // The rim band [dentRadius, 1.65*dentRadius] rises on both sides.
  PileModel rim(400.f, p);
  const std::vector<uint8_t> exposed(rim.columns(), 1);
  for (int i = 30; i <= 90; ++i) rim.deposit(rim.columnCenter(i), 12.f);
  const double before = rim.mass();
  rim.impact(x, 650.f, 0.0, exposed, 34.f);
  CHECK(rim.height(77) > 12.f && rim.height(43) > 12.f);  // d = 51 px, inside the band
  // Mass is conserved: every displaced column reappears in the apron.
  CHECK(rim.mass() >= before - 0.001);
}
