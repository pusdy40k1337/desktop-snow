#include "decor.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace snow {

float TreeWidth(float height) { return 0.72f * height; }

TreeBox TreeBounds(Vec2 base, float height) {
  float w = TreeWidth(height);
  return {base.x - w / 2, base.y - height, base.x + w / 2, base.y};
}

bool TreeFoliageContains(float u, float v) {
  if (v < 0.10f || v > 0.86f) return false;
  return std::fabs(u - 0.5f) <= 0.49f * (v - 0.08f) / 0.78f;
}

Vec2 TreeLocalToScreen(Vec2 base, float height, float u, float v) {
  TreeBox b = TreeBounds(base, height);
  return {b.left + u * (b.right - b.left), b.top + v * height};
}

bool TreeScreenToLocal(Vec2 base, float height, Vec2 p, float& u, float& v) {
  TreeBox b = TreeBounds(base, height);
  if (height <= 0.f) return false;
  u = (p.x - b.left) / (b.right - b.left);
  v = (p.y - b.top) / height;
  return u >= 0.f && u <= 1.f && v >= 0.f && v <= 1.f;
}

SnowmanParts SnowmanProportions(const SnowmanDecor& sm) {
  SnowmanParts p;
  const bool custom = sm.rBottom > 0.01f;
  if (!custom) return p;  // classic constants, byte-identical to the old look
  p.layers = sm.layers == 2 ? 2 : 3;
  p.rb = clampf(sm.rBottom, 0.06f, 0.48f);
  p.rm = p.layers == 3 ? clampf(sm.rMiddle, 0.04f, 0.40f) : 0.f;
  p.rh = clampf(sm.rTop > 0.01f ? sm.rTop : 0.112f, 0.04f, 0.34f);
  const float ovMid = 0.22f * std::min(p.rb, p.rm);
  const float ovTop = 0.22f * std::min(p.layers == 3 ? p.rm : p.rb, p.rh);
  p.cbY = -p.rb;
  if (p.layers == 3) {
    p.cmY = p.cbY - p.rb - p.rm + ovMid;
    p.chY = p.cmY - p.rm - p.rh + ovTop;
  } else {
    p.cmY = p.cbY;
    p.chY = p.cbY - p.rb - p.rh + ovTop;
  }
  return p;
}

namespace {

float SnowmanBuildSpring(float t) {
  t = clampf(t, 0.f, 1.f);
  constexpr float c1 = 1.70158f, c3 = c1 + 1.f;
  const float u = t - 1.f;
  return 1.f + c3 * u * u * u + c1 * u * u;
}

Vec2 UnrotateSnowmanPoint(Vec2 p, float angle) {
  const float c = std::cos(angle), s = std::sin(angle);
  return {p.x * c + p.y * s, p.y * c - p.x * s};
}

}  // namespace

float SnowmanRecovery::progress(double now) const {
  if (lastContact < 0.0) return 1.f;
  return static_cast<float>(clampd((now - lastContact - kSnowmanRecoveryDelay) /
                                       kSnowmanRecoveryDuration, 0.0, 1.0));
}

bool SnowmanRecovery::interactive(double now) const {
  return lastContact < 0.0 || now >= lastContact + kSnowmanRecoveryDelay + kSnowmanRecoveryDuration;
}

bool SnowmanRecovery::hit(double now) {
  const bool first = interactive(now);
  lastContact = now;
  return first;
}

SnowmanRegrowth SnowmanRegrowthAt(const SnowmanDecor& sm, float progress, float heightPx, float dpiScale,
                                 bool reducedMotion) {
  constexpr float ballEnd = static_cast<float>(1.6 / kSnowmanRecoveryDuration);
  constexpr float bottomEnd = 0.30f, middleEnd = 0.53f;
  const auto stage = [progress](float from, float to) {
    const float u = clampf((progress - from) / (to - from), 0.f, 1.f);
    return u * u * (3.f - 2.f * u);
  };
  const auto parts = SnowmanProportions(sm);
  const bool classic = sm.rBottom <= 0.01f;
  const bool middle = parts.layers == 3;
  const float bottom = stage(0.f, bottomEnd);
  const float fractionLeft = 1.f - bottom;
  const float acc = clampf((progress - ballEnd) / (1.f - ballEnd), 0.f, 1.f);
  const float slide = stage(ballEnd, 1.f);
  const float arc = 4.f * slide * (1.f - slide);
  const float spring = reducedMotion ? acc : SnowmanBuildSpring(acc);
  const float hatSize = classic ? 1.f : parts.rh / 0.112f;
  const float scarfSize = classic ? 1.f :
      0.5f * (hatSize + (middle ? parts.rm / 0.150f : parts.rb / 0.200f));
  const float moundHeight = 12.f * dpiScale / std::max(1.f, heightPx);
  const float ground = -2.5f * dpiScale / std::max(1.f, heightPx);
  const auto wear = [&](Vec2 from, float targetY, float angle, int palette) -> SnowmanAccessoryPose {
    const float up = reducedMotion ? 0.f : 0.105f * arc;
    const float bounce = reducedMotion ? 0.f : 0.36f * std::max(0.f, spring - 1.f);
    return {{lerpf(from.x, 0.f, slide), lerpf(from.y, targetY, slide) - up},
            angle * (1.f - slide), lerpf(0.85f, 1.f, slide) + bounce, palette};
  };
  return {{bottom, middle ? stage(bottomEnd, middleEnd) : 0.f,
           stage(middle ? middleEnd : bottomEnd, ballEnd)}, spring,
          parts.rb * (0.5f + 0.65f * fractionLeft) * fractionLeft, moundHeight * fractionLeft, ground,
          wear({-0.47f * parts.rb, ground - 0.64f * moundHeight},
               parts.chY + (-0.862f + 0.747f) * hatSize, -0.36f, sm.hatColor),
          wear({0.54f * parts.rb, ground - 0.78f * moundHeight},
               classic ? -0.651f : parts.chY + parts.rh + (-0.651f + 0.64f) * scarfSize,
               0.96f, sm.scarf)};
}

