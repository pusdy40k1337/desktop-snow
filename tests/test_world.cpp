#include <algorithm>
#include <cmath>
#include <vector>

#include "../src/core/actors.h"
#include "../src/core/decor.h"
#include "../src/core/snowball.h"
#include "../src/core/strings.h"
#include "../src/core/theme.h"
#include "../src/core/world.h"
#include "test.h"

using namespace snow;

static std::vector<MonitorInfo> OneMonitor() {
  MonitorInfo m;
  m.id = "M1";
  m.rect = RectI(0, 0, 1920, 1080);
  m.work = RectI(0, 0, 1920, 1040);
  m.scale = 1;
  m.primary = true;
  return {m};
}

static WindowInput Win(uint64_t id, RectI r, int z) {
  WindowInput w;
  w.id = id;
  w.rect = r;
  w.z = z;
  w.holdsSnow = true;
  return w;
}

static SimSettings Quiet() {
  SimSettings s;
  s.windGusts = false;
  s.sparkle = false;
  s.cursorSweep = false;
  s.initialDusting = 0;
  return s;
}

TEST(world_snow_accumulates_on_window_top_edge) {
  World w;
  w.configure(Quiet());
  w.setMonitors(OneMonitor());
  std::vector<WindowInput> wins = {Win(1, RectI(400, 500, 1400, 900), 0)};
  double t = 0;
  for (int f = 0; f < 60 * 120; ++f) {
    t += 1 / 60.0;
    w.update(t, 1 / 60.f, wins);
  }
  const Surface* s = w.surface(1);
  CHECK(s != nullptr);
  CHECK(s->pile.mass() > 100.f);
  CHECK(s->pile.peak() <= 34.f + 1e-3f);
  // The pile's base is exactly the window's top edge.
  CHECK(World::BaseY(*s, 900) == 500.f);
}

TEST(world_pile_follows_window_exactly) {
  World w;
  SimSettings set = Quiet();
  set.initialDusting = 0.3f;
  w.configure(set);
  w.setMonitors(OneMonitor());
  std::vector<WindowInput> wins = {Win(1, RectI(400, 500, 1400, 900), 0)};
  w.update(0.016, 1 / 60.f, wins);
  float massBefore = w.surface(1)->pile.mass();
  // Slow drag: 300 px/s for 2 s. Pile must stay attached and in place.
  double t = 0.016;
  for (int f = 0; f < 120; ++f) {
    t += 1 / 60.0;
    int dx = static_cast<int>(std::lround(300 * (t - 0.016)));
    wins[0].rect = RectI(400 + dx, 500 + dx / 3, 1400 + dx, 900 + dx / 3);
    wins[0].velocity = Vec2(300, 100);
    w.update(t, 1 / 60.f, wins);
    const Surface* s = w.surface(1);
    CHECK(s->rect == wins[0].rect);
    CHECK(World::BaseY(*s, static_cast<float>(wins[0].rect.left + 500)) == static_cast<float>(wins[0].rect.top));
  }
  CHECK(w.surface(1)->pile.mass() >= massBefore * 0.95f);
  CHECK(w.stats().bursts == 0);
}

TEST(world_fast_fling_scatters_and_regrows) {
  World w;
  SimSettings set = Quiet();
  set.initialDusting = 0.4f;
  w.configure(set);
  w.setMonitors(OneMonitor());
  std::vector<WindowInput> wins = {Win(1, RectI(400, 500, 1400, 900), 0)};
  w.update(0.016, 1 / 60.f, wins);
  float before = w.surface(1)->pile.mass();
  CHECK(before > 100.f);
  wins[0].velocity = Vec2(2400, 0);
  w.update(0.033, 1 / 60.f, wins);
  float after = w.surface(1)->pile.mass();
  CHECK(after < before * 0.2f);
  CHECK(w.stats().debris > 50);
  CHECK(w.stats().bursts == 1);
  // Window rests: after the regrow delay the pile grows back.
  wins[0].velocity = Vec2();
  double t = 0.033;
  for (int f = 0; f < 60 * 20; ++f) {
    t += 1 / 60.0;
    w.update(t, 1 / 60.f, wins);
  }
  CHECK(w.surface(1)->pile.mass() > after * 3.f);
}

TEST(world_shake_uses_measured_motion_without_shifting_the_simulation_to_prediction) {
  World world;
  SimSettings set = Quiet();
  set.growth = 0.f;
  world.configure(set);
  world.setMonitors(OneMonitor());

  const RectI start(400, 500, 700, 900);
  std::vector<WindowInput> windows = {Win(1, start, 0)};
  world.update(0.0, 0.f, windows);
  world.depositPile(1, 150.f, 30.f);
  const auto heights = world.surface(1)->pile.heights();
  const float before = world.surface(1)->pile.mass();
  const float peak = world.surface(1)->pile.peak();

  MotionTracker motion;
  motion.addSample(0.0, Vec2d(start.left, start.top));
  motion.addSample(0.012, Vec2d(start.left + 45, start.top));
  motion.addSample(0.030, Vec2d(start.left + 125, start.top));
  windows[0].rect = start.offset(125, 0);
  windows[0].velocity = Vec2(static_cast<float>(motion.velocity().x), 0.f);
  windows[0].accel = static_cast<float>(motion.accelMagnitude());
  CHECK(motion.predict(0.046, 0.030).x > windows[0].rect.left);

  world.update(0.046, 0.f, windows);
  CHECK(world.surface(1)->rect == windows[0].rect);
  CHECK(world.surface(1)->shakeRevision == 1);
  CHECK(world.surface(1)->pile.mass() < before);
  CHECK(world.surface(1)->pile.peak() < peak);
  CHECK(world.stats().debris > 0);
  const auto& pile = world.surface(1)->pile;
  std::vector<float> airborne(heights.size());
  for (const Particle& p : world.particles()) {
    if (p.kind == ParticleKind::Debris)
      airborne[pile.columnAt(p.x - windows[0].rect.left)] += p.snowMass / pile.step();
  }
  for (int i = 0; i < pile.columns(); ++i)
    CHECK_NEAR(heights[i] - pile.height(i), airborne[i], 1e-5);
}

TEST(world_shake_spawns_nothing_from_empty_or_thin_drifts) {
  for (float mass : {0.f, 3.f}) {
    World world;
    SimSettings set = Quiet();
    set.growth = 0.f;
    world.configure(set);
    world.setMonitors(OneMonitor());
    std::vector<WindowInput> windows = {Win(1, RectI(400, 500, 700, 900), 0)};
    world.update(0.0, 0.f, windows);
    world.depositPile(1, 150.f, mass);
    const auto& pile = world.surface(1)->pile;
    const float before = pile.mass();
    CHECK(pile.peak() < 1.5f);
    windows[0].velocity = Vec2(2400.f, 0.f);
    windows[0].accel = 15000.f;
    world.update(0.016, 0.f, windows);
    CHECK(world.stats().debris == 0);
    CHECK(world.stats().bursts == 0);
    CHECK(world.surface(1)->shakeRevision == 0);
    CHECK(pile.mass() == before);
  }
}

TEST(world_drag_sheds_continuously_at_measured_bounds_and_stops_on_release) {
  World world;
  SimSettings set = Quiet();
  set.snowing = false;
  world.configure(set);
  world.setMonitors(OneMonitor());
  const RectI start(400, 500, 700, 900);
  std::vector<WindowInput> windows = {Win(1, start, 0)};
  world.update(0.0, 0.f, windows);
  for (float x = 1.5f; x < 300.f; x += 3.f) world.depositPile(1, x, 20.f);

  windows.front().dragging = true;
  windows.front().velocity = Vec2(3000.f, 600.f);
  float priorMass = world.surface(1)->pile.mass();
  constexpr float dt = 1.f / 60.f;
  for (int frame = 1; frame <= 4; ++frame) {
    windows.front().rect = start.offset(20 * frame, 10 * frame);
    world.update(frame * dt, dt, windows);
    const Surface& surface = *world.surface(1);
    CHECK(surface.rect == windows.front().rect);
    CHECK(surface.pile.mass() < priorMass);
    CHECK(surface.pile.mass() > priorMass * 0.9f);
    CHECK(!surface.resizing);
    CHECK(surface.shakeRevision == 0);
    priorMass = surface.pile.mass();
  }
  CHECK(world.stats().debris > 0);
  CHECK(world.stats().bursts == 0);
  const auto trailCount = [&world] {
    return std::count_if(world.particles().begin(), world.particles().end(),
                         [](const Particle& p) { return p.sourceSurface == 1; });
  };
  CHECK(trailCount() > 0);
  bool rising = false, descending = false;
  for (const Particle& p : world.particles()) {
    if (p.sourceSurface == 0) continue;  // ordinary snow spilling off the ends
    CHECK(p.vx < 0.f && p.alpha == 1.f);
    rising = rising || p.vy < 0.f;
    descending = descending || p.vy > 0.f;
  }
  CHECK(rising && descending);

  const auto trailBeforeRelease = trailCount();
  windows.front().dragging = false;
  windows.front().rect = start.offset(85, 43);
  windows.front().velocity = {};
  world.update(5 * dt, dt, windows);
  CHECK(world.surface(1)->rect == windows.front().rect);
  CHECK(trailCount() == trailBeforeRelease);
  CHECK(world.stats().bursts == 0);
}

TEST(window_snow_mass_survives_budget_and_long_flight_and_lands_on_the_first_lower_edge) {
  World world;
  SimSettings set = Quiet();
  set.snowing = false;
  set.inherit = 0.f;
  set.maxParticles = 1;
  world.configure(set);
  auto monitors = OneMonitor();
  monitors[0].rect.bottom = 3600;
  monitors[0].work.bottom = 3560;
  world.setMonitors(monitors);
  std::vector<WindowInput> windows = {Win(1, RectI(100, 250, 1100, 650), 0),
                                     Win(2, RectI(100, 2800, 1100, 3100), 2),
                                     Win(3, RectI(0, 3560, 1920, 3600), 1)};
  windows.back().isTaskbar = true;
  world.update(0.0, 0.f, windows);
  world.depositPile(1, 500.f, 24.f);
  const float before = world.surface(1)->pile.mass();
  windows[0].dragging = true;
  windows[0].velocity.x = 3000.f;
  constexpr float dt = 1.f / 60.f;
  world.update(dt, dt, windows);
  CHECK(world.particles().size() == 1);
  const Particle initial = world.particles().front();
  CHECK(initial.snowMass > 0.f && initial.vy < 0.f && initial.alpha == 1.f);
  const float leftOnSource = world.surface(1)->pile.mass();
  // Particle.snowMass is volume; the heightmap is in height units.
  CHECK_NEAR(leftOnSource + initial.snowMass / world.surface(1)->pile.step(), before, 1e-4);
  world.update(2 * dt, dt, windows);  // the single particle slot is in use
  CHECK(world.particles().size() == 1);
  CHECK_NEAR(world.surface(1)->pile.mass(), leftOnSource, 1e-4);
  CHECK(world.particles().front().y < initial.y);
  CHECK_NEAR(world.particles().front().vy, initial.vy + initial.gravity * dt, 1e-4);

  windows[0].velocity = {};
  windows[0].dragging = false;
  for (int frame = 3; frame <= 66; ++frame) world.update(frame * dt, dt, windows);
  CHECK(world.particles().size() == 1);  // past the old timeout and still in flight
  CHECK(world.particles().front().y > windows[0].rect.bottom);
  CHECK(world.particles().front().alpha == 1.f);
  CHECK_NEAR(world.surface(1)->pile.mass(), leftOnSource, 1e-3);
  for (int frame = 67; frame <= 150; ++frame) world.update(frame * dt, dt, windows);
  CHECK(world.particles().empty());
  CHECK_NEAR(world.surface(2)->pile.mass(), initial.snowMass / world.surface(2)->pile.step(), 1e-4);
  CHECK(world.surface(3)->pile.mass() == 0.f);
}

