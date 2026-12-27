// Decorations: persistent model + layout and hit-testing helpers (portable).
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>
#include "geom.h"

namespace snow {

enum class OrnamentKind : int { Bauble = 0, CandyCane = 1 };

// Free-standing decorations: placed anywhere on the desktop (not attached to a
// tree or a window edge). Hat/Scarf pieces can additionally be worn by a
// snowman when dropped onto it.
enum class FreeKind : int { Bauble = 0, CandyCane, Star, Hat, Scarf, Gift, Wreath, Stocking, Bell };

// Identifies "the same window" across moves and restarts.
struct WindowAnchor {
  bool taskbar = false;
  uint64_t hwnd = 0;         // last known handle (only trusted together with process+class)
  std::string process;       // exe file name, lower-case
  std::string className;
  std::string title;
};

struct FreeDecor {
  int frostSlot = -1;           // supplied preset slot, -1 for a regular decoration
  bool frostMoved = false;      // moved by user: use persisted work-area coordinates
  uint32_t id = 0;
  FreeKind kind = FreeKind::Bauble;
  std::string monitor;         // monitor device name; empty = primary
  float nx = 0.5f, ny = 0.5f;  // centre, normalized to the monitor work area
  float scale = 1.0f;
  int color = 0;               // index into the decor colour palette
  // A hand-placed Frost snowman stays the same preset item (including its tint).
  bool snowmanAttached = false;
  WindowAnchor snowmanAnchor;
  float snowmanRelX = 0.5f;
  int variant = 1;             // Hat: 1 top hat, 2 beanie, 3 bucket
};

struct Ornament {
  OrnamentKind kind = OrnamentKind::Bauble;
  float u = 0.5f, v = 0.5f;  // position inside the tree box, 0..1 (v=0 top, v=1 bottom)
  int color = 0;             // index into the theme ornament palette
  int paletteColor = -1;     // direct decor swatch; -1 keeps the legacy theme colour
  float scale = 1.f;
  int authoredTreeBall = -1;  // -1 manual ornament; 0..5 previous auto-seeded, editable Snowday layer
};

struct TreeDecor {
  uint32_t id = 0;
  std::string monitor;       // monitor device name ("\\\\.\\DISPLAY1"); empty = primary
  float nx = 0.5f, ny = 1.0f;  // trunk base position, normalized to the monitor work area
  float scale = 1.0f;
  float grow = 1.0f;         // 0..1 growth animation progress (runtime, persisted as 1)
  bool star = false;
  float starScale = 1.f;
  bool lights = false;
  float lightsScale = 1.f;
  int foliageColor = -1, lightsColor = -1, starColor = -1;  // -1 uses the original theme
  std::vector<Ornament> ornaments;
};

struct SnowmanDecor {
  uint32_t id = 0;
  WindowAnchor anchor;
  float relX = 0.5f;         // 0..1 along the anchored edge
  float scale = 1.0f;
  int hat = 1;               // 0 none, 1 top hat, 2 beanie, 3 bucket
  int scarf = 0;             // index into the decor colour palette
  int hatColor = 0;          // index into the decor colour palette
  bool free = false;         // free-standing anywhere on the desktop
  std::string monitor;       // free: monitor device name (empty = primary)
  float nx = 0.5f, ny = 1.0f;  // free: base point normalized to the work area
  // A snowman rolled from real snowballs keeps the radii the user built it
  // with (fractions of its height, 0 = the classic proportions), and how many
  // ball tiers it has (2 = body + head, 3 = body + middle + head).
  // Snow actually removed from piles, not inferred from visual radii. Old
  // saves and decorative figures carry no deposit budget.
  float collectedSnow = 0, sweptSnow = 0;
  float rBottom = 0.f;
  float rMiddle = 0.f;
  float rTop = 0.f;
  int layers = 3;
  bool sculpted() const { return rBottom > .01f; }
};

// Unit-space placement of the balls (1 = full height, y = 0 at the base).
// Classic snowmen keep the exact original numbers; snowmen built from rolled
// balls use their saved radii and stack without gaps:
//   y_i = y_{i-1} - r_{i-1} - r_i + overlap
struct SnowmanParts {
  int layers = 3;
  float rb = 0.200f, rm = 0.150f, rh = 0.112f;
  float cbY = -0.200f, cmY = -0.515f, chY = -0.747f;
};

SnowmanParts SnowmanProportions(const SnowmanDecor& sm);

// Transient snowplow damage; the persisted snowman and its anchor never change.
inline constexpr double kSnowmanRecoveryDelay = 1.2;
inline constexpr double kSnowmanRecoveryDuration = 2.2;
struct SnowmanRecovery {
  double lastContact = -1.0;
  float progress(double now) const;
  bool interactive(double now) const;
  // True for the first impact only. Continued contact and repeat passes
  // during recovery restart the delay without another burst.
  bool hit(double now);
};

struct SnowmanAccessoryPose {
  Vec2 pivot;            // normalized to snowman height, relative to its base
  float angle = 0.f;     // radians relative to the worn shape
  float scale = 1.f;     // relative to worn size
  int palette = 0;
};
struct SnowmanRegrowth {
  std::array<float, 3> ballScales;
  float accessories;    // spring scale for face, arms and buttons
  float moundHalfWidth; // normalized to snowman height
  float moundHeight;
  float moundGround;    // taskbar edge, above the snowman base embed
  SnowmanAccessoryPose hat, scarf;
};
SnowmanRegrowth SnowmanRegrowthAt(const SnowmanDecor& sm, float progress, float heightPx, float dpiScale,
                                 bool reducedMotion);
std::array<float, 4> SnowmanClassicBuildScales(float build);

// Turns a tower of rolled balls into a complete snowman: the real radii and
// tier count are kept, and it is dressed immediately (hat, scarf, face,
// buttons, twig arms are drawn by the renderer for every snowman).
inline SnowmanDecor MakeSnowmanFromBalls(uint32_t id, float scale, float relX, float fBottom, float fMiddle,
                                         float fTop, int layers, int hatColor, int scarfColor) {
  SnowmanDecor s;
  s.id = id;
  s.scale = scale > 0.05f ? scale : 1.f;
  s.relX = relX;
  s.rBottom = fBottom;
  s.rMiddle = layers == 3 ? fMiddle : 0.f;
  s.rTop = fTop;
  s.layers = layers == 2 ? 2 : 3;
  s.hat = 1;  // top hat with the colour band: never a bare white ball
  s.hatColor = hatColor;
  s.scarf = scarfColor;
  return s;
}

// ---- dressing after the third ball -----------------------------------------
// The finished tower dresses in stages: the three balls settle first, then the
// buttons and the face, the carrot nose, the twig arms, the scarf, and finally
// the hat drops onto the head. The weights ease out and slightly overlap.
struct SnowmanDress {
  float settle = 0.f;  // balls drop into place (springy scale)
  float face = 0.f;    // eyes, smile, buttons
  float nose = 0.f;
  float arms = 0.f;
  float scarf = 0.f;
  float hat = 0.f;     // the hat descends in the last step
  bool done() const { return hat >= 1.f; }
};
inline constexpr float kSnowmanDressSeconds = 0.9f;
SnowmanDress SnowmanDressAt(float seconds);

// ---- carrying and throwing a finished snowman -------------------------------
// Grabbing lifts the snowman off its edge into the hand; releasing lets it fall
// under gravity or throws it with the pointer impulse. Portable, so the carry
// rules are unit-tested on Linux.
inline constexpr float kSnowmanGravity = 2400.f;  // px/s², the same pull the snowballs feel

struct SnowmanCarry {
  bool held = false, flying = false;
  Vec2 pos;     // base point (feet) in screen space
  Vec2 offset;  // pointer -> base offset fixed at the grab
  float vx = 0.f, vy = 0.f;
  void grab(Vec2 base, Vec2 pointer);
  void drag(Vec2 pointer);
  void release(Vec2 impulse);
  void step(float dt,float dpi=1.f);                // gravity while flying
  void land(Vec2 base) { pos = base; vx = vy = 0.f; flying = held = false; }
};

// A gentle lowering stays whole; a hard hit scatters the balls again.
inline constexpr float kSnowmanShatterSpeed = 980.f;  // px/s at the landing
inline bool SnowmanShatters(float impactSpeed) { return impactSpeed >= kSnowmanShatterSpeed; }

// Per-snowman lean spring: a click or a landing rocks only that instance, the
// drift's shared wobble never moves its neighbours.
struct SnowmanLean {
  float angle = 0.f;  // radians, + leans right
  float vel = 0.f;
  void kick(float impulse) { vel += impulse; }
  void step(float dt);  // damped spring, clamped to kSnowmanLeanLimit
};
inline constexpr float kSnowmanLeanLimit = 0.6f;

// The real ball radii (px) a snowman scatters into, bottom first.
struct SnowmanBalls {
  int count = 3;
  float radius[3] = {0.f, 0.f, 0.f};  // bottom, middle (0 when two tiers), top
};
SnowmanBalls SnowmanBallSizes(const SnowmanDecor& sm, float height);

// ---- the landed pieces of a shattered snowman -------------------------------
// One rolled ball of a shattered snowman: its real radius and the exact spot
// around the impact point where it starts its spread (never the canvas origin).
struct ScatteredBall {
  float radius = 0.f;
  float localX = 0.f;   // along the edge, from its left, clamped inside the canvas
  float flightX = 0.f;  // absolute x the ball starts from
  float y = 0.f;        // absolute y at that layer's height on the snowman
  float vx = 0.f, vy = 0.f;
};
int SnowmanScatterBalls(const SnowmanDecor& sm, float height, Vec2 impact, float edgeLeft, float edgeWidth,
                        ScatteredBall out[3]);

// ---- the landing tick of a finished snowman ---------------------------------
// One tick decides everything: above the shatter threshold the snowman is gone
// in that same tick (retire it from every draw list before any render), and only
// its rolled balls and clothes remain; below it the snowman lands upright.
struct SnowmanLanding {
  bool scattered = false;  // gone now: it must never be drawn standing again
  bool landed = false;     // soft landing: it stands on the drift
  int ballCount = 0;       // the balls it left behind when it scatters
  float ballRadius[3] = {};
};
SnowmanLanding LandFinishedSnowman(const SnowmanDecor& sm, float height, float impactSpeed);

// ---- clothes and parts thrown off a shattered snowman -----------------------
// Every accessory becomes its own physical piece: it keeps the snowman's look
// (shape, size, colours), flies off with a spin, lands on the snow instead of
// sinking into it, lies there and fades out after a few seconds.
enum class SnowmanPropKind { Hat, Carrot, Scarf, ArmLeft, ArmRight, Coal };

struct SnowmanProp {
  SnowmanPropKind kind = SnowmanPropKind::Coal;
  Vec2 pos;            // world position of the part's pivot
  float vx = 0.f, vy = 0.f;
  float rot = 0.f, vr = 0.f;  // the tumble that stays frozen once it lands
  float size = 1.f;    // physical pixels per DIP of the original Frost V9 artwork
  float life = 0.f, maxLife = 6.f;
  int hatVariant = 1;  // preserve top hat, beanie or bucket when shattered
  int palette = 0;     // hat / scarf colour index
  bool landed = false;
};

// The full set of pieces a shattering snowman sheds (hat, carrot, scarf, two
// twig arms and five pieces of coal), each at the exact part position and with
// deterministic-per-seed impulses.
std::vector<SnowmanProp> SpawnSnowmanProps(const SnowmanDecor& sm, Vec2 base, float height, uint32_t seed);
// Gravity, the landing on the snow top `floorY` (with a small damped bounce),
// then a frozen pose while the piece lies on the drift. False = lifetime over.
bool AdvanceSnowmanProp(SnowmanProp& p, float dt, float floorY);
// Fades out over the last fifth of the piece's life.
inline float PropAlpha(const SnowmanProp& p) {
  if (p.maxLife <= 0.f) return 0.f;
  const float t = clampf(p.life / p.maxLife, 0.f, 1.f);
  return t < 0.8f ? 1.f : clampf((1.f - t) / 0.2f, 0.f, 1.f);
}

struct DecorState {
  std::vector<TreeDecor> trees;
  std::vector<SnowmanDecor> snowmen;
  std::vector<FreeDecor> free;
  uint32_t nextId = 1;
};

// "Remove all decorations": trees (with their ornaments), snowmen and the
// free-standing pieces. Rolled snowballs live in the renderer and are cleared
// separately.
inline void ClearAllDecorations(DecorState& d) {
  d.trees.clear();
  d.snowmen.clear();
  d.free.clear();
}

// "Remove snowmen": only snowmen (placed and rolled ones); trees and the other
// decorations stay exactly where they are.
inline void ClearSnowmenOnly(DecorState& d) { d.snowmen.clear(); }

constexpr int kMaxTrees = 3;
constexpr int kMaxSnowmen = 12;
constexpr int kMaxFreeDecor = 24;  // manual placements; preset slots are reserved separately
constexpr int kMaxOrnamentsPerTree = 40;

// Shared colour palette for free decorations, scarves and hats.
constexpr int kDecorColorCount = 10;
enum class DecorColorPart { None, SnowmanHat, SnowmanScarf, Free, Foliage, Lights, Star, Ornament };
int* DecorColorSlot(DecorState& decor, DecorColorPart part, uint32_t id, int ornament = -1);
bool SetPlacedDecorColor(DecorState& decor, DecorColorPart part, uint32_t id, int color, int ornament = -1);
uint32_t DecorColorRgb(int index);  // wraps around

// Nominal size in px at scale 1 / 96 DPI.
float FreeDecorBaseSize(FreeKind kind);
bool FreeDecorHit(const FreeDecor& item, Vec2 center, float size, Vec2 point);
RectI FreeDecorBounds(const FreeDecor& item, Vec2 center, float size);
inline constexpr float kDecorMinScale = 0.5f, kDecorMaxScale = 2.5f;
inline constexpr int kWholeDecor = -1, kTreeStar = -2, kTreeLights = -3;
struct DecorSelection {
  uint32_t id = 0;
  int attachment = kWholeDecor;  // index of a tree ornament, or one of the named sentinels
};
float ClampDecorScale(float scale);
float ClampSnowmanScale(float scale,bool sculpted);
float PlacedDecorScale(const DecorState& state, DecorSelection selection);
bool ResizePlacedDecor(DecorState& state, DecorSelection selection, float steps);
bool ErasePlacedDecor(DecorState& state, DecorSelection selection);
inline constexpr std::array<int, 3> kTreeGarlandBulbs{5, 7, 9};
inline constexpr float kTreeGarlandPivotY = -0.52f + 5.f/184.f;
Vec2 TreeGarlandPoint(int row, float along);
int HitTreeAttachment(const TreeDecor& tree, Vec2 base, float height, Vec2 point);
RectI TreeAttachmentBounds(const TreeDecor& tree, int attachment, Vec2 base, float height);
struct DecorSelectionLayout {
  RectI frame, toolbar, scaleLabel;
  std::array<RectI, 4> buttons;  // minus, plus, colour, delete
};
DecorSelectionLayout LayoutDecorSelection(RectI object, RectI work, float dpi);

// Tree geometry: full transparent frame in logical DIP, anchored exactly as Frost V9.
inline constexpr float kTreeArtWidth=148.f, kTreeArtHeight=184.f, kTreeArtAnchorX=74.f, kTreeArtAnchorY=179.f;
// The unit coordinates of an ornament and the supplied topper, relative to the anchor.
Vec2 TreeUnitPoint(float u,float v);
Vec2 TreeTopperPoint();
// One-time migration of unchanged, explicitly auto-seeded decorations from the prior build.
void RemoveAutoTreeDecorations(TreeDecor& tree);
struct TreeBox {
  float left, top, right, bottom;
  bool contains(float x, float y) const { return x >= left && x < right && y >= top && y < bottom; }
};
float TreeWidth(float height);
TreeBox TreeBounds(Vec2 base, float height);
// True if (u,v) lies on the foliage (where ornaments can hang).
bool TreeFoliageContains(float u, float v);
bool TreeBodyContains(float u,float v);
Vec2 TreeLocalToScreen(Vec2 base, float height, float u, float v);
bool TreeScreenToLocal(Vec2 base, float height, Vec2 p, float& u, float& v);

// Snowman geometry: base = point on the edge it stands on.
struct SnowmanBox { float left, top, right, bottom; };
// The interactive contour is independent of the much wider paint footprint.
inline constexpr SnowmanBox kSnowmanTopHatRect{-0.063f, -0.995f, 0.063f, -0.866f};
struct SnowmanHitShape {
  Vec2 base;
  float height = 0.f, angle = 0.f;
  struct Ellipse { Vec2 center; float rx=0,ry=0; };
  std::array<Ellipse,3> tiers{};
  SnowmanBox hatRect{};  // canonical Frost DIP coordinates
  bool contains(Vec2 screen) const;
};
SnowmanHitShape MakeSnowmanHitShape(const SnowmanDecor& sm, Vec2 base, float height,
                                    float angle, float build, float dressSeconds);
SnowmanBox SnowmanBounds(Vec2 base, float height,const SnowmanDecor& sm={});
float SnowmanHeightPx(float scale, float dpiScale);  // default ~92 DIP
float TreeHeightPx(float scale, float dpiScale);     // default 184 DIP

// Window identity matching. Score 0 = no match; higher is better.
struct WindowIdentity {
  uint64_t hwnd = 0;
  std::string process;
  std::string className;
  std::string title;
  bool taskbar = false;
};
int AnchorMatchScore(const WindowAnchor& a, const WindowIdentity& w);
constexpr int kAnchorMinScore = 40;
// Normalises a title for fuzzy matching: lower-case ASCII, strips a leading "*"
// (unsaved marker) and trailing " - <app>" style suffix noise is kept but
// compared via longest common suffix/prefix ratios.
std::string NormalizeTitle(const std::string& title);

// Decorate-mode palette (drawn by the overlay, hit-tested by the input catcher).
enum class Tool : int { Tree = 0, Bauble, Lights, CandyCane, Star, Snowman, Hat, Scarf, Erase, Done, Gift, Wreath, Stocking, Bell, Count };
struct PaletteButton { Tool tool; RectI rect; };
struct PaletteLayout { RectI bar; std::vector<PaletteButton> buttons; float scale=1.f; };
// left/top: absolute position of the bar; -1 (or anything off-screen) keeps the
// default centred-at-the-top spot. The bar is always kept fully inside `work`.
PaletteLayout LayoutPalette(const RectI& monitorWork, float dpiScale, int left = -1, int top = -1);
bool PaletteHit(const PaletteLayout& layout, int x, int y, Tool& out);
// The toolbar grabs the mouse as a whole: buttons, the frame around them and a
// few pixels of slack. Everything inside this rect must be swallowed.
bool PaletteUiHit(const PaletteLayout& layout, int x, int y, int margin = 6);
// Drag: where the bar should end up when its top-left is pulled to (left, top).
RectI ClampPaletteRect(RectI bar, const RectI& monitorWork);
// The desktop-only hint plate under (bar in the upper half) or above the bar.
RectI HintRect(const RectI& monitorWork, const RectI& bar, float dpiScale);

// Colour picker popup for hats/scarves (anchored at the click point).
struct ColorPickerLayout { RectI bar; std::vector<RectI> swatches; };
ColorPickerLayout LayoutColorPicker(int anchorX, int anchorY, const RectI& monitorWork, float dpiScale);
// `margin` grows every swatch by that many px (the popup is a UI element: a
// near miss inside its frame must not fall through to the canvas).
int ColorPickerHit(const ColorPickerLayout& layout, int x, int y, int margin = 0);  // -1 = miss
bool ColorPickerUiHit(const ColorPickerLayout& layout, int x, int y, int margin = 6);

}  // namespace snow
