#include "test.h"

#include "../src/core/decor.h"

using namespace snow;

namespace {
const RectI kWork(0, 0, 1920, 1050);
const RectI kBar(449, 16, 1471, 96);  // default toolbar at 100 %
}  // namespace

TEST(palette_default_position_is_centred_at_the_top) {
  PaletteLayout pl = LayoutPalette(kWork, 1.f);
  CHECK(pl.bar.top == 16);
  CHECK(pl.bar.left == kBar.left);
  CHECK(pl.bar.right == kBar.right);
  CHECK(pl.buttons.size() == static_cast<size_t>(Tool::Count));
}

TEST(palette_drag_clamps_inside_the_monitor) {
  // Dragged far left/up: the bar sticks to the work-area corner.
  PaletteLayout pl = LayoutPalette(kWork, 1.f, -500, -240);
  CHECK(pl.bar.left == kWork.left);
  CHECK(pl.bar.top == kWork.top);
  // Dragged far right/down: never leaves the work area.
  pl = LayoutPalette(kWork, 1.f, 5000, 4000);
  CHECK(pl.bar.right == kWork.right);
  CHECK(pl.bar.bottom == kWork.bottom);
  // A legible position is kept exactly (the drag follows the mouse).
  pl = LayoutPalette(kWork, 1.f, 300, 700);
  CHECK(pl.bar.left == 300);
  CHECK(pl.bar.top == 700);
  // And a bar wider than a tiny monitor still starts at the left edge.
  RectI tiny(0, 0, 400, 300);
  PaletteLayout small = LayoutPalette(tiny, 1.f, 900, 900);
  CHECK(small.bar.left >= tiny.left);
  CHECK(small.bar.top >= tiny.top);
  CHECK(small.bar.right <= tiny.right);
  CHECK(small.bar.bottom <= tiny.bottom);
}

TEST(palette_is_a_solid_ui_block_with_a_6px_margin) {
  PaletteLayout pl = LayoutPalette(kWork, 1.f);
  CHECK(PaletteUiHit(pl, pl.bar.left - 5, pl.bar.top - 5, 6));  // just outside: still UI
  CHECK(!PaletteUiHit(pl, pl.bar.left - 8, pl.bar.top, 6));
  CHECK(!PaletteUiHit(pl, pl.bar.right + 7, pl.bar.top + 20, 6));
  // Frame between the buttons: a hit on the bar but not on a tool.
  Tool t = Tool::Tree;
  CHECK(!PaletteHit(pl, pl.bar.left + 2, pl.bar.top + 2, t));
  CHECK(PaletteHit(pl, pl.buttons[1].rect.left + 2, pl.buttons[1].rect.top + 2, t));
  CHECK(t == Tool::Bauble);
}

TEST(hint_plate_follows_the_toolbar) {
  PaletteLayout top = LayoutPalette(kWork, 1.f);  // default: at the very top
  RectI hint = HintRect(kWork, top.bar, 1.f);
  CHECK(hint.top >= top.bar.bottom);  // the plate sits under the bar
  CHECK(hint.bottom <= kWork.bottom);
  // Dragged to the bottom half: the plate moves above the bar.
  PaletteLayout low = LayoutPalette(kWork, 1.f, 300, 900);
  RectI hintLow = HintRect(kWork, low.bar, 1.f);
  CHECK(hintLow.bottom <= low.bar.top);
  CHECK(hintLow.top >= kWork.top);
  // The plate never leaves the monitor on a very small work area.
  RectI tiny(0, 0, 600, 260);
  PaletteLayout tinyBar = LayoutPalette(tiny, 1.f);
  RectI tinyHint = HintRect(tiny, tinyBar.bar, 1.f);
  CHECK(tinyHint.top >= tiny.top);
  CHECK(tinyHint.bottom <= tiny.bottom);
}