TEST(window_snow_past_the_desktop_edge_disappears_without_taskbar_return) {
  World world;
  SimSettings set = Quiet();
  set.snowing = false;
  set.inherit = 1.f;
  set.taskbarMaxHeight = 0.f;
  world.configure(set);
  world.setMonitors(OneMonitor());

  auto source = Win(1, RectI(0, 160, 300, 450), 0);
  auto taskbar = Win(2, RectI(0, 1040, 1920, 1080), 1);
  taskbar.isTaskbar = true;
  world.update(0.0, 0.f, {source});
  world.depositPile(1, 80.f, 30.f);
  source.dragging = true;
  source.velocity.x = 1800.f;
  world.update(0.1, 0.1f, {source});
  float airborne = 0.f;
  for (const Particle& p : world.particles()) {
    if (p.sourceSurface != 1) continue;
    CHECK(p.x < 0.f);
    airborne += p.snowMass / p.sourceStep;  // volume -> height units
  }
  CHECK(airborne > 0.f);
  source.velocity = {};
  source.dragging = false;
  for (int frame = 2; frame <= 20; ++frame) world.update(frame * 0.1, 0.1f, {source});
  CHECK(world.particles().empty());
  world.update(2.1, 0.1f, {source, taskbar});
  CHECK(world.surface(2)->pile.mass() == 0.f);  // past the edge: gone, not re-dropped
  set.taskbarMaxHeight = 40.f;
  world.configure(set);
  world.update(2.2, 0.1f, {source, taskbar});
  CHECK(world.surface(2)->pile.mass() == 0.f);  // still no refill from off-screen snow
}

TEST(world_snowball_grows_by_mass_between_dry_endpoints_on_both_surfaces) {
  for (const bool taskbar : {false, true}) {
    World world;
    SimSettings set = Quiet();
    set.snowing = false;
    world.configure(set);
    world.setMonitors(OneMonitor());
    auto edge = Win(1, taskbar ? RectI(0, 1040, 300, 1080) : RectI(300, 500, 600, 900), 0);
    edge.isTaskbar = taskbar;
    world.update(0.0, 0.f, {edge});
    world.depositPile(1, 100.f, 180.f);
    const PileModel& pile = world.surface(1)->pile;
    CHECK(pile.heightAt(60.f) == 0.f && pile.heightAt(140.f) == 0.f);
    const float before = pile.mass();
    SnowballRollState ball;
    ball.surface = 1;
    ball.localX = 60.f;
    ball.radius0 = ball.radius = 5.f;
    ball.y = static_cast<float>(edge.rect.top) - ball.radius;
    const float pointerY = edge.rect.top - ball.radius;  // horizontal drag at the surface
    float pointerX = edge.rect.left + 140.f;
    CHECK(MoveHeldSnowball(world, ball, Vec2(pointerX, pointerY)) == SnowballRoll::Held);
    CHECK(ball.radius > ball.radius0);
    CHECK_NEAR(kPi * (ball.radius * ball.radius - ball.radius0 * ball.radius0), before - pile.mass(), 1e-4);
    CHECK(ball.y == edge.rect.top - ball.radius);
    const float radius = ball.radius;
    pointerX = edge.rect.left + 60.f;
    CHECK(MoveHeldSnowball(world, ball, Vec2(pointerX, pointerY - 5.f)) == SnowballRoll::Held);
    CHECK_NEAR(ball.radius, radius, 2.0f);  // a bigger ball may nibble leftover shoulders

    edge.rect = edge.rect.offset(0, -18);
    world.update(0.016, 0.f, {edge});
    CHECK(MoveHeldSnowball(world, ball, std::nullopt) == SnowballRoll::Held);
    CHECK(ball.y == edge.rect.top - ball.radius);
    CHECK(MoveHeldSnowball(world, ball, Vec2(pointerX, pointerY + 5.f)) == SnowballRoll::Held);
    CHECK(ball.y == edge.rect.top - ball.radius && ball.surface == edge.id);
    CHECK_NEAR(ball.radius, radius, 2.0f);  // a bigger ball may nibble leftover shoulders

    world.depositPile(1, 295.f, 30.f);
    CHECK(MoveHeldSnowball(world, ball, Vec2(edge.rect.right, pointerY + 5.f)) == SnowballRoll::Held);
    CHECK(ball.radius > radius);
    CHECK(MoveHeldSnowball(world, ball, Vec2(edge.rect.right + 400.f, pointerY + 20.f)) == SnowballRoll::FellRight);
    CHECK(ball.flightX == edge.rect.right && ball.y == edge.rect.top - ball.radius);
  }
}

TEST(world_occluded_columns_do_not_accumulate) {
  World w;
  w.configure(Quiet());
  w.setMonitors(OneMonitor());
  // Window 2 (on top) covers the middle of window 1's top edge.
  std::vector<WindowInput> wins = {Win(2, RectI(700, 300, 1000, 800), 0), Win(1, RectI(400, 500, 1400, 900), 1)};
  double t = 0;
  for (int f = 0; f < 60 * 60; ++f) {
    t += 1 / 60.0;
    w.update(t, 1 / 60.f, wins);
  }
  const Surface* s = w.surface(1);
  CHECK(s != nullptr);
  int covered = s->pile.columnAt(850 - 400);
  CHECK(!s->exposed[static_cast<size_t>(covered)]);
  CHECK(s->pile.height(covered) < 1.f);
  CHECK(s->pile.height(s->pile.columnAt(100)) > 1.f);
}

TEST(world_maximized_like_window_at_screen_top_has_no_snow) {
  World w;
  w.configure(Quiet());
  w.setMonitors(OneMonitor());
  std::vector<WindowInput> wins = {Win(1, RectI(0, 0, 1920, 1040), 0)};
  double t = 0;
  for (int f = 0; f < 600; ++f) {
    t += 1 / 60.0;
    w.update(t, 1 / 60.f, wins);
  }
  const Surface* s = w.surface(1);
  CHECK(s == nullptr || s->pile.mass() < 1e-3f);
}

TEST(world_minimised_window_sheds_its_snow_and_is_removed) {
  World w;
  SimSettings set = Quiet();
  set.initialDusting = 0.4f;
  w.configure(set);
  w.setMonitors(OneMonitor());
  std::vector<WindowInput> wins = {Win(1, RectI(400, 500, 1400, 900), 0)};
  w.update(0.016, 1 / 60.f, wins);
  CHECK(w.surface(1) != nullptr);
  const size_t debrisBefore = w.stats().debris;
  std::vector<WindowInput> none;
  w.update(0.033, 1 / 60.f, none);  // minimised: the drift becomes falling snow
  CHECK(w.surface(1) == nullptr);
  CHECK(static_cast<size_t>(w.stats().debris) > debrisBefore);
  w.update(0.05, 1 / 60.f, wins);   // restored: a fresh, empty drift
  CHECK(w.surface(1) != nullptr);
  CHECK(w.surface(1)->pile.mass() < 400.f);
  w.windowDestroyed(1);
  CHECK(w.surface(1) == nullptr);
}

TEST(world_resize_resamples_pile) {
  World w;
  SimSettings set = Quiet();
  set.initialDusting = 0.4f;
  w.configure(set);
  w.setMonitors(OneMonitor());
  std::vector<WindowInput> wins = {Win(1, RectI(400, 500, 1400, 900), 0)};
  w.update(0.016, 1 / 60.f, wins);
  float m = w.surface(1)->pile.mass();
  wins[0].rect.right = 1600;  // drag the right edge outward
  w.update(0.033, 1 / 60.f, wins);
  // Widening adds zero columns at once, without stretching the drift.
  CHECK(w.surface(1)->pile.width() == 1200.f);
  CHECK(w.surface(1)->pile.mass() >= m * 0.98f);
}

TEST(world_flake_count_scales_with_intensity) {
  World a, b;
  SimSettings s = Quiet();
  a.configure(s);
  s.intensity = 0.5f;
  b.configure(s);
  a.setMonitors(OneMonitor());
  b.setMonitors(OneMonitor());
  std::vector<WindowInput> none;
  a.update(0.016, 1 / 60.f, none);
  b.update(0.016, 1 / 60.f, none);
  CHECK(a.stats().flakes > 0);
  CHECK_NEAR(static_cast<double>(b.stats().flakes) / a.stats().flakes, 0.5, 0.02);
}

TEST(world_cursor_sweeps_snow) {
  World w;
  SimSettings set = Quiet();
  set.initialDusting = 0.5f;
  set.cursorSweep = true;
  w.configure(set);
  w.setMonitors(OneMonitor());
  std::vector<WindowInput> wins = {Win(1, RectI(400, 500, 1400, 900), 0)};
  w.update(0.016, 1 / 60.f, wins);
  float before = w.surface(1)->pile.mass();
  for (int f = 0; f < 30; ++f) {
    w.setCursor(Vec2(450.f + f * 30.f, 495.f), true);  // 1800 px/s along the pile
    w.update(0.033 + f / 60.0, 1 / 60.f, wins);
  }
  CHECK(w.surface(1)->pile.mass() < before * 0.85f);
}

TEST(theme_twinkle_respects_flash_limit) {
  for (float rate : {0.2f, 0.8f, 5.f, 50.f}) {
    std::vector<float> samples;
    for (int i = 0; i < 240 * 10; ++i) samples.push_back(Twinkle(i / 240.0, 0.3f, rate, false));
    int flashes = CountFlashes(samples, 0.1f);
    CHECK_MSG(flashes <= 3 * 10, "at most 3 flashes per second");
    CHECK(flashes <= 9);  // clamped to 0.8 Hz -> <= 8 in 10 s
  }
  CHECK(Twinkle(1.23, 0.1f, 0.5f, true) == 1.f);
}

TEST(theme_night_factor) {
  CHECK(NightFactor(12, 0) == 0.f);
  CHECK(NightFactor(23, 0) == 1.f);
  CHECK(NightFactor(3, 0) == 1.f);
  float dusk = NightFactor(17, 30);
  CHECK(dusk > 0.f && dusk < 1.f);
}

TEST(decor_anchor_matching) {
  WindowAnchor a;
  a.process = "notepad.exe";
  a.className = "Notepad";
  a.title = "*shopping.txt - Notepad";
  a.hwnd = 0x10;
  WindowIdentity same{0x10, "notepad.exe", "Notepad", "shopping.txt - Notepad", false};
  WindowIdentity reopened{0x99, "notepad.exe", "Notepad", "shopping.txt - Notepad", false};
  WindowIdentity otherDoc{0x98, "notepad.exe", "Notepad", "todo.txt - Notepad", false};
  WindowIdentity otherApp{0x10, "chrome.exe", "Chrome_WidgetWin_1", "shopping.txt - Notepad", false};
  int s1 = AnchorMatchScore(a, same), s2 = AnchorMatchScore(a, reopened), s3 = AnchorMatchScore(a, otherDoc),
      s4 = AnchorMatchScore(a, otherApp);
  CHECK(s1 > s2 && s2 > s3);
  CHECK(s3 >= kAnchorMinScore);  // safe fallback: same app, different document
  CHECK(s4 == 0);                // never another process, even with the same handle
  WindowAnchor tb;
  tb.taskbar = true;
  CHECK(AnchorMatchScore(tb, WindowIdentity{1, "explorer.exe", "Shell_TrayWnd", "", true}) == 100);
}

