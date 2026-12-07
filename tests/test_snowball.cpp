#include "test.h"

#include "../src/core/pile.h"
#include "../src/core/resize.h"
#include "../src/core/snowball.h"

using namespace snow;

namespace {
PileModel MakePile(float width, float height) {
  PileParams p;
  p.columnStep = 3.f;
  p.maxHeight = 34.f;
  PileModel pile(width, p);
  for (int i = 0; i < pile.columns(); ++i) {
    // PileModel has no setter; deposit the exact mass column by column.
    pile.deposit(pile.columnCenter(i), height, nullptr);  // kernel sums to ~1 per column
  }
  return pile;
}
}  // namespace

TEST(snowball_carve_eats_the_pile_along_its_path) {
  PileModel pile = MakePile(300.f, 20.f);
  const float before = pile.mass();
  const float peakBefore = pile.peak();
  CHECK(before > 1000.f);
  const float collected = pile.carveRange(90.f, 120.f);
  CHECK(collected > 0.f);
  CHECK(pile.mass() < before - collected + 1.f);
  // The carved columns are gone, the neighbours keep their snow.
  CHECK(pile.heightAt(105.f) < 0.5f);
  CHECK(pile.heightAt(20.f) > peakBefore * 0.5f);
  // Nothing left in the same span: a second pass collects nothing.
  CHECK(pile.carveRange(90.f, 120.f) == 0.f);
  // A complete sweep empties the whole edge.
  pile.carveRange(0.f, 300.f);
  CHECK(pile.empty());
}

TEST(snowball_grows_into_a_big_ball_quickly_and_stops) {
  const float r0 = 5.f;
  float area = 0.f;
  CHECK_NEAR(GrowSnowball(area, 0.f, r0), r0, 1e-4);
  CHECK(GrowSnowball(area, 800.f, r0) >= r0 * 2.f);
  CHECK(GrowSnowball(area, 1e6f, r0) == 34.f);
  CHECK_NEAR(area, kPi * 34.f * 34.f, 1e-3);
}

TEST(snowball_can_be_lifted_and_only_stops_at_the_surface) {
  const float top = 1000.f, r = 12.f;
  const float floorY = BallFloorY(top, r);
  CHECK_NEAR(floorY, top - r + kBallEmbed, 1e-4);
  // Lifted above the edge: the ball follows the cursor.
  CHECK_NEAR(BallClampToFloor(600.f, top, r), 600.f, 1e-4);
  // Pushed into the surface: it cannot sink below the edge.
  CHECK_NEAR(BallClampToFloor(1200.f, top, r), floorY, 1e-4);
  // Released in the air it falls under gravity and lands exactly on the edge.
  float y = 600.f, vy = 0.f;
  for (int i = 0; i < 240; ++i) BallFallStep(y, vy, top, r, 1.f / 60.f);
  CHECK_NEAR(y, floorY, 0.01);
  CHECK(vy == 0.f);
}

TEST(snowball_stacks_only_on_a_bigger_ball_below_it) {
  // A ball released right above a bigger one glues on top.
  CHECK(BallCanStack(500.f, 900.f, 10.f, 505.f, 985.f, 22.f));
  // Released beside it (not above) - no stack, it just falls.
  CHECK(!BallCanStack(560.f, 900.f, 10.f, 505.f, 985.f, 22.f));
  // A bigger ball dropped on a smaller one does not use it as a base.
  CHECK(!BallCanStack(500.f, 900.f, 30.f, 505.f, 985.f, 12.f));
}

TEST(notification_clicks_are_never_eaten_by_snowball_sculpting) {
  CHECK(SnowballPressBelongsToPopup(true, false, false, true));
  CHECK(!SnowballPressBelongsToPopup(true, false, true, true));
  CHECK(!SnowballPressBelongsToPopup(true, true, false, true));
  CHECK(!SnowballPressBelongsToPopup(true, false, false, false));
  CHECK(!SnowballPressBelongsToPopup(false, false, false, false));
}