std::array<float, 4> SnowmanClassicBuildScales(float build) {
  build = clampf(build, 0.f, 1.f);
  return {SnowmanBuildSpring(build / 0.3f), SnowmanBuildSpring((build - 0.3f) / 0.25f),
          SnowmanBuildSpring((build - 0.55f) / 0.25f), SnowmanBuildSpring((build - 0.8f) / 0.2f)};
}

std::array<float, 3> SnowmanRolledBallScales(float settle) {
  auto scale = [settle](float delay) {
    return 0.86f + 0.14f * clampf((settle - delay) / (1.f - delay), 0.f, 1.f);
  };
  return {scale(0.f), scale(0.14f), scale(0.28f)};
}

SnowmanHitShape MakeSnowmanHitShape(const SnowmanDecor& sm, Vec2 base, float height,
                                    float angle, float build, float dressSeconds) {
  SnowmanHitShape shape;
  if (height < 4.f || build <= 0.001f) return shape;  // not painted yet
  shape.base = base;
  shape.height = height;
  shape.angle = angle;
  shape.body = SnowmanProportions(sm);
  bool hatVisible = false;
  if (sm.rBottom > 0.01f) {
    const auto dress = SnowmanDressAt(dressSeconds);
    const auto scales = SnowmanRolledBallScales(dress.settle);
    shape.hatScale = shape.body.rh / 0.112f;
    shape.hatPivotY = shape.body.chY;
    shape.hatDrop = -(1.f - dress.hat) * 0.22f;
    hatVisible = dress.hat > 0.005f;
    shape.body.rb *= scales[0];
    shape.body.rm *= scales[1];
    shape.body.rh *= scales[2];
  } else {
    const auto [bottom, middle, head, accessories] = SnowmanClassicBuildScales(build);
    shape.body.rb *= bottom;
    shape.body.rm *= middle;
    shape.body.rh *= head;
    shape.hatTilt = 0.09f;
    shape.hatDrop = -(1.f - accessories) * 0.2f;
    hatVisible = accessories > 0.001f;
  }
  if (hatVisible) {
    if (sm.hat == 1) shape.hatRect = kSnowmanTopHatRect;  // crown only, not the wide brim
    if (sm.hat == 2) shape.hatRect = {-0.063f, -0.919f, 0.063f, -0.836f};
    if (sm.hat == 3) shape.hatRect = {-0.068f, -0.99f, 0.068f, -0.84f};
  }
  return shape;
}

bool SnowmanHitShape::contains(Vec2 screen) const {
  if (height <= 0.f) return false;
  const Vec2 p = UnrotateSnowmanPoint((screen - base) * (1.f / height), angle);
  auto circle = [p](float y, float r) {
    const float dy = p.y - y;
    return r > 0.002f && p.x * p.x + dy * dy <= r * r;
  };
  if (circle(body.cbY, body.rb) || (body.layers == 3 && circle(body.cmY, body.rm)) ||
      circle(body.chY, body.rh)) return true;
  if (hatRect.right <= hatRect.left) return false;
  // Undo the same accessory transforms as the renderer; the compact rectangle
  // stays on the hat when the snowman leans or is built from different radii.
  Vec2 hatPoint = p;
  if (hatTilt != 0.f) {
    const Vec2 pivot(0.f, -0.86f);
    hatPoint.y -= hatDrop;
    hatPoint = pivot + UnrotateSnowmanPoint(hatPoint - pivot, hatTilt);
  } else {
    hatPoint.x /= hatScale;
    hatPoint.y = (hatPoint.y - hatPivotY) / hatScale - 0.747f - hatDrop;
  }
  return hatPoint.x > hatRect.left && hatPoint.x < hatRect.right &&
         hatPoint.y > hatRect.top && hatPoint.y < hatRect.bottom;
}

SnowmanBox SnowmanBounds(Vec2 base, float height) {
  return {base.x - 0.30f * height, base.y - height, base.x + 0.30f * height, base.y};
}

float SnowmanHeightPx(float scale, float dpiScale) { return 92.f * scale * dpiScale; }
float TreeHeightPx(float scale, float dpiScale) { return 230.f * scale * dpiScale; }

std::string NormalizeTitle(const std::string& title) {
  std::string s;
  s.reserve(title.size());
  for (unsigned char c : title) s += static_cast<char>(c < 0x80 ? std::tolower(c) : c);
  // Leading unsaved-changes markers ("*file.txt", "● file.txt").
  while (!s.empty() && (s[0] == '*' || s[0] == ' ')) s.erase(0, 1);
  if (s.rfind("\xE2\x97\x8F ", 0) == 0) s.erase(0, 4);
  while (!s.empty() && (s.back() == ' ' || s.back() == '*')) s.pop_back();
  return s;
}

