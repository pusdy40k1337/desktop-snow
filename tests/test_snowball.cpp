#include "test.h"

#include "../src/core/pile.h"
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

TEST(snowball_grab_needs_real_snow_and_scales_with_height) {
  PileModel empty(300.f, PileParams{});
  CHECK(!SnowballGrabAt(empty, 100.f, 0.f, 1.f));

  PileModel thin = MakePile(300.f, 2.5f);  // below the 4 px threshold
  CHECK(thin.heightAt(100.f) < 4.f);
  CHECK(!SnowballGrabAt(thin, 100.f, -1.f, 1.f));
  CHECK(!SnowballGrabAt(thin, 100.f, 10.f, 1.f));

  PileModel tall = MakePile(300.f, 30.f);
  CHECK(tall.heightAt(100.f) >= 4.f);
  CHECK(SnowballGrabAt(tall, 100.f, 0.f, 1.f));
  CHECK(SnowballGrabAt(tall, 100.f, 10.f, 1.f));
  // A tall pile has a longer reach than a thin one.
  CHECK(SnowballReach(30.f, 1.f) > SnowballReach(8.f, 1.f));
  CHECK(SnowballReach(2.f, 1.f) == 0.f);  // no reach at all below the threshold
  // Very far above the snow: no grab, so window drags still work there.
  CHECK(!SnowballGrabAt(tall, 100.f, 200.f, 1.f));
  // Far outside the edge span: no grab.
  CHECK(!SnowballGrabAt(tall, -200.f, 0.f, 1.f));
  CHECK(!SnowballGrabAt(tall, 900.f, 0.f, 1.f));
}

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

TEST(snowball_radius_grows_with_collected_snow) {
  const float r0 = 6.f;
  CHECK(SnowballRadius(0.f, r0) == r0);
  const float a = SnowballRadius(900.f, r0);
  const float b = SnowballRadius(3600.f, r0);
  CHECK(a > r0);
  CHECK(b > a);
  // Saturating growth: doubling mass never doubles the radius.
  CHECK(b < 2.f * a);
}

