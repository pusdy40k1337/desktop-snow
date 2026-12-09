#include <algorithm>
#include <cmath>

#include "../src/core/decor.h"
#include "../src/core/world.h"
#include "test.h"

using namespace snow;

TEST(snowplow_snowman_chunks_bounce_slow_and_break_into_dust) {
  for (bool reducedMotion : {false, true}) {
    World world;
    SimSettings cfg;
    cfg.snowing = false;
    cfg.initialDusting = 0;
    cfg.autoSnowplow = false;
    cfg.reducedMotion = reducedMotion;
    world.configure(cfg);
    world.setMonitors({{"test", {0, 0, 800, 640}, {0, 0, 800, 600}, 1.f, true}});
    WindowInput bar;
    bar.id = 123;
    bar.rect = {0, 600, 800, 640};
    bar.isTaskbar = true;
    SnowmanDecor placed;
    placed.anchor.taskbar = true;
    SnowmanRecovery recovery;
    world.triggerSnowplow();
    constexpr float dt = 1.f / 120.f;
    bool hit = false;
    int f = 0;
    for (; f < 480 && !hit; ++f) {
      world.update(f * dt, dt, {bar});
      hit = world.checkSnowplowSnowman(bar.id, placed, {300, 600}, 80, recovery);
    }
    CHECK(hit);
    const auto& particles = world.particles();
    const int chunkCount = std::count_if(particles.begin(), particles.end(),
                                        [&](const auto& p) { return p.chunkTaskbar == bar.id; });
    CHECK(chunkCount == (reducedMotion ? 3 : 4));
    for (const auto& p : particles) {
      if (!p.chunkTaskbar) continue;
      CHECK(p.snowChunk && p.size >= 11.f);
      CHECK(p.vx > 0 && p.vy < 0);
    }
    int bounceDepth = 0;
    bool sawDust = false;
    for (int end = f + 200; f < end; ++f) {
      world.update(f * dt, dt, {bar});
      for (const auto& p : particles) {
        if (p.gravity == 440.f && !p.snowChunk) sawDust = true;
        if (!p.chunkTaskbar) continue;
        CHECK(p.y + p.size * 0.5f <= bar.rect.top + 0.001f);
        if (p.chunkBounces > bounceDepth) {
          bounceDepth = p.chunkBounces;
          CHECK(p.vy < 0);
          CHECK(p.vx <= 145.f * std::pow(0.62f, static_cast<float>(bounceDepth)));
        }
      }
    }
    CHECK(bounceDepth == 2);
    CHECK(sawDust);
    CHECK_NEAR(world.surface(bar.id)->pile.mass(), 0.f, 0.001f);
    CHECK(std::none_of(particles.begin(), particles.end(), [](const auto& p) { return p.chunkTaskbar != 0; }));
  }
}