int AnchorMatchScore(const WindowAnchor& a, const WindowIdentity& w) {
  if (a.taskbar || w.taskbar) return (a.taskbar && w.taskbar) ? 100 : 0;
  if (a.process.empty() && a.className.empty()) return 0;
  if (!a.process.empty() && a.process != w.process) return 0;
  int score = 30;
  if (!a.className.empty()) score += (a.className == w.className) ? 15 : -10;
  if (a.hwnd != 0 && a.hwnd == w.hwnd) score += 40;
  std::string at = NormalizeTitle(a.title), wt = NormalizeTitle(w.title);
  if (!at.empty() && at == wt) {
    score += 30;
  } else if (!at.empty() && !wt.empty()) {
    size_t n = std::min(at.size(), wt.size());
    size_t pre = 0, suf = 0;
    while (pre < n && at[pre] == wt[pre]) ++pre;
    while (suf < n - pre && at[at.size() - 1 - suf] == wt[wt.size() - 1 - suf]) ++suf;
    float sim = static_cast<float>(pre + suf) / static_cast<float>(std::max(at.size(), wt.size()));
    score += static_cast<int>(20.f * std::min(1.f, sim));
  }
  return std::max(0, score);
}

int* DecorColorSlot(DecorState& decor, DecorColorPart part, uint32_t id, int ornament) {
  if (!id) return nullptr;
  if (part == DecorColorPart::SnowmanHat || part == DecorColorPart::SnowmanScarf) {
    for (auto& sm : decor.snowmen)
      if (sm.id == id) return part == DecorColorPart::SnowmanHat ? &sm.hatColor : &sm.scarf;
    return nullptr;
  }
  if (part == DecorColorPart::Free) {
    for (auto& f : decor.free)
      if (f.id == id) return &f.color;
    return nullptr;
  }
  for (auto& tree : decor.trees) {
    if (tree.id != id) continue;
    switch (part) {
      case DecorColorPart::Foliage: return &tree.foliageColor;
      case DecorColorPart::Lights: return tree.lights ? &tree.lightsColor : nullptr;
      case DecorColorPart::Star: return tree.star ? &tree.starColor : nullptr;
      case DecorColorPart::Ornament:
        if (ornament >= 0 && static_cast<size_t>(ornament) < tree.ornaments.size())
          return &tree.ornaments[static_cast<size_t>(ornament)].paletteColor;
        return nullptr;
      default: return nullptr;
    }
  }
  return nullptr;
}

bool SetPlacedDecorColor(DecorState& decor, DecorColorPart part, uint32_t id, int color, int ornament) {
  if (color < 0 || color >= kDecorColorCount) return false;
  auto* slot = DecorColorSlot(decor, part, id, ornament);
  if (!slot) return false;
  *slot = color;
  return true;
}

PaletteLayout LayoutPalette(const RectI& work, float dpiScale, int left, int top) {
  PaletteLayout l;
  const int count = static_cast<int>(Tool::Count);
  float btnW = 66.f * dpiScale, btnH = 60.f * dpiScale, gap = 6.f * dpiScale, pad = 10.f * dpiScale;
  float total = count * btnW + (count - 1) * gap + 2 * pad;
  float avail = static_cast<float>(work.width()) - 20.f * dpiScale;
  if (total > avail && avail > 0) {
    float k = avail / total;
    btnW *= k;
    btnH *= k;
    gap *= k;
    pad *= k;
    total = avail;
  }
  int barLeft = work.left + static_cast<int>((work.width() - total) / 2);
  int barTop = work.top + static_cast<int>(16.f * dpiScale);
  if (!(left == -1 && top == -1)) {
    barLeft = left;
    barTop = top;
  }
  RectI raw(barLeft, barTop, barLeft + static_cast<int>(total), barTop + static_cast<int>(btnH + 2 * pad));
  l.bar = ClampPaletteRect(raw, work);
  barLeft = l.bar.left;
  barTop = l.bar.top;
  for (int i = 0; i < count; ++i) {
    int x = barLeft + static_cast<int>(pad + i * (btnW + gap));
    int y = barTop + static_cast<int>(pad);
    // Keep Done at the far end, without changing the existing tool enum values.
    const Tool tool = i < static_cast<int>(Tool::Done) ? static_cast<Tool>(i) :
                      (i == count - 1 ? Tool::Done : static_cast<Tool>(i + 1));
    l.buttons.push_back({tool, RectI(x, y, x + static_cast<int>(btnW), y + static_cast<int>(btnH))});
  }
  return l;
}

RectI ClampPaletteRect(RectI bar, const RectI& work) {
  const int w = bar.width(), h = bar.height();
  const int maxLeft = std::max(work.left, work.right - w);
  const int maxTop = std::max(work.top, work.bottom - h);
  const int left = std::min(std::max(bar.left, work.left), maxLeft);
  const int top = std::min(std::max(bar.top, work.top), maxTop);
  return RectI(left, top, left + w, top + h);
}

bool PaletteHit(const PaletteLayout& layout, int x, int y, Tool& out) {
  for (const auto& b : layout.buttons) {
    if (b.rect.contains(x, y)) {
      out = b.tool;
      return true;
    }
  }
  return false;
}

bool PaletteUiHit(const PaletteLayout& layout, int x, int y, int margin) {
  return x >= layout.bar.left - margin && x < layout.bar.right + margin && y >= layout.bar.top - margin &&
         y < layout.bar.bottom + margin;
}

RectI HintRect(const RectI& work, const RectI& bar, float dpiScale) {
  const float w = std::min(720.f * dpiScale, static_cast<float>(work.width()) - 40.f * dpiScale);
  const float h = 46.f * dpiScale;
  const float x = static_cast<float>(work.left) + (static_cast<float>(work.width()) - w) / 2.f;
  const bool topHalf = bar.top < work.top + work.height() / 2;
  const float y = topHalf ? static_cast<float>(bar.bottom) + 8.f * dpiScale : static_cast<float>(bar.top) - h - 8.f * dpiScale;
  RectI r(static_cast<int>(x), static_cast<int>(y), static_cast<int>(x + w), static_cast<int>(y + h));
  // Never leave the work area (the bar can be dragged to the very bottom).
  const int top = std::min(std::max(r.top, work.top), std::max(work.top, work.bottom - r.height()));
  const int left = std::min(std::max(r.left, work.left), std::max(work.left, work.right - r.width()));
  return RectI(left, top, left + r.width(), top + r.height());
}