TEST(snowball_grows_into_a_big_ball_quickly_and_stops) {
  const float r0 = 5.f;
  CHECK_NEAR(SnowballRadius(0.f, r0), r0, 1e-4);
  // ~1.5 s of rolling (a few hundred height-px scooped) makes a proper ball.
  CHECK(SnowballRadius(800.f, r0) >= r0 * 2.0f);
  CHECK(SnowballRadius(2000.f, r0) <= r0 * kSnowballMaxRadiusFactor + 1e-4f);
  CHECK(SnowballRadius(1e6f, r0) == r0 * kSnowballMaxRadiusFactor);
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

TEST(rolling_over_snow_grows_the_ball_and_keeps_it_on_the_surface) {
  const float surfaceTop = 1000.f;
  const float snowTop = 970.f;  // 30 px drift
  const float r0 = 5.f;
  float radius = r0;
  // Rolling right along the drift: bottom within 8 px of the snow surface.
  float bottom = snowTop;
  CHECK(BallIsRolling(bottom, surfaceTop, snowTop, 1.f));
  const float grown = BallRollRadius(radius, 40.f, r0);
  CHECK(grown > radius);
  radius = grown;
  // The engine puts the centre at edgeTop - radius, so the bottom stays exactly
  // on the window edge line while the ball grows.
  const float centre = surfaceTop - radius;
  CHECK_NEAR(centre + radius, surfaceTop, 1e-4);
  // Rolling over bare edge (no snow) does not grow.
  CHECK(!BallIsRolling(900.f, surfaceTop, snowTop, 1.f));
  // Lifted into the air: the radius is frozen.
  const float frozen = BallRollRadius(radius, 0.f, r0);
  CHECK_NEAR(frozen, radius, 1e-6);
  // Growth saturates instead of exploding.
  const float capped = BallRollRadius(radius, 100000.f, r0);
  CHECK(capped <= std::min(34.f, r0 * 7.5f) + 1e-4f);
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

TEST(rolling_band_accepts_a_pointer_below_the_window_top) {
  const float top = 1000.f;
  CHECK(BallInRollBand(top - 40.f, top));
  CHECK(BallInRollBand(top, top));
  CHECK(BallInRollBand(top + 20.f, top));   // pointer on/slightly below the frame
  CHECK(BallInRollBand(top + 30.f, top));
  CHECK(!BallInRollBand(top + 35.f, top));  // far below: it detaches
  // The horizontal support margin is separate from the vertical band.
  CHECK(BallOnEdgeSpan(105.f, 100.f, 200.f, 10.f));
  CHECK(!BallOnEdgeSpan(103.f, 100.f, 200.f, 10.f));
  CHECK(!BallInRollBand(top - 50.f, top));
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

TEST(no_magnetic_attraction_to_the_window_top) {
  // 20 px above the frame: no contact, the held ball follows the pointer.
  CHECK(!BallTouchesEdge(1000.f - 20.f, 1000.f));
  // Actually touching (within 3 px): contact and rolling.
  CHECK(BallTouchesEdge(1002.f, 1000.f));
  CHECK(BallTouchesEdge(998.f, 1000.f));
  // Released two pixels into the line: the tolerant landing still catches it.
  BallEdge e[1];
  e[0] = {1, 0.f, 800.f, 1000.f, 0, true, false};
  CHECK(BallLandingEdge(1002.f, 1010.f, 400.f, e, 1) == -1);
  CHECK(BallLandingEdgeTol(1002.f, 1010.f, 400.f, e, 1, 2.5f) == 0);
  // A ball released above the frame lands through normal gravity crossing.
  CHECK(BallLandingEdge(995.f, 1003.f, 400.f, e, 1) == 0);
}

TEST(hold_corridor_and_quiet_release_keep_the_ball_on_the_frame) {
  const float top = 1000.f;
  // A handed tremor of +-10 px around the frame stays inside the corridor.
  for (float d = -10.f; d <= 10.f; d += 2.f) CHECK(BallInHoldCorridor(top + d, top));
  CHECK(BallInHoldCorridor(top - 12.f, top));
  CHECK(BallInHoldCorridor(top + 18.f, top));
  CHECK(!BallInHoldCorridor(top - 20.f, top));  // lifted: it detaches
  CHECK(!BallInHoldCorridor(top + 25.f, top));  // pulled below: it drops
  // Stopped in contact: no throw; a deliberate flick keeps its speed.
  CHECK(BallReleaseSpeed(120.f, true) == 0.f);
  CHECK(BallReleaseSpeed(-260.f, true) == 0.f);
  CHECK(BallReleaseSpeed(600.f, true) == 600.f);
  CHECK(BallReleaseSpeed(120.f, false) == 120.f);
}

TEST(dragging_a_ball_down_hands_it_to_the_taskbar) {
  const float taskTop = 1040.f;
  // Bottom reached the taskbar zone with the centre still above it.
  CHECK(BallInTaskbarZone(1035.f, 1020.f, taskTop));
  CHECK(BallInTaskbarZone(1040.f, 1025.f, taskTop));
  // Centre already far below the top: not the hand-over zone.
  CHECK(!BallInTaskbarZone(1040.f, 1060.f, taskTop));
  // Still above the zone.
  CHECK(!BallInTaskbarZone(1020.f, 1005.f, taskTop));
}

TEST(window_top_is_a_solid_floor_while_held) {
  const float top = 1000.f, radius = 12.f;
  // Pointer above top - radius: free lift, no floor.
  CHECK(!BallHeldRidesTop(top - radius - 1.f, top, radius));
  // On the frame or slightly below (up to +70 px): the ball rides on top.
  CHECK(BallHeldRidesTop(top - radius, top, radius));
  CHECK(BallHeldRidesTop(top, top, radius));
  CHECK(BallHeldRidesTop(top + 50.f, top, radius));
  CHECK(BallHeldRidesTop(top + 70.f, top, radius));
  // Deliberately dragged deep inside the window: the floor releases.
  CHECK(!BallHeldRidesTop(top + 80.f, top, radius));
  // Span margin radius*0.35.
  CHECK(BallInsideWindowSpan(104.8f, 100.f, 500.f, 12.f));
  CHECK(!BallInsideWindowSpan(103.f, 100.f, 500.f, 12.f));
  CHECK(!BallInsideWindowSpan(497.f, 100.f, 500.f, 12.f));
}

TEST(one_way_roof_catches_only_from_above) {
  // Ball below the frame (bottom well under the top): passes through upward.
  CHECK(!BallRoofCaptures(1030.f, 1000.f, 400.f, 0.f, 800.f, 12.f));
  // Bottom has risen above the top: the roof captures it.
  CHECK(BallRoofCaptures(995.f, 1000.f, 400.f, 0.f, 800.f, 12.f));
  CHECK(BallRoofCaptures(1000.f, 1000.f, 400.f, 0.f, 800.f, 12.f));
  // Beside the window: no capture, the ball drops past the side.
  CHECK(!BallRoofCaptures(995.f, 1000.f, 3.f, 0.f, 800.f, 12.f));
  CHECK(!BallRoofCaptures(995.f, 1000.f, 798.f, 0.f, 800.f, 12.f));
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

TEST(sculpting_click_band_covers_taskbar_and_window_edges) {
  // Thin snow on a taskbar: -max(h,16)-8 .. +12 around the edge.
  CHECK(SnowballClickInBand(100.f, 100.f, 3.f, 1.f));    // at the edge
  CHECK(SnowballClickInBand(100.f - 20.f, 100.f, 3.f, 1.f));
  CHECK(SnowballClickInBand(100.f + 11.f, 100.f, 3.f, 1.f));
  CHECK(!SnowballClickInBand(100.f + 13.f, 100.f, 3.f, 1.f));
  CHECK(!SnowballClickInBand(100.f - 25.f, 100.f, 3.f, 1.f));
  // The same band works on a window top edge with thick snow.
  CHECK(SnowballClickInBand(300.f, 300.f, 30.f, 1.f));
  CHECK(SnowballClickInBand(300.f - 35.f, 300.f, 30.f, 1.f));
  CHECK(!SnowballClickInBand(300.f - 40.f, 300.f, 30.f, 1.f));
  // DPI scale widens the band proportionally.
  CHECK(SnowballClickInBand(100.f - 20.f, 100.f, 3.f, 2.f));
  CHECK(SnowballClickInBand(100.f - 45.f, 100.f, 3.f, 2.f));
  CHECK(!SnowballClickInBand(100.f - 50.f, 100.f, 3.f, 2.f));
}

TEST(taskbar_clicks_never_eat_icons_or_empty_snow) {
  // Body of the taskbar / icons: never captured.
  CHECK(!TaskbarSculptClickAllowed(101.5f, 100.f, 20.f));
  CHECK(!TaskbarSculptClickAllowed(120.f, 100.f, 20.f));
  // At the edge or on the snow above it: captured.
  CHECK(TaskbarSculptClickAllowed(100.f, 100.f, 20.f));
  CHECK(TaskbarSculptClickAllowed(85.f, 100.f, 20.f));
  // No real snow: not captured at all.
  CHECK(!TaskbarSculptClickAllowed(99.f, 100.f, 1.9f));
  CHECK(!TaskbarSculptClickAllowed(99.f, 100.f, 0.f));
  // Below the drift's bottom: not captured.
  CHECK(!TaskbarSculptClickAllowed(75.f, 100.f, 20.f));
}