TEST(decor_tree_geometry) {
  Vec2 base(500, 900);
  float h = 230;
  TreeBox b = TreeBounds(base, h);
  CHECK_NEAR(b.right - b.left, kTreeArtWidth/kTreeArtHeight * h, 1e-3);
  float u, v;
  Vec2 p = TreeLocalToScreen(base, h, 0.3f, 0.6f);
  CHECK(TreeScreenToLocal(base, h, p, u, v));
  CHECK_NEAR(u, 0.3, 1e-5);
  CHECK_NEAR(v, 0.6, 1e-5);
  CHECK(TreeFoliageContains(0.5f, 0.5f));
  CHECK(!TreeFoliageContains(0.05f, 0.2f));
}

TEST(decor_palette_fits_and_hits) {
  RectI work(0, 0, 1024, 728);
  PaletteLayout l = LayoutPalette(work, 1.5f);
  CHECK(l.buttons.size() == static_cast<size_t>(Tool::Count));
  CHECK(l.bar.left >= 0 && l.bar.right <= 1024);
  Tool t;
  const RectI& r = l.buttons[3].rect;
  CHECK(PaletteHit(l, r.left + 2, r.top + 2, t) && t == Tool::CandyCane);
  CHECK(!PaletteHit(l, 1, 700, t));
}

TEST(strings_complete_and_resolved) {
  for (int i = 0; i < static_cast<int>(Str::Count); ++i) {
    for (Lang l : {Lang::En, Lang::Ru, Lang::Uk}) CHECK(Tr(static_cast<Str>(i), l)[0] != '\0');
  }
  CHECK(ResolveLanguage("auto", 0x19) == Lang::Ru);
  CHECK(ResolveLanguage("auto", 0x22) == Lang::Uk);
  CHECK(ResolveLanguage("auto", 0x09) == Lang::En);
  CHECK(ResolveLanguage("uk", 0x09) == Lang::Uk);
}

TEST(actors_santa_and_yeti_lifecycle) {
  ActorSystem a;
  std::vector<MonitorInfo> mons = OneMonitor();
  std::vector<SnowmanSpot> spots = {{7, Vec2(900, 500), 0}};
  CHECK(a.trigger(ActorKind::Santa, 0, mons, spots));
  double t = 0;
  for (; t < 9; t += 1 / 60.0) a.update(t, 1 / 60.f, mons, spots);
  CHECK(!a.santa().active);
  CHECK(a.trigger(ActorKind::Yeti, t, mons, spots));
  bool scared = false, landed = false;
  for (double e = t + 30; t < e; t += 1 / 60.0) {
    a.update(t, 1 / 60.f, mons, spots);
    uint32_t id;
    float dir;
    Vec2 at;
    if (a.popSnowmanScare(id, dir)) scared = id == 7;
    if (a.popLanding(at)) landed = true;
    if (!a.yeti().active) break;
  }
  CHECK(scared);
  CHECK(landed);
  CHECK(!a.yeti().active);
  CHECK(!a.trigger(ActorKind::Yeti, t, mons, {}));  // nobody to hunt
}

TEST(world_cursor_breeze_pushes_falling_flakes) {
  World w;
  SimSettings set = Quiet();
  set.snowing = true;
  set.intensity = 1.f;
  set.cursorBreeze = 1.f;  // slider at 100 %: the strongest allowed draught
  w.configure(set);
  w.setMonitors(OneMonitor());
  std::vector<WindowInput> none;
  for (int i = 0; i < 120; ++i) w.update(i / 60.0, 1 / 60.f, none);
  w.setCursor(Vec2(300.f, 300.f), true);
  w.setCursor(Vec2(1500.f, 300.f), true);  // a fast stroke across the screen
  w.update(2.1, 1 / 60.f, none);
  int pushed = 0;
  for (const auto& p : w.particles())
    if (p.kind == ParticleKind::Flake && std::fabs(p.vx) > 25.f) ++pushed;
  CHECK(pushed > 0);
}

TEST(world_sweep_keeps_debris_per_frame_bounded) {
  World w;
  SimSettings set = Quiet();
  set.initialDusting = 0.9f;
  set.cursorSweep = true;
  w.configure(set);
  w.setMonitors(OneMonitor());
  std::vector<WindowInput> wins = {Win(1, RectI(400, 500, 1400, 900), 0)};
  w.update(0.016, 1 / 60.f, wins);
  int prev = w.stats().debris;
  for (int f = 0; f < 24; ++f) {
    w.setCursor(Vec2(450.f + f * 35.f, 495.f), true);
    w.update(0.033 + f / 60.0, 1 / 60.f, wins);
    const int nowDebris = w.stats().debris;
    CHECK_MSG(nowDebris - prev <= 60, "sweeping spawns a bounded burst per frame");
    prev = nowDebris;
  }
}

TEST(world_slow_cursor_still_erases_the_drift) {
  World w;
  SimSettings set = Quiet();
  set.initialDusting = 0.5f;
  set.cursorSweep = true;
  w.configure(set);
  w.setMonitors(OneMonitor());
  std::vector<WindowInput> wins = {Win(1, RectI(400, 500, 1400, 900), 0)};
  w.update(0.016, 1 / 60.f, wins);
  const float before = w.surface(1)->pile.mass();
  const float beforeLocal = w.surface(1)->pile.heightAt(100.f);
  float x = 450.f;
  for (int f = 0; f < 60; ++f) {
    x += 2.f;  // ~120 px/s: slow, below the old 280 px/s threshold
    w.setCursor(Vec2(x, 495.f), true);
    w.update(0.033 + f / 60.0, 1 / 60.f, wins);
  }
  CHECK(w.surface(1)->pile.mass() < before);  // it really removes snow
  CHECK(w.surface(1)->pile.heightAt(100.f) < beforeLocal - 1.f);  // local erased path
}

TEST(world_breeze_moves_flakes_not_just_their_velocity_field) {
  SimSettings set = Quiet();
  set.snowing = true;
  set.intensity = 1.f;
  set.cursorBreeze = 1.f;
  World a, b;
  a.configure(set);
  b.configure(set);
  a.setMonitors(OneMonitor());
  b.setMonitors(OneMonitor());
  std::vector<WindowInput> none;
  for (int i = 0; i < 120; ++i) {
    a.update(i / 60.0, 1 / 60.f, none);
    b.update(i / 60.0, 1 / 60.f, none);
  }
  a.setCursor(Vec2(300.f, 300.f), true);
  a.setCursor(Vec2(1500.f, 300.f), true);  // fast stroke
  b.setCursor(Vec2(300.f, 300.f), true);
  b.setCursor(Vec2(300.f, 300.f), true);  // no movement
  a.update(2.1, 1 / 60.f, none);
  b.update(2.1, 1 / 60.f, none);
  const auto& pa = a.particles();
  const auto& pb = b.particles();
  CHECK(!pa.empty() && pa.size() == pb.size());
  bool moved = false;
  for (size_t i = 0; i < pa.size(); ++i)
    if (pa[i].kind == ParticleKind::Flake && (std::fabs(pa[i].x - pb[i].x) > 0.5f || std::fabs(pa[i].y - pb[i].y) > 0.5f))
      moved = true;
  CHECK(moved);
}

TEST(world_cursor_breeze_scales_with_the_setting) {
  // Measures the draught itself (Particle::breezeX) after a realistic mouse
  // stroke: 15 px per frame (~900 px/s), not a teleport across the screen.
  auto breeze = [](float amount) {
    SimSettings set = Quiet();
    set.snowing = true;
    set.intensity = 1.f;
    set.cursorBreeze = amount;
    World w;
    w.configure(set);
    w.setMonitors(OneMonitor());
    std::vector<WindowInput> none;
    for (int i = 0; i < 120; ++i) w.update(i / 60.0, 1 / 60.f, none);
    float x = 300.f;
    for (int f = 0; f < 20; ++f) {
      x += 15.f;
      w.setCursor(Vec2(x, 300.f), true);
      w.update(2.0 + f / 60.0, 1 / 60.f, none);
    }
    double sum = 0.0;
    int n = 0;
    float peak = 0.f;
    for (const auto& p : w.particles()) {
      if (p.kind != ParticleKind::Flake) continue;
      sum += std::fabs(p.breezeX);
      peak = std::max(peak, std::fabs(p.breezeX));
      ++n;
    }
    return std::pair<double, float>{n > 0 ? sum / n : 0.0, peak};
  };
  const auto off = breeze(0.f);
  const auto soft = breeze(0.30f);
  const auto full = breeze(1.f);
  CHECK(off.first == 0.0 && off.second == 0.f);  // 0 %: the mouse never touches snow
  CHECK(soft.first > 0.0);
  CHECK_MSG(full.first / soft.first >= 1.8 && full.first / soft.first <= 5.0,
            "the slider scales the draught proportionally");
  CHECK_MSG(full.second <= 260.5f, "the draught is clamped, flakes never turn into bullets");
}

TEST(world_pile_height_slider_shrinks_live_snow) {
  World w;
  SimSettings set = Quiet();
  set.initialDusting = 0.9f;
  set.pileMaxHeight = 40.f;
  w.configure(set);
  w.setMonitors(OneMonitor());
  std::vector<WindowInput> wins = {Win(1, RectI(400, 500, 1400, 900), 0)};
  for (int i = 0; i < 30; ++i) w.update(i / 60.0, 1 / 60.f, wins);
  const float tall = w.surface(1)->pile.peak();
  CHECK(tall > 12.f);
  // The user drags "Pile height" down to 10: what is already lying shrinks now.
  set.pileMaxHeight = 10.f;
  w.configure(set);
  CHECK(w.surface(1)->pile.peak() <= 10.f + 1e-3f);
  CHECK(w.surface(1)->pile.peak() < tall);
  // And raising it again allows the drift to grow past the old low cap.
  set.pileMaxHeight = 40.f;
  w.configure(set);
  for (int i = 0; i < 60; ++i) w.update(1.0 + i / 60.0, 1 / 60.f, wins);
  CHECK(w.surface(1)->pile.peak() > 10.5f);
}

TEST(resting_snowball_presses_a_dent_into_the_drift) {
  PileParams pp;
  pp.columnStep = 3.f;
  pp.maxHeight = 40.f;
  PileModel pile(200.f, pp);
  // Build a drift of uniform height.
  // Build a wide, even drift (a real pile is relaxed, not one spike).
  for (int pass = 0; pass < 150; ++pass)
    for (float x = 0.f; x <= 200.f; x += 6.f) pile.deposit(x, 1.2f);
  const float before = pile.heightAt(100.f);
  CHECK(before > 10.f);
  const float removed = pile.indent(100.f, 12.f);
  CHECK(removed > 0.f);
  const float under = pile.heightAt(100.f);
  CHECK(under < before);
  // The displaced snow is pushed to the rim just outside the contact.
  const float rim = std::max(pile.heightAt(100.f - 12.f), pile.heightAt(100.f + 12.f));
  CHECK(rim >= before - 0.01f);
  // Idempotent: another frame does not dig deeper.
  const float removed2 = pile.indent(100.f, 12.f);
  CHECK(removed2 <= removed + 0.01f);
  CHECK(std::fabs(pile.heightAt(100.f) - under) < 0.05f);
}

