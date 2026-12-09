#include "test.h"

#include "../src/core/decor.h"
#include "../src/core/pile.h"
#include "../src/core/resize.h"
#include "../src/core/snowball.h"
#include "../src/core/world.h"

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

TEST(snowball_side_impact_threshold) {
  CHECK(kBallShatterSpeed == 450.f);
  CHECK(!BallShatters(300.f));
  CHECK(!BallShatters(kBallShatterSpeed - 1.f));
  CHECK(BallShatters(kBallShatterSpeed + 1.f));
}

TEST(edge_support_stops_at_the_corners) {
  // Centre must sit inside the span with a radius*0.4 margin.
  CHECK(BallOnEdgeSpan(500.f, 100.f, 900.f, 20.f));
  CHECK(BallOnEdgeSpan(108.f, 100.f, 900.f, 20.f));
  CHECK(!BallOnEdgeSpan(104.f, 100.f, 900.f, 20.f));   // sticking in the left corner
  CHECK(!BallOnEdgeSpan(898.f, 100.f, 900.f, 20.f));   // ...or the right one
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

TEST(throw_breaks_on_every_top_contact_and_bounces_off_soft_side_hits) {
  Vec2 v(1800, 100);
  CHECK(ResolveContact(v, false) == BallResponse::Break);
  CHECK(ResolveContact(v, true) == BallResponse::Break);
  v = {150, 300};
  CHECK(ResolveContact(v, true) == BallResponse::Bounce && v.x < 0);
  CHECK(ResolveContact(v, false) == BallResponse::Break);
  v = {0, 900};
  CHECK(ResolveContact(v, false) == BallResponse::Break);
}

// ---- towers of stacked balls -------------------------------------------------

namespace {
std::vector<MonitorInfo> TowerMonitor() {
  MonitorInfo m;
  m.id = "M1";
  m.rect = RectI(0, 0, 1920, 1080);
  m.work = RectI(0, 0, 1920, 1040);
  m.scale = 1;
  m.primary = true;
  return {m};
}

WindowInput TowerWin(uint64_t id, RectI r, int z) {
  WindowInput w;
  w.id = id;
  w.rect = r;
  w.z = z;
  w.holdsSnow = true;
  return w;
}

SimSettings TowerQuiet() {
  SimSettings s;
  s.windGusts = false;
  s.sparkle = false;
  s.cursorSweep = false;
  s.initialDusting = 0;
  return s;
}

SnowballTower ThreeBallTower(float localX, float radius = 6.f) {
  SnowballTower t;
  for (uint32_t id : {1u, 2u, 3u}) t.ensure(id, localX, radius);
  t.attach(1, 2, localX, radius);  // middle on the base
  t.attach(2, 3, localX, radius);  // top on the middle
  return t;
}
}  // namespace

TEST(tower_three_stacked_balls_become_a_snowman) {
  SnowballTower tower;
  for (uint32_t id : {1u, 2u, 3u}) tower.ensure(id, 100.f, 6.f);
  // Two balls are only a tower; the third one completes it.
  CHECK(tower.attach(1, 2, 104.f, 6.f));  // 4 px off: inside the 60 % tolerance
  CHECK(!tower.completesSnowman(1));
  CHECK(tower.attach(2, 3, 102.f, 6.f));  // the top rests on the middle
  CHECK(tower.completesSnowman(3));
  CHECK(tower.tier(2) == 1 && tower.tier(3) == 2);
  CHECK(tower.root(3) == 1 && tower.children(1) == 1 && tower.children(2) == 1);
  // The tower's real radii become a dressed snowman, stacked without gaps.
  const float H = 5.f * 6.f;  // the engine keeps the base at 0.2 of the height
  const SnowmanDecor sm = MakeSnowmanFromBalls(9, H / 92.f, 0.5f, 6.f / H, 6.f / H, 6.f / H, 3, 2, 3);
  CHECK(sm.layers == 3 && sm.hat == 1 && sm.scarf == 3 && sm.hatColor == 2);
  const SnowmanParts parts = SnowmanProportions(sm);
  CHECK(parts.layers == 3);
  CHECK_NEAR(parts.rb, 0.2f, 1e-4f);
  CHECK_NEAR(parts.rm, 0.2f, 1e-4f);
  CHECK_NEAR(parts.rh, 0.2f, 1e-4f);
  CHECK(parts.cmY < parts.cbY && parts.chY < parts.cmY);  // each tier sits higher
  // A full tower refuses a fourth ball.
  tower.ensure(4, 100.f, 6.f);
  CHECK(!tower.attach(3, 4, 100.f, 6.f));
  // The horizontal tolerance is 60 % of the summed radii, and a bigger ball
  // can only be the base, never rest on a smaller one.
  SnowballTower loose;
  loose.ensure(10, 50.f, 6.f);
  loose.ensure(11, 50.f, 6.f);
  loose.ensure(12, 50.f, 9.f);
  CHECK(!loose.attach(10, 11, 50.f + 8.f, 6.f));
  CHECK(loose.attach(10, 11, 50.f + 7.f, 6.f));
  CHECK(!loose.attach(10, 11, 50.f, 6.f));  // already linked
  CHECK(!loose.attach(10, 12, 50.f, 9.f));
}

TEST(tower_grab_frees_every_ball_above_and_never_restores_the_stack) {
  // Grab the base: both balls above come free, top-down.
  {
    SnowballTower t = ThreeBallTower(200.f);
    const auto dropped = t.detach(1);
    CHECK(dropped.size() == 2 && dropped[0] == 3 && dropped[1] == 2);
    CHECK(t.parent(1) == 0 && t.parent(2) == 0 && t.parent(3) == 0);
    CHECK(t.children(1) == 0 && t.children(2) == 0);
  }
  // Grab the middle: only the top falls; the base keeps no invisible child.
  {
    SnowballTower t = ThreeBallTower(200.f);
    const auto dropped = t.detach(2);
    CHECK(dropped.size() == 1 && dropped[0] == 3);
    CHECK(t.parent(1) == 0 && t.parent(2) == 0 && t.parent(3) == 0);
    CHECK(t.children(1) == 0 && t.children(2) == 0);
  }
  // Grab the top: nothing above it, the tower below stays intact.
  {
    SnowballTower t = ThreeBallTower(200.f);
    CHECK(t.detach(3).empty());
    CHECK(t.tier(2) == 1 && t.children(1) == 1);
  }
  // The freed balls fall under gravity to the edge, well below the stack.
  float y = 500.f - 4.f * 6.f;  // the top ball's centre in the tower
  const float start = y;
  float vy = 0.f;
  for (int i = 0; i < 240; ++i) BallFallStep(y, vy, 500.f, 6.f, 1.f / 120.f);
  CHECK(y > start);
  CHECK_NEAR(y, BallFloorY(500.f, 6.f), 1e-4f);
  CHECK(vy == 0.f);
}

TEST(tower_thrown_ball_dents_the_drift_and_leaves_no_stack_behind) {
  World w;
  w.configure(TowerQuiet());
  w.setMonitors(TowerMonitor());
  auto edge = TowerWin(1, {0, 1040, 600, 1080}, 0);
  edge.isTaskbar = true;
  w.update(0, 0, {edge});
  const auto& pile = w.surface(1)->pile;
  const float x = pile.columnCenter(100);
  for (int i = 80; i <= 120; ++i) w.depositPile(1, pile.columnCenter(i), 15);
  const float before = pile.heightAt(x);
  // Pull the middle ball out of a tower: the top falls free, the thrown ball
  // keeps no link that could drag it (or the tower) back into place.
  SnowballTower t = ThreeBallTower(x);
  const auto dropped = t.detach(2);
  CHECK(dropped.size() == 1 && dropped[0] == 3);
  CHECK(t.parent(2) == 0 && t.parent(3) == 0);
  SnowballRollState ball;
  ball.surface = 1;
  ball.radius = ball.radius0 = 6.f;
  ball.localX = x;
  ball.collectedVolume = 40;
  ball.sweptVolume = 40 * pile.step();
  std::vector<BallDebris> debris;
  w.breakSnowball(ball, {x, 1030.f}, {0, 900}, 7, debris);
  CHECK(before - pile.heightAt(x) > 8.f);  // the crater follows the impact speed
  CHECK(!debris.empty());                   // the ball bursts into particles
  CHECK(t.parent(2) == 0);                  // nothing re-anchors it to the stack
}

TEST(grabbed_tower_ball_stays_airborne_instead_of_snapping_to_the_edge) {
  World w;
  w.configure(TowerQuiet());
  w.setMonitors(TowerMonitor());
  auto edge = TowerWin(1, {0, 1040, 600, 1080}, 0);
  edge.isTaskbar = true;
  w.update(0, 0, {edge});
  const float top = 1040.f;
  SnowballRollState ball;
  ball.surface = 1;
  ball.radius = ball.radius0 = 6.f;
  ball.localX = 100.f;
  ball.lifted = true;
  // A ball grabbed from the middle of a tower hangs ~2r above the edge: the
  // cursor holding it there must not snap it down onto the drift.
  const float y = top - 2.f * ball.radius;
  ball.y = y;
  CHECK(MoveHeldSnowball(w, ball, Vec2(100.f, y)) == SnowballRoll::Held);
  CHECK(ball.lifted);
  CHECK_NEAR(ball.y, y, 1e-3f);
  CHECK(ball.y < top - ball.radius - 4.f);
  // Lowering the cursor onto the edge resumes rolling instead of hovering.
  CHECK(MoveHeldSnowball(w, ball, Vec2(100.f, top - ball.radius)) == SnowballRoll::Held);
  CHECK(!ball.lifted);
  CHECK_NEAR(ball.y, top - ball.radius, 1e-3f);
}

// ---- finished snowmen: dressing, carrying, scattering ------------------------

TEST(snowman_dress_animation_stages_appear_in_order) {
  const SnowmanDress start = SnowmanDressAt(0.f);
  CHECK(start.settle <= 0.001f && start.face <= 0.001f && start.hat <= 0.001f);
  CHECK(!start.done());
  // The balls settle first, then the face/buttons, the nose, the arms, the
  // scarf, and the hat lands last.
  const SnowmanDress early = SnowmanDressAt(0.2f);
  CHECK(early.settle > 0.2f);
  const SnowmanDress mid = SnowmanDressAt(0.45f);
  CHECK(mid.face > 0.9f);
  CHECK(mid.nose > 0.4f && mid.nose < 1.f);
  CHECK(mid.arms > 0.2f && mid.arms < 0.9f);
  CHECK(mid.scarf < 0.2f);
  CHECK(mid.hat <= 0.001f);
  const SnowmanDress late = SnowmanDressAt(0.75f);
  CHECK(late.scarf > 0.8f);
  CHECK(late.hat > 0.3f && late.hat < 1.f);
  // Everything is on after kSnowmanDressSeconds and stays on.
  const SnowmanDress end = SnowmanDressAt(kSnowmanDressSeconds);
  CHECK(end.done());
  CHECK(end.face >= 1.f && end.nose >= 1.f && end.arms >= 1.f && end.scarf >= 1.f && end.hat >= 1.f);
  const SnowmanDress later = SnowmanDressAt(5.f);
  CHECK(later.done() && later.settle >= 1.f);
  // Except for the springy settle, every weight only grows with time.
  float prevFace = -1.f, prevNose = -1.f, prevArms = -1.f, prevScarf = -1.f, prevHat = -1.f;
  float settlePeak = 0.f;
  for (int i = 0; i <= 100; ++i) {
    const SnowmanDress d = SnowmanDressAt(static_cast<float>(i) / 100.f);
    CHECK(d.face >= prevFace - 1e-4f && d.nose >= prevNose - 1e-4f && d.arms >= prevArms - 1e-4f &&
          d.scarf >= prevScarf - 1e-4f && d.hat >= prevHat - 1e-4f);
    prevFace = d.face;
    prevNose = d.nose;
    prevArms = d.arms;
    prevScarf = d.scarf;
    prevHat = d.hat;
    settlePeak = std::max(settlePeak, d.settle);
  }
  CHECK(settlePeak > 1.02f);  // the balls land with a small springy bounce
}

TEST(snowman_carry_grabs_follows_and_throws) {
  SnowmanCarry c;
  c.grab({400.f, 500.f}, {420.f, 460.f});  // grabbed 20 px right, 40 px above the base
  CHECK(c.held && !c.flying);
  c.drag({460.f, 430.f});  // the snowman follows the pointer, keeping the offset
  CHECK_NEAR(c.pos.x, 440.f, 1e-4f);
  CHECK_NEAR(c.pos.y, 470.f, 1e-4f);
  // A gentle release just falls and lands back on the edge, still whole.
  c.release({0.f, 0.f});
  CHECK(!c.held && c.flying);
  float landingVy = 0.f;
  for (int i = 0; i < 240 && c.flying; ++i) {
    c.step(1.f / 120.f);
    if (c.pos.y >= 500.f) {
      landingVy = c.vy;
      c.land({c.pos.x, 500.f});
    }
  }
  CHECK(!c.flying);
  CHECK(landingVy > 0.f);
  CHECK(!SnowmanShatters(landingVy));
  // A throw keeps the pointer impulse and then pulls down under gravity.
  SnowmanCarry t;
  t.grab({300.f, 500.f}, {300.f, 500.f});
  t.release({900.f, -300.f});
  CHECK(t.vx == 900.f && t.vy == -300.f);
  for (int i = 0; i < 4; ++i) t.step(1.f / 120.f);
  CHECK(t.pos.x > 300.f);
  CHECK(t.vy > -300.f);
  // A short drop stays whole; a long fall or a hard throw scatters the balls.
  const float gentle = std::sqrt(2.f * kSnowmanGravity * 60.f);    // ~537 px/s
  const float hard = std::sqrt(2.f * kSnowmanGravity * 300.f);     // ~1200 px/s
  CHECK(!SnowmanShatters(gentle));
  CHECK(SnowmanShatters(hard));
  CHECK(SnowmanShatters(2000.f));  // a violent throw always breaks it
}

TEST(snowman_scatters_into_three_rolled_balls) {
  // The balls keep the radii the user rolled: a 60 px snowman from 12 / 9 / 7 px balls.
  const SnowmanDecor sm = MakeSnowmanFromBalls(3, 1.f, 0.5f, 12.f / 60.f, 9.f / 60.f, 7.f / 60.f, 3, 1, 1);
  const SnowmanBalls b = SnowmanBallSizes(sm, 60.f);
  CHECK(b.count == 3);
  CHECK_NEAR(b.radius[0], 12.f, 1e-3f);
  CHECK_NEAR(b.radius[1], 9.f, 1e-3f);
  CHECK_NEAR(b.radius[2], 7.f, 1e-3f);
  // A two-tier snowman scatters into two balls.
  const SnowmanDecor two = MakeSnowmanFromBalls(4, 1.f, 0.5f, 0.2f, 0.f, 0.12f, 2, 1, 1);
  const SnowmanBalls t = SnowmanBallSizes(two, 92.f);
  CHECK(t.count == 2);
  CHECK(t.radius[1] == 0.f);
  CHECK_NEAR(t.radius[0], 0.2f * 92.f, 1e-3f);
  CHECK_NEAR(t.radius[2], 0.12f * 92.f, 1e-3f);
}

TEST(snowman_lean_is_isolated_per_instance) {
  SnowmanLean clicked, neighbour;
  clicked.kick(2.5f);  // a click gives the spring velocity, not an instant angle
  CHECK(clicked.angle == 0.f);
  for (int i = 0; i < 30; ++i) {
    clicked.step(1.f / 120.f);
    neighbour.step(1.f / 120.f);
  }
  CHECK(std::fabs(clicked.angle) > 0.01f);
  CHECK(neighbour.angle == 0.f && neighbour.vel == 0.f);  // the neighbour never moves
  // The rock overshoots once and settles back upright.
  float peak = 0.f;
  for (int i = 0; i < 600; ++i) {
    clicked.step(1.f / 120.f);
    peak = std::max(peak, std::fabs(clicked.angle));
  }
  CHECK(peak > 0.03f && peak <= kSnowmanLeanLimit + 1e-4f);
  CHECK(std::fabs(clicked.angle) < 0.005f && std::fabs(clicked.vel) < 0.01f);
  // Even a violent landing is clamped - the snowman rocks, never falls flat -
  // and a third instance stays perfectly still the whole time.
  SnowmanLean violent, still;
  violent.kick(400.f);
  for (int i = 0; i < 240; ++i) {
    violent.step(1.f / 120.f);
    still.step(1.f / 120.f);
  }
  CHECK(std::fabs(violent.angle) <= kSnowmanLeanLimit + 1e-4f);
  CHECK(still.angle == 0.f && still.vel == 0.f);
}

TEST(snowman_shatter_scatters_its_clothes_physics) {
  const SnowmanDecor sm = MakeSnowmanFromBalls(5, 1.f, 0.5f, 0.2f, 0.15f, 0.112f, 3, 3, 4);
  const float height = 92.f;
  const Vec2 base(400.f, 500.f);
  auto props = SpawnSnowmanProps(sm, base, height, 42u);
  // The hat, the carrot, the scarf, both twig arms and five pieces of coal.
  CHECK(props.size() == 10);
  int hat = 0, carrot = 0, scarf = 0, armL = 0, armR = 0, coal = 0;
  for (const auto& p : props) {
    switch (p.kind) {
      case SnowmanPropKind::Hat: ++hat; CHECK(p.vy < 0.f); break;  // knocked upward
      case SnowmanPropKind::Carrot: ++carrot; break;
      case SnowmanPropKind::Scarf: ++scarf; break;
      case SnowmanPropKind::ArmLeft: ++armL; CHECK(p.vx < 0.f); break;
      case SnowmanPropKind::ArmRight: ++armR; CHECK(p.vx > 0.f); break;
      case SnowmanPropKind::Coal: ++coal; break;
    }
    CHECK(p.vx != 0.f || p.vy != 0.f);            // every piece flies off
    CHECK(p.maxLife >= 5.f && p.maxLife <= 8.f);  // it lies on the snow for a while
    CHECK(p.pos.y <= base.y);                     // spawned at its snowman position
    CHECK(p.pos.x > base.x - 0.5f * height && p.pos.x < base.x + 0.5f * height);
    CHECK(p.size > 0.05f);
    if (p.kind == SnowmanPropKind::Hat) CHECK(p.palette == 3);    // colours travel with the clothes
    if (p.kind == SnowmanPropKind::Scarf) CHECK(p.palette == 4);
  }
  CHECK(hat == 1 && carrot == 1 && scarf == 1 && armL == 1 && armR == 1 && coal == 5);
  // Gravity brings them down; they land ON the snow and stop there.
  const float floorY = 560.f;
  for (auto& p : props) {
    for (int i = 0; i < 1200 && !p.landed; ++i) AdvanceSnowmanProp(p, 1.f / 120.f, floorY);
    CHECK(p.landed);
    CHECK_NEAR(p.pos.y, floorY, 1e-3f);  // rests on the surface, never below it
    CHECK(p.vy == 0.f && p.vr == 0.f);
    // The pose freezes at the angle it landed on.
    const float landedRot = p.rot;
    AdvanceSnowmanProp(p, 1.f / 60.f, floorY);
    CHECK_NEAR(p.rot, landedRot, 1e-5f);
    CHECK_NEAR(p.pos.y, floorY, 1e-3f);
  }
  // It lies for a few seconds, then fades to nothing and the caller drops it.
  for (auto& p : props) {
    CHECK(PropAlpha(p) >= 0.999f);
    while (p.life < p.maxLife * 0.9f) AdvanceSnowmanProp(p, 1.f / 60.f, floorY);
    CHECK(PropAlpha(p) < 0.6f);
    bool alive = true;
    while (alive) alive = AdvanceSnowmanProp(p, 1.f / 60.f, floorY);
    CHECK(!alive && p.life >= p.maxLife);
    CHECK(PropAlpha(p) <= 0.f);
  }
}

TEST(snowman_hard_impact_retires_it_in_the_same_tick) {
  const SnowmanDecor sm = MakeSnowmanFromBalls(5, 1.f, 0.5f, 0.2f, 0.15f, 0.112f, 3, 3, 4);
  const float height = 92.f;
  // Above the shatter threshold the landing tick scatters the snowman: it is
  // gone in that same tick and never spends a frame standing on the drift, so
  // no render can show a one-frame ghost of it.
  const SnowmanLanding hard = LandFinishedSnowman(sm, height, kSnowmanShatterSpeed + 50.f);
  CHECK(hard.scattered && !hard.landed);
  CHECK(hard.ballCount == 3);
  CHECK(hard.ballRadius[0] > hard.ballRadius[1] && hard.ballRadius[1] > hard.ballRadius[2]);
  // The clothes leave on that very tick too: the full ten props appear at once.
  const auto props = SpawnSnowmanProps(sm, {400.f, 500.f}, height, 9u);
  CHECK(props.size() == 10);
  // A gentle landing is the other half of the same decision: it stays upright.
  const SnowmanLanding soft = LandFinishedSnowman(sm, height, kSnowmanShatterSpeed - 50.f);
  CHECK(soft.landed && !soft.scattered);
  CHECK(soft.ballCount == 0);
  // Exactly at the threshold the snowman already scatters (a "shards" boundary,
  // never an ambiguous frame where both outcomes are possible).
  const SnowmanLanding edge = LandFinishedSnowman(sm, height, kSnowmanShatterSpeed);
  CHECK(edge.scattered && !edge.landed);
  // A two-tier snowman scatters into its two real balls, never into three.
  const SnowmanDecor two = MakeSnowmanFromBalls(5, 1.f, 0.5f, 0.2f, 0.f, 0.16f, 2, 3, 4);
  const SnowmanLanding pair = LandFinishedSnowman(two, height, kSnowmanShatterSpeed + 400.f);
  CHECK(pair.scattered && pair.ballCount == 2 && pair.ballRadius[1] == 0.f && pair.ballRadius[2] > 0.f);
}

TEST(snowman_scatter_stays_at_the_impact_point) {
  const SnowmanDecor sm = MakeSnowmanFromBalls(5, 1.f, 0.5f, 0.2f, 0.15f, 0.112f, 3, 3, 4);
  const float height = 92.f;
  const Vec2 impact(650.f, 700.f);  // an arbitrary spot, far away from the origin
  ScatteredBall balls[3];
  const int n = SnowmanScatterBalls(sm, height, impact, 0.f, 1920.f, balls);
  CHECK(n == 3);
  for (int i = 0; i < n; ++i) {
    // Every ball appears around the hit point, never in the bottom-left corner.
    CHECK(balls[i].localX > 600.f && balls[i].localX < 700.f);
    CHECK(balls[i].flightX > 600.f && balls[i].flightX < 700.f);
    CHECK(balls[i].y < impact.y + 1.f);  // at its layer's height on the snowman
    CHECK(balls[i].vx != 0.f || balls[i].vy != 0.f);
  }
  // The clothes spawn around the same point too.
  const auto props = SpawnSnowmanProps(sm, impact, height, 3u);
  CHECK(props.size() == 10);
  for (const auto& p : props) {
    CHECK(p.pos.x > 600.f && p.pos.x < 700.f);
    CHECK(p.pos.y < impact.y + 1.f);
  }
  // A hit near the left edge keeps the balls inside the canvas instead of
  // clamping them to a corner-like spot.
  ScatteredBall edgeBalls[3];
  const int m = SnowmanScatterBalls(sm, height, Vec2(2.f, 700.f), 0.f, 1920.f, edgeBalls);
  CHECK(m == 3);
  for (int i = 0; i < m; ++i) CHECK(edgeBalls[i].localX >= edgeBalls[i].radius - 1e-3f);
}