TEST(taskbar_is_an_absolute_floor_for_the_ball) {
  BallEdge e[2];
  e[0] = {1, 0.f, 900.f, 300.f, 0, true, false};     // window above
  e[1] = {2, 0.f, 1900.f, 1040.f, 1, true, true};    // taskbar
  // Held/released right on the drift: the bottom is already past taskbarTop,
  // so the crossing test alone would miss it.
  CHECK(BallLandingEdge(1050.f, 1070.f, 500.f, e, 2) == -1);
  CHECK(BallTaskbarClamp(1070.f, 500.f, e, 2) == 1);
  // Above the taskbar there is no clamp.
  CHECK(BallTaskbarClamp(900.f, 500.f, e, 2) == -1);
  // Outside the taskbar span nothing happens either.
  CHECK(BallTaskbarClamp(1070.f, 2500.f, e, 2) == -1);
}

TEST(flying_ball_lands_on_the_topmost_window_edge) {
  BallEdge e[3];
  e[0] = {1, 100.f, 700.f, 300.f, 0, true, false};   // topmost window
  e[1] = {2, 0.f, 900.f, 600.f, 1, true, false};     // window below it
  e[2] = {3, 0.f, 1900.f, 1040.f, 9, true, true};    // taskbar last
  CHECK(BallLandingEdge(250.f, 310.f, 400.f, e, 3) == 0);
  CHECK(BallLandingEdge(550.f, 610.f, 880.f, e, 3) == 1);
  CHECK(BallLandingEdge(1000.f, 1050.f, 950.f, e, 3) == 2);
  e[1].active = false;
  CHECK(BallLandingEdge(1000.f, 1050.f, 880.f, e, 3) == 2);
  CHECK(BallLandingEdge(310.f, 250.f, 400.f, e, 3) == -1);
}

TEST(snowball_shatters_on_a_hard_hit_and_survives_a_soft_one) {
  CHECK(kBallShatterSpeed == 450.f);
  CHECK(!BallShatters(300.f));
  CHECK(!BallShatters(kBallShatterSpeed - 1.f));
  CHECK(BallShatters(kBallShatterSpeed + 1.f));
  CHECK(BallBounceSpeed(300.f) < 0.f);
  CHECK(BallBounceSpeed(300.f) > -300.f);
  CHECK(BallBounceSpeed(100.f) == 0.f);

  BurstChunk chunks[12];
  const int nc = BallBurstChunks(900.f, 600.f, 42, chunks, 12);
  CHECK(nc >= 6 && nc <= 10);
  float meanVx = 0.f;
  for (int i = 0; i < nc; ++i) {
    CHECK(chunks[i].r >= 3.5f && chunks[i].r <= 6.5f);
    CHECK(std::fabs(chunks[i].vr) <= 9.f + 1e-4f);
    // A low surface-hugging fan: every chunk launches at 5..33 degrees.
    CHECK(chunks[i].angleDeg >= 5.f && chunks[i].angleDeg <= 33.f);
    meanVx += chunks[i].vx;
  }
  CHECK(meanVx / nc > 0.f);  // a rightward throw carries the mass right

  BurstGrain grains[96];
  const int ng = BallBurstGrains(900.f, 600.f, 42, grains, 96);
  CHECK(ng >= 55 && ng <= 85);
  int small = 0;
  for (int i = 0; i < ng; ++i) {
    CHECK(grains[i].r >= 1.0f && grains[i].r <= 3.5f);
    CHECK(grains[i].tint >= 0 && grains[i].tint <= 2);
    if (grains[i].r < 1.8f) ++small;
  }
  CHECK(small > ng / 2);  // power law: mostly tiny crumbs
}

TEST(edge_support_stops_at_the_corners_and_the_squash_is_short) {
  // Centre must sit inside the span with a radius*0.4 margin.
  CHECK(BallOnEdgeSpan(500.f, 100.f, 900.f, 20.f));
  CHECK(BallOnEdgeSpan(108.f, 100.f, 900.f, 20.f));
  CHECK(!BallOnEdgeSpan(104.f, 100.f, 900.f, 20.f));   // sticking in the left corner
  CHECK(!BallOnEdgeSpan(898.f, 100.f, 900.f, 20.f));   // ...or the right one
  // Squash: starts round, flattens to sy 0.45 / sx 1.45 within ~40 ms.
  const BallSquash start = BallSquashScale(0.f);
  CHECK_NEAR(start.sx, 1.0, 1e-6);
  CHECK_NEAR(start.sy, 1.0, 1e-6);
  const BallSquash mid = BallSquashScale(0.022f);
  CHECK(mid.sy < 0.8f && mid.sy > 0.4f);
  const BallSquash end = BallSquashScale(0.05f);
  CHECK_NEAR(end.sy, 0.45, 1e-5);
  CHECK_NEAR(end.sx, 1.45, 1e-5);
}