TEST(settling_debris_raises_the_drift_where_it_lands) {
  PileParams pp;
  pp.columnStep = 3.f;
  pp.maxHeight = 40.f;
  PileModel pile(200.f, pp);
  for (int pass = 0; pass < 40; ++pass)
    for (float x = 0.f; x <= 200.f; x += 6.f) pile.deposit(x, 1.0f);
  const float before = pile.heightAt(120.f);
  // Three shatter pieces settle near x=120 and melt into the pile.
  pile.deposit(118.f, 2.2f);
  pile.deposit(120.f, 2.2f);
  pile.deposit(122.f, 2.2f);
  CHECK(pile.heightAt(120.f) > before);
  // A piece landing elsewhere leaves its own local trace.
  const float elsewhere = pile.heightAt(40.f);
  pile.deposit(40.f, 2.2f);
  CHECK(pile.heightAt(40.f) > elsewhere);
  CHECK(pile.heightAt(120.f) > before);
}

TEST(impact_crater_is_lopsided_towards_the_throw) {
  PileParams pp;
  pp.columnStep = 3.f;
  pp.maxHeight = 90.f;
  PileModel pile(200.f, pp);
  for (int pass = 0; pass < 80; ++pass)
    for (float x = 0.f; x <= 200.f; x += 6.f) pile.deposit(x, 1.2f);
  const float before = pile.heightAt(100.f);
  CHECK(before >= 18.f);
  std::vector<float> heightsBefore;
  for (int i = 0; i < pile.columns(); ++i) heightsBefore.push_back(pile.height(i));
  const float removed = pile.crater(100.f, 14.f, 6.f, +1);
  CHECK(removed > 0.f);
  CHECK(pile.heightAt(100.f) < before);
  // Compare the *gained* snow on each side (the initial drift profile may be
  // slightly asymmetric on the column grid).
  double forwardGain = 0, backwardGain = 0;
  for (int i = 0; i < pile.columns(); ++i) {
    const float gain = std::max(0.f, pile.height(i) - heightsBefore[static_cast<size_t>(i)]);
    if (pile.columnCenter(i) > 100.f) forwardGain += gain;
    else backwardGain += gain;
  }
  CHECK(forwardGain > backwardGain);
}

TEST(pile_resize_reuses_its_buffer_during_a_drag) {
  PileParams pp;
  pp.columnStep = 3.f;
  pp.maxHeight = 40.f;
  PileModel pile(200.f, pp);
  for (int pass = 0; pass < 60; ++pass)
    for (float x = 0.f; x <= 200.f; x += 6.f) pile.deposit(x, 1.0f);
  const float anchored = pile.heightAt(10.f);
  const size_t cap0 = pile.capacity();
  // A 1 px-per-frame drag from 200 to 600 px must not reallocate a fresh
  // heightmap every frame (the buffer is reused) and keeps the left edge.
  for (int w = 201; w <= 600; ++w) pile.resize(0.f, pile.width(), 0.f, static_cast<float>(w));
  CHECK(pile.columns() >= 199);
  CHECK(pile.capacity() <= std::max<size_t>(cap0, static_cast<size_t>(600 / 3 + 8)) * 2);
  CHECK_NEAR(pile.heightAt(10.f), anchored, 0.05);
}

TEST(resizing_a_window_trims_the_drift_live_and_rebuilds_once) {
  World w;
  w.configure(Quiet());
  w.setMonitors(OneMonitor());
  std::vector<WindowInput> wins = {Win(1, RectI(400, 500, 900, 900), 0)};
  for (int f = 0; f < 180; ++f) w.update(f / 60.0, 1 / 60.f, wins);
  const Surface* s = w.surface(1);
  CHECK(s != nullptr);
  const float w0 = s->pile.width();
  CHECK(w0 > 100.f);
  const float hMid = s->pile.heightAt(100.f);
  // Drag the right edge inward step by step: every frame trims immediately.
  wins[0].moveSize = true;
  for (int step = 1; step <= 5; ++step) {
    wins[0].rect = RectI(400, 500, 900 - step * 40, 900);
    w.update(4.0 + step / 60.0, 1 / 60.f, wins);
    s = w.surface(1);
    CHECK(s != nullptr);
    CHECK_NEAR(s->pile.width(), static_cast<float>(500 - step * 40), 1.f);
    CHECK_NEAR(s->pile.heightAt(100.f), hMid, 0.2f);  // no squash at a fixed column
    CHECK(s->resizing);
  }
  // Ending the drag forces exactly one final geometry rebuild.
  wins[0].moveSize = false;
  w.update(5.0, 1 / 60.f, wins);
  s = w.surface(1);
  CHECK(s != nullptr);
  CHECK(s->resizeDirty);
  CHECK(!s->resizing);
}

TEST(moving_a_window_carries_the_drift_without_a_resample) {
  World w;
  SimSettings still = Quiet();
  still.snowing = false;
  w.configure(still);
  w.setMonitors(OneMonitor());
  std::vector<WindowInput> wins = {Win(1, RectI(400, 500, 900, 900), 0)};
  for (int f = 0; f < 120; ++f) w.update(f / 60.0, 1 / 60.f, wins);
  const Surface* s = w.surface(1);
  CHECK(s != nullptr);
  const float mass0 = s->pile.mass();
  const float width0 = s->pile.width();
  const float baseY = World::BaseY(*s, 600.f);
  // Move the window by (dx, dy): the pile keeps its shape and follows exactly.
  wins[0].rect = RectI(430, 520, 930, 920);
  wins[0].moveSize = true;
  w.update(2.5, 1 / 60.f, wins);
  s = w.surface(1);
  CHECK(s != nullptr);
  CHECK_NEAR(s->pile.mass(), mass0, 0.01f);
  CHECK_NEAR(s->pile.width(), width0, 1e-3);
  CHECK_NEAR(World::BaseY(*s, 630.f), baseY + 20.f, 0.01);
  CHECK_NEAR(static_cast<float>(s->rect.left), 430.f, 1e-3);
}

TEST(shrinking_a_window_trims_columns_without_stretching_the_drift) {
  PileParams pp;
  pp.columnStep = 3.f;
  pp.maxHeight = 40.f;
  PileModel pile(200.f, pp);
  for (int pass = 0; pass < 80; ++pass)
    for (float x = 20.f; x <= 120.f; x += 6.f) pile.deposit(x, 1.2f);
  const float h40 = pile.heightAt(40.f);
  const float h100 = pile.heightAt(100.f);
  const float spilled = pile.resize(0.f, 200.f, 0.f, 120.f);  // right edge moved left
  CHECK(spilled > 0.f);  // cut-off snow is returned for debris
  CHECK_NEAR(pile.width(), 120.f, 0.01);
  // The remaining profile keeps its heights: no horizontal squash.
  CHECK_NEAR(pile.heightAt(40.f), h40, 0.05);
  CHECK_NEAR(pile.heightAt(100.f), h100, 0.05);
}

TEST(narrowing_a_window_spawns_falling_snow) {
  World w;
  w.configure(Quiet());
  w.setMonitors(OneMonitor());
  std::vector<WindowInput> wins = {Win(1, RectI(300, 500, 1100, 900), 0)};
  w.configure(Quiet());
  for (int f = 0; f < 240; ++f) w.update(f / 60.0, 1 / 60.f, wins);
  const Surface* s = w.surface(1);
  CHECK(s != nullptr);
  CHECK(s->pile.mass() > 50.f);
  const size_t debrisBefore = w.stats().debris;
  wins[0].rect = RectI(300, 500, 700, 900);  // narrow by 400 px
  wins[0].moveSize = true;
  w.update(4.2, 1 / 60.f, wins);
  wins[0].moveSize = false;
  for (int f = 0; f < 20; ++f) w.update(4.4 + f / 60.0, 1 / 60.f, wins);
  s = w.surface(1);
  CHECK(s != nullptr);
  CHECK_NEAR(s->pile.width(), 400.f, 1.f);
  CHECK(static_cast<size_t>(w.stats().debris) > debrisBefore);  // snow falls from the cut edge
}

TEST(stepwise_shrinking_trims_each_step_and_spills_snow) {
  PileParams pp;
  pp.columnStep = 3.f;
  pp.maxHeight = 40.f;
  PileModel pile(400.f, pp);
  for (int pass = 0; pass < 90; ++pass)
    for (float x = 20.f; x <= 380.f; x += 6.f) pile.deposit(x, 1.2f);
  const float h = pile.heightAt(100.f);
  float spilledTotal = 0.f;
  for (float width = 380.f; width >= 300.f; width -= 20.f) {
    const float left = 0.f;
    spilledTotal += pile.resize(left, left + pile.width(), left, width);
    CHECK_NEAR(pile.width(), width, 0.01);
    CHECK_NEAR(pile.heightAt(100.f), h, 0.1f);  // heights preserved, not squashed
  }
  CHECK(spilledTotal > 0.f);
}

TEST(indent_stays_within_eighty_five_percent_of_the_radius) {
  PileParams pp;
  pp.columnStep = 3.f;
  pp.maxHeight = 40.f;
  PileModel pile(200.f, pp);
  for (int pass = 0; pass < 120; ++pass)
    for (float x = 0.f; x <= 200.f; x += 6.f) pile.deposit(x, 1.2f);
  const float beforeFar = pile.heightAt(100.f + 21.f);
  pile.indent(100.f, 20.f);
  // Contact half-width is radius*0.85 = 17 px: columns beyond it are untouched.
  CHECK_NEAR(pile.heightAt(100.f + 21.f), beforeFar, 0.01f);
  CHECK(pile.heightAt(100.f) < pile.heightAt(100.f + 21.f));
}

TEST(resize_trims_every_pixel_and_rebuilds_only_at_the_end) {
  World w;
  w.configure(Quiet());
  w.setMonitors(OneMonitor());
  std::vector<WindowInput> wins = {Win(1, RectI(400, 500, 900, 900), 0)};
  for (int f = 0; f < 120; ++f) w.update(f / 60.0, 1 / 60.f, wins);
  const Surface* s = w.surface(1);
  CHECK(s != nullptr);
  const float w0 = s->pile.width();
  wins[0].moveSize = true;
  // 1-2 px steps trim immediately: the drift never sticks out.
  wins[0].rect = RectI(400, 500, 898, 900);
  w.update(2.1, 1 / 60.f, wins);
  CHECK_NEAR(w.surface(1)->pile.width(), w0 - 2.f, 0.6f);
  wins[0].rect = RectI(400, 500, 894, 900);
  w.update(2.2, 1 / 60.f, wins);
  CHECK_NEAR(w.surface(1)->pile.width(), w0 - 6.f, 1.f);
  CHECK(!w.surface(1)->resizeDirty);  // geometry is never rebuilt mid-drag
  wins[0].moveSize = false;
  w.update(2.3, 1 / 60.f, wins);
  CHECK(w.surface(1)->resizeDirty);   // exactly one rebuild after the drag
}