TEST(colour_picker_swallows_near_misses_and_hits_swatches) {
  ColorPickerLayout cp = LayoutColorPicker(1000, 600, kWork, 1.f);
  CHECK(!cp.swatches.empty());
  const RectI& s = cp.swatches[3];
  const int cx = (s.left + s.right) / 2, cy = (s.top + s.bottom) / 2;
  CHECK(ColorPickerHit(cp, cx, cy) == 3);
  CHECK(ColorPickerHit(cp, cx, cy, 3) == 3);
  // A point inside the popup frame but between two swatches: UI, not a colour.
  const int gapX = (cp.swatches[0].right + cp.swatches[1].left) / 2;
  const int gapY = (cp.swatches[0].top + cp.swatches[0].bottom) / 2;
  CHECK(ColorPickerUiHit(cp, gapX, gapY, 6));
  CHECK(ColorPickerHit(cp, cp.bar.left + 1, cp.bar.top + 1, 2) == -1);
  // Well outside: nothing.
  CHECK(!ColorPickerUiHit(cp, cp.bar.left - 30, cp.bar.top - 30, 6));
}

TEST(decor_clear_all_versus_snowmen_only) {
  DecorState d;
  d.trees.push_back(TreeDecor{});
  d.snowmen.push_back(SnowmanDecor{});
  d.free.push_back(FreeDecor{});
  ClearSnowmenOnly(d);
  CHECK(d.snowmen.empty());
  CHECK(d.trees.size() == 1);
  CHECK(d.free.size() == 1);
  d.snowmen.push_back(SnowmanDecor{});
  ClearAllDecorations(d);
  CHECK(d.trees.empty());
  CHECK(d.snowmen.empty());
  CHECK(d.free.empty());
}

TEST(snowman_from_balls_keeps_its_radii) {
  SnowmanDecor sm;
  // Huge bottom, medium middle, small top, as rolled by hand.
  sm.rBottom = 0.26f;
  sm.rMiddle = 0.15f;
  sm.rTop = 0.09f;
  sm.layers = 3;
  const SnowmanParts p = SnowmanProportions(sm);
  CHECK(p.layers == 3);
  CHECK_NEAR(p.rb, 0.26, 1e-4);
  CHECK_NEAR(p.rm, 0.15, 1e-4);
  CHECK_NEAR(p.rh, 0.09, 1e-4);
  // Stacked without gaps: each centre is one ball below the previous one.
  CHECK_NEAR(p.cmY, p.cbY - p.rb - p.rm + 0.22f * std::min(p.rb, p.rm), 1e-4);
  CHECK_NEAR(p.chY, p.cmY - p.rm - p.rh + 0.22f * std::min(p.rm, p.rh), 1e-4);
  CHECK(p.cmY < p.cbY);
  CHECK(p.chY < p.cmY);
  // Two tiers: body + head only, no middle ball.
  SnowmanDecor two = sm;
  two.layers = 2;
  const SnowmanParts q = SnowmanProportions(two);
  CHECK(q.layers == 2);
  CHECK(q.rm == 0.f);
  CHECK(q.chY < q.cbY);
  // Classic snowmen keep the original constants.
  SnowmanDecor classic;
  const SnowmanParts c = SnowmanProportions(classic);
  CHECK_NEAR(c.rb, 0.200, 1e-6);
  CHECK_NEAR(c.cmY, -0.515, 1e-6);
  CHECK_NEAR(c.chY, -0.747, 1e-6);
}