TEST(tolerant_landing_catches_a_ball_already_two_pixels_into_the_edge) {
  const BallEdge e{1, 0.f, 800.f, 1000.f, 0, true, false};
  CHECK(BallLandingEdge(1002.f, 1010.f, 400.f, &e, 1) == -1);
  CHECK(BallLandingEdgeTol(1002.f, 1010.f, 400.f, &e, 1, 2.5f) == 0);
  CHECK(BallLandingEdge(995.f, 1003.f, 400.f, &e, 1) == 0);
}

TEST(horizontal_release_keeps_quiet_rolls_at_rest_and_preserves_a_flick) {
  CHECK(BallReleaseSpeed(120.f, true) == 0.f);
  CHECK(BallReleaseSpeed(-260.f, true) == 0.f);
  CHECK(BallReleaseSpeed(600.f, true) == 600.f);
  CHECK(BallReleaseSpeed(120.f, false) == 120.f);
  CHECK(BallCanStackOnRoll(500.f, 10.f, 505.f, 22.f));
  CHECK(!BallCanStackOnRoll(560.f, 10.f, 505.f, 22.f));
  CHECK(!BallCanStackOnRoll(500.f, 30.f, 505.f, 12.f));
}

TEST(hook_and_raw_release_recover_a_missing_event_and_reject_duplicates) {
  SnowballButton button;
  button.capture(100);
  CHECK(!button.release(99));   // delayed Raw Input from the preceding press
  CHECK(button.release(110));  // hook UP (ordinary release)
  CHECK(!button.release(110)); // its Raw Input duplicate
  button.capture(120);
  CHECK(button.release(130));  // only Raw Input arrives
  CHECK(!button.release(130));
  button.capture(0xfffffff0u);
  CHECK(button.release(4));    // tick-count wraparound during the hold
}

TEST(existing_ball_hit_works_on_bare_window_or_taskbar_outside_the_snow_band) {
  for (const int top : {500, 1040}) {
    const RectI support(100, top, 400, top + 40);
    const std::vector<float> bare(100, 0.f);
    const SnowballSphere balls[] = {{1, Vec2(200.f, top - 8.f), 8.f},
                                    {2, Vec2(207.f, top - 15.f), 8.f}};
    const Vec2 pt(203.f, top - 15.f);
    CHECK(!SnowballSurfaceHit(support, pt.x, pt.y, 300.f, 3.f, bare));
    CHECK(SnowballAt(balls, pt) == &balls[1]);  // the topmost sphere wins
    CHECK(SnowballAt(balls, Vec2(192.f, top - 8.f)) == &balls[0]);
    CHECK(!SnowballAt(balls, Vec2(150.f, top - 3.f)));
  }
}

TEST(chunks_shed_a_trail_and_particles_fade_softly) {
  BurstGrain after[2];
  const int n = BallChunkShed(7, -400.f, -100.f, after, 2);
  CHECK(n >= 1 && n <= 2);
  for (int i = 0; i < n; ++i) {
    CHECK(after[i].r >= 0.9f && after[i].r <= 2.2f);
    // Shed crumbs lag the chunk instead of flying ahead of it.
    CHECK(after[i].vx > -400.f);
  }
  CHECK(ParticleFadeAlpha(0.2f, 1.0f) == 1.f);
  CHECK_NEAR(ParticleFadeAlpha(0.875f, 1.0f), 0.5, 1e-4);
  CHECK_NEAR(ParticleFadeAlpha(1.0f, 1.0f), 0.f, 1e-4);
  CHECK_NEAR(ParticleSinkOffset(0.f), 0.f, 1e-4);
  CHECK_NEAR(ParticleSinkOffset(0.075f), 1.5f, 1e-4);
  CHECK_NEAR(ParticleSinkOffset(0.5f), 3.f, 1e-4);
}