TEST(narrowing_from_either_side_keeps_the_drift_inside_the_window) {
  World w;
  w.configure(Quiet());
  w.setMonitors(OneMonitor());
  std::vector<WindowInput> wins = {Win(1, RectI(400, 500, 900, 900), 0)};
  for (int f = 0; f < 120; ++f) w.update(f / 60.0, 1 / 60.f, wins);
  wins[0].moveSize = true;
  // Shrink from the right edge: right moves left, left stays.
  for (int step = 1; step <= 6; ++step) {
    wins[0].rect = RectI(400, 500, 900 - step * 10, 900);
    w.update(3.0 + step / 60.0, 1 / 60.f, wins);
    const Surface* s = w.surface(1);
    CHECK(s != nullptr);
    CHECK_NEAR(s->rect.right - s->rect.left, static_cast<float>(wins[0].rect.width()), 0.6f);
    CHECK_NEAR(s->pile.width(), static_cast<float>(wins[0].rect.width()), 1.f);
  }
  // Shrink from the left edge: left moves right, right stays.
  for (int step = 1; step <= 6; ++step) {
    wins[0].rect = RectI(400 + step * 10, 500, 840, 900);
    w.update(4.0 + step / 60.0, 1 / 60.f, wins);
    const Surface* s = w.surface(1);
    CHECK(s != nullptr);
    CHECK_NEAR(s->rect.right - s->rect.left, static_cast<float>(wins[0].rect.width()), 0.6f);
    CHECK_NEAR(s->pile.width(), static_cast<float>(wins[0].rect.width()), 1.f);
  }
}

TEST(hidden_high_window_dents_the_taskbar_and_adds_its_mass) {
  World w;
  SimSettings set = Quiet();
  set.initialDusting = 0.6f;
  w.configure(set);
  w.setMonitors(OneMonitor());
  WindowInput bar;
  bar.id = 99;
  bar.rect = RectI(0, 1040, 1920, 1080);
  bar.isTaskbar = true;
  bar.holdsSnow = true;
  std::vector<WindowInput> both = {bar, Win(1, RectI(300, 420, 900, 900), 1)};
  w.update(0.016, 1 / 60.f, both);
  CHECK(w.surface(1) != nullptr);
  CHECK(w.surface(99) != nullptr);
  const float barMass0 = w.surface(99)->pile.mass();
  double t = 0.02;
  // The window disappears (minimised): its drift becomes an avalanche.
  std::vector<WindowInput> onlyBar = {bar};
  for (int f = 0; f < 240; ++f) {
    t += 1 / 60.0;
    w.update(t, 1 / 60.f, onlyBar);
  }
  const Surface* barAfter = w.surface(99);
  CHECK(barAfter != nullptr);
  CHECK(w.surface(1) == nullptr);
  CHECK(barAfter->pile.mass() > barMass0 + 5.f);  // avalanche mass landed
  CHECK(w.stats().debris > 0);
}

TEST(carve_ball_removes_snow_across_the_full_width_with_round_shoulders) {
  PileParams pp;
  pp.columnStep = 3.f;
  pp.maxHeight = 60.f;
  PileModel pile(200.f, pp);
  for (int pass = 0; pass < 150; ++pass)
    for (float x = 0.f; x <= 200.f; x += 6.f) pile.deposit(x, 2.0f);
  const float hCenter = pile.heightAt(100.f);
  const float hEdge = pile.heightAt(100.f + 18.f);
  const float hShoulder = pile.heightAt(100.f + 24.f);
  const float hFar = pile.heightAt(100.f + 32.f);
  CHECK(hCenter > 10.f);
  const float removed = pile.carveBall(100.f, 20.f, 5.f);
  CHECK(removed > 0.f);
  // Full width: both rims of the ball touch the snow, not just a narrow strip.
  CHECK(pile.heightAt(100.f + 18.f) < hEdge - 0.1f);
  CHECK(pile.heightAt(100.f - 18.f) < hEdge - 0.1f);
  // Rounded underside: the centre is deeper than the rim (no vertical walls).
  CHECK(pile.heightAt(100.f) < pile.heightAt(100.f + 18.f));
  // Soft shoulder outside the radius, untouched further away.
  CHECK(pile.heightAt(100.f + 24.f) < hShoulder);
  CHECK_NEAR(pile.heightAt(100.f + 32.f), hFar, 0.01f);
}

TEST(held_ball_lifts_above_the_surface_and_rolls_horizontally) {
  World w;
  SimSettings set;
  set.initialDusting = 0.3f;
  w.configure(set);
  MonitorInfo m;
  m.id = "M1";
  m.rect = RectI(0, 0, 1920, 1080);
  m.work = RectI(0, 0, 1920, 1040);
  w.setMonitors({m});
  WindowInput win;
  win.id = 7;
  win.rect = RectI(300, 500, 1200, 900);
  win.holdsSnow = true;
  std::vector<WindowInput> wins = {win};
  w.update(0.016, 1 / 60.f, wins);
  const Surface* s = w.surface(7);
  CHECK(s != nullptr);

  SnowballRollState b;
  b.surface = 7;
  b.localX = 400.f;
  b.radius = 12.f;
  b.radius0 = 6.f;
  b.y = BallSurfaceCenterY(500.f, b.radius);
  b.grabOffsetX = 0.f;
  b.grabOffsetY = 0.f;
  const float centerX = 300.f + b.localX;
  // Horizontal drag at the surface: still rolling, never lifted.
  const SnowballRoll r1 = MoveHeldSnowball(w, b, Vec2(centerX + 15.f, b.y));
  CHECK(r1 == SnowballRoll::Held);
  CHECK(!b.lifted);
  CHECK_NEAR(b.y, 500.f - b.radius, 0.01f);
  CHECK_NEAR(b.flightX, centerX + 15.f, 0.01f);
  // Pull the cursor 20 px up: bottom rises more than 14 px above the edge -> lift.
  const float grabbedY = b.y;
  const SnowballRoll r2 = MoveHeldSnowball(w, b, Vec2(b.flightX, grabbedY - 20.f));
  CHECK(r2 == SnowballRoll::Held);
  CHECK(b.lifted);
  CHECK_NEAR(b.y, grabbedY - 20.f, 0.01f);
  // In the air it follows the cursor exactly, including sideways moves.
  MoveHeldSnowball(w, b, Vec2(b.flightX + 40.f, b.y - 25.f));
  CHECK(b.lifted);
  CHECK_NEAR(b.y, grabbedY - 45.f, 0.01f);
  // Lowered back onto the edge: rolling resumes, snapped to surfaceTop - radius.
  const float top = 500.f;
  const float pointerAtSurface = top - b.radius - b.grabOffsetY;
  MoveHeldSnowball(w, b, Vec2(b.flightX + 10.f, pointerAtSurface));
  CHECK(!b.lifted);
  CHECK_NEAR(b.y, top - b.radius, 0.01f);
}

TEST(window_shed_snow_adds_no_more_mass_than_it_carried_to_the_taskbar) {
  World w;
  SimSettings set = Quiet();
  set.initialDusting = 0.f;
  set.snowing = false;
  w.configure(set);
  w.setMonitors(OneMonitor());
  std::vector<WindowInput> wins = {Win(1, RectI(300, 300, 900, 600), 0),
                                   Win(2, RectI(0, 700, 1000, 760), 5)};
  wins[1].isTaskbar = true;
  w.update(0.016, 1 / 60.f, wins);
  CHECK(w.surface(1) != nullptr && w.surface(2) != nullptr);
  const_cast<Surface*>(w.surface(1))->pile.deposit(300.f, 60.f);
  const float removedVolume = w.surface(1)->pile.volume();
  CHECK(removedVolume > 20.f);
  const float before = w.surface(2)->pile.volume();
  w.windowMinimised(1);  // last valid top edge, immediate shed
  int shedCount = 0;
  for (const auto& p : w.particles()) {
    if (p.kind != ParticleKind::Debris || p.snowMass <= 0.f) continue;
    ++shedCount;
    CHECK(p.x >= 300.f && p.x <= 900.f);  // last valid visible span
    CHECK(p.y <= 600.f + 1.f);
  }
  CHECK(shedCount > 0);
  // Let every shed flake fall all the way to the taskbar.
  for (int i = 0; i < 400; ++i) w.update(0.1 + i / 60.0, 1 / 60.f, wins);
  const float landed = w.surface(2)->pile.volume() - before;
  CHECK_NEAR(landed, removedVolume, 0.01);  // exact budget, never amplified
}

TEST(fast_drag_thin_snow_never_creates_a_larger_taskbar_drift) {
  World w;
  SimSettings set = Quiet();
  set.snowing = false;
  set.initialDusting = 0.f;
  set.inherit = 0.f;
  w.configure(set);
  auto monitors = OneMonitor();
  monitors[0].rect.bottom = 3000;
  monitors[0].work.bottom = 2960;
  w.setMonitors(monitors);
  auto source = Win(1, RectI(200, 200, 900, 500), 0);
  auto taskbar = Win(2, RectI(0, 2900, 1920, 3000), 1);
  taskbar.isTaskbar = true;
  w.update(0.0, 0.f, {source, taskbar});
  w.depositPile(1, 400.f, 5.f);  // a thin layer, not a tower
  const float beforeMass = w.surface(1)->pile.mass();
  const float beforeTaskbar = w.surface(2)->pile.volume();
  source.dragging = true;
  source.velocity.x = 2200.f;
  for (int i = 1; i <= 30; ++i) w.update(i * 0.016, 0.016f, {source, taskbar});
  source.dragging = false;
  source.velocity = {};
  const float removedVolume = (beforeMass - w.surface(1)->pile.mass()) * w.surface(1)->pile.step();
  CHECK(removedVolume > 0.f);
  for (int i = 31; i <= 500; ++i) w.update(i * 0.016, 0.016f, {source, taskbar});
  const float landed = w.surface(2)->pile.volume() - beforeTaskbar;
  CHECK(landed >= 0.f);
  CHECK(landed <= removedVolume + 0.02f);
}

TEST(taskbar_gain_from_a_shed_window_ignores_flake_size) {
  auto run = [](float flakeSize) {
    World w;
    SimSettings set = Quiet();
    set.initialDusting = 0.f;
    set.snowing = false;
    set.flakeMin = flakeSize;
    set.flakeMax = flakeSize;
    w.configure(set);
    auto monitors = OneMonitor();
    monitors[0].rect.bottom = 3000;
    monitors[0].work.bottom = 2960;
    w.setMonitors(monitors);
    auto source = Win(1, RectI(300, 300, 900, 600), 0);
    auto taskbar = Win(2, RectI(0, 2900, 1920, 3000), 1);
    taskbar.isTaskbar = true;
    w.update(0.0, 0.f, {source, taskbar});
    w.depositPile(1, 300.f, 40.f);
    const float removed = w.surface(1)->pile.volume();
    w.windowMinimised(1);
    for (int i = 1; i <= 500; ++i) w.update(i / 60.0, 1 / 60.f, {source, taskbar});
    return std::pair<float, float>(removed, w.surface(2)->pile.volume());
  };
  const auto small = run(3.f);
  const auto big = run(16.f);
  CHECK_NEAR(small.first, big.first, 1e-3);
  CHECK_NEAR(small.second, big.second, 1e-3);  // size never multiplies the mass
  CHECK(big.second <= big.first + 1e-3f);     // local, exact budget
}

