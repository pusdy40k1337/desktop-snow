// Procedural Direct2D artwork for decorations and visitors.
// All positions are in the context's current coordinate space (the renderer
// sets a transform mapping absolute virtual-screen px to the overlay target);
// every function composes its own local transform with the current one and
// restores it before returning.
#pragma once
#include "gfx_frost_snowman.h"
#include "gfx_frost.h"
#include "gfx_common.h"
#include "gfx_decor_shapes.h"
#include "gfx_yeti.h"
#include "../core/actors.h"
#include "../core/decor.h"
#include "../core/theme.h"

namespace snow::gfx {

struct DecorFrame {
  double time = 0;            // seconds, monotonic (animation clock)
  bool reducedMotion = false; // no twinkle / wobble / waving
  const Theme* theme = nullptr;
  float night = 0;            // 0 day .. 1 night (lights glow stronger)
  float dpiScale = 1;         // monitor DPI / 96
  bool treeBodyFromSprite = false;  // a PNG tree was drawn: only ornaments, lights, star
};

class DecorRenderer {
 public:
  // Must be called whenever the device context is (re)created; drops caches.
  void Reset(ID2D1DeviceContext* dc, ID2D1Factory1* factory);

  bool DrawFrostSnowmanPart(FrostSnowmanPart part, Vec2 pivot, float scale, float angle=0, int palette=-1, float alpha=1, bool sculpted=false);
  FrostRenderer frost;

  // base = bottom centre of the trunk, height = full tree height in px
  // (star included). Tree width = TreeWidth(height) (core/decor.h);
  // ornaments use TreeLocalToScreen(u, v) for placement.
  void DrawTree(const DecorFrame& f, const TreeDecor& tree, D2D1_POINT_2F base, float height, bool highlight);

  // base = point between the snowman's "feet" (on the window's top edge).
  // build: 0..1 build-up animation (bottom ball, middle, head, then accessories).
  // dressSeconds: seconds since the tower was assembled; the rolled snowman
  // dresses in stages (see core/decor.h SnowmanDressAt).
  // wobble: lean angle in radians (window jolts, yeti scares).
  void DrawSnowman(const DecorFrame& f, const SnowmanDecor& sm, D2D1_POINT_2F base, float height,
                   float build, float wobble, bool highlight, float dressSeconds = 99.f,
                   const SnowmanRegrowth* regrowth = nullptr);
  // A snowman hit by the train: every piece (three balls, stick arms, coal
  // buttons, scarf, face with the carrot, hat) flies on its own pose from
  // core/knock.h and is rebuilt on the spot when the tumble ends.
  void DrawSnowmanBroken(const DecorFrame& f, const SnowmanDecor& sm, D2D1_POINT_2F base, float height,
                         double t, int dir, uint32_t seed);
  // Snowman assembled from rolled balls: keeps the user's actual radii.
  void DrawSnowmanCustom(const DecorFrame& f, const SnowmanDecor& sm, D2D1_POINT_2F base, float height,
                         float wobble, bool highlight, float dressSeconds = 99.f,
                         const SnowmanRegrowth* regrowth = nullptr);
  // One physical piece thrown off a shattered snowman: the same shape, size and
  // colours it had on the snowman, at its own position and tumble angle.
  void DrawSnowmanMound(const SnowmanRegrowth& growth, float px);
  void DrawSnowmanProp(const DecorFrame& f, const SnowmanProp& p);

  void DrawSanta(const DecorFrame& f, const SantaState& s);
  static float TrainHeight(const TrainState& train);
  void DrawTrain(const DecorFrame& f, const TrainState& t);
  bool DrawYeti(const DecorFrame& f, const YetiState& y);

  // Free-standing decoration placed anywhere on the desktop.
  void DrawFreeDecor(const DecorFrame& f, const FreeDecor& d, D2D1_POINT_2F centre, float size, bool highlight);
  // A loose/stacked ball uses the corresponding supplied Frost art. Radius
  // is in physical pixels, the lighting remains in place even while rolling.
  void DrawSnowball(const DecorFrame& f, D2D1_POINT_2F centre, float radius,
                    SculptSnowArt kind=SculptSnowArt::Loose,float angle=0);
  // Shatter debris: irregular chunks, cold grains and a powder-mist puff.
  void DrawSnowChunk(const DecorFrame& f, D2D1_POINT_2F centre, float radius, float rot, uint32_t rgb,
                     float alpha = 1.f);
  void DrawSnowGrain(const DecorFrame& f, D2D1_POINT_2F centre, float radius, uint32_t rgb, float alpha = 1.f);
  void DrawSnowMist(const DecorFrame& f, D2D1_POINT_2F centre, float radius, float alpha);
  // Motion streak for fast grains.
  void DrawSnowStreak(const DecorFrame& f, D2D1_POINT_2F from, D2D1_POINT_2F to, float width, uint32_t rgb);

  // Colour picker popup for hats/scarves.
  void DrawColorPicker(const DecorFrame& f, const ColorPickerLayout& layout, int selected);

  // Decorate-mode toolbar. labels: Tool::Count UTF-16 strings.
  void DrawPalette(const DecorFrame& f, const PaletteLayout& layout, Tool active,
                   const wchar_t* const* labels, IDWriteTextFormat* labelFormat);

 private:
  void ensureGeometry();
  // Radial-gradient fills (brushes cached per kind + colour).
  void shadedEllipse(GradKind k, const D2D1_COLOR_F& c, float cx, float cy, float rx, float ry, float ox, float oy);
  void shadedGeometry(ID2D1Geometry* g, GradKind k, const D2D1_COLOR_F& c, float cx, float cy, float rx, float ry,
                      float ox, float oy);
  void glow(const D2D1_COLOR_F& c, float cx, float cy, float rx, float ry, float opacity);
  void drawIcon(Tool tool, float cx, float cy, float size, const DecorFrame& f);

  FrostSnowmanArt snowmanArt_;
  ID2D1DeviceContext* dc_ = nullptr;
  ID2D1Factory1* factory_ = nullptr;
  SolidBrush brush_;
  ComPtr<ID2D1RadialGradientBrush> spray_;  // cached soft spray for grains
  RadialCache radial_;
  bool built_ = false;
  ComPtr<ID2D1StrokeStyle> roundCap_;   // round caps + joins for outlines and limbs
  ComPtr<ID2D1StrokeStyle> candyDash_;  // flat dashes for candy-cane stripes
  // Unit-space geometries (tree: 1 unit = tree height, x centred, y up = negative).
  ComPtr<ID2D1PathGeometry> treeTier_[3];
  ComPtr<ID2D1PathGeometry> treeFrost_[3];
  ComPtr<ID2D1PathGeometry> garland_[3];
  ComPtr<ID2D1PathGeometry> star_;
  ComPtr<ID2D1PathGeometry> candy_;
  ComPtr<ID2D1PathGeometry> carrot_;
  ComPtr<ID2D1PathGeometry> bucket_;
  ComPtr<ID2D1PathGeometry> beanie_;
  ComPtr<ID2D1PathGeometry> beard_;
  ComPtr<ID2D1PathGeometry> santaHat_;
  ComPtr<ID2D1PathGeometry> elfEar_;
  ComPtr<ID2D1PathGeometry> elfHat_;
  YetiPainter yetiPainter_;
};

}  // namespace snow::gfx