uint32_t DecorColorRgb(int index) {
  static const uint32_t kPalette[kDecorColorCount] = {
      0xE5484D,  // red
      0xF2A93B,  // orange
      0xF7D046,  // yellow
      0x46B17B,  // green
      0x2FB7C9,  // teal
      0x3B82F6,  // blue
      0x8B5CF6,  // violet
      0xE85C9E,  // pink
      0xF4F7FB,  // white
      0x2A2D36,  // charcoal
  };
  int i = index % kDecorColorCount;
  if (i < 0) i += kDecorColorCount;
  return kPalette[i];
}

float FreeDecorBaseSize(FreeKind kind) {
  switch (kind) {
    case FreeKind::Bauble: return 30.f;
    case FreeKind::CandyCane: return 46.f;
    case FreeKind::Star: return 38.f;
    case FreeKind::Hat: return 42.f;
    case FreeKind::Scarf: return 48.f;
    case FreeKind::Gift: return 56.f;
    case FreeKind::Wreath: return 68.f;
    case FreeKind::Stocking: return 58.f;
    case FreeKind::Bell: return 46.f;
  }
  return 34.f;
}

float ClampDecorScale(float scale) {
  return std::isfinite(scale) ? clampf(scale, kDecorMinScale, kDecorMaxScale) : 1.f;
}

template <class State>
auto FindPlacedDecorScale(State& state, DecorSelection selection) -> decltype(&state.trees.front().scale) {
  if (!selection.id) return nullptr;
  for (auto& tree : state.trees) {
    if (tree.id != selection.id) continue;
    if (selection.attachment == kWholeDecor) return &tree.scale;
    if (selection.attachment == kTreeStar) return tree.star ? &tree.starScale : nullptr;
    if (selection.attachment == kTreeLights) return tree.lights ? &tree.lightsScale : nullptr;
    if (selection.attachment >= 0 && static_cast<size_t>(selection.attachment) < tree.ornaments.size())
      return &tree.ornaments[static_cast<size_t>(selection.attachment)].scale;
    return nullptr;
  }
  if (selection.attachment != kWholeDecor) return nullptr;
  for (auto& man : state.snowmen) if (man.id == selection.id) return &man.scale;
  for (auto& item : state.free) if (item.id == selection.id) return &item.scale;
  return nullptr;
}

float PlacedDecorScale(const DecorState& state, DecorSelection selection) {
  const auto* scale = FindPlacedDecorScale(state, selection);
  return scale ? ClampDecorScale(*scale) : 1.f;
}

bool ResizePlacedDecor(DecorState& state, DecorSelection selection, float steps) {
  if (!std::isfinite(steps) || steps == 0.f) return false;
  auto* scale = FindPlacedDecorScale(state, selection);
  if (!scale) return false;
  const float next = ClampDecorScale(ClampDecorScale(*scale) + steps * 0.1f);
  if (next == *scale) return false;
  *scale = next;
  return true;
}

bool ErasePlacedDecor(DecorState& state, DecorSelection selection) {
  if (!selection.id) return false;
  if (selection.attachment != kWholeDecor) {
    for (auto& tree : state.trees) {
      if (tree.id != selection.id) continue;
      if (selection.attachment == kTreeLights && tree.lights) {
        tree.lights = false;
        return true;
      }
      if (selection.attachment == kTreeStar && tree.star) {
        tree.star = false;
        return true;
      }
      if (selection.attachment >= 0 && static_cast<size_t>(selection.attachment) < tree.ornaments.size()) {
        tree.ornaments.erase(tree.ornaments.begin() + selection.attachment);
        return true;
      }
    }
    return false;
  }
  const auto ids = [&](const auto& item) { return item.id == selection.id; };
  return std::erase_if(state.trees, ids) + std::erase_if(state.snowmen, ids) + std::erase_if(state.free, ids) != 0;
}

namespace {
bool EllipseHit(Vec2 p, Vec2 c, float rx, float ry) {
  const Vec2 d = p - c;
  return (d.x / rx) * (d.x / rx) + (d.y / ry) * (d.y / ry) <= 1.f;
}
bool RoundedDecorHit(Vec2 p, float l, float t, float r, float b, float radius) {
  if (p.x < l || p.x > r || p.y < t || p.y > b) return false;
  return EllipseHit(p, {clampf(p.x, l + radius, r - radius), clampf(p.y, t + radius, b - radius)},
                    radius, radius);
}
bool CandyCaneHit(Vec2 p) {
  // Same centreline as the painted handle, with its nominal 0.25-wide stroke.
  if (p.y <= -0.25f) {
    const float r = (p - Vec2(0.25f, -0.25f)).length();
    return r >= 0.125f && r <= 0.375f;
  }
  return (p - Vec2(0.f, clampf(p.y, -0.25f, 0.5f))).length() <= 0.125f ||
         (p - Vec2(0.5f, clampf(p.y, -0.25f, -0.12f))).length() <= 0.125f;
}
bool DecorStarHit(Vec2 p) {
  // Intersect the ray with the ten edges of the rendered five-point star.
  bool inside = false;
  Vec2 before;
  for (int i = 0; i <= 10; ++i) {
    const float angle = -kPi * 0.5f + static_cast<float>(i % 10) * (kPi * 0.2f);
    const float radius = (i & 1) ? 0.42f : 1.f;
    const Vec2 next(std::cos(angle) * radius, std::sin(angle) * radius);
    if (i != 0 && ((before.y > p.y) != (next.y > p.y)) &&
        p.x < before.x + (next.x - before.x) * (p.y - before.y) / (next.y - before.y)) inside = !inside;
    before = next;
  }
  return inside;
}
}  // namespace