TEST(high_taskbar_drift_drops_visibly_on_the_first_sweep_even_with_low_breeze) {
  World w;
  SimSettings set = Quiet();
  set.initialDusting = 0.f;
  set.snowing = true;
  set.intensity = 2.f;
  set.cursorSweep = true;
  set.cursorBreeze = 0.15f;
  w.configure(set);
  w.setMonitors(OneMonitor());
  std::vector<WindowInput> wins = {Win(2, RectI(0, 900, 1000, 960), 1)};
  wins[0].isTaskbar = true;
  wins[0].holdsSnow = true;
  w.update(0.0, 0.f, wins);
  w.depositPile(2, 400.f, 120.f);  // high drift (capped at taskbar max)
  const float before = w.surface(2)->pile.heightAt(400.f);
  w.setCursor(Vec2(400.f, 870.f), true);
  w.update(0.016, 1 / 60.f, wins);
  w.setCursor(Vec2(402.f, 870.f), true);
  const int debrisBefore = w.stats().debris;
  w.update(0.032, 1 / 60.f, wins);
  const float after = w.surface(2)->pile.heightAt(400.f);
  CHECK(before > 10.f);
  CHECK(after < before - 1.f);  // visible groove on the very first pass
  CHECK(w.stats().debris >= debrisBefore);  // particles never exceed the cut
  // The cut column is guarded from instant relax refill in the same frame.
  CHECK(w.surface(2)->swept[static_cast<size_t>(std::clamp(w.surface(2)->pile.columnAt(400.f), 0,
                                                              w.surface(2)->pile.columns() - 1))] == 1);
}

TEST(shake_wide_thin_window_never_overfills_the_taskbar_60_frames) {
  World w;
  SimSettings set = Quiet();
  set.snowing = false;
  set.initialDusting = 0.f;
  set.flakeMin = 16.f;
  set.flakeMax = 16.f;
  set.intensity = 2.f;
  w.configure(set);
  auto monitors = OneMonitor();
  monitors[0].rect.bottom = 1000;
  monitors[0].work.bottom = 960;
  w.setMonitors(monitors);
  auto source = Win(1, RectI(100, 300, 900, 650), 0);
  auto taskbar = Win(2, RectI(0, 660, 1920, 760), 1);
  taskbar.isTaskbar = true;
  w.update(0.0, 0.f, {source, taskbar});
  for (float x = 0.f; x <= 800.f; x += 4.f) w.depositPile(1, x, 2.f);
  const float windowBefore = w.surface(1)->pile.volume();
  const float taskbarBefore = w.surface(2)->pile.volume();
  for (int f = 1; f <= 60; ++f) {
    source.velocity.x = (f % 2 ? 1.f : -1.f) * 2400.f;
    source.accel = 60000.f;
    source.dragging = false;
    w.update(f / 60.0, 1 / 60.f, {source, taskbar});
  }
  const float removed = windowBefore - w.surface(1)->pile.volume();
  const float added = w.surface(2)->pile.volume() - taskbarBefore;
  CHECK(removed > 0.f);
  CHECK(w.stats().bursts > 0);  // the shake path really fired
  CHECK(added > 0.01f);  // particles must reach the taskbar in 60 frames
  CHECK(added <= removed + 0.05f);  // exact budget for the shake path
  CHECK(w.surface(2)->pile.peak() <= 40.01f);
}


TEST(sky_snow_accumulates_and_scales_linearly_with_flake_size) {
  auto run = [](float flakeSize) {
    World w;
    SimSettings set = Quiet();
    set.snowing = true;
    set.intensity = 1.f;
    set.initialDusting = 0.f;
    set.flakeMin = flakeSize;
    set.flakeMax = flakeSize;
    set.windSpeed = 0.f;
    set.sway = 0.f;
    w.configure(set);
    auto monitors = OneMonitor();
    monitors[0].rect.bottom = 1000;
    monitors[0].work.bottom = 960;
    w.setMonitors(monitors);
    auto win = Win(1, RectI(100, 300, 900, 650), 0);
    auto taskbar = Win(2, RectI(0, 700, 1000, 800), 1);
    taskbar.isTaskbar = true;
    float windowMass = 0.f, taskbarMass = 0.f;
    for (int f = 1; f <= 180; ++f) {
      w.update(f / 60.0, 1 / 60.f, {win, taskbar});
      if (w.surface(1)) windowMass = w.surface(1)->pile.mass();
      if (w.surface(2)) taskbarMass = w.surface(2)->pile.mass();
    }
    return std::pair<float, float>(windowMass, taskbarMass);
  };
  const auto small = run(3.f);
  const auto big = run(16.f);
  CHECK(small.first > 0.1f);
  CHECK(small.second > 0.1f);
  CHECK(big.first > 0.1f);
  CHECK(big.second > 0.1f);
  const float ratio = (big.first + big.second) / std::max(0.1f, small.first + small.second);
  CHECK(ratio > 2.0f);  // 16 px is noticeably faster than 3 px
  CHECK(ratio < 6.0f);  // linear, not the old quadratic explosion
}

TEST(cursor_only_sweeps_when_touching_the_drift_within_7px) {
  World w;
  SimSettings set = Quiet();
  set.initialDusting = 0.f;
  set.snowing = false;
  set.cursorSweep = true;
  w.configure(set);
  w.setMonitors(OneMonitor());
  std::vector<WindowInput> wins = {Win(2, RectI(0, 900, 1000, 960), 1)};
  wins[0].isTaskbar = true;
  w.update(0.0, 0.f, wins);
  for (float x = 0.f; x <= 1000.f; x += 4.f) w.depositPile(2, x, 10.f);  // flat drift
  const float before = w.surface(2)->pile.heightAt(400.f);
  CHECK(before > 5.f);

  // Two moves in the air, more than 4 px above the drift: no contact.
  w.setCursor(Vec2(400.f, 840.f), true);
  w.update(0.016, 1 / 60.f, wins);
  w.setCursor(Vec2(402.f, 840.f), true);
  w.update(0.032, 1 / 60.f, wins);
  CHECK_NEAR(w.surface(2)->pile.heightAt(400.f), before, 1e-2);

  // A point 20+ px to the right is outside the 7 px tip radius.
  w.setCursor(Vec2(460.f, 895.f), true);
  w.update(0.048, 1 / 60.f, wins);
  w.setCursor(Vec2(480.f, 895.f), true);
  w.update(0.064, 1 / 60.f, wins);
  CHECK_NEAR(w.surface(2)->pile.heightAt(400.f), before, 0.2f);

  // Real tip contact: the column under the pointer drops.
  w.setCursor(Vec2(402.f, 895.f), true);
  w.update(0.080, 1 / 60.f, wins);
  CHECK(w.surface(2)->pile.heightAt(400.f) < before - 0.3f);

}


TEST(drag_shake_threshold_600_ignores_slow_move_and_width_jitter) {
  World w;
  SimSettings set = Quiet();
  set.snowing = false;
  set.scatter.speedOn = 600.0;
  w.configure(set);
  w.setMonitors(OneMonitor());
  auto win = Win(1, RectI(100, 300, 900, 650), 0);
  auto taskbar = Win(2, RectI(0, 700, 1920, 800), 1);
  taskbar.isTaskbar = true;
  w.update(0.0, 0.f, {win, taskbar});
  for (float x = 0.f; x <= 800.f; x += 4.f) w.depositPile(1, x, 2.f);
  const float beforeMass = w.surface(1)->pile.mass();
  const float beforeTaskbar = w.surface(2)->pile.volume();
  win.dragging = true;
  win.velocity.x = 200.f;
  for (int f = 1; f <= 60; ++f) {
    win.rect.right = 900 + ((f % 2) ? 1 : -1);  // pointer width noise, not a resize
    w.update(f / 60.0, 1 / 60.f, {win, taskbar});
  }
  CHECK_NEAR(w.surface(1)->pile.mass(), beforeMass, 0.05);
  CHECK_NEAR(w.surface(2)->pile.volume(), beforeTaskbar, 0.01);
  CHECK(w.stats().debris == 0);
}

TEST(drag_shake_threshold_zero_sheds_even_slowly_and_preserves_volume) {
  World w;
  SimSettings set = Quiet();
  set.snowing = false;
  set.scatter.speedOn = 0.0;
  w.configure(set);
  w.setMonitors(OneMonitor());
  auto win = Win(1, RectI(100, 300, 900, 650), 0);
  auto taskbar = Win(2, RectI(0, 700, 1920, 800), 1);
  taskbar.isTaskbar = true;
  w.update(0.0, 0.f, {win, taskbar});
  for (float x = 0.f; x <= 800.f; x += 4.f) w.depositPile(1, x, 10.f);
  const float beforeMass = w.surface(1)->pile.mass();
  const float beforeTaskbar = w.surface(2)->pile.volume();
  win.dragging = true;
  win.velocity.x = 80.f;
  for (int f = 1; f <= 60; ++f) w.update(f / 60.0, 1 / 60.f, {win, taskbar});
  const float removed = beforeMass - w.surface(1)->pile.mass();
  const float added = w.surface(2)->pile.volume() - beforeTaskbar;
  CHECK(removed > 0.f);
  CHECK(added >= 0.f);
  CHECK(added <= removed + 0.05f);
}

TEST(throw_hits_actual_drift_and_visible_side_only) {
  World w;
  w.configure(Quiet());
  w.setMonitors(OneMonitor());
  auto edge = Win(1, {300, 500, 700, 800}, 4);
  w.update(0, 0, {edge});
  w.depositPile(1, 100, 90);
  const float top = World::SurfaceY(*w.surface(1), 400);
  CHECK(top < 500);
  const Vec2 a(400, top - 11), b(400, top - 9);
  CHECK(FindBallContact(w, {}, a, b, 10).id == 1);
  auto cover = Win(2, {390, 300, 450, 510}, 1);
  CHECK(!FindBallContact(w, {&cover, 1}, a, b, 10).id);
  cover.z = 5;
  CHECK(FindBallContact(w, {&cover, 1}, a, b, 10).id == 1);
  const auto side = FindBallContact(w, {}, {289, 600}, {291, 600}, 10);
  CHECK(side.id == 1 && side.side && BallShatters(1200));
  CHECK(!FindBallContact(w, {}, {289, 850}, {291, 850}, 10).id);
}

TEST(throw_returns_only_scooped_volume_across_dpi) {
  World w;
  w.configure(Quiet());
  w.setMonitors(OneMonitor());
  auto edge = Win(1, {300, 500, 700, 800}, 1);
  auto bar = Win(2, {0, 1040, 1920, 1080}, 0);
  bar.isTaskbar = true;
  bar.scale = 2;
  w.update(0, 0, {edge, bar});
  w.depositPile(1, 100, 160);
  const auto& source = w.surface(1)->pile;
  const auto& target = w.surface(2)->pile;
  const float before = source.volume(), floor = target.volume();
  SnowballRollState ball;
  ball.surface = 1;
  ball.radius = ball.radius0 = 8;
  const float initialMass = source.mass();
  w.scoopSnowball(ball, 100, 100);
  CHECK(ball.collectedVolume > 0);
  w.scoopSnowball(ball, 60, 140);
  const float removed = before - source.volume();
  CHECK(removed > 0);
  CHECK_NEAR(ball.collectedVolume, initialMass - source.mass(), 0.001);
  CHECK_NEAR(ball.sweptVolume, removed, 0.001);
  const double budget = ball.collectedVolume;
  ball.surface = 2;
  ball.localX = 400;
  std::vector<BallDebris> particles;
  w.breakSnowball(ball, {400, 1040}, {0, 400}, 42, particles);
  CHECK(target.mass() > 0 && target.mass() <= budget);
  CHECK(target.volume() - floor <= removed + 0.001f);
  CHECK(target.peak() <= 0.45f * ball.radius);
  CHECK(ball.collectedVolume == 0 && ball.sweptVolume == 0);
  const float landed = target.mass();
  w.breakSnowball(ball, {400, 1040}, {}, 43, particles);
  CHECK(target.mass() == landed);
  CHECK(FindBallContact(w, {}, {800, 1029}, {800, 1031}, 10).id == 2);
}