TEST(tower_becomes_a_dressed_snowman_with_the_same_radii) {
  const SnowmanDecor s = MakeSnowmanFromBalls(7, 1.3f, 0.42f, 0.26f, 0.15f, 0.09f, 3, 4, 2);
  CHECK(s.id == 7);
  CHECK(s.layers == 3);
  // Every ball keeps the size the user rolled.
  CHECK_NEAR(s.rBottom, 0.26, 1e-6);
  CHECK_NEAR(s.rMiddle, 0.15, 1e-6);
  CHECK_NEAR(s.rTop, 0.09, 1e-6);
  // Never a bare ball: hat with a colour band and a scarf are always on.
  CHECK(s.hat == 1);
  CHECK(s.hatColor == 4);
  CHECK(s.scarf == 2);
  CHECK_NEAR(s.relX, 0.42, 1e-6);
  // A two-tier tower stays two-tier and drops the middle radius.
  const SnowmanDecor two = MakeSnowmanFromBalls(8, 1.f, 0.5f, 0.24f, 0.14f, 0.11f, 2, 1, 1);
  CHECK(two.layers == 2);
  CHECK(two.rMiddle == 0.f);
  CHECK_NEAR(two.rTop, 0.11, 1e-6);
}

TEST(snowman_hit_uses_each_ball_and_only_the_compact_hat) {
  const SnowmanDecor sm = MakeSnowmanFromBalls(12, 1.f, 0.5f, 0.25f, 0.15f, 0.10f, 3, 0, 0);
  const Vec2 base(-160.f, 300.f);
  constexpr float h = 128.f;
  const auto shape = MakeSnowmanHitShape(sm, base, h, 0.f, 1.f, 99.f);
  const auto p = SnowmanProportions(sm);
  const auto hit = [&](float x, float y) { return shape.contains(base + Vec2(x, y) * h); };
  CHECK(hit(0.f, p.cbY));
  CHECK(hit(0.f, p.cmY));
  CHECK(hit(0.f, p.chY));
  CHECK(hit(p.rb, p.cbY));  // the exact circle boundary is included
  CHECK(!hit(p.rb + 0.001f, p.cbY));  // no padding outside it
  const float hatY = p.chY + (-0.93f + 0.747f) * (p.rh / 0.112f);
  CHECK(hit(0.f, hatY));
  CHECK(!hit(0.08f, hatY));  // just past the crown
  CHECK(!hit(0.105f, p.chY));
  CHECK(!hit(-0.105f, p.chY));
  const float waist = p.cmY + p.rm * 0.8f;
  CHECK(!hit(-0.20f, waist));
  CHECK(!hit(0.20f, waist));
  CHECK(!hit(0.22f, p.cmY - 0.07f));  // the old arm area
  CHECK(!hit(-0.63f, -1.20f));
  CHECK(!hit(0.63f, -1.20f));
  CHECK(!hit(-0.63f, 0.35f));
  CHECK(!hit(0.63f, 0.35f));
}

TEST(snowman_hit_follows_a_leaning_two_ball_snowman_and_hides_the_unpainted_hat) {
  SnowmanDecor sm = MakeSnowmanFromBalls(12, 1.f, 0.5f, 0.25f, 0.f, 0.10f, 2, 0, 0);
  const Vec2 base(160.f, 300.f);
  constexpr float h = 96.f, angle = 0.20f;
  const auto screen = [&](float x, float y) {
    return base + Vec2(x * std::cos(angle) - y * std::sin(angle), x * std::sin(angle) + y * std::cos(angle)) * h;
  };
  const auto p = SnowmanProportions(sm);
  const Vec2 hat = screen(0.f, p.chY + (-0.93f + 0.747f) * (p.rh / 0.112f));
  const auto finished = MakeSnowmanHitShape(sm, base, h, angle, 1.f, 99.f);
  CHECK(finished.contains(screen(0.f, p.chY)));
  CHECK(finished.contains(hat));
  CHECK(!finished.contains(screen(0.107f, p.chY)));
  CHECK(!MakeSnowmanHitShape(sm, base, h, angle, 1.f, 0.4f).contains(hat));
  sm.hat = 0;
  CHECK(!MakeSnowmanHitShape(sm, base, h, angle, 1.f, 99.f).contains(hat));
}