bool FreeDecorHit(const FreeDecor& item, Vec2 center, float size, Vec2 point) {
  if (size < 6.f) return false;
  const Vec2 p = (point - center) * (1.f / size);
  switch (item.kind) {
    case FreeKind::Bauble:
      return EllipseHit(p, {}, 0.40f, 0.40f) || RoundedDecorHit(p, -0.09f, -0.62f, 0.09f, -0.47f, 0.03f) ||
             EllipseHit(p, {0.f, -0.62f}, 0.075f, 0.075f);
    case FreeKind::CandyCane:
      return CandyCaneHit({p.x / 0.9f + 0.32f, (p.y + 0.5f) / 0.9f});
    case FreeKind::Star: return DecorStarHit(p * (1.f / 0.45f));
    case FreeKind::Hat:
      if (item.variant == 2) {
        const Vec2 cap(p.x / 0.46f, (p.y - 0.06f) / 0.40f);
        return (cap.y <= 0.f && EllipseHit(cap, {}, 1.f, 1.f)) ||
               RoundedDecorHit(cap, -0.48f, -0.02f, 0.48f, 0.16f, 0.06f) ||
               EllipseHit(cap, {0.f, -0.38f}, 0.11f, 0.11f);
      }
      if (item.variant == 3)
        return RoundedDecorHit(p, -0.32f, -0.26f, 0.32f, 0.30f, 0.08f) ||
               EllipseHit(p, {0.f, -0.23f}, 0.30f, 0.09f);
      return RoundedDecorHit(p, -0.31f, -0.40f, 0.31f, 0.30f, 0.05f) ||
             EllipseHit(p, {0.f, -0.40f}, 0.31f, 0.055f) || EllipseHit(p, {0.f, 0.30f}, 0.54f, 0.10f);
    case FreeKind::Scarf: {
      if (RoundedDecorHit(p, -0.30f, -0.46f, 0.30f, 0.10f, 0.12f)) return true;
      for (int i = 0; i < 5; ++i) {
        const Vec2 start(-0.27f + 0.135f * i, 0.10f), delta(-0.02f, 0.10f);
        const Vec2 from = p - start;
        const float k = clampf((from.x * delta.x + from.y * delta.y) / 0.0104f, 0.f, 1.f);
        if ((from - delta * k).length() <= 0.025f) return true;
      }
      return false;
    }
    case FreeKind::Gift:
      return RoundedDecorHit(p, -0.36f, -0.17f, 0.36f, 0.39f, 0.04f) ||
             RoundedDecorHit(p, -0.40f, -0.25f, 0.40f, -0.13f, 0.04f) ||
             EllipseHit(p, {-0.12f, -0.29f}, 0.14f, 0.075f) || EllipseHit(p, {0.12f, -0.29f}, 0.14f, 0.075f);
    case FreeKind::Wreath: {
      const float r = p.length();
      return (r >= 0.23f && r <= 0.41f) || EllipseHit(p, {-0.115f, 0.31f}, 0.135f, 0.07f) ||
             EllipseHit(p, {0.115f, 0.31f}, 0.135f, 0.07f);
    }
    case FreeKind::Stocking:
      return RoundedDecorHit(p, -0.14f, -0.35f, 0.20f, 0.20f, 0.07f) ||
             RoundedDecorHit(p, -0.20f, -0.41f, 0.26f, -0.24f, 0.055f) ||
             EllipseHit(p, {-0.08f, 0.20f}, 0.28f, 0.18f);
    case FreeKind::Bell:
      return EllipseHit(p, {0.f, -0.06f}, 0.30f, 0.29f) || EllipseHit(p, {0.f, 0.19f}, 0.36f, 0.09f) ||
             EllipseHit(p, {0.f, 0.27f}, 0.08f, 0.08f) || EllipseHit(p, {0.f, -0.36f}, 0.088f, 0.065f);
  }
  return false;
}

RectI FreeDecorBounds(const FreeDecor& item, Vec2 c, float size) {
  SnowmanBox b{};
  switch (item.kind) {
    case FreeKind::Bauble: b = {-0.40f, -0.695f, 0.40f, 0.40f}; break;
    case FreeKind::CandyCane: b = {-0.401f, -1.063f, 0.275f, 0.063f}; break;
    case FreeKind::Star: b = {-0.45f, -0.45f, 0.45f, 0.37f}; break;
    case FreeKind::Hat:
      b = item.variant == 2 ? SnowmanBox{-0.46f, -0.34f, 0.46f, 0.124f}
          : item.variant == 3 ? SnowmanBox{-0.32f, -0.32f, 0.32f, 0.30f}
                              : SnowmanBox{-0.54f, -0.455f, 0.54f, 0.40f};
      break;
    case FreeKind::Scarf: b = {-0.32f, -0.46f, 0.32f, 0.225f}; break;
    case FreeKind::Gift: b = {-0.40f, -0.365f, 0.40f, 0.39f}; break;
    case FreeKind::Wreath: b = {-0.41f, -0.41f, 0.41f, 0.41f}; break;
    case FreeKind::Stocking: b = {-0.36f, -0.41f, 0.26f, 0.38f}; break;
    case FreeKind::Bell: b = {-0.36f, -0.425f, 0.36f, 0.35f}; break;
  }
  return {static_cast<int>(std::floor(c.x + b.left * size)), static_cast<int>(std::floor(c.y + b.top * size)),
          static_cast<int>(std::ceil(c.x + b.right * size)), static_cast<int>(std::ceil(c.y + b.bottom * size))};
}