TEST(splat_leaves_a_low_local_mound_even_after_a_long_roll) {
  World w;
  w.configure(Quiet());
  w.setMonitors(OneMonitor());
  auto bar = Win(2, {0, 1040, 1920, 1080}, 0);
  bar.isTaskbar = true;
  w.update(0, 0, {bar});
  SnowballRollState ball;
  ball.surface = 2;
  ball.localX = 901.5f;
  ball.radius = 20;
  ball.collectedVolume = 50000;
  ball.sweptVolume = 150000;
  std::vector<BallDebris> particles;
  w.breakSnowball(ball, {ball.localX, 1040}, {0, 800}, 99, particles);
  const auto& pile = w.surface(2)->pile;
  CHECK(pile.peak() <= 5.f && pile.peak() > 4.f);
  CHECK(pile.mass() < 50000);
  const int center = pile.columnAt(ball.localX);
  CHECK(pile.height(center) == 0 && pile.height(center + 10) > 0);
  for (int i = 1; i <= 21; ++i) {
    CHECK_NEAR(pile.height(center + i), pile.height(center - i), 0.001);
  }
  CHECK(pile.height(center + 21) == 0);
  CHECK(!particles.empty());
}

TEST(splat_particles_survive_first_frame_and_fan_out_in_screen_space) {
  World w;
  std::vector<BallDebris> debris;
  SnowballRollState ball;
  ball.surface = 17;
  const Vec2 impact(-654, -120);
  for (unsigned seed = 1; seed <= 32; ++seed) {
    debris.clear();
    w.breakSnowball(ball, impact, {0, 600}, seed, debris);
    int chunks = 0, clouds = 0;
    bool left = false, right = false;
    for (auto& d : debris) {
      CHECK(d.host == 17 && d.x == impact.x);
      CHECK(d.y >= impact.y - 6 && d.y <= impact.y - 4);
      CHECK(d.life == 0 && d.vy < 0);
      const float y = d.y, radius = d.r, rotation = d.rot;
      if (d.kind == 0) {
        ++chunks;
        CHECK(d.r * 2 >= 3 && d.r * 2 <= 8);
        CHECK(d.vx >= -380 && d.vx <= 380 && d.vy >= -340 && d.vy <= -100);
        CHECK(d.maxLife >= 0.45f && d.maxLife <= 0.80f);
        CHECK(d.alpha >= 0.85f && d.alpha <= 1);
        left |= d.vx < -200;
        right |= d.vx > 200;
      } else {
        ++clouds;
        CHECK(d.kind == 2 && d.r * 2 >= 6 && d.r * 2 <= 16);
        CHECK(d.maxLife >= 0.35f && d.maxLife <= 0.60f);
        CHECK(d.alpha >= 0.55f && d.alpha <= 0.80f);
      }
      AdvanceDebris(d, 1.f / 38.f);
      CHECK(d.y < y && d.alpha > 0.5f && d.life < d.maxLife);
      CHECK(d.kind == 0 ? d.rot != rotation : d.r > radius);
      AdvanceDebris(d, 0.9f * d.maxLife - d.life);
      CHECK(d.alpha > 0 && d.alpha < d.initialAlpha);
      AdvanceDebris(d, d.maxLife);
      CHECK(d.alpha == 0);
    }
    CHECK(chunks >= 16 && chunks <= 24 && left && right);
    CHECK(clouds >= 10 && clouds <= 16);
  }
  for (unsigned i = 0; i < 40; ++i) w.breakSnowball(ball, impact, {0, 600}, i, debris);
  CHECK(debris.size() <= kBallDebrisLimit);
}

TEST(splat_crosses_host_edges_but_respects_current_higher_windows_and_menus) {
  WindowInput windows[] = {Win(1, {0, 20, 80, 100}, 2), Win(2, {-50, 0, 20, 30}, 1),
                           Win(3, {80, 0, 120, 100}, 3)};
  const RectI menus[] = {{50, 10, 60, 50}};
  auto visible = [&](int x, int y) {
    for (const auto& band : BurstVisibleBands({-100, -100, 150, 150}, 1, windows, menus))
      if (band.contains(x, y)) return true;
    return false;
  };
  CHECK(visible(90, 25) && visible(30, 25));
  CHECK(!visible(5, 25) && visible(5, 31));
  CHECK(!visible(55, 20));
  windows[1].z = 4;
  CHECK(visible(5, 25));
}

TEST(splat_small_budget_is_spent_once_without_filling_hidden_columns) {
  PileModel pile(300, PileParams{});
  const double budget = 3.125;
  std::vector<uint8_t> exposed(pile.columns(), 1);
  pile.impact(151.5f, 0, budget, exposed);
  double added = 0;
  for (float height : pile.heights()) added += height;
  CHECK(added <= budget);
  CHECK_NEAR(added, budget, 0.00001);
  const int center = pile.columnAt(181.5f);
  const float before = pile.height(center);
  exposed[center] = 0;
  pile.impact(151.5f, 0, budget, exposed);
  CHECK(pile.height(center) == before);
}

TEST(impact_depth_uses_total_speed_only_on_windows_and_taskbar) {
  for (bool taskbar : {false, true}) {
    auto dent = [&](Vec2 velocity, float radius, double collected) {
      World w;
      w.configure(Quiet());
      w.setMonitors(OneMonitor());
      const int top = taskbar ? 1040 : 500;
      auto edge = Win(1, {300, top, 900, top + 40}, 0);
      edge.isTaskbar = taskbar;
      w.update(0, 0, {edge});
      const auto& pile = w.surface(1)->pile;
      const float x = pile.columnCenter(100);
      for (int i = 80; i <= 120; ++i) w.depositPile(1, pile.columnCenter(i), 15);
      const double before = pile.mass();
      const float old = pile.heightAt(x);
      // The dent is as wide as the ball: dentRadius = max(13, radius*1.35).
      const float dentRadius = std::max(13.f, radius * 1.35f);
      const float rim = pile.heightAt(x + 1.3f * dentRadius);
      const std::vector<float> pre = pile.heights();
      SnowballRollState ball;
      ball.surface = 1;
      ball.radius = radius;
      ball.collectedVolume = collected;
      ball.sweptVolume = collected * pile.step();
      std::vector<BallDebris> particles;
      w.breakSnowball(ball, {300 + x, top - old}, velocity, 42, particles);
      // The rim band [dentRadius, 1.65*dentRadius] rises on both sides.
      CHECK(pile.heightAt(x + 1.3f * dentRadius) > rim);
      CHECK(pile.heightAt(x - 1.3f * dentRadius) > rim);
      // Round bowl, not a V: at half the dent radius the cut keeps ~87 % of
      // the centre depth (a linear slope would keep only 50 %).
      const float centre = old - pile.heightAt(x);
      CHECK(old - pile.heightAt(x + 0.5f * dentRadius) >= 0.8f * centre);
      // Nothing is carved past the dent radius; the shoulder only adds there.
      CHECK(pile.heightAt(x + dentRadius + 3.f) >= rim);
      // The carved span matches the dent radius exactly.
      int carved = 0;
      for (size_t i = 0; i < pre.size(); ++i)
        if (pile.height(static_cast<int>(i)) < pre[i] - 0.001f) ++carved;
      CHECK(carved == 2 * static_cast<int>(std::floor((dentRadius - 0.01f) / pile.step())) + 1);
      CHECK(pile.mass() <= before + collected + 0.001);
      CHECK(pile.mass() >= before - 0.001);
      CHECK(pile.peak() <= old + 10.001f);
      CHECK(!particles.empty() && particles.front().x == 300 + x && particles.front().vy < 0);
      return centre;
    };
    const float slow = dent({0, 325}, 5, 0);
    CHECK_NEAR(slow, 5, 0.001);
    CHECK_NEAR(dent({390, 520}, 5, 0), 2 * slow, 0.001);
    CHECK_NEAR(dent({0, 650}, 34, 50000), 2 * slow, 0.001);
  }
}

TEST(snowplow_manual_runs_the_whole_edge_and_clears_only_the_taskbar) {
  World w;
  auto cfg = Quiet();
  cfg.snowing = false;
  cfg.autoSnowplow = false;
  w.configure(cfg);
  w.setMonitors(OneMonitor());
  auto taskbar = Win(1, {0, 1040, 300, 1080}, 0);
  taskbar.isTaskbar = true;
  auto window = Win(2, {0, 700, 300, 900}, 1);
  const std::vector<WindowInput> inputs{taskbar, window};
  w.update(0, 0, inputs);
  const auto& surface = *w.surface(1);
  for (int x = 0; x < 300; x += 3) w.depositPile(1, x, 8.f);
  w.depositPile(2, 150, 10);
  const float windowMass = w.surface(2)->pile.mass();
  w.triggerSnowplow();
  w.update(0.05, 0.05f, inputs);
  CHECK(surface.snowplow.active);
  CHECK(surface.snowplow.x < taskbar.rect.left - 34);
  CHECK_NEAR(surface.snowplow.speed, 160, 0.001);
  CHECK_NEAR(surface.snowplow.y, 1040, 0.001);
  bool sawSpray = false, sawBladeHit = false;
  for (int i = 2; i <= 60; ++i) {
    w.update(i * 0.05, 0.05f, inputs);
    for (const auto& p : w.particles())
      if (p.kind == ParticleKind::Debris && p.vx > 0 && p.vy < 0) sawSpray = true;
    if (surface.snowplow.bladeHits({150, 1033}, 6.f)) sawBladeHit = true;
    CHECK(!surface.snowplow.bladeHits({150, 990}, 6.f));
  }
  CHECK(sawSpray && sawBladeHit);
  CHECK(!surface.snowplow.active);
  CHECK(surface.snowplow.x >= taskbar.rect.right + 64.f);
  CHECK(surface.pile.peak() <= 1.501f);
  CHECK_NEAR(w.surface(2)->pile.mass(), windowMass, 0.005);
}