TEST(soft_landing_presses_a_deep_dent_and_sinks_the_ball) {
  const float slow = BallImpactDentDepth(10.f, 120.f, 42.f);
  const float fast = BallImpactDentDepth(10.f, 700.f, 42.f);
  CHECK(fast > slow);
  CHECK(slow >= 10.f);           // clearly visible in a 30-44 px drift
  CHECK(fast >= 20.f);
  CHECK(fast <= 28.f);
  CHECK(BallImpactDentDepth(10.f, 120.f, 20.f) <= 15.f);  // never > 75 % of the drift
  // The ball sits 45-55 % deep inside its crater.
  for (float d : {4.f, 10.f, 20.f}) {
    const float sink = BallSinkOffset(d);
    CHECK(sink >= 0.44f * d - 1e-4f && sink <= 0.56f * d + 1e-4f);
  }
  CHECK(BallSinkOffset(0.f) == 0.f);
}

TEST(debris_is_pushed_out_of_the_fresh_crater) {
  // Inside the crater: shifted to the rim on the same side.
  CHECK(AvoidCraterDepositX(102.f, 100.f, 20.f) > 120.f);
  CHECK(AvoidCraterDepositX(98.f, 100.f, 20.f) < 80.f);
  // Outside: untouched.
  CHECK(AvoidCraterDepositX(140.f, 100.f, 20.f) == 140.f);
}

TEST(grab_hitbox_is_the_ball_plus_two_pixels) {
  CHECK(BallHitTest(112.f, 100.f, 100.f, 100.f, 10.f));
  CHECK(BallHitTest(100.f, 112.f, 100.f, 100.f, 10.f));
  CHECK(!BallHitTest(113.f, 100.f, 100.f, 100.f, 10.f));
  CHECK(!BallHitTest(100.f, 125.f, 100.f, 100.f, 10.f));
  CHECK(BallOutsideEdge(99.f, 100.f, 400.f));
  CHECK(BallOutsideEdge(401.f, 100.f, 400.f));
  CHECK(!BallOutsideEdge(250.f, 100.f, 400.f));
}

TEST(snowball_surface_click_uses_only_the_clicked_column) {
  const float heights[] = {1.99f, 20.f, 2.f, 0.f};
  const auto hit = [&heights](float x, float y) {
    return SnowballSurfaceHit(RectI(0, 100, 12, 150), x, y, 12.f, 3.f, heights);
  };
  CHECK(!hit(2.99f, 100.f));
  CHECK(hit(3.f, 78.f));
  CHECK(!hit(3.f, 77.99f));
  CHECK(hit(5.99f, 101.f));
  CHECK(!hit(5.99f, 101.01f));
  CHECK(hit(6.f, 96.f));
  CHECK(!hit(6.f, 95.99f));
  CHECK(!hit(9.f, 100.f));
  CHECK(!hit(-0.01f, 100.f));
  CHECK(!hit(12.f, 100.f));
}

TEST(snowball_window_click_and_center_use_the_shadow_corrected_edge) {
  const RectI raw(-108, 92, 12, 450);
  const RectI edge = ApplyShadowInset(raw, ShadowInset{8, 8, 8, 0});
  const float columns[] = {3.f, 20.f, 2.f};
  CHECK(!SnowballSurfaceHit(edge, -99.f, 94.99f, 9.f, 3.f, columns));
  CHECK(SnowballSurfaceHit(edge, -99.f, 95.f, 9.f, 3.f, columns));
  CHECK(SnowballSurfaceHit(edge, -96.f, 78.f, 9.f, 3.f, columns));
  CHECK(!SnowballSurfaceHit(edge, -96.f, 77.99f, 9.f, 3.f, columns));
  CHECK(SnowballSurfaceHit(edge, -96.f, 101.f, 9.f, 3.f, columns));
  CHECK(!SnowballSurfaceHit(edge, -96.f, 101.01f, 9.f, 3.f, columns));
  float area = 0.f;
  const float radius = GrowSnowball(area, 70.f, 5.f);
  const float top = static_cast<float>(edge.top);
  CHECK(BallSurfaceCenterY(top, radius) == top - radius);
  const float grown = GrowSnowball(area, 70.f, 5.f);
  const float movedTop = top + 23.f;
  CHECK(BallSurfaceCenterY(movedTop, grown) == movedTop - grown);
}