Vec2 TreeGarlandPoint(int row, float along) {
  constexpr float heights[] = {0.25f, 0.47f, 0.71f};
  constexpr float sag[] = {0.045f, 0.058f, 0.070f};
  const float w = 0.9f * (0.49f * 0.72f / 0.78f) * (heights[row] - 0.08f);
  return {w * (2.f * along - 1.f), heights[row] + sag[row] * 4.f * along * (1.f - along) - 1.f};
}

int HitTreeAttachment(const TreeDecor& tree, Vec2 base, float height, Vec2 point) {
  if (height <= 0.f) return kWholeDecor;
  const Vec2 p = (point - base) * (1.f / height);
  if (tree.star && DecorStarHit((p - Vec2(0.f, -0.94f)) * (1.f / (0.052f * tree.starScale))))
    return kTreeStar;
  for (size_t i = tree.ornaments.size(); i-- > 0;) {
    const auto& o = tree.ornaments[i];
    const Vec2 d = (p - Vec2((o.u - 0.5f) * 0.72f, o.v - 1.f)) * (1.f / o.scale);
    const float flip = (i & 1) ? -1.f : 1.f;
    if (o.kind == OrnamentKind::CandyCane ? CandyCaneHit({d.x * flip / 0.09f + 0.25f, d.y / 0.09f})
                                        : EllipseHit(d, {}, 0.035f, 0.035f))
      return static_cast<int>(i);
  }
  if (tree.lights) {
    const Vec2 pivot(0.f, kTreeGarlandPivotY);
    const Vec2 g = pivot + (p - pivot) * (1.f / tree.lightsScale);
    for (int row = 0; row < 3; ++row) {
      const float w = TreeGarlandPoint(row, 1.f).x;
      if (std::fabs(g.x) <= w &&
          std::fabs(g.y - TreeGarlandPoint(row, 0.5f + g.x / (2.f * w)).y) <= 0.55f / (height * tree.lightsScale))
        return kTreeLights;
      for (int i = 0; i < kTreeGarlandBulbs[row]; ++i) {
        const Vec2 lamp = TreeGarlandPoint(row, (static_cast<float>(i) + 0.5f) / kTreeGarlandBulbs[row]);
        if (EllipseHit(g, lamp + Vec2(0.f, 0.0155f), 0.0125f, 0.0125f)) return kTreeLights;
      }
    }
  }
  return kWholeDecor;
}

RectI TreeAttachmentBounds(const TreeDecor& tree, int attachment, Vec2 base, float height) {
  Vec2 point;
  float r;
  if (attachment == kTreeLights && tree.lights) {
    const Vec2 pivot = base + Vec2(0.f, kTreeGarlandPivotY * height);
    const float scale = height * tree.lightsScale;
    return {static_cast<int>(std::floor(pivot.x - 0.21f * scale)),
            static_cast<int>(std::floor(pivot.y - 0.23f * scale)),
            static_cast<int>(std::ceil(pivot.x + 0.21f * scale)),
            static_cast<int>(std::ceil(pivot.y + 0.33f * scale))};
  }
  if (attachment == kTreeStar && tree.star) {
    point = {0.f, -0.94f};
    r = 0.062f * tree.starScale;
  } else if (attachment >= 0 && static_cast<size_t>(attachment) < tree.ornaments.size()) {
    const auto& o = tree.ornaments[static_cast<size_t>(attachment)];
    point = {(o.u - 0.5f) * 0.72f, o.v - 1.f};
    r = 0.058f * o.scale;
  } else {
    return {};
  }
  point = base + point * height;
  r *= height;
  return {static_cast<int>(std::floor(point.x - r)), static_cast<int>(std::floor(point.y - r)),
          static_cast<int>(std::ceil(point.x + r)), static_cast<int>(std::ceil(point.y + r))};
}

DecorSelectionLayout LayoutDecorSelection(RectI object, RectI work, float dpi) {
  DecorSelectionLayout result{};
  if (object.empty() || work.empty()) return result;
  result.frame = object.intersect(work);
  const int gap = std::max(2, static_cast<int>(std::ceil(4.f * dpi)));
  const int button = std::max(24, static_cast<int>(std::ceil(24.f * dpi)));
  const int label = std::max(42, static_cast<int>(std::ceil(42.f * dpi)));
  const int width = 4 * button + label + 6 * gap;
  const int height = button + 2 * gap;
  if (work.width() < width || work.height() < height) return result;
  const int left = std::clamp((object.left + object.right - width) / 2, work.left, work.right - width);
  const int top = std::clamp(object.bottom + gap + height <= work.bottom ? object.bottom + gap
                                                                          : object.top - gap - height,
                             work.top, work.bottom - height);
  result.toolbar = {left, top, left + width, top + height};
  int x = left + gap;
  for (size_t i = 0; i < result.buttons.size(); ++i) {
    if (i == 1) {
      result.scaleLabel = {x, top + gap, x + label, top + gap + button};
      x += label + gap;
    }
    result.buttons[i] = {x, top + gap, x + button, top + gap + button};
    x += button + gap;
  }
  return result;
}