TEST(snowplow_honors_threshold_cooldown_and_automatic_setting) {
  for (bool automatic : {false, true}) {
    World w;
    auto cfg = Quiet();
    cfg.density = 0;
    cfg.growth = 0;
    cfg.autoSnowplow = automatic;
    w.configure(cfg);
    w.setMonitors(OneMonitor());
    auto taskbar = Win(1, {0, 1040, 300, 1080}, 0);
    taskbar.isTaskbar = true;
    w.update(0, 0, {taskbar});
    const auto& surface = *w.surface(1);
    for (int x = 15; x < 285; x += 3) w.depositPile(1, x, 31.f);
    CHECK(surface.pile.peak() < 32.f);
    w.update(0.05, 0.05f, {taskbar});
    CHECK(!surface.snowplow.active);
    for (int x = 15; x < 285; x += 3) w.depositPile(1, x, 20.f);
    CHECK(surface.pile.peak() >= 32.f);
    w.update(0.1, 0.05f, {taskbar});
    CHECK(surface.snowplow.active == automatic);
    if (!automatic) continue;
    for (int i = 3; i <= 60; ++i) w.update(i * 0.05, 0.05f, {taskbar});
    CHECK(!surface.snowplow.active);
    for (int x = 15; x < 285; x += 3) w.depositPile(1, x, 100.f);
    w.update(4, 0.05f, {taskbar});
    CHECK(!surface.snowplow.active);
    w.update(50, 0.05f, {taskbar});
    CHECK(surface.snowplow.active && surface.snowplow.direction == -1);
  }
}

TEST(snowplow_pass_does_not_disturb_the_decoration_support_geometry) {
  World w;
  auto cfg = Quiet();
  cfg.snowing = false;
  cfg.autoSnowplow = false;
  w.configure(cfg);
  w.setMonitors(OneMonitor());
  auto taskbar = Win(1, {0, 1040, 240, 1080}, 0);
  taskbar.isTaskbar = true;
  w.update(0, 0, {taskbar});
  const auto& surface = *w.surface(1);
  const RectI edge = surface.rect;
  for (int x = 0; x < 240; x += 3) w.depositPile(1, x, 8.f);
  w.triggerSnowplow();
  // Simulate an existing snowman's taskbar anchor: relative position, fixed
  // embed in the base edge (not the transient surface of the snow drift).
  SnowmanDecor placed;
  placed.anchor.taskbar = true;
  placed.relX = 0.4f;
  const float x = edge.left + placed.relX * edge.width();
  const float oldBase = World::BaseY(surface, x);
  CHECK(World::SurfaceY(surface, x) < oldBase - 4.f);
  bool bladePassed = false;
  for (int i = 1; i <= 55; ++i) {
    w.update(i * 0.05, 0.05f, {taskbar});
    bladePassed |= surface.snowplow.bladeHits({x, oldBase - 9.f}, 9.f);
    CHECK(surface.active && surface.rect == edge);
    CHECK_NEAR(World::BaseY(surface, x), oldBase, 0.001);
  }
  CHECK(bladePassed && surface.pile.heightAt(x) <= 1.501f);
}

TEST(snowplow_snowball_break_makes_particles_without_redepositing_snow) {
  World w;
  w.configure(Quiet());
  w.setMonitors(OneMonitor());
  auto taskbar = Win(1, {0, 1040, 300, 1080}, 0);
  taskbar.isTaskbar = true;
  w.update(0, 0, {taskbar});
  SnowballRollState ball;
  ball.surface = 1;
  ball.radius = 9.f;
  ball.collectedVolume = 70.f;
  ball.sweptVolume = 210.f;
  std::vector<BallDebris> debris;
  w.breakSnowball(ball, {150.f, 1031.f}, {160.f, -150.f}, 42, debris, false);
  CHECK(debris.size() >= 26);
  CHECK_NEAR(w.surface(1)->pile.mass(), 0.f, 0.001);
  CHECK(ball.collectedVolume == 0 && ball.sweptVolume == 0);
}

TEST(snowplow_smashes_only_taskbar_snowmen_and_they_regrow_without_losing_customization) {
  World w;
  auto cfg = Quiet();
  cfg.snowing = false;
  cfg.autoSnowplow = false;
  w.configure(cfg);
  w.setMonitors(OneMonitor());
  auto bar = Win(1, {0, 1040, 200, 1080}, 0);
  bar.isTaskbar = true;
  const auto window = Win(2, {0, 500, 200, 700}, 1);
  std::vector<SnowmanDecor> snowmen{
      MakeSnowmanFromBalls(11, 1.4f, 0.5f, 0.2f, 0.16f, 0.1f, 3, 2, 4),
      MakeSnowmanFromBalls(12, 0.9f, 0.5f, 0.2f, 0.16f, 0.1f, 3, 6, 7)};
  snowmen[0].anchor.taskbar = true;
  SnowmanRecovery onBar, onWindow, freeDecor;
  SnowmanDecor free = snowmen[0];
  free.free = true;
  const Vec2 base(100.f, 1042.5f);
  constexpr float dt = 0.025f;
  constexpr float height = 100.f;
  double now = 0.0;
  int bursts = 0;
  auto step = [&] {
    now += dt;
    w.update(now, dt, {bar, window});
    if (w.checkSnowplowSnowman(bar.id, snowmen[0], base, height, onBar)) ++bursts;
    // Deliberately use the same geometry to ensure that support identity,
    // not merely the difference in Y, protects window and free decorations.
    CHECK(!w.checkSnowplowSnowman(window.id, snowmen[1], base, height, onWindow));
    CHECK(!w.checkSnowplowSnowman(bar.id, free, base, height, freeDecor));
  };
  w.triggerSnowplow();
  for (int i = 0; i < 70 && !bursts; ++i) step();
  CHECK(bursts == 1);
  CHECK(!onBar.interactive(now));
  CHECK(onBar.progress(now) == 0.f);
  CHECK(onWindow.interactive(now));
  CHECK(freeDecor.interactive(now));
  CHECK(snowmen.size() == 2);
  CHECK(w.particles().size() == 30);
  int chunks = 0;
  for (const auto& p : w.particles()) {
    CHECK(p.vx > 0.f && p.vy < 0.f && p.snowMass == 0.f);
    if (p.snowChunk) ++chunks;
  }
  CHECK(chunks == 4);

  for (int i = 0; i < 150 && w.surface(bar.id)->snowplow.active; ++i) step();
  CHECK(!w.surface(bar.id)->snowplow.active);
  const double firstPassEnd = onBar.lastContact;
  for (int i = 0; i < 80 && onBar.progress(now) == 0.f; ++i) step();
  CHECK(onBar.progress(now) > 0.f);
  CHECK(!onBar.interactive(now));
  w.triggerSnowplow();
  for (int i = 0; i < 100 && onBar.lastContact == firstPassEnd; ++i) step();
  CHECK(onBar.lastContact > firstPassEnd);
  CHECK(onBar.progress(now) == 0.f);
  CHECK(w.surface(bar.id)->snowplow.direction == -1);
  CHECK(bursts == 1);

  for (int i = 0; i < 300 && !onBar.interactive(now); ++i) step();
  CHECK(bursts == 1);
  CHECK(onBar.interactive(now));
  CHECK(onBar.progress(now) == 1.f);
  CHECK(snowmen.size() == 2);
  CHECK(snowmen[0].id == 11);
  CHECK(snowmen[0].anchor.taskbar);
  CHECK_NEAR(bar.rect.left + snowmen[0].relX * bar.rect.width(), base.x, 0.001f);
  CHECK_NEAR(snowmen[0].scale, 1.4f, 0.001f);
  CHECK(snowmen[0].hatColor == 2 && snowmen[0].scarf == 4);
  CHECK(MakeSnowmanHitShape(snowmen[0], base, height, 0.f, 1.f, 99.f).contains({base.x, base.y - 20.f}));
}

TEST(snowman_recovery_keeps_visible_snow_and_custom_clothes_above_taskbar) {
  for (const bool classic : {false, true}) {
    SnowmanDecor sm = MakeSnowmanFromBalls(9, 1.35f, 0.42f, 0.20f, 0.15f, 0.11f, 3, 2, 6);
    if (classic) sm.rBottom = 0.f;
    const auto body = SnowmanProportions(sm);
    constexpr double impactTime = 10.0;
    constexpr float height = 144.f, dpi = 1.5f, taskbarWidth = 1200.f, baseX = 504.f;
    SnowmanRecovery recovery;
    CHECK(recovery.hit(impactTime));
    const auto frame = [&](double elapsed, bool reduced = false) {
      return SnowmanRegrowthAt(sm, recovery.progress(impactTime + elapsed), height, dpi, reduced);
    };
    CHECK(!recovery.interactive(impactTime + 3.39));
    CHECK(recovery.interactive(impactTime + 3.41));
    CHECK_NEAR(recovery.progress(impactTime + 1.2), 0.f, 0.0001f);

    const auto hit = frame(0.0);
    const auto paused = frame(0.6);
    CHECK_NEAR(hit.moundHeight * height / dpi, 12.f, 0.001f);
    CHECK_NEAR(hit.moundGround * height / dpi, -2.5f, 0.001f);
    CHECK_NEAR(hit.moundHalfWidth / body.rb, 1.15f, 0.001f);
    CHECK_NEAR(paused.moundHeight, hit.moundHeight, 0.0001f);
    CHECK_NEAR(paused.scarf.pivot.x, hit.scarf.pivot.x, 0.0001f);
    CHECK_NEAR(paused.hat.pivot.y, hit.hat.pivot.y, 0.0001f);
    CHECK(hit.hat.angle < 0.f && hit.scarf.angle > 0.f);
    CHECK(hit.hat.pivot.y < hit.moundGround && hit.scarf.pivot.y < hit.moundGround);

    const auto bottom = frame(1.53);
    CHECK_NEAR(bottom.ballScales[0], 0.5f, 0.001f);
    CHECK(bottom.ballScales[1] == 0.f && bottom.ballScales[2] == 0.f);
    CHECK_NEAR(bottom.moundHeight, 0.5f * hit.moundHeight, 0.001f);
    const auto middle = frame(2.12);
    CHECK(middle.ballScales[0] == 1.f && middle.ballScales[2] == 0.f);
    CHECK(middle.ballScales[1] > 0.f && middle.ballScales[1] < 1.f);
    const auto head = frame(2.60);
    CHECK(head.ballScales[0] == 1.f && head.ballScales[1] == 1.f);
    CHECK(head.ballScales[2] > 0.f && head.ballScales[2] < 1.f);
    CHECK_NEAR(head.accessories, 0.f, 0.0001f);
    const auto air = frame(3.17);
    CHECK(air.hat.pivot.y < frame(3.17, true).hat.pivot.y);
    CHECK(air.scarf.pivot.y < frame(3.17, true).scarf.pivot.y);
    CHECK(air.accessories > 1.f && frame(3.17, true).accessories < 1.f);
    const auto done = frame(3.41);
    CHECK(done.hat.pivot.x == 0.f && done.scarf.pivot.x == 0.f);
    CHECK_NEAR(done.hat.pivot.y, body.chY - 0.115f * body.rh / 0.112f, 0.0001f);
    CHECK(done.hat.angle == 0.f && done.scarf.angle == 0.f);
    CHECK(done.hat.scale == 1.f && done.scarf.scale == 1.f);
    CHECK(done.accessories == 1.f);

    // Exercise the same poses the renderer consumes at 120 Hz. The mound
    // and bottom ball overlap while one replaces the other, never both zero.
    for (int n = 0; n <= 408; ++n) {
      const auto f = frame(n / 120.0);
      CHECK(f.moundHeight + f.ballScales[0] * body.rb >= std::min(hit.moundHeight, body.rb) - 0.00001f);
      CHECK(f.hat.palette == 2 && f.scarf.palette == 6);
      CHECK_NEAR(sm.relX * taskbarWidth, baseX, 0.001f);
    }
  }
}