TEST(taskbar_body_guard_preserves_system_clicks_in_virtual_coordinates) {
  const RectI taskbar(-100, 100, 0, 130);
  CHECK(SnowballTaskbarBodyHit(taskbar, -55, 102));
  CHECK(!SnowballTaskbarBodyHit(taskbar, -55, 101));
  CHECK(!SnowballTaskbarBodyHit(taskbar, -155, 110));
  CHECK(!SnowballTaskbarBodyHit(taskbar, -55, 130));
}


TEST(throw_uses_active_motion_across_tick_wrap_and_expires) {
  ThrowHistory h;
  h.start({0, 0}, UINT32_MAX - 29);
  h.sample({30, -15}, 0);
  h.sample({60, -30}, 30);
  h.sample({60, -30}, 85);
  CHECK_NEAR(h.velocity(85).x, 1000.f, 0.01);
  CHECK_NEAR(h.velocity(85).y, -500.f, 0.01);
  CHECK(h.velocity(91).length() == 0.f);
  h.sample({61, -30}, 200);
  CHECK(h.velocity(200).length() < 100.f);
}

TEST(throw_ring_caps_vector_and_keeps_diagonal_direction) {
  ThrowHistory h;
  h.start({}, 0);
  for (unsigned i = 1; i <= 300; ++i) h.sample({4.f * i, -4.f * i}, i);
  const auto v = h.velocity(301);
  CHECK_NEAR(v.length(), 2600.f, 0.01);
  CHECK_NEAR(v.x, -v.y, 0.01);
  CHECK(v.x > 0);
}

TEST(throw_arc_spin_bounds_and_canvas_transfer) {
  const RectI screen(-900, 0, 1000, 900);
  Vec2 p(0, 400), v(500, -600);
  float spin = 0;
  CHECK(BallLayer(7, false, false) == 7);
  CHECK(BallLayer(7, true, false) == 0);
  CHECK(BallLayer(7, false, true) == 0);
  for (int i = 0; i < 20; ++i) AdvanceBall(p, v, spin, 10, screen, 0.01f);
  CHECK(p.y < 400 && p.x > 0 && v.x < 500 && spin > 0);
  for (int i = 0; i < 40; ++i) AdvanceBall(p, v, spin, 10, screen, 0.01f);
  CHECK(p.y > 400 && v.y > 0);
  p = {-889, 11};
  v = {-800, -700};
  AdvanceBall(p, v, spin, 10, screen, 0.01f);
  CHECK(p.x >= -890 && p.y >= 10 && v.x > 0 && v.y > 0 && v.length() < 1000);
  p.x = 990;
  AdvanceBall(p, v, spin, 10, screen, 0.01f);
  CHECK(v.x < 0);
  CHECK(BallLayer(9, false, false) == 9);
}

TEST(throw_spray_scales_with_distance_and_scrapes_backwards) {
  float a = 0, b = 0;
  CHECK(SprayCount(a, 50, 6) < SprayCount(b, 50, 30));
  CHECK(SprayCount(a, 5000, 30) == 24);
  const auto roll = MakeSpray({400, 0}, 10, true, 23);
  CHECK(roll.velocity.x < 0 && roll.velocity.y < 0 && roll.life > 0);
  CHECK(MakeSpray({-400, 0}, 10, true, 23).velocity.x > 0);
  const auto air = MakeSpray({1500, 0}, 15, false, 50);
  CHECK(air.velocity.x > 0 && air.velocity.x < 1500 && air.radius > 0);
}

TEST(throw_grazing_landing_keeps_roll_and_hard_normal_impact_breaks) {
  Vec2 v(1800, 100);
  CHECK(ResolveContact(v, false) == BallResponse::Roll);
  CHECK(v.x > 0 && v.x < 1800 && v.y == 0);
  CHECK(ResolveContact(v, true) == BallResponse::Break);
  v = {150, 300};
  CHECK(ResolveContact(v, true) == BallResponse::Bounce && v.x < 0);
  CHECK(ResolveContact(v, false) == BallResponse::Bounce && v.y < 0);
  v = {0, 900};
  CHECK(ResolveContact(v, false) == BallResponse::Break);
}