ColorPickerLayout LayoutColorPicker(int anchorX, int anchorY, const RectI& work, float dpiScale) {
  ColorPickerLayout l;
  const float sw = 26.f * dpiScale, gap = 6.f * dpiScale, pad = 8.f * dpiScale;
  const float total = kDecorColorCount * sw + (kDecorColorCount - 1) * gap + 2 * pad;
  const float h = sw + 2 * pad;
  float left = static_cast<float>(anchorX) - total * 0.5f;
  float top = static_cast<float>(anchorY) + 14.f * dpiScale;
  left = clampf(left, static_cast<float>(work.left) + 4.f * dpiScale,
                std::max(static_cast<float>(work.left) + 4.f * dpiScale, static_cast<float>(work.right) - total - 4.f * dpiScale));
  if (top + h > static_cast<float>(work.bottom) - 4.f * dpiScale)
    top = static_cast<float>(anchorY) - h - 14.f * dpiScale;
  top = clampf(top, static_cast<float>(work.top) + 4.f * dpiScale, std::max(static_cast<float>(work.top) + 4.f * dpiScale, static_cast<float>(work.bottom) - h - 4.f * dpiScale));
  l.bar = RectI(static_cast<int>(left), static_cast<int>(top), static_cast<int>(left + total), static_cast<int>(top + h));
  for (int i = 0; i < kDecorColorCount; ++i) {
    const float x = left + pad + static_cast<float>(i) * (sw + gap);
    const float y = top + pad;
    l.swatches.push_back(RectI(static_cast<int>(x), static_cast<int>(y), static_cast<int>(x + sw), static_cast<int>(y + sw)));
  }
  return l;
}

int ColorPickerHit(const ColorPickerLayout& layout, int x, int y, int margin) {
  for (size_t i = 0; i < layout.swatches.size(); ++i) {
    const RectI& r = layout.swatches[i];
    const int cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
    const int rad = (r.right - r.left) / 2 + 2 + margin;
    const int dx = x - cx, dy = y - cy;
    if (dx * dx + dy * dy <= rad * rad) return static_cast<int>(i);
  }
  return -1;
}

bool ColorPickerUiHit(const ColorPickerLayout& layout, int x, int y, int margin) {
  return x >= layout.bar.left - margin && x < layout.bar.right + margin && y >= layout.bar.top - margin &&
         y < layout.bar.bottom + margin;
}

// ---- dressing, carrying and scattering a finished snowman --------------------

SnowmanDress SnowmanDressAt(float seconds) {
  const float t = std::max(0.f, seconds);
  auto easeOut = [](float u) {
    u = clampf(u, 0.f, 1.f);
    const float f = 1.f - u;
    return 1.f - f * f * f;
  };
  auto spring = [](float u) {
    u = clampf(u, 0.f, 1.f);
    constexpr float c1 = 1.70158f;
    constexpr float c3 = c1 + 1.f;
    const float f = u - 1.f;
    return 1.f + c3 * f * f * f + c1 * f * f;
  };
  auto stage = [&](float start, float dur, auto easing) { return easing((t - start) / dur); };
  SnowmanDress d;
  d.settle = stage(0.00f, 0.30f, spring);  // the balls drop into place with a small bounce
  d.face = stage(0.12f, 0.30f, easeOut);   // eyes, smile and buttons
  d.nose = stage(0.26f, 0.24f, easeOut);   // the carrot
  d.arms = stage(0.36f, 0.26f, easeOut);   // the twig arms
  d.scarf = stage(0.50f, 0.22f, easeOut);  // the scarf wraps the neck
  d.hat = stage(0.58f, kSnowmanDressSeconds - 0.58f, easeOut);  // the hat lands last
  return d;
}

void SnowmanLean::step(float dt) {
  if (dt <= 0.f) return;
  constexpr float k = 60.f, c = 7.f;  // damped spring, same feel as the drift wobble
  vel += (-k * angle - c * vel) * dt;
  angle = clampf(angle + vel * dt, -kSnowmanLeanLimit, kSnowmanLeanLimit);
}

void SnowmanCarry::grab(Vec2 base, Vec2 pointer) {
  held = true;
  flying = false;
  pos = base;
  offset = base - pointer;
  vx = vy = 0.f;
}

void SnowmanCarry::drag(Vec2 pointer) {
  if (!held) return;
  pos = pointer + offset;
}

void SnowmanCarry::release(Vec2 impulse) {
  if (!held) return;
  held = false;
  flying = true;
  vx = impulse.x;
  vy = impulse.y;
}

void SnowmanCarry::step(float dt) {
  if (!flying || dt <= 0.f) return;
  vy += kSnowmanGravity * dt;
  pos.x += vx * dt;
  pos.y += vy * dt;
}

SnowmanBalls SnowmanBallSizes(const SnowmanDecor& sm, float height) {
  const SnowmanParts p = SnowmanProportions(sm);
  SnowmanBalls b;
  b.count = p.layers;
  b.radius[0] = p.rb * height;
  b.radius[1] = p.layers == 3 ? p.rm * height : 0.f;
  b.radius[2] = p.rh * height;
  return b;
}