TEST(placed_decor_resize_clamps_and_keeps_selection_geometry_proportional) {
  DecorState state;
  FreeDecor gift;
  gift.id = 52;
  gift.kind = FreeKind::Gift;
  state.free.push_back(gift);
  TreeDecor tree;
  tree.id = 53;
  tree.star = true;
  tree.lights = true;
  tree.ornaments.emplace_back();
  state.trees.push_back(tree);
  const Vec2 center(300.f, 200.f);
  const float nominal = FreeDecorBaseSize(gift.kind);
  const auto hit = [&](Vec2 p) { return FreeDecorHit(state.free.front(), center, nominal * state.free.front().scale, p); };
  CHECK(hit(center));
  CHECK(!hit(center + Vec2(nominal * 0.47f, nominal * 0.10f)));
  CHECK(ResizePlacedDecor(state, {52}, 10.f));
  CHECK_NEAR(state.free.front().scale, 2.f, 1e-6f);
  CHECK(hit(center + Vec2(nominal * 0.47f, nominal * 0.10f)));
  CHECK(!hit(center + Vec2(nominal * 0.82f, nominal * 0.10f)));
  CHECK(!hit(center + Vec2(nominal * 0.65f, -nominal * 0.66f)));  // corner is transparent
  CHECK(ResizePlacedDecor(state, {52}, 200.f));
  CHECK_NEAR(state.free.front().scale, 2.5f, 1e-6f);
  CHECK(!ResizePlacedDecor(state, {52}, 1.f));
  CHECK(ResizePlacedDecor(state, {52}, -200.f));
  CHECK_NEAR(state.free.front().scale, 0.5f, 1e-6f);
  CHECK(ResizePlacedDecor(state, {53, 0}, 1.f));
  CHECK_NEAR(state.trees.front().ornaments.front().scale, 1.1f, 1e-6f);
  CHECK(ResizePlacedDecor(state, {53, kTreeStar}, 3.f));
  CHECK_NEAR(state.trees.front().starScale, 1.3f, 1e-6f);
  CHECK_NEAR(PlacedDecorScale(state, {53, kTreeStar}), 1.3f, 1e-6f);
  CHECK_NEAR(PlacedDecorScale(state, {53, kWholeDecor}), 1.f, 1e-6f);
  CHECK_NEAR(state.trees.front().scale, 1.f, 1e-6f);
  CHECK(ResizePlacedDecor(state, {53, kTreeLights}, 5.f));
  CHECK_NEAR(state.trees.front().lightsScale, 1.5f, 1e-6f);
  const Vec2 pivot(0.f, kTreeGarlandPivotY);
  const Vec2 originalLamp = TreeGarlandPoint(0, 0.5f) + Vec2(0.f, 0.0155f);
  const Vec2 resizedLamp = pivot + (originalLamp - pivot) * 1.5f;
  CHECK(HitTreeAttachment(state.trees.front(), center, 200.f, center + resizedLamp * 200.f) == kTreeLights);
  CHECK(HitTreeAttachment(state.trees.front(), center, 200.f,
                          center + (resizedLamp + Vec2(0.f, 0.04f)) * 200.f) == kWholeDecor);
  CHECK(ErasePlacedDecor(state, {53, 0}));
  CHECK(state.trees.front().ornaments.empty());
  CHECK(state.trees.front().star);
}

TEST(decor_selection_buttons_remain_inside_the_monitor_near_its_edges) {
  const RectI work(-1024, 0, 0, 768);
  const auto ui = LayoutDecorSelection({-80, 690, 0, 766}, work, 1.25f);
  CHECK(ui.buttons[0].right <= ui.scaleLabel.left);
  CHECK(ui.scaleLabel.right <= ui.buttons[1].left);
  CHECK(work.contains(ui.toolbar.right - 1, ui.toolbar.bottom - 1));
  for (const auto& button : ui.buttons) {
    CHECK(button.width() >= 30);
    CHECK(button.height() >= 30);
    CHECK(ui.toolbar.contains(button.left, button.top));
    CHECK(!button.empty());
    CHECK(work.contains(button.left, button.top));
    CHECK(work.contains(button.right - 1, button.bottom - 1));
    CHECK(button.bottom <= ui.frame.top);
  }
}