int SnowmanScatterBalls(const SnowmanDecor& sm, float height, Vec2 impact, float edgeLeft, float edgeWidth,
                        ScatteredBall out[3]) {
  const SnowmanBalls sizes = SnowmanBallSizes(sm, height);
  const SnowmanParts pr = SnowmanProportions(sm);
  const float ys[3] = {pr.cbY, pr.cmY, pr.chY};
  int n = 0;
  for (int layer = 0; layer < 3; ++layer) {
    if (layer == 1 && sizes.count == 2) continue;
    const float r = sizes.radius[layer];
    if (r <= 1.5f) continue;
    ScatteredBall& b = out[n++];
    b.radius = r;
    b.localX = clampf(impact.x - edgeLeft, r, std::max(r, edgeWidth - r));
    b.flightX = impact.x + static_cast<float>(layer - 1) * 0.35f * pr.rb * height;
    b.y = impact.y + ys[layer] * height;
    b.vx = static_cast<float>(layer - 1) * 130.f;
    b.vy = -150.f - 40.f * static_cast<float>(layer);
  }
  return n;
}

SnowmanLanding LandFinishedSnowman(const SnowmanDecor& sm, float height, float impactSpeed) {
  SnowmanLanding out;
  if (SnowmanShatters(impactSpeed)) {
    out.scattered = true;
    const SnowmanBalls sizes = SnowmanBallSizes(sm, height);
    out.ballCount = sizes.count;
    for (int i = 0; i < 3; ++i) out.ballRadius[i] = sizes.radius[i];
  } else {
    out.landed = true;
  }
  return out;
}

std::vector<SnowmanProp> SpawnSnowmanProps(const SnowmanDecor& sm, Vec2 base, float height, uint32_t seed) {
  const SnowmanParts pr = SnowmanProportions(sm);
  const float kM = pr.layers == 3 ? pr.rm / 0.150f : pr.rb / 0.200f;
  const float kT = pr.rh / 0.112f;
  const float kS = 0.5f * (kM + kT);
  const float midY = pr.layers == 3 ? pr.cmY : pr.cbY;
  uint32_t x = seed ? seed : 0x9E3779B9u;
  auto rnd = [&x]() {
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x;
  };
  auto range = [&](float lo, float hi) { return lo + (hi - lo) * (static_cast<float>(rnd() % 1000) / 999.f); };
  auto make = [&](SnowmanPropKind kind, float ux, float uy, float size, int palette, float vx, float vy, float vr) {
    SnowmanProp p;
    p.kind = kind;
    p.pos = Vec2(base.x + ux * height, base.y + uy * height);
    p.size = size;
    p.palette = palette;
    p.vx = vx;
    p.vy = vy;
    p.vr = vr;
    p.rot = range(-0.3f, 0.3f);
    p.maxLife = range(5.f, 8.f);
    return p;
  };
  std::vector<SnowmanProp> out;
  out.reserve(10);
  // The hat is knocked up and sideways, tumbling.
  out.push_back(make(SnowmanPropKind::Hat, 0.f, pr.chY - pr.rh * 0.95f, height * kT, sm.hatColor,
                     range(-140.f, 140.f), range(-380.f, -260.f), range(-10.f, 10.f)));
  // The carrot spins off the face.
  out.push_back(make(SnowmanPropKind::Carrot, 0.02f * kT, pr.chY + 0.01f * kT, height * 0.09f * kT, 0,
                     range(-220.f, 220.f), range(-180.f, -80.f), range(-14.f, 14.f)));
  // The scarf glides sideways and falls slower.
  out.push_back(make(SnowmanPropKind::Scarf, 0.f, pr.chY + pr.rh * 0.95f, height * kS, sm.scarf,
                     range(-170.f, 170.f), range(-120.f, -40.f), range(-7.f, 7.f)));
  // The twig arms fly apart, each to its own side.
  out.push_back(make(SnowmanPropKind::ArmLeft, -0.135f * kM, midY, height * kM, 0, range(-220.f, -120.f),
                     range(-140.f, -60.f), range(-9.f, -5.f)));
  out.push_back(make(SnowmanPropKind::ArmRight, 0.135f * kM, midY, height * kM, 0, range(120.f, 220.f),
                     range(-140.f, -60.f), range(5.f, 9.f)));
  // Coal eyes and buttons scatter as small pieces.
  for (int side = -1; side <= 1; side += 2)
    out.push_back(make(SnowmanPropKind::Coal, 0.04f * kT * static_cast<float>(side), pr.chY - 0.016f * kT,
                       0.0155f * kM * height, 0, static_cast<float>(side) * range(60.f, 160.f),
                       range(-140.f, -40.f), range(-14.f, 14.f)));
  for (int i = -1; i <= 1; ++i)
    out.push_back(make(SnowmanPropKind::Coal, 0.f, midY + 0.047f * kM * static_cast<float>(i),
                       0.0155f * kM * height, 0, range(-160.f, 160.f), range(-120.f, -30.f), range(-14.f, 14.f)));
  return out;
}

bool AdvanceSnowmanProp(SnowmanProp& p, float dt, float floorY) {
  if (dt <= 0.f) return p.life < p.maxLife;
  p.life += dt;
  if (!p.landed) {
    p.vy += kSnowmanGravity * dt;
    p.pos.x += p.vx * dt;
    p.pos.y += p.vy * dt;
    p.rot += p.vr * dt;
    if (p.pos.y >= floorY) {
      p.pos.y = floorY;
      if (p.vy > 90.f) {
        // A small damped bounce: the piece rebounds once or twice, losing speed.
        p.vy = -p.vy * 0.28f;
        p.vx *= 0.62f;
        p.vr *= 0.55f;
      } else {
        // Rest on the snow at its current angle: no sinking, no sliding.
        p.vy = 0.f;
        p.vx = 0.f;
        p.vr = 0.f;
        p.landed = true;
      }
    }
  } else {
    p.pos.y = floorY;  // the piece lies on the drift and follows its height
  }
  return p.life < p.maxLife;
}

}  // namespace snow
