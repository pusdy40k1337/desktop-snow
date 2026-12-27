#include "engine.h"

#include <cstring>

#include "../core/knock.h"
#include "../core/snowball.h"

#include <d3d11.h>
#include <dcomp.h>
#include <dwmapi.h>
#include <wincodec.h>
#include <dxgi1_3.h>
#include <mmsystem.h>
#include <winuser.h>

#if defined(__has_include)
#if __has_include(<d2d1_3.h>)
#include <d2d1_3.h>
#define SNOW_HAS_SPRITE_BATCH 1
#endif
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "../core/actors.h"
#include "../core/rail_placement.h"
#include "gfx_snowman_impact.h"
#include "gfx_rail_crew.h"
#include "rail_shell.h"
#include "scene_composite.h"
#include "../core/drag_motion.h"
#include "../core/motion.h"
#include "../core/pacing.h"
#include "../core/shared_stats.h"
#include "../core/theme.h"
#include "../core/world.h"
#include "../core/window_canvas.h"
#include "gfx_common.h"
#include "gfx_decor.h"

namespace snow::win {

using gfx::ComPtr;

namespace {

LRESULT CALLBACK OverlayProc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_NCHITTEST:
      return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
      return MA_NOACTIVATE;
    case WM_ERASEBKGND:
      return 1;
    case WM_DPICHANGED:
      return 0;  // keep the exact monitor rectangle; never accept the suggested one
    case WM_WINDOWPOSCHANGING: {
      auto* wp = reinterpret_cast<WINDOWPOS*>(l);
      wp->flags |= SWP_NOACTIVATE;
      break;
    }
    case WM_CLOSE:
      return 0;
    default:
      break;
  }
  return DefWindowProcW(h, m, w, l);
}

struct Overlay {
  HWND hwnd = nullptr;
  HMONITOR monitor = nullptr;
  std::string device;
  RectI lastRailWork;
  std::vector<HWND> autoHideBars;
  std::vector<RectI> railControls;
  RectI rect;
  RectI work;
  float scale = 1;
  bool primary = false;
  bool shown = false;
  bool hadContent = true;
  double fadeStart = 0;     // when the overlay was (re)shown: content fades in
  int pending = 0;          // presents whose frame-latency release has not been consumed yet
  double stalledSince = 0;  // DWM stopped taking our frames: present nothing until it catches up
  ComPtr<IDXGISwapChain1> swap;
  HANDLE waitable = nullptr;
  ComPtr<IDCompositionTarget> target;
  ComPtr<IDCompositionVisual> visual;
  ComPtr<ID2D1Bitmap1> bitmap;
};

struct PileGeom {
  uint32_t version = 0xffffffffu;
  uint32_t shakeRevision = 0;
  float width = -1, radius = -1;
  float peak = 0;
  double builtAt = -1;
  std::vector<float> paintedHeights;
  float paintedStep = 0;
  ComPtr<ID2D1PathGeometry> fill, rim;
};

struct CanvasObject {
  enum class Kind { Ball, Sparkle };
  Kind kind;
  size_t index;
  uint32_t id;
  Vec2 local;
  float size, a, b;
  double animation;

  bool operator==(const CanvasObject& other) const {
    return kind == other.kind && id == other.id && local.x == other.local.x && local.y == other.local.y &&
           size == other.size && a == other.a && b == other.b && animation == other.animation;
  }
};

struct CanvasPaint {
  RectI bounds;
  RectI outline;
  int pileFrameWidth = 0;
  double pileBuiltAt = -1;
  float pileWidth = 0, scale = 1, opacity = 1;
  float night = 0;
  std::string theme;
  uint64_t decorVersion = 0;
  uint32_t hover = 0;
  bool reducedMotion = false;
  std::vector<CanvasObject> objects;

  bool operator==(const CanvasPaint&) const = default;
};

struct LocalCanvas {
  HWND hwnd = nullptr;
  ComPtr<IDCompositionTarget> target;
  ComPtr<IDCompositionVisual> visual;
  ComPtr<IDCompositionSurface> pixels;
  RectI capacity;
  CanvasPaint paint;
  uint64_t seenFrame = 0;
};

struct SnowmanRt {
  HWND bound = nullptr;
  bool hidden = false;
  double buildStart = -100;
  double hopStart = -100;
  float hopFrom = 0.5f, hopTo = 0.5f;
  uint64_t lastSnapSeq = 0;
  uint64_t anchorHwnd = ~0ull;  // anchor the binding was made for (user re-anchoring resets it)
  bool anchorTaskbar = false;
  SnowmanCarry carry;                 // held in the hand / flying through the air
  SnowmanRecovery plowRecovery;
  SnowmanLean lean;                   // per-snowman rock: clicks and landings tilt only this one
  bool settleHold = false;            // keep drawing at the landed spot until decor syncs
  double settleAt = 0;                // when the settle hold started
  float settleRel = 0.5f;             // relX we asked the app to save
  uint64_t sculptSurface=0;            // transient visual origin during dressing
  Vec2 sculptLocalBase;
};

struct SnowmanDraw {
  const SnowmanDecor* sm = nullptr;
  uint64_t surfaceId = 0;  // window it stands on (0 = desktop ground)
  Vec2 base;
  Vec2 local;
  float height = 0;
  float build = 1, wobble = 0, lift = 0;
  float dress = 99.f;  // seconds since the tower was assembled (staged dressing)
  bool recovering = false;
  float recoveryProgress = 1.f;
  bool carried = false;  // held or flying: the base comes from SnowmanCarry
};

struct FrameTiming {
  double sample = 0, target = 0, period = 1.0 / 60;
  bool latch = false;
};

struct WindowDrawTrace {
  HWND hwnd;
  double sample;
  RectI measured, drawn;
  Vec2d velocity;
};

constexpr double kFadeIn = 0.6;  // s, overlay content fading in after a pause

std::optional<RectI> ReadWindowRect(HWND window) {
  RECT raw{};
  if (!GetWindowRect(window, &raw)) return std::nullopt;
  return RectI(raw.left, raw.top, raw.right, raw.bottom);
}

}  // namespace

struct Engine::Impl {
  // ---------------------------------------------------------------- shared
  std::mutex mu;
  EngineConfig cfg;
  uint64_t cfgVer = 1;
  DecorState decor;
  uint64_t decorVer = 0;
  std::deque<EngineCommand> cmds;
  std::vector<DecorLayoutItem> layout;
  std::vector<MaskPart> publishedMask;
  std::vector<SnowmanUpdate> updates;
  std::vector<SculptResolution> sculptResolutions;
  std::vector<HWND> overlayHwnds;
  HANDLE wake = nullptr;
  std::thread worker;
  std::atomic<bool> stop{false};
  LaunchOptions opts;
  WindowTracker* tracker = nullptr;
  HWND notify = nullptr;

  // ---------------------------------------------------------- render thread
  EngineConfig c;
  uint64_t seenCfg = 0;
  DecorState d;
  uint64_t seenDecor = 0;
  bool decorLoaded = false;
  std::wstring className;
  bool deviceLost = false;

  ComPtr<ID3D11Device> d3d;
  ComPtr<IDXGIDevice> dxgiDev;
  ComPtr<IDXGIFactory2> dxgiFactory;
  ComPtr<IDCompositionDevice> dcomp;
  ComPtr<ID2D1Factory1> d2dFactory;
  ComPtr<ID2D1Device> d2dDevice;
  ComPtr<ID2D1DeviceContext> dc;
  ComPtr<IDWriteFactory> dwrite;
  ComPtr<ID2D1Bitmap1> flakeBmp, squareBmp;
#ifdef SNOW_HAS_SPRITE_BATCH
  ComPtr<ID2D1DeviceContext3> dc3;
  ComPtr<ID2D1SpriteBatch> batch;
  std::vector<D2D1_RECT_F> sprRects;
  std::vector<D2D1_COLOR_F> sprColors;
  std::vector<D2D1_MATRIX_3X2_F> sprXforms;
#endif
  ComPtr<ID2D1GradientStopCollection> pileStops;
  ComPtr<ID2D1LinearGradientBrush> pileBrush;
  std::string pileBrushTheme;
  std::unordered_map<int, ComPtr<IDWriteTextFormat>> fmtLabel, fmtMono, fmtHint;
  gfx::SolidBrush brush;
  gfx::DecorRenderer decorR;
  std::vector<std::wstring> toolLabels;
  std::wstring hintText, eraseTipText;
  Lang labelsLang = static_cast<Lang>(-1);

  std::vector<Overlay> overlays;
  std::vector<MonitorInfo> monitors;
  World world;
  double frostEpoch=0;    // shared wall-clock epoch for the three V9 tracks
  ActorSystem actors;
  RailCrewPass railCrew;
  gfx::RailCrewRenderer railArt;
  std::unordered_map<HWND, MotionTracker> motion;
  std::vector<WindowDrawTrace> drawTrace;
  std::unordered_map<HWND, LocalCanvas> canvases;
  std::vector<RectI> visibleCanvasMonitors;
  void DestroyCanvases();
  std::unordered_map<uint64_t, PileGeom> pileGeoms;
  // Displayed heights: eased copy of each pile's target heightmap so a mouse
  // stroke is smoothed, never a per-event jump.
  std::unordered_map<uint64_t, std::vector<float>> visualH;
  std::unordered_set<uint64_t> visualDirty;
  void UpdateVisualHeights(float dt);
  std::unordered_map<uint32_t, SnowmanRt> smRt;
  std::unordered_map<uint32_t, double> treeGrow;
  // Optional PNG overrides from <exe dir>\assets (see assets/README.md).
  struct Sprites {
    ComPtr<ID2D1Bitmap1> train;
  } sprites;
  void LoadSprites();
  ComPtr<ID2D1Bitmap1> LoadPng(const std::wstring& path);
  void DrawSprite(ID2D1Bitmap1* bmp, float cx, float bottom, float height, bool mirror, float angle, float alpha);

  std::shared_ptr<const TrackerSnapshot> snap;
  std::vector<HotWindow> hot;
  std::vector<WindowInput> inputs;
  std::vector<const TrackedWindow*> inputSrc;
  // Last frame's tracked windows: detects minimise/hide/close even before the
  // tracker drops them from its snapshot, so the drift collapses immediately.
  std::unordered_map<HWND, bool> knownWindowState;
  std::vector<SnowmanDraw> snowmenDraw;
  // Render-only adapters. The persisted preset remains a FreeDecor with its
  // original ID, packed sprite, tint, scale and place in the draw order.
  std::unordered_map<uint32_t,size_t> frostMen;
  const FreeDecor* FrostSource(uint32_t id) const {
    const auto f=frostMen.find(id);
    return f==frostMen.end()?nullptr:&d.free[f->second];
  }
  std::vector<DecorLayoutItem> layoutLocal;
  // Vehicle hits own their detached art until the last snow clump settles.
  std::vector<SnowmanImpact> vehicleImpacts;
  // Restored figures resume their own actual V9 idle cycle from the exact
  // authored end pose, not the shared wall-clock's arbitrary animation frame.
  std::unordered_map<uint32_t,double> snowmanIdleEpoch;
  TrainState previousImpactTrain;
  bool DrawVehicleSnowmanImpacts(const Overlay& ov, const gfx::DecorFrame& f);
  bool VehicleSnowmanSuppressed(uint32_t id) const;
  std::vector<MaskPart> sceneMask;   // sampled once per frame, shared by all monitors
  std::vector<HWND> destroyedTmp;

  // Snowballs: a ball rolled out of a drift stays on the edge after the mouse
  // is released, can be picked up again and stacked into a snowman.
  struct Ball : SnowballRollState {
    uint32_t id = 0;
    float spray = 0;
    float vy = 0;       // falling speed after release in the air
    float vx = 0;       // horizontal speed in flight / sliding after a landing
    bool falling = false;
    bool held = false;
    double hitT0 = -1;    // train knock start time, < 0 = not hit
    int hitDir = 1;
    float sinkOffset = 1.5f;  // how deep the ball sits in its own dent
  };
  std::vector<Ball> balls;
  SnowballTower tower;  // links of the resting stacks (parent/tier per ball id)
  uint32_t nextBallId = 1;
  std::vector<SnowballSnowmanSpawn> spawns;
  SculptHandoffQueue pendingSculpts;
  uint32_t nextSculptToken=1;
  Ball* FindBall(uint32_t id);
  const Ball* FindBall(uint32_t id) const;
  uint64_t BallCanvasHost(const Ball& b) const;
  bool GrabSnowball(Ball& ball, float pointerX, float centerX, float pointerY);
  Vec2 BallPos(const Ball& b) const;
  Vec2 RestingBallOffset(const Ball& b, const Surface& surface) const;
  void KnockBalls(double now, const TrainHitBox& hb);
  void SpawnSnowmanFromTower(Ball& base, double now);
  Ball* TowerRoot(Ball* ball);
  bool ForeignPopupAt(POINT pt, uint64_t support = 0) const;
  uint32_t towerPressId = 0;
  POINT pressPoint{};
  float towerPressCenterX = 0.f;
  HHOOK mouseHook = nullptr;  // created and destroyed on the hook thread only
  std::thread mouseThread;
  HANDLE mouseReady = nullptr;
  DWORD mouseThreadId = 0;
  struct SnowballHitSnapshot {
    struct Edge {
      RectI rect;
      float width, step;
      std::vector<float> heights;
    };
    struct Local {
      HWND canvas;
      uint64_t host;
      RectI bounds;
      float pileWidth = 0, cornerRadius = 0, step = 0;
      std::vector<float> heights;
      std::vector<SnowballSphere> balls;
    };
    std::vector<Edge> edges;
    std::vector<SnowballSphere> balls;
    std::vector<RectI> taskbars;
    struct SnowmanHit {
      uint32_t id = 0;
      SnowmanHitShape shape;
    };
    std::vector<SnowmanHit> snowmen;  // finished snowmen: grab any part of the body
    std::vector<Local> local;
    std::vector<RectI> visibleMonitors, menus;
    std::vector<MaskPart> bodies;
  };
  std::atomic<std::shared_ptr<const SnowballHitSnapshot>> snowballHits;
  struct SnowballClick {
    UINT msg;
    std::optional<POINT> point;
    uint32_t ball = 0;
    uint32_t snowman = 0;  // a finished snowman was clicked (drag/throw like a ball)
    float centerX = 0.f;
    uint64_t host = 0;
    Vec2 local{};
    Vec2 impulse{};
  };
  ThrowHistory history;  // hook thread only
  SnowballButton mouseButton;  // hook thread only
  bool swallowHookUp = false;
  std::mutex clickMutex;
  std::deque<SnowballClick> clicks, frameClicks;
  HWND rejectedClickTarget = nullptr;  // render thread only
  void PublishSnowballHits();
  bool CanCaptureSnowballPress(POINT pt, SnowballClick& click) const;
  void QueueSnowballClick(SnowballClick click);
  void ForwardRejectedSnowballClick(UINT msg, POINT pt);
  HWND moveCand_ = nullptr;
  std::optional<RectI> dragRawRect;
  std::unordered_map<HWND, RectI> measuredRects;
  static DWORD WINAPI HookThreadMain(LPVOID self);
  static Impl* hookOwner;
  double ballLastNow = 0;
  // True while a ball is held/sculpted: the cursor must not erase the drift.
  bool sculpting = false;
  std::vector<BallDebris> ballDebris;
  std::vector<SnowmanProp> propDebris;  // clothes and parts of shattered snowmen
  // Snowmen that shattered this tick: they are gone from every draw list and hit
  // test immediately, even though the roster update to the app is asynchronous.
  std::unordered_set<uint32_t> deadSnowmen;
  uint32_t spraySeed = 1;
  void EmitSpray(Ball& b, Vec2 start, Vec2 delta, Vec2 velocity, bool rolling);
  void BurstBall(Ball& b, Vec2 impact);
  std::vector<uint32_t> goneBalls;

  // Exclude the rectangles of tray/context menus from the taskbar drift.
  std::vector<RectI> menuRects;
  double menuScanAt = -1e9;
  void ScanPopupMenus(double now);

  HANDLE timer = nullptr;
  bool hiResTimer = false;
  double lastTarget = 0, prevSimTime = 0;
  FrameCosts frameCosts;
  double lastLead = 0;
  // debug statistics
  double fpsWindowStart = 0;
  int fpsFrames = 0;
  double fps = 0, lastCostMs = 0;
  std::atomic<double> fpsShared{0};  // `fps` for other threads (settings window)
  FILE* telemetry = nullptr;
  FILE* frameTrace = nullptr;
  uint64_t frameNo = 0;
  HANDLE readyEvent = nullptr;
  bool readySignaled = false;
  uint64_t lastSnapSeqPruned = 0;
  int idleFrames = 0;
  struct {
    double start = 0;
    int frames = 0, presents = 0, timeouts = 0, stalledSkips = 0, hiddenWaits = 0;
    int movingFrames = 0;
    double movingSpan = 0;  // seconds covered by consecutive frames while a window moved
  } stats;  // logged once a minute
  double lastFrameSample = 0;
  bool lastFrameMoving = false;
  double lastPeriod = 1.0 / 60;
  void LogStats(bool final = false);  // final: also log a partial interval (shutdown)
  // Live counters for SnowHarness (named shared memory, see shared_stats.h).
  HANDLE sharedMap = nullptr;
  SharedStats* shared = nullptr;
  void OpenSharedStats();
  void PublishOverlayState();
  void ClearAndHide(Overlay& ov);

  // ------------------------------------------------------------------ setup
  void Run();
  bool CreateDevice();
  void ReleaseDevice();
  void RegisterClass();
  void RebuildOverlays();
  void DestroyOverlays();
  bool CreateOverlayResources(Overlay& ov);
  void ApplyVisibility();
  void PullShared();
  void Pump();
  void SleepUntil(double t, bool spin);
  void WaitSwapChains(double timeout);
  FrameTiming Pace();
  int EffectiveFpsCap() const;
  bool windowResizing_ = false;
  bool SyncLatch() const;
  bool Frame(FrameTiming ft);  // true if anything was presented
  void BuildInputs(const FrameTiming& ft);
  void RefreshRailwayAreas();
  std::vector<HWND> railTaskbars_;
  struct RailControlsSample { int width=0, height=0; double at=-1; std::vector<RectI> local; };
  std::unordered_map<HWND,RailControlsSample> railControlsSamples_;
  void UpdateDecor(double now);
  SimSettings MakeSimSettings() const;
  void ConfigureWorld();
  // drawing
  bool RenderOverlay(Overlay& ov, const FrameTiming& ft);
  bool RenderCanvases(const FrameTiming& ft);
  bool PaintCanvas(LocalCanvas& canvas, const CanvasPaint& paint, const WindowInput& window,
                   const Surface* surface, bool newPixels, double now);
  void CollectCanvasObjects(const WindowInput& window, double now, CanvasPaint& paint);
  gfx::DecorFrame DecorFrame(float scale, double now) const;
  void UpdateKnocks(double now, float dt);
  RectI SnowmanFootprint(const SnowmanDraw& dr, Vec2 base, bool flying) const;
  bool DrawSnowman(const SnowmanDraw& dr, const RectI& viewport, const gfx::DecorFrame& f);
  // A finished snowman can be picked up, carried and thrown like a snowball.
  bool GrabSnowman(uint32_t id, POINT pt);
  bool ReleaseSnowman(Vec2 impulse, std::optional<POINT> releasePoint);
  void UpdateSnowmanCarry(float dt, std::optional<POINT> cursor);
  void LandSnowman(uint32_t id, SnowmanRt& rt, const WindowInput& edge, const SnowmanDecor& sm, float height,
                   float impactSpeed);
  void ShatterSnowman(uint32_t id, const SnowmanDecor& sm, const WindowInput& edge, float height,
                      float impactSpeed, Vec2 impactPos);
  void UpdatePropDebris(float dt);
  bool DrawPropDebris(const Overlay& ov, const gfx::DecorFrame& f);
  Vec2 DrawBallPosition(const Ball& b, double now) const;
  bool DrawSnowplow(const Snowplow& plow, const RectI& viewport);
  bool DrawBall(const Ball& b, const RectI& viewport, const gfx::DecorFrame& f);
  bool DrawSparkle(const Sparkle& sp, const RectI& viewport, double now);
  void DrawHarnessOutline(const RectI& rect);
  PileGeom* PreparePileGeom(const Surface& s);
  bool DrawPile(const Surface& s, const RectI& rect, const RectI& viewport, const D2D1_MATRIX_3X2_F& base);
  void BuildPileGeom(const Surface& s, PileGeom& g);
  bool DrawParticles(const Overlay& ov);
  bool DrawDebug(const Overlay& ov, const FrameTiming& ft);
  bool DrawDesktopPalette(const Overlay& ov);
  bool DrawDecorateUi(const Overlay& ov);
  // Snowball rolling: press on a snow drift, drag to scoop it up and grow.
  static LRESULT CALLBACK MouseHookProc(int code, WPARAM w, LPARAM l);
  bool OnSnowballMouse(const SnowballClick& click);
  void UpdateSnowball(double now, float dt, std::optional<POINT> cursor);
  void UpdateHeldSnowball(Ball& b, std::optional<POINT> pointer);
  void MoveTowerPress(float pointerX);
  void ClearWindowRect(const RectI& rect, float cornerRadius);
  IDWriteTextFormat* Format(std::unordered_map<int, ComPtr<IDWriteTextFormat>>& cache, const wchar_t* family,
                            float size, float scale, bool bold);
  const Theme& CurTheme() const { return GetTheme(c.settings.theme); }
  Color SnowColor() const;
  void EnsureLabels();
};

Engine::Impl* Engine::Impl::hookOwner = nullptr;

// ============================================================== Engine API

Engine::Engine() : impl_(std::make_unique<Impl>()) {}
Engine::~Engine() { Stop(); }

bool Engine::Start(const LaunchOptions& opts, WindowTracker* tracker, HWND notify) {
  Impl& m = *impl_;
  m.opts = opts;
  m.tracker = tracker;
  m.notify = notify;
  m.wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  m.stop = false;
  m.worker = std::thread([&m] { m.Run(); });
  return true;
}

void Engine::Stop() {
  Impl& m = *impl_;
  if (!m.worker.joinable()) return;
  m.stop = true;
  SetEvent(m.wake);
  m.worker.join();
  m.pendingSculpts.clear();
  CloseHandle(m.wake);
  m.wake = nullptr;
}

void Engine::SetConfig(const EngineConfig& cfg) {
  Impl& m = *impl_;
  {
    std::lock_guard<std::mutex> lock(m.mu);
    m.cfg = cfg;
    ++m.cfgVer;
  }
  if (m.wake) SetEvent(m.wake);
}

void Engine::SetDecor(const DecorState& decor,std::span<const SculptResolution> sculpted) {
  Impl& m = *impl_;
  {
    std::lock_guard<std::mutex> lock(m.mu);
    m.decor = decor;
    m.sculptResolutions.insert(m.sculptResolutions.end(),sculpted.begin(),sculpted.end());
    ++m.decorVer;
  }
  if (m.wake) SetEvent(m.wake);
}

void Engine::Command(EngineCommand c) {
  Impl& m = *impl_;
  {
    std::lock_guard<std::mutex> lock(m.mu);
    m.cmds.push_back(c);
  }
  if (m.wake) SetEvent(m.wake);
}

void Engine::TriggerSnowplow() { Command(EngineCommand::Snowplow); }

void Engine::GetDecorLayout(std::vector<DecorLayoutItem>& out) {
  std::lock_guard<std::mutex> lock(impl_->mu);
  out = impl_->layout;
}

void Engine::GetDesktopMask(std::vector<MaskPart>& out) {
  std::lock_guard<std::mutex> lock(impl_->mu);
  out = impl_->publishedMask;
}

bool Engine::DesktopPointCovered(POINT pt) {
  std::lock_guard<std::mutex> lock(impl_->mu);
  return InsideDesktopBody(impl_->publishedMask, pt.x, pt.y);
}

void Engine::TakeSnowmanUpdates(std::vector<SnowmanUpdate>& out) {
  std::lock_guard<std::mutex> lock(impl_->mu);
  out.swap(impl_->updates);
  impl_->updates.clear();
}

void Engine::TakeSnowballSpawns(std::vector<SnowballSnowmanSpawn>& out) {
  std::lock_guard<std::mutex> lock(impl_->mu);
  out.swap(impl_->spawns);
  impl_->spawns.clear();
}

std::vector<HWND> Engine::OverlayWindows() {
  std::lock_guard<std::mutex> lock(impl_->mu);
  return impl_->overlayHwnds;
}



double Engine::Fps() const { return impl_ ? impl_->fpsShared.load() : 0.0; }

// ============================================================ render thread

void Engine::Impl::RegisterClass() {
  className = L"DesktopSnowOverlay." + opts.instance;
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = OverlayProc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = className.c_str();
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  RegisterClassExW(&wc);
}

bool Engine::Impl::CreateDevice() {
  ReleaseDevice();
  const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                      D3D_FEATURE_LEVEL_10_0, D3D_FEATURE_LEVEL_9_3};
  UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
  HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels,
                                 static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &d3d, nullptr, nullptr);
  if (FAILED(hr)) {
    Log("engine: hardware device failed (0x%08lx), using WARP", static_cast<unsigned long>(hr));
    hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, static_cast<UINT>(std::size(levels)),
                           D3D11_SDK_VERSION, &d3d, nullptr, nullptr);
  }
  if (FAILED(hr)) return false;
  if (FAILED(d3d.As(&dxgiDev))) return false;
  // Frame latency of the device itself: no CPU run-ahead.
  ComPtr<IDXGIDevice1> dev1;
  if (SUCCEEDED(dxgiDev.As(&dev1))) dev1->SetMaximumFrameLatency(1);
  if (FAILED(CreateDXGIFactory2(0, __uuidof(IDXGIFactory2), reinterpret_cast<void**>(dxgiFactory.GetAddressOf()))))
    return false;
  if (FAILED(DCompositionCreateDevice(dxgiDev.Get(), __uuidof(IDCompositionDevice),
                                      reinterpret_cast<void**>(dcomp.GetAddressOf()))))
    return false;
  D2D1_FACTORY_OPTIONS fo{};
  if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &fo,
                               reinterpret_cast<void**>(d2dFactory.GetAddressOf()))))
    return false;
  if (FAILED(d2dFactory->CreateDevice(dxgiDev.Get(), &d2dDevice))) return false;
  if (FAILED(d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc))) return false;
  dc->SetUnitMode(D2D1_UNIT_MODE_PIXELS);
  dc->SetDpi(96.f, 96.f);
  if (!dwrite)
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                        reinterpret_cast<IUnknown**>(dwrite.GetAddressOf()));
#ifdef SNOW_HAS_SPRITE_BATCH
  if (SUCCEEDED(dc.As(&dc3))) dc3->CreateSpriteBatch(&batch);
#endif
  brush.reset(dc.Get());
  decorR.Reset(dc.Get(), d2dFactory.Get());
  if (!opts.harness) railArt.reset(dc.Get());

  // Soft flake sprite (premultiplied radial falloff) and a solid square for confetti.
  const UINT N = 32;
  std::vector<uint32_t> px(N * N), sq(N * N, 0xFFFFFFFFu);
  for (UINT y = 0; y < N; ++y) {
    for (UINT x = 0; x < N; ++x) {
      float dx = (x + 0.5f) / N * 2.f - 1.f, dy = (y + 0.5f) / N * 2.f - 1.f;
      float r = std::sqrt(dx * dx + dy * dy);
      float a = r < 0.45f ? 1.f : (r < 1.f ? std::pow(1.f - (r - 0.45f) / 0.55f, 1.6f) : 0.f);
      uint32_t A = static_cast<uint32_t>(a * 255.f + 0.5f);
      px[y * N + x] = (A << 24) | (A << 16) | (A << 8) | A;
    }
  }
  D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
      D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
  dc->CreateBitmap(D2D1::SizeU(N, N), px.data(), N * 4, &bp, &flakeBmp);
  dc->CreateBitmap(D2D1::SizeU(N, N), sq.data(), N * 4, &bp, &squareBmp);
  pileBrush.Reset();
  pileStops.Reset();
  pileBrushTheme.clear();
  pileGeoms.clear();
  deviceLost = false;
  LoadSprites();
  Log("engine: device ready (sprite batch: %s)",
#ifdef SNOW_HAS_SPRITE_BATCH
      batch ? "yes" : "no"
#else
      "not compiled"
#endif
  );
  return true;
}

void Engine::Impl::ReleaseDevice() {
  for (auto& ov : overlays) {
    ov.bitmap.Reset();
    ov.visual.Reset();
    ov.target.Reset();
    if (ov.waitable) CloseHandle(ov.waitable);
    ov.waitable = nullptr;
    ov.swap.Reset();
  }
  decorR.Reset(nullptr, nullptr);
  railArt.reset(nullptr);
  brush.reset(nullptr);
#ifdef SNOW_HAS_SPRITE_BATCH
  batch.Reset();
  dc3.Reset();
#endif
  pileGeoms.clear();
  pileBrush.Reset();
  pileStops.Reset();
  flakeBmp.Reset();
  squareBmp.Reset();
  sprites = Sprites();
  fmtLabel.clear();
  fmtMono.clear();
  fmtHint.clear();
  dc.Reset();
  d2dDevice.Reset();
  d2dFactory.Reset();
  dcomp.Reset();
  dxgiFactory.Reset();
  dxgiDev.Reset();
  d3d.Reset();
}

ComPtr<ID2D1Bitmap1> Engine::Impl::LoadPng(const std::wstring& path) {
  ComPtr<ID2D1Bitmap1> out;
  if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES || !dc) return out;
  ComPtr<IWICImagingFactory> wic;
  if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory),
                              reinterpret_cast<void**>(wic.GetAddressOf()))))
    return out;
  ComPtr<IWICBitmapDecoder> dec;
  ComPtr<IWICBitmapFrameDecode> frame;
  ComPtr<IWICFormatConverter> conv;
  if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &dec)) ||
      FAILED(dec->GetFrame(0, &frame)) || FAILED(wic->CreateFormatConverter(&conv)) ||
      FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0,
                              WICBitmapPaletteTypeCustom))) {
    Log("assets: cannot decode %s", Narrow(path).c_str());
    return out;
  }
  D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
      D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
  dc->CreateBitmapFromWicBitmap(conv.Get(), &bp, &out);
  if (out) Log("assets: loaded %s", Narrow(path).c_str());
  return out;
}

void Engine::Impl::LoadSprites() {
  sprites = Sprites();
  if (opts.harness) return;
  std::wstring dir = ExeDir() + L"\\assets\\";
  sprites.train = LoadPng(dir + L"train.png");
}

// Draws a sprite with its bottom centre at (cx, bottom), scaled to `height`.
void Engine::Impl::DrawSprite(ID2D1Bitmap1* bmp, float cx, float bottom, float height, bool mirror, float angle,
                              float alpha) {
  if (!bmp || height <= 1.f) return;
  D2D1_SIZE_F sz = bmp->GetSize();
  if (sz.height <= 0) return;
  float w = height * sz.width / sz.height;
  D2D1_MATRIX_3X2_F saved;
  dc->GetTransform(&saved);
  D2D1_MATRIX_3X2_F local = D2D1::Matrix3x2F::Scale(mirror ? -1.f : 1.f, 1.f) *
                            D2D1::Matrix3x2F::Rotation(angle * 57.29578f) *
                            D2D1::Matrix3x2F::Translation(cx, bottom);
  dc->SetTransform(local * *D2D1::Matrix3x2F::ReinterpretBaseType(&saved));
  dc->DrawBitmap(bmp, D2D1::RectF(-w / 2, -height, w / 2, 0), alpha, D2D1_INTERPOLATION_MODE_LINEAR, nullptr, nullptr);
  dc->SetTransform(saved);
}

bool Engine::Impl::CreateOverlayResources(Overlay& ov) {
  DXGI_SWAP_CHAIN_DESC1 sd{};
  sd.Width = static_cast<UINT>(std::max(1, ov.rect.width()));
  sd.Height = static_cast<UINT>(std::max(1, ov.rect.height()));
  sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  sd.SampleDesc.Count = 1;
  sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
  sd.BufferCount = 2;
  sd.Scaling = DXGI_SCALING_STRETCH;
  sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
  sd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
  sd.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
  HRESULT hr = dxgiFactory->CreateSwapChainForComposition(d3d.Get(), &sd, nullptr, &ov.swap);
  if (FAILED(hr)) {
    Log("engine: CreateSwapChainForComposition failed 0x%08lx", static_cast<unsigned long>(hr));
    return false;
  }
  ComPtr<IDXGISwapChain2> sc2;
  if (SUCCEEDED(ov.swap.As(&sc2))) {
    sc2->SetMaximumFrameLatency(1);
    ov.waitable = sc2->GetFrameLatencyWaitableObject();
    // The waitable starts signalled. Consume that count before the first frame,
    // otherwise every later wait returns one frame early and two frames queue up
    // (measured: +1 frame of lag).
    if (ov.waitable) WaitForSingleObjectEx(ov.waitable, 1000, FALSE);
  }
  ov.pending = 0;
  ov.stalledSince = 0;
  if (FAILED(dcomp->CreateTargetForHwnd(ov.hwnd, TRUE, &ov.target))) return false;
  if (FAILED(dcomp->CreateVisual(&ov.visual))) return false;
  ov.visual->SetContent(ov.swap.Get());
  ov.target->SetRoot(ov.visual.Get());
  ComPtr<IDXGISurface> surface;
  if (FAILED(ov.swap->GetBuffer(0, __uuidof(IDXGISurface), reinterpret_cast<void**>(surface.GetAddressOf()))))
    return false;
  D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
      D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
  if (FAILED(dc->CreateBitmapFromDxgiSurface(surface.Get(), &bp, &ov.bitmap))) return false;
  ov.hadContent = true;
  return true;
}

void Engine::Impl::DestroyOverlays() {
  DestroyCanvases();
  for (auto& ov : overlays) {
    ov.bitmap.Reset();
    ov.visual.Reset();
    ov.target.Reset();
    if (ov.waitable) CloseHandle(ov.waitable);
    ov.swap.Reset();
    if (ov.hwnd) DestroyWindow(ov.hwnd);
  }
  overlays.clear();
  if (dcomp) dcomp->Commit();
  std::lock_guard<std::mutex> lock(mu);
  overlayHwnds.clear();
}

void Engine::Impl::RebuildOverlays() {
  DestroyOverlays();
  std::vector<MonitorHandle> mons = EnumerateMonitors();
  monitors.clear();
  const DWORD ex = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW |
                   WS_EX_NOREDIRECTIONBITMAP;
  for (const auto& m : mons) {
    Overlay ov;
    ov.device = m.info.id;
    ov.monitor = m.handle;
    ov.lastRailWork = m.info.work;
    if (!opts.harness) ov.autoHideBars = AutoHideBars(m.info.rect);
    ov.rect = m.info.rect;
    ov.work = m.info.work;
    ov.scale = m.info.scale;
    ov.primary = m.info.primary;
    ov.hwnd = CreateWindowExW(ex, className.c_str(), L"Desktop Snow", WS_POPUP, ov.rect.left, ov.rect.top,
                              ov.rect.width(), ov.rect.height(), nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!ov.hwnd) {
      Log("engine: CreateWindowEx failed %lu", GetLastError());
      continue;
    }
    // Layered + transparent = input passes through; alpha 255 keeps DirectComposition content as is.
    SetLayeredWindowAttributes(ov.hwnd, 0, 255, LWA_ALPHA);
    if (!CreateOverlayResources(ov)) {
      Log("engine: overlay resources failed for %s", ov.device.c_str());
      deviceLost = true;
    }
    monitors.push_back(m.info);
    overlays.push_back(std::move(ov));
  }
  if (dcomp) dcomp->Commit();
  world.setMonitors(monitors);
  {
    std::lock_guard<std::mutex> lock(mu);
    overlayHwnds.clear();
    for (auto& ov : overlays) overlayHwnds.push_back(ov.hwnd);
  }
  Log("engine: %zu overlay(s)", overlays.size());
  for (const auto& m : monitors)
    Log("  monitor %s %dx%d at %d,%d scale %.2f%s", m.id.c_str(), m.rect.width(), m.rect.height(), m.rect.left,
        m.rect.top, m.scale, m.primary ? " primary" : "");
}

void Engine::Impl::ClearAndHide(Overlay& ov) {
  // Leave a transparent frame in the swap chain so that showing the window
  // again can't flash the snow it held before the pause.
  if (ov.bitmap && dc && !deviceLost) {
    dc->SetTarget(ov.bitmap.Get());
    dc->BeginDraw();
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    dc->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    HRESULT hr = dc->EndDraw();
    dc->SetTarget(nullptr);
    if (hr == static_cast<HRESULT>(D2DERR_RECREATE_TARGET)) deviceLost = true;
    else if (ov.swap) ov.swap->Present(0, 0);
  }
  ShowWindow(ov.hwnd, SW_HIDE);
}

void Engine::Impl::ApplyVisibility() {
  bool changed = false;
  std::vector<uint8_t> paused(overlays.size());
  std::vector<RectI> visible;
  for (size_t i = 0; i < overlays.size(); ++i) {
    const auto& ov = overlays[i];
    const bool fullscreen =
        std::find(c.hiddenMonitors.begin(), c.hiddenMonitors.end(), ov.device) != c.hiddenMonitors.end();
    paused[i] = (c.paused || fullscreen) ? 1 : 0;
    if (c.decorateMode || !paused[i]) visible.push_back(ov.rect);
  }
  // Decorating can show a monitor while its simulation stays frozen.
  world.setPausedMonitors(paused);
  if (visible != visibleCanvasMonitors) {
    visibleCanvasMonitors = std::move(visible);
    if (tracker) tracker->Canvases().SetVisibleMonitors(visibleCanvasMonitors);
    if (visibleCanvasMonitors.empty()) DestroyCanvases();
  }
  for (size_t i = 0; i < overlays.size(); ++i) {
    auto& ov = overlays[i];
    // Decorating needs the palette and the decorations on screen even when the
    // snow itself is paused (maximised browser, fullscreen app).
    const bool want = c.decorateMode || !paused[i];
    if (want == ov.shown) continue;
    changed = true;
    if (!want) {
      // Hidden overlays cost nothing and never sit above fullscreen games.
      ClearAndHide(ov);
      Log("engine: overlay %s hidden (%s)", ov.device.c_str(), c.paused ? "snow paused" : "fullscreen app");
    } else {
      // Releases that arrived while hidden are stale.
      if (ov.waitable)
        while (WaitForSingleObjectEx(ov.waitable, 0, FALSE) == WAIT_OBJECT_0) {
        }
      ov.pending = 0;
      ov.stalledSince = 0;
      ShowWindow(ov.hwnd, SW_SHOWNOACTIVATE);
      SetWindowPos(ov.hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                   SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
      ov.fadeStart = opts.harness ? 0 : Now();
      Log("engine: overlay %s shown", ov.device.c_str());
    }
    ov.shown = want;
    ov.hadContent = true;
  }
  if (changed) PublishOverlayState();
}

void Engine::Impl::OpenSharedStats() {
  std::wstring name = L"Local\\DesktopSnow." + opts.instance + L".Stats";
  sharedMap = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(SharedStats), name.c_str());
  if (!sharedMap) return;
  shared = static_cast<SharedStats*>(MapViewOfFile(sharedMap, FILE_MAP_WRITE, 0, 0, sizeof(SharedStats)));
  if (!shared) {
    CloseHandle(sharedMap);
    sharedMap = nullptr;
    return;
  }
  ZeroMemory(shared, sizeof(SharedStats));
  shared->version = kSharedStatsVersion;
}

void Engine::Impl::PublishOverlayState() {
  if (!shared) return;
  uint32_t n = static_cast<uint32_t>(std::min<size_t>(overlays.size(), kSharedStatsMaxOverlays));
  for (uint32_t i = 0; i < n; ++i) {
    const Overlay& ov = overlays[i];
    shared->overlay[i] = SharedOverlayInfo{ov.rect.left, ov.rect.top, ov.rect.right, ov.rect.bottom, ov.shown ? 1 : 0, 0};
  }
  shared->overlays = n;
}

void Engine::Impl::Pump() {
  MSG msg;
  while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
}

SimSettings Engine::Impl::MakeSimSettings() const {
  const Settings& s = c.settings;
  SimSettings sim;
  sim.snowing = s.effect == "snow";
  sim.confetti = s.effect == "confetti";
  sim.piles = s.piles.enabled;
  sim.taskbarPile = s.piles.onTaskbar;
  sim.autoSnowplow = s.extras.autoSnowplow && !opts.harness;
  sim.density = static_cast<float>(s.snow.density);
  sim.intensity = s.intensity / 100.f * (c.batteryMode ? 0.5f : 1.f);
  sim.windSpeed = s.snow.windSpeed;
  sim.flakeMin = s.snow.flakeMin;
  sim.flakeMax = s.snow.flakeMax;
  sim.fallSpeed = s.snow.fallSpeed;
  sim.sway = s.snow.sway;
  sim.pileMaxHeight = s.piles.maxHeight;
  // The "Pile height" slider drives both edges: windows and the taskbar.
  sim.taskbarMaxHeight = s.piles.maxHeight;
  sim.growth = s.piles.growth;
  sim.cornerRadiusOverride = s.piles.cornerRadius;
  sim.scatter.speedOn = s.scatter.speedOn;
  sim.scatter.speedOff = s.scatter.speedOn * s.scatter.hysteresis;
  sim.scatter.accelOn = s.scatter.accelOn;
  sim.scatter.regrowDelay = s.scatter.regrowDelay;
  sim.inherit = s.scatter.inherit;
  sim.windGusts = s.extras.windGusts;
  sim.cursorSweep = s.extras.cursorSweep;
  sim.cursorBreeze = std::clamp(s.breezePercent / 100.f, 0.f, 1.f);
  sim.melt = s.extras.melt;
  sim.sparkle = s.extras.sparkle;
  sim.reducedMotion = c.reducedMotion;
  if (opts.harness) {
    sim.snowing = sim.confetti = false;
    sim.piles = false;
  }
  return sim;
}

void Engine::Impl::ConfigureWorld() {
  world.configure(MakeSimSettings());
  ActorSettings as;
  as.santa = c.settings.extras.santa;
  as.train = c.settings.extras.train;
  as.yeti = c.settings.extras.yeti;
  as.reducedMotion = c.reducedMotion || opts.harness;
  actors.configure(as);
}

void Engine::Impl::PullShared() {
  std::deque<EngineCommand> local;
  std::vector<SculptResolution> resolved;
  bool cfgChanged = false, decorChanged = false;
  {
    std::lock_guard<std::mutex> lock(mu);
    if (cfgVer != seenCfg) {
      c = cfg;
      seenCfg = cfgVer;
      cfgChanged = true;
    }
    if (decorVer != seenDecor) {
      d = decor;
      resolved.swap(sculptResolutions);
      seenDecor = decorVer;
      decorChanged = true;
    }
    local.swap(cmds);
  }
  if (cfgChanged) ConfigureWorld();
  if (decorChanged) {
    double now = Now();
    snowmenDraw.clear(); // pointers into the previous decor snapshot are invalid
    frostMen.clear();
    for(size_t i=0;i<d.free.size();++i) if(IsFrostSnowman(d.free[i])) {
      frostMen.emplace(d.free[i].id,i);
      d.snowmen.push_back(FrostCarryModel(d.free[i]));
    }
    std::erase_if(smRt,[&](const auto& entry) {
      return std::none_of(d.snowmen.begin(),d.snowmen.end(),[&](const SnowmanDecor& s){return s.id==entry.first;});
    });
    // Items present in the first decor state were loaded from disk: no build animation.
    for (const auto& t : d.trees)
      if (!treeGrow.count(t.id)) treeGrow[t.id] = decorLoaded ? now : -100.0;
    for (const auto& s : d.snowmen) {
      bool known = smRt.count(s.id) != 0;
      auto& rt = smRt[s.id];
      if (!known && decorLoaded && !FrostSource(s.id)) rt.buildStart = now;  // newly built snowman
      if (rt.anchorHwnd != ~0ull && (rt.anchorHwnd != s.anchor.hwnd || rt.anchorTaskbar != s.anchor.taskbar))
        rt.bound = nullptr;  // moved to another window in decorate mode
      rt.anchorHwnd = s.anchor.hwnd;
      rt.anchorTaskbar = s.anchor.taskbar;
      rt.lastSnapSeq = 0;  // re-resolve the anchor
    }
    for(const auto& resolution:resolved) {
      auto pose=pendingSculpts.take(resolution.token);
      const auto it=smRt.find(resolution.id);
      if(!pose || it==smRt.end())continue;
      auto& rt=it->second;
      rt.buildStart=now;
      rt.sculptSurface=pose->surface;
      rt.sculptLocalBase=pose->localBase;
    }
    decorLoaded = true;
  }
  for (EngineCommand cmd : local) {
    std::vector<SnowmanSpot> spots;
    for (const auto& item : layoutLocal)
      if (!item.tree && item.visible)
        spots.push_back({item.id, Vec2(item.baseX, item.baseY), World::MonitorIndexAt(monitors, item.baseX, item.baseY - 1)});
    switch (cmd) {
      case EngineCommand::ClearSnow: world.clearSnow(); break;
      case EngineCommand::ClearSnowballs:
        // Rolled snowballs (and any pending "three balls -> snowman" spawn).
        balls.clear();
        tower.clear();
        pendingSculpts.clear();
        ballDebris.clear();
        propDebris.clear();
        {
          std::lock_guard<std::mutex> lock(mu);
          spawns.clear();
        }
        break;
      case EngineCommand::Snowplow: world.triggerSnowplow(); break;
      case EngineCommand::Frost: frostEpoch=Now(); actors.startFrostVisit(frostEpoch, monitors); break;
      case EngineCommand::Santa: actors.trigger(ActorKind::Santa, Now(), monitors, spots); break;
      case EngineCommand::Train: actors.trigger(ActorKind::Train, Now(), monitors, spots); break;
      case EngineCommand::Yeti: actors.trigger(ActorKind::Yeti, Now(), monitors, spots); break;
      case EngineCommand::MonitorsChanged:
        RebuildOverlays();
        for (auto& ov : overlays) ov.shown = false;
        break;
      case EngineCommand::ReassertTopmost:
        for (auto& ov : overlays)
          if (ov.shown)
            SetWindowPos(ov.hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        break;
    }
  }
}

int Engine::Impl::EffectiveFpsCap() const {
  int cap = c.settings.fpsCap;
  if (c.batteryMode || c.remoteSession) cap = std::min(cap, 30);
  // Do not fight DWM while a (heavy) Explorer window is being resized.
  // Resizing never lowers the frame rate: snow keeps 60+ FPS; only the heavy
  // window/path work is deferred.
  return std::max(20, cap);
}

bool Engine::Impl::SyncLatch() const {
  std::string mode = opts.syncOverride.empty() ? c.settings.sync.mode : opts.syncOverride;
  return mode == "latch" && !c.remoteSession;
}

void Engine::Impl::SleepUntil(double t, bool spin) {
  for (;;) {
    double rem = t - Now();
    if (rem <= 0) return;
    double coarse = rem - (spin ? (hiResTimer ? 0.0006 : 0.0018) : 0.0);
    if (coarse > 0.0002) {
      LARGE_INTEGER due;
      due.QuadPart = -static_cast<LONGLONG>(coarse * 1e7);
      SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
      HANDLE hs[2] = {timer, wake};
      DWORD r = MsgWaitForMultipleObjectsEx(2, hs, 1000, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
      if (r == WAIT_OBJECT_0 + 2) Pump();
      if (stop) return;
      if (!spin && Now() >= t - 0.0005) return;
      continue;
    }
    if (!spin) return;
    // Short busy-wait for sub-millisecond precision (only while a window moves).
    while (Now() < t) YieldProcessor();
    return;
  }
}

void Engine::Impl::WaitSwapChains(double timeout) {
  // Each present releases the frame-latency semaphore once, when DWM takes the
  // frame. Block until every present has been taken (latency 1). With nothing
  // pending, any count left in the semaphore is stale (a release that arrived
  // after a timeout) and is drained, or every later wait returns a frame early.
  const double kStallRetry = 0.5;
  double deadline = Now() + std::max(0.0, timeout);
  for (auto& ov : overlays) {
    if (!ov.waitable) {
      ov.pending = 0;
      continue;
    }
    bool timedOut = false;
    for (;;) {
      bool block = ov.pending > 0 && ov.shown && ov.stalledSince == 0;
      double rem = block ? deadline - Now() : 0.0;
      DWORD ms = rem > 0 ? static_cast<DWORD>(rem * 1000.0 + 0.5) : 0;
      if (WaitForSingleObjectEx(ov.waitable, ms, FALSE) != WAIT_OBJECT_0) {
        timedOut = block;
        break;
      }
      if (ov.pending > 0) --ov.pending;
    }
    if (ov.pending == 0) {
      ov.stalledSince = 0;
    } else if (timedOut) {
      // This overlay isn't being composed (e.g. its display is off): stop
      // presenting to it so one dead output can't hold every frame for the timeout.
      ov.stalledSince = Now();
      ++stats.timeouts;
    } else if (ov.stalledSince > 0 && Now() - ov.stalledSince > kStallRetry) {
      ov.pending = 0;  // a release may be lost for good; retry, a late one drains as stale
      ov.stalledSince = 0;
    }
  }
}

void Engine::Impl::LogStats(bool final) {
  double now = Now();
  if (stats.start == 0) stats.start = now;
  double span = now - stats.start;
  if (span < (final ? 5.0 : 60.0)) return;
  Log("engine: last %.0f s: %d frames (%.1f fps, cap %d%s%s, display %.1f Hz), %d while windows moved "
      "(%.1f fps), %d presents, %d latency-wait timeouts, %d stalled-overlay skips, %d hidden waits",
      span, stats.frames, stats.frames / span, EffectiveFpsCap(), c.batteryMode ? " battery" : "",
      c.remoteSession ? " remote" : "", 1.0 / lastPeriod, stats.movingFrames,
      stats.movingSpan > 0.5 ? stats.movingFrames / stats.movingSpan : 0.0, stats.presents, stats.timeouts,
      stats.stalledSkips, stats.hiddenWaits);
  stats = {};
  stats.start = now;
}

FrameTiming Engine::Impl::Pace() {
  FrameTiming ft;
  const HWND mv = WindowInMoveSize();
  double now = Now();
  double period = 1.0 / 60.0, next = 0;
  DCOMPOSITION_FRAME_STATISTICS fs{};
  const bool haveComposition = dcomp && SUCCEEDED(dcomp->GetFrameStatistics(&fs)) &&
                               fs.timeFrequency.QuadPart > 0 && fs.nextEstimatedFrameTime.QuadPart > 0;
  DWM_TIMING_INFO ti{};
  ti.cbSize = sizeof(ti);
  const bool haveTiming = !haveComposition &&
                          SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &ti)) && ti.qpcRefreshPeriod;
  const double refresh = haveTiming ? QpcToSeconds(static_cast<int64_t>(ti.qpcRefreshPeriod)) : 0;
  if (haveComposition) {
    if (fs.currentCompositionRate.Numerator && fs.currentCompositionRate.Denominator)
      period = static_cast<double>(fs.currentCompositionRate.Denominator) / fs.currentCompositionRate.Numerator;
    double f = static_cast<double>(fs.timeFrequency.QuadPart);
    next = static_cast<double>(fs.nextEstimatedFrameTime.QuadPart) / f;
  } else if (haveTiming && refresh > 0) {
    period = refresh;
    next = QpcToSeconds(static_cast<int64_t>(ti.qpcVBlank)) + period;
  } else {
    next = now + period;
  }
  period = clampd(period, 1.0 / 400.0, 1.0 / 20.0);
  lastPeriod = period;
  now = Now();
  if (next < now - 1.0 || next > now + 1.0) next = now + period;  // nonsense estimate
  if (tracker) tracker->HotWindows(now, hot);
  // GUI_INMOVESIZE covers both moving and resizing: only a real size change is
  // economy mode; a move keeps every composition (snow stays glued to the frame).
  const bool moving = !hot.empty() || opts.harness || mv || moveCand_;
  // Keep the snowfall cadence during moves. Window translation itself runs on
  // the event thread, independent of this clock.
  now = Now();
  next = ChooseFrameTarget(UpcomingComposition(next, now, period), lastTarget, period, EffectiveFpsCap(),
                           moving && !c.remoteSession && !(mv && mv == moveCand_ && windowResizing_));
  ft.period = period;
  ft.latch = SyncLatch() && moving;
  if (ft.latch) {
    const double margin = (opts.latchMarginOverride >= 0 ? opts.latchMarginOverride : c.settings.sync.latchMarginMs);
    SleepUntil(FrameWorkStart(next, now, period, frameCosts.work(), margin / 1000.0), true);
  } else {
    // Vsync starts scene work on the preceding composition cadence.
    SleepUntil(next - period, false);
  }
  ft.sample = Now();
  ft.target = UpcomingComposition(next, ft.sample, period);
  lastLead = ft.target - ft.sample;
  if (tracker) tracker->HotWindows(ft.sample, hot);
  lastTarget = ft.target;
  return ft;
}

void Engine::Impl::BuildInputs(const FrameTiming& ft) {
  const HWND mv = WindowInMoveSize();
  const HWND released = mv != moveCand_ ? moveCand_ : nullptr;
  if (mv != moveCand_) {
    if (mv) motion.erase(mv);
    windowResizing_ = false;
    dragRawRect.reset();
    moveCand_ = mv;
    if (tracker && released) tracker->RequestRescan();
  }
  if (tracker) tracker->SetResizing(mv != nullptr);
  inputs.clear();
  inputSrc.clear();
  if (!snap) return;
  for (const auto& tw : snap->windows) {
    const auto it = std::find_if(hot.begin(), hot.end(), [&](const HotWindow& h) { return h.hwnd == tw.hwnd; });
    const HotWindow* h = it != hot.end() ? &*it : nullptr;
    const bool interactive = tw.hwnd == mv;
    const bool endingDrag = !interactive && (tw.hwnd == released || (h && h->moveSize));
    const auto& f = tw.frame;
    auto& measured = measuredRects.try_emplace(tw.hwnd, f.left, f.top, f.right, f.bottom).first->second;
    const RectI previous = measured;
    const auto frame = interactive || endingDrag || h ? ReadExtendedFrame(tw.hwnd) : std::nullopt;
    const auto raw = interactive || (!frame && !mv && tw.inset) ? ReadWindowRect(tw.hwnd) : std::nullopt;
    if (frame) {
      measured = *frame;
    } else if (raw && tw.inset) {
      measured = FrameRect(previous, raw, *tw.inset);
    } else {
      // No direct read this frame: use the tracker's fresh visible frame. Keeping
      // the old `previous` here left a restored window's full-screen rectangle in
      // the occlusion pass after leaving fullscreen/maximize.
      const RectI fresh(f.left, f.top, f.right, f.bottom);
      if (!(fresh == measured)) measured = fresh.empty() ? previous : fresh;
    }
    bool resized = FrameSizeChanged(previous, measured);
    if (interactive) {
      if (raw && dragRawRect) resized = FrameSizeChanged(*dragRawRect, *raw);
      if (raw) dragRawRect = raw;
      windowResizing_ = windowResizing_ || resized;
    }

    MotionTracker& mt = motion[tw.hwnd];
    const Vec2d position(measured.left, measured.top);
    if (endingDrag || resized) mt.reset(ft.sample, position);
    else mt.addSample(ft.sample, position);
    if (h && !interactive && !endingDrag && !resized) mt.noteInputEvent(h->lastEvent, h->interval);

    WindowInput wi;
    wi.id = reinterpret_cast<uintptr_t>(tw.hwnd);
    wi.rect = measured;
    wi.z = tw.z;
    wi.holdsSnow = tw.holdsSnow;
    wi.isTaskbar = tw.isTaskbar;
    wi.cornerRadius = tw.cornerRadius;
    wi.scale = tw.scale;
    if (frame && !tw.isTaskbar) {
      const POINT oldMid{f.left + (f.right - f.left) / 2, f.top};
      const POINT newMid{measured.left + measured.width() / 2, measured.top};
      const HMONITOR mon = MonitorFromPoint(newMid, MONITOR_DEFAULTTONEAREST);
      if (mon != MonitorFromPoint(oldMid, MONITOR_DEFAULTTONEAREST)) {
        wi.scale = MonitorScale(mon);
        wi.cornerRadius = tw.cornerRadius * wi.scale / tw.scale;
      }
    }
    if (!endingDrag && (!interactive || !windowResizing_)) {
      wi.velocity = Vec2(static_cast<float>(mt.velocity().x), static_cast<float>(mt.velocity().y));
      wi.accel = static_cast<float>(mt.accelMagnitude());
    }
    wi.moveSize = interactive && windowResizing_;
    wi.dragging = interactive && !windowResizing_;
    inputs.push_back(wi);
    inputSrc.push_back(&tw);
  }
  if (snap->seq != lastSnapSeqPruned && (frameNo % 120) == 0) {
    lastSnapSeqPruned = snap->seq;
    // Drop cached pile geometry of windows whose surface no longer exists.
    for (auto it = pileGeoms.begin(); it != pileGeoms.end();) {
      if (!world.surface(it->first)) it = pileGeoms.erase(it);
      else ++it;
    }
    for (auto it = motion.begin(); it != motion.end();) {
      bool alive = false;
      for (const auto& tw : snap->windows) alive = alive || tw.hwnd == it->first;
      if (!alive) {
        measuredRects.erase(it->first);
        it = motion.erase(it);
      } else {
        ++it;
      }
    }
  }
}

void Engine::Impl::UpdateDecor(double now) {
  pendingSculpts.expire(now);
  snowmenDraw.clear();
  layoutLocal.clear();
  // A shattered snowman stays dead only until the app confirms it left the
  // roster; the id cannot come back, so the tombstone can go.
  std::erase_if(deadSnowmen, [&](uint32_t id) {
    return std::none_of(d.snowmen.begin(), d.snowmen.end(),
                        [&](const SnowmanDecor& sm) { return sm.id == id; }) &&
           std::none_of(d.free.begin(),d.free.end(),[&](const FreeDecor& f){return f.id==id;});
  });
  std::erase_if(snowmanIdleEpoch,[&](const auto& e){
    return std::none_of(d.snowmen.begin(),d.snowmen.end(),[&](const SnowmanDecor& sm){return sm.id==e.first;}) &&
           std::none_of(d.free.begin(),d.free.end(),[&](const FreeDecor& fd){return fd.id==e.first;});
  });
  if (opts.harness) return;
  // Every snowman rocks on its own spring: a click or a landing on one of them
  // never tilts the others.
  const float decorDt = static_cast<float>(std::min(0.1, now - prevSimTime));
  for (auto& entry : smRt) entry.second.lean.step(decorDt);
  auto monitorFor = [&](const std::string& id) -> const MonitorInfo* {
    for (const auto& m : monitors)
      if (m.id == id) return &m;
    for (const auto& m : monitors)
      if (m.primary) return &m;
    return monitors.empty() ? nullptr : &monitors.front();
  };

  for (const auto& t : d.trees) {
    const MonitorInfo* m = monitorFor(t.monitor);
    if (!m) continue;
    float h = TreeHeightPx(t.scale, m->scale);
    Vec2 base(static_cast<float>(m->work.left) + t.nx * m->work.width(),
              static_cast<float>(m->work.top) + t.ny * m->work.height());
    TreeBox b = TreeBounds(base, h);
    DecorLayoutItem it;
    it.id = t.id;
    it.tree = true;
    it.cls = 0;
    it.left = b.left;
    it.top = b.top;
    it.right = b.right;
    it.bottom = b.bottom;
    it.baseX = base.x;
    it.baseY = base.y;
    it.height = h;
    layoutLocal.push_back(it);
  }

  // Free-standing decorations: placed anywhere on the desktop.
  for (const auto& fd : d.free) {
    const MonitorInfo* m = monitorFor(fd.monitor);
    if (!m) continue;
    if (deadSnowmen.count(fd.id) || FrostSource(fd.id)) continue;
    if (IsFrostSlot(fd.frostSlot)) {
      auto pose=PlaceFrost(fd,m->work,m->scale,std::max(0.,now-frostEpoch),c.reducedMotion);
      auto b=FrostBounds(fd.frostSlot,pose);
      DecorLayoutItem it; it.id=fd.id; it.cls=2; it.frostSlot=fd.frostSlot; it.freeKind=fd.kind;
      it.baseX=pose.anchor.x;it.baseY=pose.anchor.y;it.height=float(b.height());
      it.left=float(b.left);it.top=float(b.top);it.right=float(b.right);it.bottom=float(b.bottom);
      layoutLocal.push_back(it);continue;
    }
    const float size = FreeDecorBaseSize(fd.kind) * fd.scale * m->scale;
    const float cx = static_cast<float>(m->work.left) + fd.nx * m->work.width();
    const float cy = static_cast<float>(m->work.top) + fd.ny * m->work.height();
    DecorLayoutItem it;
    it.id = fd.id;
    it.cls = 2;
    it.freeKind = fd.kind;
    it.freeVariant = fd.variant;
    const auto box = FreeDecorBounds(fd, {cx, cy}, size);
    it.left = static_cast<float>(box.left);
    it.top = static_cast<float>(box.top);
    it.right = static_cast<float>(box.right);
    it.bottom = static_cast<float>(box.bottom);
    it.baseX = cx;
    it.baseY = cy;
    it.height = size;
    layoutLocal.push_back(it);
  }

  // Snowmen: bind to a window (HWND first, then process/class/title heuristics),
  // fall back to the taskbar / screen bottom so they never get lost.
  const WindowInput* taskbar = nullptr;
  for (const auto& w : inputs)
    if (w.isTaskbar && w.holdsSnow && (!taskbar || (!monitors.empty() && w.rect.left == monitors.front().rect.left)))
      taskbar = &w;
  for (const auto& sm : d.snowmen) {
    // Shattered in this very tick: it must not be built into the frame the
    // scatter happens on, or a standing ghost flashes for one frame.
    if (deadSnowmen.count(sm.id)) continue;
    SnowmanRt& rt = smRt[sm.id];
    // Carried in the hand or flying: the base comes from the carry state and
    // ignores the edge it used to stand on.
    if (rt.carry.held || rt.carry.flying) {
      const float scale = ScaleAtPoint(static_cast<int>(rt.carry.pos.x), static_cast<int>(rt.carry.pos.y) - 1);
      const float h = SnowmanHeightPx(sm.scale, scale);
      SnowmanDraw dr;
      dr.sm = &sm;
      dr.surfaceId = 0;
      dr.base = rt.carry.pos;
      dr.local = rt.carry.pos;
      dr.height = h;
      dr.build = 1.f;
      dr.wobble = rt.lean.angle;
      dr.dress = rt.buildStart > 0 ? static_cast<float>(now - rt.buildStart) : 99.f;
      dr.carried = true;
      snowmenDraw.push_back(dr);
      SnowmanBox b = SnowmanBounds(dr.base, h, sm);
      DecorLayoutItem it;
      it.id = sm.id;
      it.cls = 1;
      it.snowman = MakeSnowmanHitShape(sm, dr.base, h, c.reducedMotion ? 0.f : dr.wobble, dr.build, dr.dress);
      it.left = b.left;
      it.top = b.top;
      it.right = b.right;
      it.bottom = b.bottom;
      it.baseX = dr.base.x;
      it.baseY = dr.base.y;
      it.height = h;
      layoutLocal.push_back(it);
      continue;
    }
    if (sm.free && !rt.settleHold) {
      const MonitorInfo* m = monitorFor(sm.monitor);
      if (!m) continue;
      float h = SnowmanHeightPx(sm.scale, m->scale);
      SnowmanDraw dr;
      dr.sm = &sm;
      dr.base = Vec2(static_cast<float>(m->work.left) + sm.nx * m->work.width(),
                     static_cast<float>(m->work.top) + sm.ny * m->work.height());
      if(const auto* fd=FrostSource(sm.id)) {
        const auto pose=PlaceFrost(*fd,m->work,m->scale,std::max(0.,now-frostEpoch),c.reducedMotion);
        dr.base=pose.anchor+Vec2{0,4.f*pose.scale};
      }
      dr.height = h;
      dr.build = 1.f;
      dr.surfaceId = 0;
      snowmenDraw.push_back(dr);
      SnowmanBox b = SnowmanBounds(dr.base, h, sm);
      DecorLayoutItem it;
      it.id = sm.id;
      it.cls = 1;
      it.snowman = MakeSnowmanHitShape(sm, dr.base, h, c.reducedMotion ? 0.f : dr.wobble, dr.build, dr.dress);
      it.left = b.left;
      it.top = b.top;
      it.right = b.right;
      it.bottom = b.bottom;
      it.baseX = dr.base.x;
      it.baseY = dr.base.y;
      it.height = h;
      it.hwnd = 0;
      layoutLocal.push_back(it);
      continue;
    }
    const WindowInput* target = nullptr;
    const TrackedWindow* targetSrc = nullptr;
    rt.hidden = false;
    if (!sm.anchor.taskbar) {
      if (rt.bound) {
        for (size_t i = 0; i < inputs.size(); ++i)
          if (inputSrc[i]->hwnd == rt.bound) {
            target = &inputs[i];
            targetSrc = inputSrc[i];
          }
        if (!target) {
          DWORD pid = 0;
          if (IsWindow(rt.bound) && GetWindowThreadProcessId(rt.bound, &pid) && ProcessName(pid) == sm.anchor.process)
            rt.hidden = true;  // minimised or on another desktop: keep the binding
          else
            rt.bound = nullptr;
        }
      }
      if (!rt.bound && snap && rt.lastSnapSeq != snap->seq) {
        rt.lastSnapSeq = snap->seq;
        int best = 0;
        size_t bestIdx = 0;
        for (size_t i = 0; i < inputs.size(); ++i) {
          if (!inputs[i].holdsSnow) continue;
          const TrackedWindow& tw = *inputSrc[i];
          WindowIdentity wid{static_cast<uint64_t>(reinterpret_cast<uintptr_t>(tw.hwnd)), tw.process, tw.className,
                             tw.title, false};
          int score = AnchorMatchScore(sm.anchor, wid);
          if (score > best) {
            best = score;
            bestIdx = i;
          }
        }
        if (best >= kAnchorMinScore) {
          rt.bound = inputSrc[bestIdx]->hwnd;
          target = &inputs[bestIdx];
          targetSrc = inputSrc[bestIdx];
          uint64_t boundId = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(targetSrc->hwnd));
          if (boundId != sm.anchor.hwnd || targetSrc->title != sm.anchor.title) {
            // Remember the new handle/title so the next launch finds the window faster.
            rt.anchorHwnd = boundId;
            SnowmanUpdate up;
            up.id = sm.id;
            up.relX = sm.relX;
            up.anchorChanged = true;
            up.anchor = sm.anchor;
            up.anchor.hwnd = boundId;
            up.anchor.title = targetSrc->title;
            std::lock_guard<std::mutex> lock(mu);
            updates.push_back(up);
          }
        }
      }
      if (target && !target->holdsSnow) rt.hidden = true;  // maximised: no edge to stand on
    }
    if (rt.hidden) {
      DecorLayoutItem it;
      it.id = sm.id;
      it.visible = false;
      layoutLocal.push_back(it);
      continue;
    }
    SnowmanDraw dr;
    dr.sm = &sm;
    RectI edge;
    float scale = 1;
    if (target) {
      edge = target->rect;
      scale = target->scale;
      dr.surfaceId = target->id;
    } else if (const auto* home=monitorFor(sm.monitor); home && (sm.anchor.taskbar || rt.settleHold || taskbar==nullptr)) {
      // A landed figure belongs to its actual display, even without a
      // taskbar pile, or with a top/side/autohidden taskbar.
      edge={home->work.left,home->work.bottom,home->work.right,home->work.bottom+1};
      scale=home->scale;
      for(const auto& w:inputs) if(w.isTaskbar && w.rect.width()>w.rect.height() &&
          w.rect.intersects(home->rect) && w.rect.top>=home->rect.top+home->rect.height()/2) {
        edge=w.rect;scale=w.scale;dr.surfaceId=w.id;break;
      }
    } else if (taskbar) {
      edge = taskbar->rect;
      scale = taskbar->scale;
      dr.surfaceId = taskbar->id;
    } else if (!monitors.empty()) {
      const MonitorInfo& m = monitors.front();
      edge = RectI(m.work.left, m.work.bottom, m.work.right, m.work.bottom + 1);
      scale = m.scale;
    } else {
      continue;
    }
    float h = SnowmanHeightPx(sm.scale, scale);
    // A snowman wider than a shrunken window shrinks to fit instead of being
    // squashed into the corner by the clamp below.
    if (!sm.sculpted() && edge.width() < 0.6f * h) h = std::max(24.f, static_cast<float>(edge.width()) / 0.6f);
    float rel = sm.relX;
    float lift = 0;
    if (now - rt.hopStart < 0.6) {
      float u = static_cast<float>((now - rt.hopStart) / 0.6);
      rel = lerpf(rt.hopFrom, rt.hopTo, easeInOut(u));
      lift = std::sin(u * kPi) * 0.45f * h;
    }
    const float half=SnowmanEdgeHalfWidth(sm,h,float(edge.width()));
    const float x = clampf(rel * edge.width(), half, std::max(half, edge.width() - half));
    // The base sits on the window/taskbar edge with a fixed 2.5 px bite into the
    // snow, independent of how deep the drift has grown: a growing pile must not
    // lift the snowman off its sill and leave it floating.
    const float embed = 2.5f * scale;
    dr.local = Vec2(x, embed - lift);
    dr.base = dr.local + Vec2(static_cast<float>(edge.left), static_cast<float>(edge.top));
    dr.height = h;
    dr.build = rt.buildStart > 0 ? clampf(static_cast<float>((now - rt.buildStart) / 2.0), 0.f, 1.f) : 1.f;
    dr.dress = rt.buildStart > 0 ? static_cast<float>(now - rt.buildStart) : 99.f;
    if(rt.sculptSurface) {
      if(dr.dress>=.45f || dr.surfaceId!=rt.sculptSurface)rt.sculptSurface=0;
      else if(const auto* support=world.surface(rt.sculptSurface)) {
        const Vec2 source=rt.sculptLocalBase+Vec2(float(support->rect.left),float(support->rect.top));
        dr.base=SculptFinishBase(source,dr.base,dr.dress);
        dr.local=dr.base-Vec2(float(edge.left),float(edge.top));
      }
    }
    // After a throw the snowman keeps its landed spot until the app saves the
    // new relX; otherwise it would flash back to the old place for a frame.
    if (rt.settleHold) {
      if ((!sm.free && sm.anchor.taskbar==rt.anchorTaskbar && sm.anchor.hwnd==rt.anchorHwnd &&
           std::fabs(sm.relX - rt.settleRel) < .004f) || now-rt.settleAt>1.) {
        rt.settleHold = false;
      } else {
        dr.base = rt.carry.pos;
        dr.local = rt.carry.pos;
      }
    }
    dr.wobble = rt.lean.angle;  // per-snowman spring, never the shared drift wobble
    dr.lift = lift;
    dr.recovering = !rt.plowRecovery.interactive(now);
    if (dr.recovering) {
      dr.recoveryProgress = rt.plowRecovery.progress(now);
      dr.wobble = 0.f;
    }
    snowmenDraw.push_back(dr);
    if (dr.recovering) continue;  // no decorate-mode selection or overlay hit
    SnowmanBox b = SnowmanBounds(dr.base, h, sm);
    DecorLayoutItem it;
    it.id = sm.id;
    it.cls = 1;
    it.snowman = MakeSnowmanHitShape(sm, dr.base, h, c.reducedMotion ? 0.f : dr.wobble, dr.build, dr.dress);
    it.left = b.left;
    it.top = b.top;
    it.right = b.right;
    it.bottom = b.bottom;
    it.baseX = dr.base.x;
    it.baseY = dr.base.y;
    it.height = h;
    it.hwnd = dr.surfaceId;
    layoutLocal.push_back(it);
  }

  // Translate only the preset's editing box back into its native sprite
  // coordinates. It stays a regular Frost slot in decoration/edit mode.
  for(auto& item:layoutLocal) if(const auto* fd=FrostSource(item.id);fd && item.visible) {
    FrostPose pose;pose.scale=SnowmanFrostScale(item.height);
    pose.anchor={item.baseX,item.baseY-4.f*pose.scale};
    const auto box=FrostBounds(fd->frostSlot,pose);
    item.cls=2;item.frostSlot=fd->frostSlot;item.freeKind=fd->kind;
    item.baseX=pose.anchor.x;item.baseY=pose.anchor.y;
    item.left=float(box.left);item.right=float(box.right);item.top=float(box.top);item.bottom=float(box.bottom);
    item.height=float(box.height());
  }
  // Visitors.
  std::vector<SnowmanSpot> spots;
  for (const auto& dr : snowmenDraw)
    if (!dr.recovering && !FrostSource(dr.sm->id) && !VehicleSnowmanSuppressed(dr.sm->id))
      spots.push_back({dr.sm->id, dr.base, World::MonitorIndexAt(monitors, dr.base.x, dr.base.y - 1)});
  actors.update(now, static_cast<float>(std::min(0.1, now - prevSimTime)), monitors, spots);
  railCrew.observe(actors.train(), monitors, decorDt, c.settings.extras.train);
  uint32_t scaredId;
  float dir;
  if (actors.popSnowmanScare(scaredId, dir)) {
    for (const auto& sm : d.snowmen) {
      if (sm.id != scaredId || deadSnowmen.count(sm.id) || VehicleSnowmanSuppressed(sm.id) || !smRt.count(sm.id) || !smRt.at(sm.id).plowRecovery.interactive(now)) continue;
      SnowmanRt& rt = smRt[sm.id];
      rt.hopStart = now;
      rt.hopFrom = sm.relX;
      float to = sm.relX + dir * 0.18f;
      if (to > 0.95f || to < 0.05f) to = sm.relX - dir * 0.18f;
      rt.hopTo = clampf(to, 0.05f, 0.95f);
      SnowmanUpdate up;
      up.id = sm.id;
      up.relX = rt.hopTo;
      std::lock_guard<std::mutex> lock(mu);
      updates.push_back(up);
    }
    if (notify) PostMessageW(notify, WM_APP_DECOR_UPDATE, 0, 0);
  }
  Vec2 landing;
  if (actors.popLanding(landing)) world.puff(landing, 40, ScaleAtPoint(static_cast<int>(landing.x), static_cast<int>(landing.y) - 1));
  bool pendingUpdates;
  {
    std::lock_guard<std::mutex> lock(mu);
    pendingUpdates = !updates.empty();
  }
  if (pendingUpdates && notify && (frameNo % 30) == 0) PostMessageW(notify, WM_APP_DECOR_UPDATE, 0, 0);
}

Color Engine::Impl::SnowColor() const {
  const Theme& th = CurTheme();
  Color col = th.snow;
  Color custom;
  if (c.settings.snow.color != "#ffffff" && ParseHexColor(c.settings.snow.color, custom)) col = custom;
  if (c.settings.extras.dayNightTint) col = Mix(col, th.nightTint, 0.35f * c.night);
  return col;
}

void Engine::Impl::ClearWindowRect(const RectI& rect, float cornerRadius) {
  const MaskPart part{rect, cornerRadius};
  gfx::ClearWindowBodies(dc.Get(), brush(D2D1::ColorF(0.f,0.f,0.f,0.f)), rect, {&part, 1});
}

void Engine::Impl::BuildPileGeom(const Surface& s, PileGeom& g) {
  g.fill.Reset();
  g.rim.Reset();
  g.version = s.pile.version();
  g.shakeRevision = s.shakeRevision;
  g.width = s.pile.width();
  g.radius = s.cornerRadius;
  const auto& target = s.pile.heights();
  const std::vector<float>* vis = nullptr;
  auto vit = visualH.find(s.id);
  if (vit != visualH.end() && vit->second.size() == target.size()) vis = &vit->second;
  const std::vector<float>& h = vis ? *vis : target;
  if (!s.isTaskbar) {
    g.paintedHeights = h;
    g.paintedStep = s.pile.step();
  }
  float peak = 0.f;
  for (float v : h) peak = std::max(peak, v);
  g.peak = peak;
  int n = static_cast<int>(h.size());
  if (n == 0) return;
  float W = s.pile.width(), r = s.cornerRadius, step = s.pile.step();
  auto drop = [&](float x) { return cornerDrop(std::min(x, W - x), r); };
  std::vector<D2D1_POINT_2F> pts(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i) {
    float x = std::min(W, (i + 0.5f) * step);
    pts[static_cast<size_t>(i)] = D2D1::Point2F(x, drop(x) - h[static_cast<size_t>(i)]);
  }
  auto contour = [&](ID2D1GeometrySink* sink) {
    for (int i = 1; i < n; ++i) {
      D2D1_POINT_2F a = pts[static_cast<size_t>(i - 1)], b = pts[static_cast<size_t>(i)];
      D2D1_QUADRATIC_BEZIER_SEGMENT seg{a, D2D1::Point2F((a.x + b.x) / 2, (a.y + b.y) / 2)};
      sink->AddQuadraticBezier(&seg);
    }
    sink->AddLine(pts.back());
  };
  if (SUCCEEDED(d2dFactory->CreatePathGeometry(&g.fill))) {
    ComPtr<ID2D1GeometrySink> sink;
    if (SUCCEEDED(g.fill->Open(&sink))) {
      sink->BeginFigure(D2D1::Point2F(0, drop(0)), D2D1_FIGURE_BEGIN_FILLED);
      sink->AddLine(pts.front());
      contour(sink.Get());
      sink->AddLine(D2D1::Point2F(W, drop(W)));
      // Back along the base, hugging rounded corners.
      if (r > 0.5f) {
        for (float x = W; x > W - r; x -= 1.f) sink->AddLine(D2D1::Point2F(x, drop(x)));
        sink->AddLine(D2D1::Point2F(W - r, 0));
        sink->AddLine(D2D1::Point2F(r, 0));
        for (float x = r; x > 0; x -= 1.f) sink->AddLine(D2D1::Point2F(x, drop(x)));
      } else {
        sink->AddLine(D2D1::Point2F(0, 0));
      }
      sink->EndFigure(D2D1_FIGURE_END_CLOSED);
      sink->Close();
    }
  }
  if (n >= 2 && SUCCEEDED(d2dFactory->CreatePathGeometry(&g.rim))) {
    ComPtr<ID2D1GeometrySink> sink;
    if (SUCCEEDED(g.rim->Open(&sink))) {
      sink->BeginFigure(pts.front(), D2D1_FIGURE_BEGIN_HOLLOW);
      contour(sink.Get());
      sink->EndFigure(D2D1_FIGURE_END_OPEN);
      sink->Close();
    }
  }
}

void Engine::Impl::UpdateVisualHeights(float dt) {
  const float k = std::min(1.f, dt * 22.f);
  const float downAlpha = 1.f - std::exp(-dt * 32.f);
  std::unordered_set<uint64_t> alive;
  for (const WindowInput& w : inputs) {
    const Surface* s = world.surface(w.id);
    if (!s || s->pile.heights().empty()) continue;
    alive.insert(s->id);
    if (snow::SmoothHeights(visualH[s->id], s->pile.heights(), k, downAlpha)) visualDirty.insert(s->id);
  }
  for (auto it = visualH.begin(); it != visualH.end();) {
    if (alive.find(it->first) == alive.end()) {
      visualDirty.erase(it->first);
      it = visualH.erase(it);
    } else {
      ++it;
    }
  }
}

PileGeom* Engine::Impl::PreparePileGeom(const Surface& s) {
  if (s.pile.empty()) return nullptr;
  PileGeom& g = pileGeoms[s.id];
  // Slow growth changes the shape a little every frame; rebuilding the path at
  // 20 Hz is visually identical. Big changes (scatter, resize) rebuild at once.
  // While the displayed shape eases towards the target the geometry is rebuilt
  // every frame (a 20 Hz timer made the sweep look like discrete steps); plain
  // snowfall growth still rebuilds at 20 Hz to save CPU.
  const bool visualMoved = visualDirty.find(s.id) != visualDirty.end();
  const bool versionChanged = g.version != s.pile.version();
  const bool resizing = s.resizing;
  // A size change can leave a stretched path cached when the drag settles.
  const bool finishResize = !resizing && g.width != s.pile.width();
  const bool shook = g.shakeRevision != s.shakeRevision;
  if (shook) visualH[s.id] = s.pile.heights();
  if (shook || finishResize || !g.fill ||
      (!resizing && (visualMoved || s.resizeDirty || (versionChanged && Now() - g.builtAt >= 0.040)))) {
    BuildPileGeom(s, g);
    g.builtAt = Now();
    visualDirty.erase(s.id);
    s.resizeDirty = false;
  }
  return g.fill ? &g : nullptr;
}

bool Engine::Impl::DrawPile(const Surface& s, const RectI& rect, const RectI& viewport,
                            const D2D1_MATRIX_3X2_F& base) {
  const PileGeom* prepared = PreparePileGeom(s);
  if (!prepared) return false;
  const auto& g = *prepared;
  const RectI bound(rect.left, rect.top - static_cast<int>(std::ceil(g.peak + 2 * s.scale)), rect.right,
                     rect.top + static_cast<int>(std::ceil(s.cornerRadius + 2 * s.scale)));
  if (!bound.intersects(viewport)) return false;
  const Theme& th = CurTheme();
  if (!pileBrush || pileBrushTheme != th.id) {
    pileBrush.Reset();
    pileStops.Reset();
    D2D1_GRADIENT_STOP stops[2] = {{0.f, gfx::ToD2D(th.pileTop)}, {1.f, gfx::ToD2D(th.pileBottom)}};
    dc->CreateGradientStopCollection(stops, 2, &pileStops);
    if (pileStops)
      dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, -30), D2D1::Point2F(0, 0)),
                                    pileStops.Get(), &pileBrush);
    pileBrushTheme = th.id;
  }
  auto transform = D2D1::Matrix3x2F::Translation(static_cast<float>(rect.left), static_cast<float>(rect.top)) *
                   *D2D1::Matrix3x2F::ReinterpretBaseType(&base);
  const float liveWidth = s.resizing ? static_cast<float>(rect.width()) : s.pile.width();
  if (g.width > 1.f && liveWidth > 1.f) {
    const float stretch = liveWidth / g.width;
    transform = D2D1::Matrix3x2F::Scale(stretch, 1.f) * transform;
  }
  dc->PushAxisAlignedClip(D2D1::RectF(static_cast<float>(bound.left), static_cast<float>(bound.top),
                                    static_cast<float>(bound.right), static_cast<float>(bound.bottom)),
                          D2D1_ANTIALIAS_MODE_ALIASED);
  dc->SetTransform(transform);
  float tint = c.settings.extras.dayNightTint ? 0.25f * c.night : 0.f;
  if (pileBrush) {
    pileBrush->SetStartPoint(D2D1::Point2F(0, -std::max(4.f, g.peak)));
    pileBrush->SetEndPoint(D2D1::Point2F(0, s.cornerRadius));
    pileBrush->SetOpacity(1.f);
    dc->FillGeometry(g.fill.Get(), pileBrush.Get());
    if (tint > 0.01f) dc->FillGeometry(g.fill.Get(), brush(WithAlpha(th.nightTint, tint)));
  } else {
    dc->FillGeometry(g.fill.Get(), brush(th.pileTop));
  }
  if (g.rim) dc->DrawGeometry(g.rim.Get(), brush(th.pileEdge, 0.9f), 1.1f * s.scale);
  dc->SetTransform(base);
  dc->PopAxisAlignedClip();
  return true;
}

bool Engine::Impl::DrawParticles(const Overlay& ov) {
  const auto& ps = world.particles();
  if (ps.empty()) return false;
  Color snowCol = SnowColor();
  const Theme& th = CurTheme();
  bool any = false;
  float l = static_cast<float>(ov.rect.left) - 16, t = static_cast<float>(ov.rect.top) - 16;
  float r = static_cast<float>(ov.rect.right) + 16, b = static_cast<float>(ov.rect.bottom) + 16;
  for (const auto& p : ps) {
    if ((!p.sourceSurface && !p.snowChunk) || p.x < l || p.x > r || p.y < t || p.y > b) continue;
    auto* white = brush(D2D1::ColorF(1.f, 1.f, 1.f, p.alpha));
    const float radius = p.size * 0.5f;
    if (p.snowChunk) {
      const float dx = std::cos(p.angle) * radius;
      const float dy = std::sin(p.angle) * radius;
      dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(p.x + dx * 0.43f, p.y + dy * 0.43f),
                                    radius * 0.65f, radius * 0.65f), white);
      dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(p.x - dx * 0.43f, p.y - dy * 0.43f),
                                    radius * 0.52f, radius * 0.52f), white);
    } else {
      dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(p.x, p.y), radius, radius), white);
    }
    any = true;
  }
#ifdef SNOW_HAS_SPRITE_BATCH
  if (batch && dc3) {
    sprRects.clear();
    sprColors.clear();
    for (const auto& p : ps) {
      if (p.sourceSurface || p.snowChunk || p.kind == ParticleKind::Confetti ||
          p.x < l || p.x > r || p.y < t || p.y > b) continue;
      float hs = p.size * 0.5f;
      sprRects.push_back(D2D1::RectF(p.x - hs, p.y - hs, p.x + hs, p.y + hs));
      sprColors.push_back(D2D1::ColorF(snowCol.r, snowCol.g, snowCol.b, p.alpha));
    }
    dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);  // required by DrawSpriteBatch
    if (!sprRects.empty()) {
      batch->Clear();
      batch->AddSprites(static_cast<UINT32>(sprRects.size()), sprRects.data(), nullptr, sprColors.data(), nullptr,
                        sizeof(D2D1_RECT_F), 0, sizeof(D2D1_COLOR_F), 0);
      dc3->DrawSpriteBatch(batch.Get(), flakeBmp.Get(), D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,
                           D2D1_SPRITE_OPTIONS_NONE);
      any = true;
    }
    sprRects.clear();
    sprColors.clear();
    sprXforms.clear();
    for (const auto& p : ps) {
      if (p.kind != ParticleKind::Confetti || p.x < l || p.x > r || p.y < t || p.y > b) continue;
      float w = p.size * 0.9f, h = p.size * 0.45f * (0.6f + 0.4f * std::fabs(std::cos(p.angle * 1.7f)));
      sprRects.push_back(D2D1::RectF(-w / 2, -h / 2, w / 2, h / 2));
      Color cc = th.ornaments[p.colorIndex % th.ornaments.size()];
      sprColors.push_back(D2D1::ColorF(cc.r, cc.g, cc.b, 0.95f));
      D2D1_MATRIX_3X2_F m = D2D1::Matrix3x2F::Rotation(p.angle * 57.29578f) * D2D1::Matrix3x2F::Translation(p.x, p.y);
      sprXforms.push_back(m);
    }
    if (!sprRects.empty()) {
      batch->Clear();
      batch->AddSprites(static_cast<UINT32>(sprRects.size()), sprRects.data(), nullptr, sprColors.data(),
                        sprXforms.data(), sizeof(D2D1_RECT_F), 0, sizeof(D2D1_COLOR_F), sizeof(D2D1_MATRIX_3X2_F));
      dc3->DrawSpriteBatch(batch.Get(), squareBmp.Get(), D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,
                           D2D1_SPRITE_OPTIONS_NONE);
      any = true;
    }
    dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    return any;
  }
#endif
  // Fallback without sprite batches (older SDK headers): one bitmap draw per flake.
  D2D1_MATRIX_3X2_F base;
  dc->GetTransform(&base);
  for (const auto& p : ps) {
    if (p.sourceSurface || p.snowChunk || p.x < l || p.x > r || p.y < t || p.y > b) continue;
    float hs = p.size * 0.5f;
    if (p.kind == ParticleKind::Confetti) {
      Color cc = th.ornaments[p.colorIndex % th.ornaments.size()];
      dc->SetTransform(D2D1::Matrix3x2F::Rotation(p.angle * 57.29578f) * D2D1::Matrix3x2F::Translation(p.x, p.y) *
                       *D2D1::Matrix3x2F::ReinterpretBaseType(&base));
      dc->FillRectangle(D2D1::RectF(-hs, -hs * 0.5f, hs, hs * 0.5f), brush(cc, 0.95f));
      dc->SetTransform(base);
    } else {
      dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(p.x, p.y), hs * 0.8f, hs * 0.8f), brush(snowCol, p.alpha));
    }
    any = true;
  }
  return any;
}

void Engine::Impl::DrawHarnessOutline(const RectI& w) {
  // The tracking probe rides in the same HWND and DirectComposition surface as a drift.
  dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
  ID2D1SolidColorBrush* br = brush(D2D1::ColorF(1.f, 0.f, 1.f, 0.5f));
  const float l = static_cast<float>(w.left), t = static_cast<float>(w.top), r = static_cast<float>(w.right),
              b = static_cast<float>(w.bottom);
  dc->FillRectangle(D2D1::RectF(l - 1, t - 1, r + 1, t), br);
  dc->FillRectangle(D2D1::RectF(l - 1, b, r + 1, b + 1), br);
  dc->FillRectangle(D2D1::RectF(l - 1, t, l, b), br);
  dc->FillRectangle(D2D1::RectF(r, t, r + 1, b), br);
  dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
}

IDWriteTextFormat* Engine::Impl::Format(std::unordered_map<int, ComPtr<IDWriteTextFormat>>& cache,
                                        const wchar_t* family, float size, float scale, bool bold) {
  int key = static_cast<int>(std::lround(scale * 100));
  auto it = cache.find(key);
  if (it != cache.end()) return it->second.Get();
  ComPtr<IDWriteTextFormat> f;
  if (dwrite)
    dwrite->CreateTextFormat(family, nullptr, bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size * scale, L"", &f);
  cache[key] = f;
  return f.Get();
}

bool Engine::Impl::DrawDebug(const Overlay& ov, const FrameTiming& ft) {
  dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
  for (size_t i = 0; i < inputs.size(); ++i) {
    const WindowInput& w = inputs[i];
    if (!w.rect.intersects(ov.rect)) continue;
    bool isHot = false;
    for (const auto& h : hot) isHot = isHot || h.hwnd == inputSrc[i]->hwnd;
    // Only the windows that are actively tracked get an outline: the old green
    // "this window can hold snow" lines along the taskbar looked like a bug in
    // normal use and are gone.
    if (!isHot) continue;
    D2D1_COLOR_F col = D2D1::ColorF(1.f, 0.85f, 0.f, 1.f);
    float L = static_cast<float>(w.rect.left), T = static_cast<float>(w.rect.top);
    float R = static_cast<float>(w.rect.right), B = static_cast<float>(w.rect.bottom);
    ID2D1SolidColorBrush* br = brush(col);
    dc->FillRectangle(D2D1::RectF(L - 1, T - 1, R + 1, T), br);
    dc->FillRectangle(D2D1::RectF(L - 1, B, R + 1, B + 1), br);
    dc->FillRectangle(D2D1::RectF(L - 1, T, L, B), br);
    dc->FillRectangle(D2D1::RectF(R, T, R + 1, B), br);
  }
  dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
  // Text on the primary monitor, or on the first visible one while the primary is paused.
  const Overlay* textHost = nullptr;
  for (const auto& o : overlays) {
    if (!o.shown) continue;
    if (!textHost || o.primary) textHost = &o;
    if (o.primary) break;
  }
  if (textHost != &ov) return true;
  IDWriteTextFormat* f = Format(fmtMono, L"Consolas", 12.f, ov.scale, false);
  if (!f) return true;
  WorldStats st = world.stats();
  wchar_t text[768];
  swprintf(text, 768,
           L"Desktop Snow debug\n"
           L"fps %.1f  refresh %.1f Hz  cap %d\n"
           L"sync %s  lead %.2f ms\n"
           L"frame cost %.2f ms (worst %.2f)\n"
           L"hot windows %zu  snow canvases %zu\n"
           L"surfaces %d/%d  flakes %d  debris %d  bursts %d\n"
           L"wind %.0f  gust %.2f  battery %d  reduced %d",
           fps, 1.0 / ft.period, EffectiveFpsCap(), ft.latch ? L"late-latch" : L"vsync",
           lastLead * 1000.0, lastCostMs, frameCosts.maxWork() * 1000.0, hot.size(),
           canvases.size(), st.activeSurfaces, st.surfaces, st.flakes, st.debris, st.bursts,
           static_cast<double>(world.wind()), static_cast<double>(world.gust()), c.batteryMode ? 1 : 0,
           c.reducedMotion ? 1 : 0);
  std::wstring all = text;
  if (!c.diagText.empty()) all += L"\npause decision:\n" + Widen(c.diagText);
  int lines = 1;
  for (wchar_t ch : all) lines += ch == L'\n' ? 1 : 0;
  float x = static_cast<float>(ov.work.left) + 12 * ov.scale, y = static_cast<float>(ov.work.top) + 12 * ov.scale;
  D2D1_RECT_F box = D2D1::RectF(x, y, x + 460 * ov.scale, y + (16.5f * static_cast<float>(lines) + 18.f) * ov.scale);
  dc->FillRoundedRectangle(D2D1::RoundedRect(box, 6 * ov.scale, 6 * ov.scale), brush(D2D1::ColorF(0, 0, 0, 0.72f)));
  box.left += 8 * ov.scale;
  box.top += 6 * ov.scale;
  dc->DrawText(all.c_str(), static_cast<UINT32>(all.size()), f, box, brush(D2D1::ColorF(0.9f, 1.f, 0.9f, 1.f)));
  return true;
}

void Engine::Impl::EnsureLabels() {
  if (labelsLang == c.lang && !toolLabels.empty()) return;
  labelsLang = c.lang;
  toolLabels.clear();
  const Str ids[] = {Str::ToolTree,  Str::ToolBauble,  Str::ToolLights, Str::ToolCandyCane, Str::ToolStar,
                     Str::ToolSnowman, Str::ToolHat, Str::ToolScarf, Str::ToolErase, Str::ToolDone,
                     Str::ToolGift, Str::ToolWreath, Str::ToolStocking, Str::ToolBell};
  for (Str s : ids) toolLabels.push_back(Widen(Tr(s, c.lang)));
  hintText = Widen(Tr(Str::TipDecorateHint, c.lang));
  eraseTipText=Widen(Tr(Str::TipDecorErase,c.lang));
}

bool Engine::Impl::DrawDesktopPalette(const Overlay& ov) {
  EnsureLabels();
  PaletteLayout pal = LayoutPalette(ov.work, ov.scale, c.paletteLeft, c.paletteTop);
  if(pal.bar.empty())return false;
  dc->PushAxisAlignedClip(D2D1::RectF(float(ov.work.left),float(ov.work.top),float(ov.work.right),float(ov.work.bottom)),
                          D2D1_ANTIALIAS_MODE_ALIASED);
  const wchar_t* labels[static_cast<int>(Tool::Count)];
  for (int i = 0; i < static_cast<int>(Tool::Count); ++i) labels[i] = toolLabels[static_cast<size_t>(i)].c_str();
  gfx::DecorFrame f;
  f.time = Now();
  f.reducedMotion = c.reducedMotion;
  f.theme = &CurTheme();
  f.night = c.night;
  f.dpiScale = pal.scale;
  IDWriteTextFormat* lf = Format(fmtLabel, L"Segoe UI", 11.f, pal.scale, true);
  decorR.DrawPalette(f, pal, c.activeTool, labels, lf);
  const RectI hint=HintRect(ov.work,pal.bar,ov.scale);
  const float hs=std::min(ov.scale,float(hint.width())/720.f);
  IDWriteTextFormat* hf=Format(fmtHint,L"Segoe UI",13.f,hs,false);
  if(hf && !hint.empty()) {
    POINT p{}; Tool hovered=Tool::Count;
    const bool onDesktop=GetCursorPos(&p) && ov.work.contains(p.x,p.y) &&
      !InsideDesktopBody(sceneMask,p.x,p.y) &&
      std::none_of(menuRects.begin(),menuRects.end(),[&](const RectI& r){return r.contains(p.x,p.y);});
    const bool erasing=c.activeTool==Tool::Erase || (onDesktop && PaletteHit(pal,p.x,p.y,hovered) && hovered==Tool::Erase);
    const auto& text=erasing?eraseTipText:hintText;
    const float padX=12.f*hs,padY=5.f*hs;
    const auto box=D2D1::RectF(float(hint.left),float(hint.top),float(hint.right),float(hint.bottom));
    dc->FillRoundedRectangle(D2D1::RoundedRect(box,8.f*hs,8.f*hs),brush(D2D1::ColorF(0,0,0,.6f)));
    hf->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    hf->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    hf->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    dc->DrawText(text.c_str(),static_cast<UINT32>(text.size()),hf,
      D2D1::RectF(box.left+padX,box.top+padY,box.right-padX,box.bottom-padY),
      brush(D2D1::ColorF(1,1,1,.95f)),D2D1_DRAW_TEXT_OPTIONS_CLIP);
  }
  dc->PopAxisAlignedClip();
  return true;
}

bool Engine::Impl::DrawDecorateUi(const Overlay& ov) {
  // Selection controls and the colour picker remain independent foreground
  // controls; only the main palette/help was moved to the desktop layer.
  gfx::DecorFrame f=DecorFrame(ov.scale,Now()); f.night=c.night;
  IDWriteTextFormat* lf=Format(fmtLabel,L"Segoe UI",11.f,ov.scale,true);
  if (c.selection.id) {
    for (const auto& item : layoutLocal) {
      if (item.id != c.selection.id || !item.visible ||
          !ov.rect.containsF(item.baseX, item.baseY - 1.f)) continue;
      RectI bounds = DecorItemBounds(item);
      if (c.selection.attachment != kWholeDecor) {
        for (const auto& tree : d.trees)
          if (tree.id == item.id)
            bounds = TreeAttachmentBounds(tree, c.selection.attachment, {item.baseX, item.baseY}, item.height);
      }
      const auto sel = LayoutDecorSelection(bounds, ov.work, ov.scale);
      const auto rect = [](const RectI& r) {
        return D2D1::RectF(static_cast<float>(r.left), static_cast<float>(r.top),
                          static_cast<float>(r.right), static_cast<float>(r.bottom));
      };
      const float dpi = ov.scale;
      const float stroke = std::max(1.f, dpi);
      auto* edge = brush(D2D1::ColorF(0x8CD9FF, 0.9f));
      if (!sel.frame.empty()) dc->DrawRectangle(rect(sel.frame), edge, stroke);
      if (sel.toolbar.empty()) break;
      const auto toolbar = rect(sel.toolbar);
      const auto plate = [&](const D2D1_RECT_F& b, float alpha) {
        auto shadow = b;
        shadow.left -= dpi;
        shadow.right += dpi;
        shadow.top += 2.f * dpi;
        shadow.bottom += 4.f * dpi;
        const float radius = 7.f * dpi;
        dc->FillRoundedRectangle(D2D1::RoundedRect(shadow, radius, radius), brush(D2D1::ColorF(0, 0, 0, 0.26f)));
        const auto border = D2D1::RoundedRect(b, radius, radius);
        dc->FillRoundedRectangle(border, brush(D2D1::ColorF(0x14161C, alpha)));
        dc->DrawRoundedRectangle(border, brush(D2D1::ColorF(0xFFFFFF, 0.25f)), stroke);
      };
      plate(toolbar, 0.88f);

      POINT pointer{};
      const bool canHover = !c.pickerOpen && GetCursorPos(&pointer);
      int hover = -1;
      for (size_t index = 0; index < sel.buttons.size(); ++index) {
        const auto& hit = sel.buttons[index];
        if (canHover && hit.contains(pointer.x, pointer.y)) hover = static_cast<int>(index);
        const auto b = rect(hit);
        const auto rr = D2D1::RoundedRect(b, 5.f * dpi, 5.f * dpi);
        const bool hot = hover == static_cast<int>(index);
        dc->FillRoundedRectangle(rr, brush(D2D1::ColorF(hot ? 0x4D6D96 : 0x2A3444)));
        dc->DrawRoundedRectangle(rr, brush(D2D1::ColorF(hot ? 0xACDFFF : 0x56667A)), stroke);
        const float x = (b.left + b.right) * 0.5f, y = (b.top + b.bottom) * 0.5f;
        const float arm = std::min(b.right - b.left, b.bottom - b.top) * 0.23f;
        auto line = [&](float dx1, float dy1, float dx2, float dy2, ID2D1Brush* ink) {
          dc->DrawLine(D2D1::Point2F(x + dx1, y + dy1), D2D1::Point2F(x + dx2, y + dy2), ink, 2.f * stroke);
        };
        if (index < 2) {
          auto* ink = brush(D2D1::ColorF(0xF5FAFF));
          line(-arm, 0.f, arm, 0.f, ink);
          if (index == 1) line(0.f, -arm, 0.f, arm, ink);
        } else if (index == 2) {
          dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x - 0.35f * arm, y), arm, arm),
                          brush(D2D1::ColorF(0xE85C9E)));
          dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x + 0.35f * arm, y), 0.8f * arm, 0.8f * arm),
                          brush(D2D1::ColorF(0xF8D56D)));
        } else {
          auto* ink = brush(D2D1::ColorF(0xFF9DAB));
          line(-arm, -arm, arm, arm, ink);
          line(-arm, arm, arm, -arm, ink);
        }
      }
      if (dwrite && lf) {
        const auto makeLayout = [&](const std::wstring& caption, float width, float height) {
          ComPtr<IDWriteTextLayout> text;
          dwrite->CreateTextLayout(caption.c_str(), static_cast<UINT32>(caption.size()), lf, width, height,
                                   text.GetAddressOf());
          if (text) {
            text->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            text->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
          }
          return text;
        };
        const int percent = static_cast<int>(std::lround(100.f * PlacedDecorScale(d, c.selection)));
        const auto label = makeLayout(std::to_wstring(percent) + L"%", static_cast<float>(sel.scaleLabel.width()),
                                      static_cast<float>(sel.scaleLabel.height()));
        auto* ink = brush(D2D1::ColorF(0xF5FAFF));
        if (label) dc->DrawTextLayout(D2D1::Point2F(static_cast<float>(sel.scaleLabel.left),
                                                   static_cast<float>(sel.scaleLabel.top)), label.Get(), ink);
        if (hover == 0 || hover == 1) {
          const auto tip = Widen(Tr(hover == 0 ? Str::TipDecorScaleDown : Str::TipDecorScaleUp, c.lang));
          const float available = static_cast<float>(ov.work.width()) - 8.f * dpi;
          auto text = makeLayout(tip, available, 30.f * dpi);
          DWRITE_TEXT_METRICS tm{};
          if (text && SUCCEEDED(text->GetMetrics(&tm))) {
            const float height = std::max(24.f * dpi, tm.height + 8.f * dpi);
            const float width = std::min(available, std::ceil(tm.width) + 16.f * dpi);
            const auto button = rect(sel.buttons[static_cast<size_t>(hover)]);
            const float x = std::clamp((button.left + button.right - width) * 0.5f,
                                       ov.work.left + 4.f * dpi, ov.work.right - 4.f * dpi - width);
            float y = toolbar.top - height - 5.f * dpi;
            if (y < ov.work.top) y = toolbar.bottom + 5.f * dpi;
            y = std::clamp(y, static_cast<float>(ov.work.top), ov.work.bottom - height);
            text->SetMaxWidth(width);
            text->SetMaxHeight(height);
            plate(D2D1::RectF(x, y, x + width, y + height), 0.97f);
            dc->DrawTextLayout(D2D1::Point2F(x, y), text.Get(), brush(D2D1::ColorF(0xF5FAFF)));
          }
        }
      }
      break;
    }
  }
  if (c.pickerOpen && ov.work.contains(c.pickerX, c.pickerY)) {
    ColorPickerLayout cp = LayoutColorPicker(c.pickerX, c.pickerY, ov.work, ov.scale);
    decorR.DrawColorPicker(f, cp, c.pickerSelected);
  }
  return true;
}

gfx::DecorFrame Engine::Impl::DecorFrame(float scale, double now) const {
  gfx::DecorFrame f;
  f.time = now;
  f.reducedMotion = c.reducedMotion;
  f.theme = &CurTheme();
  f.night = c.settings.extras.dayNightTint ? c.night : 0.f;
  f.dpiScale = scale;
  return f;
}

bool Engine::Impl::VehicleSnowmanSuppressed(uint32_t id) const {
  return std::any_of(vehicleImpacts.begin(),vehicleImpacts.end(),
                     [&](const SnowmanImpact& run){return run.sm.id==id && !run.merged;});
}

void Engine::Impl::UpdateKnocks(double now, float dt) {
  const TrainState& train=actors.train();
  struct Target {
    SnowmanDecor sm;
    Vec2 base;
    float height=0,build=1,dress=99,wobble=0;
    uint64_t surface=0;
    int monitor=-1;
    bool frost=false,carried=false;
    int presetTint=-1;
  };
  // Continue resolving the ordinary logical source while it is suppressed, so
  // a moved support/resized display cannot make the restored figure jump.
  std::vector<Target> targets;
  targets.reserve(snowmenDraw.size()+1);
  for(const auto& dr:snowmenDraw) {
    if(!dr.sm || dr.recovering || deadSnowmen.count(dr.sm->id))continue;
    const auto* fd=FrostSource(dr.sm->id);
    targets.push_back({*dr.sm,dr.base,dr.height,dr.build,dr.dress,dr.wobble,dr.surfaceId,
                       World::MonitorIndexAt(monitors,dr.base.x,dr.base.y-1.f),fd!=nullptr,dr.carried,fd?fd->color:-1});
  }
  auto onMonitor=[&](const Surface& surface,int monitor) {
    return World::MonitorIndexAt(monitors,static_cast<float>(surface.rect.left)+surface.rect.width()*.5f,
                                 static_cast<float>(surface.rect.top)+surface.rect.height()*.5f)==monitor;
  };
  auto clearZone=[&](const SnowmanImpact& run) {
    if(train.monitor==run.monitor && TrainBlocksSnowmanRebuild(train,run))return false;
    for(const auto* sf:world.drawOrder())
      if(sf->active && sf->isTaskbar && onMonitor(*sf,run.monitor) &&
         PlowBlocksSnowmanRebuild(sf->snowplow,run))return false;
    return true;
  };
  auto exists=[&](uint32_t id) {
    return std::any_of(d.snowmen.begin(),d.snowmen.end(),[&](const SnowmanDecor& sm){return sm.id==id;}) ||
           std::any_of(d.free.begin(),d.free.end(),[&](const FreeDecor& item){return item.id==id;});
  };
  std::vector<uint32_t> restored;
  // Freeze both parked pieces and reverse playback on a paused display. Keep
  // persisted snow mass in the original logical object, not a second pile.
  for(auto& impact:vehicleImpacts) {
    const auto it=std::find_if(targets.begin(),targets.end(),
                               [&](const Target& target){return target.sm.id==impact.sm.id;});
    if(it==targets.end() || it->monitor<0) {
      impact.drawable=false;
      if(!exists(impact.sm.id))impact.merged=true; // an explicit erase cancels the scene
      continue;
    }
    impact.drawable=true;
    if(impact.monitor!=it->monitor) {
      // A topology change relocates the transient to its surviving support.
      const float oldScale=std::max(.01f,impact.hit.scale);
      const float newScale=monitors[static_cast<size_t>(it->monitor)].scale;
      impact.hit.floor+=it->base.y-impact.base.y;
      impact.base=it->base;
      impact.height=it->height;
      impact.hit.scale=newScale;
      impact.hit.speed*=newScale/oldScale;
      impact.monitor=it->monitor;
    }
    impact.home=it->base;
    impact.homeHeight=it->height;
    impact.reduced=c.reducedMotion;
    if(world.monitorPaused(static_cast<size_t>(impact.monitor)))continue;
    const bool wasRebuilding=impact.rebuildProgress>0.f;
    const bool clear=impact.age<impact.destructionTime() && impact.age+dt<impact.destructionTime()
                     ? false : clearZone(impact);
    if(impact.advance(dt,clear)) {
      restored.push_back(impact.sm.id);
      snowmanIdleEpoch[impact.sm.id]=now-kSnowmanRestPhase;
      if(opts.diagnostics)Log("snowman impact restored: id=%u vehicle=%s",impact.sm.id,
                               impact.hit.kind==SnowmanVehicle::Train?"train":"plow");
    } else if(opts.diagnostics && !wasRebuilding && impact.rebuildProgress>0.f) {
      Log("snowman impact reassemble: id=%u vehicle=%s",impact.sm.id,
          impact.hit.kind==SnowmanVehicle::Train?"train":"plow");
    }
  }
  std::erase_if(vehicleImpacts,[](const SnowmanImpact& run){return run.merged;});

  for(const auto& target:targets) {
    const uint32_t id=target.sm.id;
    const int monitor=target.monitor;
    if(monitor<0 || world.monitorPaused(static_cast<size_t>(monitor)) || VehicleSnowmanSuppressed(id) ||
       std::find(restored.begin(),restored.end(),id)!=restored.end())continue;
    // Every creation route has the same physical collision. Plow contact uses
    // the original swept blade; train uses its original rolling-stock span.
    std::optional<SnowmanVehicleHit> hit;
    uint64_t supportId=target.surface;
    for(const auto* sf:world.drawOrder()) {
      if(!sf->isTaskbar || !sf->active || !onMonitor(*sf,monitor) ||
         target.base.x<sf->rect.left || target.base.x>=sf->rect.right)continue;
      hit=PlowSnowmanImpact(sf->snowplow,target.base,target.height,sf->id,target.sm);
      if(hit)break;
      if(!supportId && monitor==train.monitor &&
         std::abs(static_cast<float>(sf->rect.top)-train.supportY.value_or(train.groundY))<2.f)supportId=sf->id;
    }
    if(!hit && c.settings.extras.train && c.settings.extras.trainKnocksSnowmen && train.monitor==monitor)
      hit=TrainSnowmanImpact(train,&previousImpactTrain,target.base,target.height,supportId,target.sm);
    if(!hit)continue;
    SnowmanImpact run;
    run.sm=target.sm;run.hit=*hit;run.base=target.base;run.height=target.height;
    run.build=target.build;run.dress=target.dress;run.initialLean=target.wobble;run.seed=id*2654435761u;
    run.monitor=monitor;run.reduced=c.reducedMotion;
    run.frostPreset=target.frost;run.presetTint=target.presetTint;
    const auto epoch=snowmanIdleEpoch.find(id);
    run.sourceIdleEpoch=epoch!=snowmanIdleEpoch.end()?epoch->second:(target.frost?frostEpoch:0.);
    run.detachPoseTime=std::max(0.,now-run.sourceIdleEpoch)+run.leanTime();
    vehicleImpacts.push_back(std::move(run));
    if(opts.diagnostics)
      Log("snowman impact: id=%u vehicle=%s kind=%s dir=%d speed=%.1f",id,
          hit->kind==SnowmanVehicle::Train?"train":"plow",
          target.frost?"frost":target.carried?"carried":target.sm.sculpted()?"rolled":target.sm.free?"free":"anchored",
          hit->direction,hit->speed);
    if(!target.frost || target.carried) {
      // Finish the original build after reconstruction; do not reset its
      // persistent dimensions, anchor, decoration variant or identifier.
      auto& rt=smRt[id];
      if(target.carried){rt.carry={};sculpting=false;}
      rt.lean={};rt.hopStart=-100;rt.settleHold=false;rt.buildStart=-100;
    }
  }
  // Paint/hit lists already contain the original source. Remove it only from
  // this frame's interactive layout; the transient owns the one silhouette.
  // Completed sources are present in this same frame, so no one-frame blink.
  if(!vehicleImpacts.empty())
    std::erase_if(layoutLocal,[&](const DecorLayoutItem& item){return VehicleSnowmanSuppressed(item.id);});
  previousImpactTrain=train;
  if(train.active && c.settings.extras.train && c.settings.extras.trainKnocksSnowmen)
    KnockBalls(now,{train.x,train.length,train.dir,train.groundY,train.scale});
}

bool Engine::Impl::DrawVehicleSnowmanImpacts(const Overlay& ov,const gfx::DecorFrame& f) {
  bool content=false;
  for (const auto& impact:vehicleImpacts) {
    if (impact.monitor != static_cast<int>(&ov-overlays.data())) continue;
    if (!impact.drawable) continue;

    content=gfx::DrawSnowmanImpact(decorR,f,impact)||content;
  }
  return content;
}

RectI Engine::Impl::SnowmanFootprint(const SnowmanDraw& dr, Vec2 base, bool flying) const {
  const float throwMargin = flying ? 240.f : 0.f;
  if(dr.sm && dr.sm->sculpted()) {
    const auto box=SnowmanBounds(base,dr.height,*dr.sm);
    const float above=base.y-box.top, half=box.right-base.x, slant=std::abs(std::sin(dr.wobble));
    return CanvasObjectBounds(base.x,base.y,half+above*slant+8.f+throwMargin,
                              above+half*slant+8.f+throwMargin,half*slant+8.f);
  }
  const float halfWidth = dr.height * (0.65f + std::abs(std::sin(dr.wobble))) + 8.f;
  return CanvasObjectBounds(base.x, base.y, halfWidth + throwMargin,
                            dr.height * 1.25f + 8.f + throwMargin, dr.height * 0.5f + 8.f);
}

bool Engine::Impl::DrawSnowman(const SnowmanDraw& dr, const RectI& viewport, const gfx::DecorFrame& f) {
  // The draw list is built before the physics tick: a snowman shattered later in
  // that frame is already dead here and must not be painted standing once.
  if (deadSnowmen.count(dr.sm->id) || VehicleSnowmanSuppressed(dr.sm->id)) return false;
  if (!SnowmanFootprint(dr, dr.base, false).intersects(viewport)) return false;
  const auto p = D2D1::Point2F(dr.base.x, dr.base.y);
  if (dr.recovering) {
    const auto growth = SnowmanRegrowthAt(*dr.sm, dr.recoveryProgress, dr.height, f.dpiScale, f.reducedMotion);
    decorR.DrawSnowman(f, *dr.sm, p, dr.height, 1.f, 0.f, false, 99.f, &growth);
  } else {
    gfx::DecorFrame idle=f;
    if(const auto e=snowmanIdleEpoch.find(dr.sm->id);e!=snowmanIdleEpoch.end())idle.time=std::max(0.,f.time-e->second);
    decorR.DrawSnowman(idle, *dr.sm, p, dr.height, dr.build, dr.wobble, c.decorateMode && c.hoverId == dr.sm->id,
                        dr.dress);
  }
  return true;
}

bool Engine::Impl::GrabSnowman(uint32_t id, POINT pt) {
  SnowmanRt& rt = smRt[id];
  for (const auto& dr : snowmenDraw) {
    if (!dr.sm || dr.sm->id != id || dr.recovering || dr.build<.999f || deadSnowmen.count(id) || VehicleSnowmanSuppressed(id)) continue;
    rt.carry.grab(dr.base, Vec2(static_cast<float>(pt.x), static_cast<float>(pt.y)));
    if(opts.diagnostics)Log("snowman hand grab: id=%u source=%s",id,FrostSource(id)?"frost":dr.sm->free?"free":"anchored");
    if(!FrostSource(id))rt.lean.kick(2.6f);  // the click itself rocks this snowman, and only it
    rt.hopStart = -100;
    rt.settleHold = false;
    sculpting = true;
    return true;
  }
  return false;
}

bool Engine::Impl::ReleaseSnowman(Vec2 impulse,std::optional<POINT> releasePoint) {
  bool released = false;
  for (auto& entry : smRt) {
    if (!entry.second.carry.held) continue;
    // DOWN and UP may be delivered in one frame; use the actual release
    // sample, not a stale rendered position (or a cursor already moved on).
    if(releasePoint)DragSnowmanOnDesktop(entry.second.carry,{float(releasePoint->x),float(releasePoint->y)},monitors);
    entry.second.carry.release(impulse);
    released = true;
  }
  if (released) sculpting = false;
  return released;
}

void Engine::Impl::UpdateSnowmanCarry(float dt, std::optional<POINT> cursor) {
  struct Landed {
    uint32_t id;
    WindowInput edge;
    float impact;
    Vec2 pos;  // exact world point of the hit, read before anything is erased
  };
  std::vector<Landed> landings;
  for (auto& [id,rt] : smRt) {
    if(rt.carry.held) {
      if(cursor)DragSnowmanOnDesktop(rt.carry,{float(cursor->x),float(cursor->y)},monitors);
      int monitor=World::MonitorIndexAt(monitors,rt.carry.pos.x,rt.carry.pos.y-1.f);
      if(monitor>=0 && world.monitorPaused(static_cast<size_t>(monitor))) {rt.carry={};sculpting=false;}
      continue;
    }
    if(!rt.carry.flying)continue;
    const int monitor=World::MonitorIndexAt(monitors,rt.carry.pos.x,rt.carry.pos.y-1.f);
    if(monitor>=0 && world.monitorPaused(static_cast<size_t>(monitor)))continue;
    for(int step=0;step<4 && rt.carry.flying;++step) {
      if(const auto hit=AdvanceSnowmanDrop(rt.carry,dt*.25f,inputs,monitors))
        landings.push_back({id,hit->edge,hit->speed,hit->point});
    }
  }
  for (const auto& landing : landings) {
    const auto it = std::find_if(d.snowmen.begin(), d.snowmen.end(),
                                 [&](const SnowmanDecor& sm) { return sm.id == landing.id; });
    if (it == d.snowmen.end()) continue;
    // find, never operator[]: a missing entry must not silently become {0, 0}.
    const auto rtIt = smRt.find(landing.id);
    if (rtIt == smRt.end()) continue;
    const float h = SnowmanHeightPx(it->scale, landing.edge.scale);
    // One tick decides: a hard impact retires the snowman in this very step, a
    // soft one lands it upright. It never spends a tick in a landed pose first.
    const SnowmanLanding outcome = LandFinishedSnowman(*it, h, landing.impact);
    if (outcome.scattered) ShatterSnowman(landing.id, *it, landing.edge, h, landing.impact, landing.pos);
    else LandSnowman(landing.id, rtIt->second, landing.edge, *it, h, landing.impact);
  }
  if (!landings.empty() && notify) PostMessageW(notify, WM_APP_DECOR_UPDATE, 0, 0);
}

void Engine::Impl::LandSnowman(uint32_t id, SnowmanRt& rt, const WindowInput& edge, const SnowmanDecor& sm,
                               float height, float impactSpeed) {
  const float width = static_cast<float>(edge.rect.width());
  const float half=SnowmanEdgeHalfWidth(sm,height,width);
  const float x = clampf(rt.carry.pos.x, static_cast<float>(edge.rect.left) + half,
                         std::max(static_cast<float>(edge.rect.left) + half,
                                  static_cast<float>(edge.rect.right) - half));
  rt.carry.land(Vec2(x, static_cast<float>(edge.rect.top)));
  // Keep drawing at the landed spot until the app saves the new relX, so the
  // snowman never flashes back to its old place for a frame.
  rt.settleHold = true;
  rt.settleAt = world.now();
  rt.settleRel = width > 1.f ? clampf((x - static_cast<float>(edge.rect.left)) / width, 0.f, 1.f) : 0.5f;
  rt.bound=edge.isTaskbar?nullptr:reinterpret_cast<HWND>(static_cast<uintptr_t>(edge.id));
  rt.anchorHwnd=edge.isTaskbar?0:edge.id;
  rt.anchorTaskbar = edge.isTaskbar;
  {
    std::lock_guard<std::mutex> lock(mu);
    SnowmanUpdate up;
    up.id = id;
    up.relX = rt.settleRel;
    up.anchorChanged = true;
    up.anchor.taskbar = edge.isTaskbar;
    up.anchor.hwnd = edge.isTaskbar ? 0 : edge.id;
    up.landed=true;
    const int monitor=World::MonitorIndexAt(monitors,x,float(edge.rect.top)-1.f);
    if(monitor>=0) up.monitor=monitors[static_cast<size_t>(monitor)].id;
    if(!edge.isTaskbar) for(size_t i=0;i<inputs.size();++i) if(inputs[i].id==edge.id) {
      up.anchor.process=inputSrc[i]->process;up.anchor.className=inputSrc[i]->className;up.anchor.title=inputSrc[i]->title;
      break;
    }
    // Advance our private render model in the very same frame; the UI
    // applies this exact change to the persisted roster asynchronously.
    ApplySnowmanUpdate(d,up);
    updates.push_back(up);
  }
  if(opts.diagnostics)Log("snowman hand land: id=%u speed=%.0f dip/s",id,impactSpeed);
  // The snowman presses the drift under its weight and rocks the pile.
  const SnowmanBalls sizes = SnowmanBallSizes(sm, height);
  if (const Surface* s = world.surface(edge.id))
    world.pressPile(edge.id, x - static_cast<float>(s->rect.left), std::max(4.f, sizes.radius[0]));
  rt.lean.kick(std::min(3.5f, impactSpeed * 0.008f));  // only the landed snowman rocks
}

void Engine::Impl::ShatterSnowman(uint32_t id, const SnowmanDecor& sm, const WindowInput& edge, float height,
                                  float impactSpeed, Vec2 impactPos) {
  // Everything is read from the live snowman first; the caller passes the exact
  // hit point, so no lookup after the retire can fall back to the canvas origin.
  const SnowmanBalls sizes = SnowmanBallSizes(sm, height);
  const Vec2 base = impactPos;
  // The crater and the splat use the same speed-driven dent as thrown balls.
  SnowballRollState stamp;
  stamp.surface = edge.id;
  stamp.collectedVolume=sm.collectedSnow;
  stamp.sweptVolume=sm.sweptSnow;
  stamp.radius = std::max(4.f, sizes.radius[0]);
  stamp.localX = base.x - static_cast<float>(edge.rect.left);
  world.breakSnowball(stamp, base, {0.f, impactSpeed*edge.scale}, id * 2654435761u, ballDebris);
  // Dust and clothes are one-way debris: never enter 'balls' or the tower
  // graph. Physics cannot build a replacement snowman from this impact.
  world.puff(base, 26, ScaleAtPoint(static_cast<int>(base.x), static_cast<int>(base.y) - 1));
  // The clothes and parts become physical pieces at the spots they occupied.
  if(opts.diagnostics)Log("snowman hand shatter: id=%u speed=%.0f dip/s",id,impactSpeed);
  auto props = SpawnSnowmanProps(sm, base, height, id * 2654435761u);
  propDebris.insert(propDebris.end(), props.begin(), props.end());
  if (propDebris.size() > 120) propDebris.erase(propDebris.begin(), propDebris.end() - 120);
  SnowmanUpdate up;
  up.id = id;
  up.removed = true;
  {
    std::lock_guard<std::mutex> lock(mu);
    updates.push_back(up);
  }
  // Retire it only now: every position above came from the live snowman.
  smRt.erase(id);
  deadSnowmen.insert(id);
  if (notify) PostMessageW(notify, WM_APP_DECOR_UPDATE, 0, 0);
}

void Engine::Impl::UpdatePropDebris(float dt) {
  if (propDebris.empty()) return;
  for (auto& p : propDebris) {
    // The snow top under the piece: the highest surface holding its x, so a
    // piece lands on the drift instead of sinking through it.
    float floorY = 1e9f;
    for (const auto& w : inputs) {
      if (!w.isTaskbar && !w.holdsSnow) continue;
      if (p.pos.x < static_cast<float>(w.rect.left) || p.pos.x > static_cast<float>(w.rect.right)) continue;
      const Surface* s = world.surface(w.id);
      if (!s || !s->active) continue;
      const float top = World::SurfaceY(*s, p.pos.x);
      if (top >= p.pos.y - 2.f) floorY = std::min(floorY, top);
    }
    for(const auto& m:monitors) if(m.rect.containsF(p.pos.x,std::min(p.pos.y,float(m.rect.bottom-1))))
      floorY=std::min(floorY,float(m.work.bottom));
    if (floorY > 1e8f) floorY = p.pos.y + 4000.f;  // outside every display
    AdvanceSnowmanProp(p, dt, floorY);
  }
  std::erase_if(propDebris, [](const SnowmanProp& p) { return p.life >= p.maxLife; });
}

bool Engine::Impl::DrawPropDebris(const Overlay& ov, const gfx::DecorFrame& f) {
  bool any = false;
  const float l = static_cast<float>(ov.rect.left) - 40.f, t = static_cast<float>(ov.rect.top) - 40.f;
  const float r = static_cast<float>(ov.rect.right) + 40.f, b = static_cast<float>(ov.rect.bottom) + 40.f;
  for (const auto& p : propDebris) {
    if (p.pos.x < l || p.pos.x > r || p.pos.y < t || p.pos.y > b) continue;
    decorR.DrawSnowmanProp(f, p);
    any = true;
  }
  return any;
}

Vec2 Engine::Impl::DrawBallPosition(const Ball& b, double now) const {
  Vec2 offset;
  if (b.hitT0 >= 0) {
    const KnockPose kp = KnockAt(now - b.hitT0, b.hitDir, b.id);
    offset = {kp.dx, kp.dy};
  }
  return BallPos(b) + offset;
}

bool Engine::Impl::DrawBall(const Ball& b, const RectI& viewport, const gfx::DecorFrame& f) {
  const Vec2 p = DrawBallPosition(b, f.time);
  const float extent = b.radius * 1.5f;
  if (b.radius <= 0.5f || !CanvasObjectBounds(p.x, p.y, extent, extent, extent).intersects(viewport)) return false;
  const auto center = D2D1::Point2F(p.x, p.y);
  const auto kind=SculptSnowArtForStack(tower.parent(b.id)!=0,tower.children(b.id)>0);
  // Do not spin the lighting with the ball. Actual rolling/throw physics and
  // velocity tracking remain unchanged. The existing vehicle tumble alone
  // rotates the whole art with its existing KnockPose.
  const float angle=b.hitT0>=0?KnockAt(f.time-b.hitT0,b.hitDir,b.id).rot:0.f;
  decorR.DrawSnowball(f,center,b.radius,kind,angle);
  return true;
}

bool Engine::Impl::DrawSparkle(const Sparkle& sp, const RectI& viewport, double now) {
  const float u = static_cast<float>((now - sp.t0) / sp.dur);
  if (u < 0 || u > 1 || !CanvasObjectBounds(sp.x, sp.y, sp.size, sp.size, sp.size).intersects(viewport)) return false;
  const float a = std::sin(u * kPi);
  const float size = sp.size * (0.6f + 0.4f * a);
  auto* br = brush(CurTheme().sparkle, 0.9f * a);
  const auto p = D2D1::Point2F(sp.x, sp.y);
  dc->FillEllipse(D2D1::Ellipse(p, size * 0.18f, size), br);
  dc->FillEllipse(D2D1::Ellipse(p, size, size * 0.18f), br);
  return true;
}

void Engine::Impl::DestroyCanvases() {
  canvases.clear();
  if (tracker) tracker->Canvases().Clear();
}

void Engine::Impl::CollectCanvasObjects(const WindowInput& window, double now, CanvasPaint& paint) {
  const Vec2 origin(static_cast<float>(window.rect.left), static_cast<float>(window.rect.top));
  const auto* surface = world.surface(window.id);
  if (surface && surface->active) {
    for (size_t i = 0; i < balls.size(); ++i) {
      const Ball& b = balls[i];
      if (BallCanvasHost(b) != window.id || b.radius <= 0.5f) continue;
      Vec2 p = RestingBallOffset(b, *surface);
      if (b.hitT0 >= 0) {
        const KnockPose kp = KnockAt(now - b.hitT0, b.hitDir, b.id);
        p = p + Vec2(kp.dx, kp.dy);
      }
      const float extent = std::ceil(b.radius * 1.5f);
      paint.bounds = UnionCanvasBounds(paint.bounds, CanvasObjectBounds(p.x, p.y, extent, extent, extent));
      const auto kind=SculptSnowArtForStack(tower.parent(b.id)!=0,tower.children(b.id)>0);
      // Include the role/tier in the paint key, so a stationary ball changing
      // from loose to stacked invalidates the cached canvas.
      paint.objects.push_back({CanvasObject::Kind::Ball, i, b.id, p, b.radius,
                               float(kind),float(tower.tier(b.id)),b.hitT0<0?-1.0:now-b.hitT0});
    }
  }
  std::stable_sort(paint.objects.begin(),paint.objects.end(),[](const auto& a,const auto& b){return a.b<b.b;});
  // A glint belongs to its drift and never creates an empty canvas by itself.
  if (paint.bounds.empty()) return;
  for (size_t i = 0; i < world.sparkles().size(); ++i) {
    const Sparkle& sp = world.sparkles()[i];
    if (sp.surface != window.id) continue;
    const Vec2 p(sp.localX, sp.y - origin.y);
    paint.bounds = UnionCanvasBounds(paint.bounds, CanvasObjectBounds(p.x, p.y, sp.size, sp.size, sp.size));
    paint.objects.push_back({CanvasObject::Kind::Sparkle, i, 0, p, sp.size, 0.f, 0.f, now - sp.t0});
  }
}

bool Engine::Impl::PaintCanvas(LocalCanvas& canvas, const CanvasPaint& paint, const WindowInput& window,
                               const Surface* surface, bool newPixels, double now) {
  RECT update{0, 0, std::max(paint.bounds.width(), canvas.paint.bounds.width()),
                    std::max(paint.bounds.height(), canvas.paint.bounds.height())};
  POINT offset{};
  ComPtr<IDXGISurface> dxgiSurface;
  HRESULT hr = canvas.pixels->BeginDraw(newPixels ? nullptr : &update, __uuidof(IDXGISurface),
                                      reinterpret_cast<void**>(dxgiSurface.GetAddressOf()), &offset);
  if (FAILED(hr)) {
    deviceLost = hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET;
    return false;
  }
  if (newPixels) {
    update.right = canvas.capacity.width();
    update.bottom = canvas.capacity.height();
  }
  const auto bp = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
  ComPtr<ID2D1Bitmap1> bitmap;
  hr = dc->CreateBitmapFromDxgiSurface(dxgiSurface.Get(), &bp, &bitmap);
  if (SUCCEEDED(hr)) {
    const RectI viewport = CanvasScreenBounds(window.rect, paint.bounds);
    const auto base = D2D1::Matrix3x2F::Translation(static_cast<float>(offset.x - viewport.left),
                                                   static_cast<float>(offset.y - viewport.top));
    dc->SetTarget(bitmap.Get());
    dc->BeginDraw();
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    // BeginDraw can return a shared atlas. Clear only the allocated update rectangle.
    dc->PushAxisAlignedClip(D2D1::RectF(static_cast<float>(offset.x), static_cast<float>(offset.y),
                                      static_cast<float>(offset.x + update.right), static_cast<float>(offset.y + update.bottom)),
                            D2D1_ANTIALIAS_MODE_ALIASED);
    dc->Clear(D2D1::ColorF(0.f, 0.f, 0.f, 0.f));
    dc->PopAxisAlignedClip();
    dc->PushAxisAlignedClip(D2D1::RectF(static_cast<float>(offset.x), static_cast<float>(offset.y),
                                      static_cast<float>(offset.x + paint.bounds.width()),
                                      static_cast<float>(offset.y + paint.bounds.height())),
                            D2D1_ANTIALIAS_MODE_ALIASED);
    dc->SetTransform(base);
    if (paint.opacity < 1.f)
      dc->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                          D2D1::IdentityMatrix(), paint.opacity), nullptr);
    if (surface && paint.pileBuiltAt >= 0) DrawPile(*surface, window.rect, viewport, base);
    const auto f = DecorFrame(window.scale, now);
    for (const auto& object : paint.objects) {
      switch (object.kind) {
        case CanvasObject::Kind::Ball: DrawBall(balls[object.index], viewport, f); break;
        case CanvasObject::Kind::Sparkle: DrawSparkle(world.sparkles()[object.index], viewport, now); break;
      }
    }
    if (!paint.outline.empty()) DrawHarnessOutline(window.rect);
    if (paint.opacity < 1.f) dc->PopLayer();
    dc->PopAxisAlignedClip();
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    hr = dc->EndDraw();
    dc->SetTarget(nullptr);
  }
  bitmap.Reset();
  dxgiSurface.Reset();
  const HRESULT end = canvas.pixels->EndDraw();
  deviceLost = hr == static_cast<HRESULT>(D2DERR_RECREATE_TARGET) || hr == DXGI_ERROR_DEVICE_REMOVED ||
               hr == DXGI_ERROR_DEVICE_RESET || end == DXGI_ERROR_DEVICE_REMOVED || end == DXGI_ERROR_DEVICE_RESET;
  return SUCCEEDED(hr) && SUCCEEDED(end);
}

bool Engine::Impl::RenderCanvases(const FrameTiming& ft) {
  if (!tracker || !dcomp || visibleCanvasMonitors.empty()) return false;
  auto& windows = tracker->Canvases();
  struct PendingPaint { HWND host; LocalCanvas* canvas; CanvasPaint paint; };
  std::vector<PendingPaint> changed;
  for (size_t i = 0; i < inputs.size() && !deviceLost; ++i) {
    const WindowInput& w = inputs[i];
    if (w.isTaskbar) continue;
    const auto& tracked = *inputSrc[i];
    const Surface* s = world.surface(w.id);
    CanvasPaint paint;
    paint.scale = w.scale;
    paint.theme = CurTheme().id;
    paint.night = c.settings.extras.dayNightTint ? c.night : 0.f;
    paint.reducedMotion = c.reducedMotion;
    for (const auto& ov : overlays) {
      if (ov.shown && ov.rect.contains(w.rect.left + w.rect.width() / 2, w.rect.top) && ov.fadeStart > 0) {
        paint.opacity = clampf(static_cast<float>((ft.sample - ov.fadeStart) / kFadeIn), 0.f, 1.f);
        break;
      }
    }
    if (opts.harness) {
      if (tracked.className != "SnowHarnessTarget") continue;
      paint.outline = {0, 0, w.rect.width(), w.rect.height()};
      paint.bounds = {-1, -1, w.rect.width() + 1, w.rect.height() + 1};
    } else {
      if (s && s->active) {
        if (const auto* g = PreparePileGeom(*s)) {
          paint.pileBuiltAt = g->builtAt;
          paint.pileWidth = s->resizing ? static_cast<float>(w.rect.width()) : s->pile.width();
          paint.bounds = {0, -static_cast<int>(std::ceil(g->peak + 2 * s->scale)), w.rect.width(),
                          static_cast<int>(std::ceil(s->cornerRadius + 2 * s->scale))};
        }
      }
      CollectCanvasObjects(w, ft.target, paint);
      if (paint.pileBuiltAt >= 0 && std::none_of(paint.objects.begin(), paint.objects.end(), [](const CanvasObject& o) {
            return o.kind != CanvasObject::Kind::Sparkle;
          })) {
        paint.pileFrameWidth = w.rect.width();
        paint.bounds.left = 0;
        paint.bounds.right = w.rect.width();
      }
      if (paint.bounds.empty()) continue;
    }
    auto& canvas = canvases[tracked.hwnd];
    const HWND hwnd = windows.Request(tracked.hwnd, tracked.pid);
    if (canvas.hwnd != hwnd) {
      canvas = LocalCanvas{};
      canvas.hwnd = hwnd;
    }
    canvas.seenFrame = frameNo;
    if (!hwnd) continue;
    if (telemetry && !canvas.paint.bounds.empty()) {
      if (const auto native = ReadWindowRect(hwnd)) {
        const RectI drawn = native->offset(-canvas.paint.bounds.left, -canvas.paint.bounds.top);
        drawTrace.push_back({tracked.hwnd, ft.sample, w.rect, drawn, motion[tracked.hwnd].velocity()});
      }
    }
    if (canvas.paint == paint) continue;
    if (!canvas.target) {
      if (FAILED(dcomp->CreateTargetForHwnd(hwnd, TRUE, &canvas.target))) continue;
    }
    if (!canvas.visual) {
      if (FAILED(dcomp->CreateVisual(&canvas.visual))) continue;
      if (FAILED(canvas.target->SetRoot(canvas.visual.Get()))) {
        canvas.visual.Reset();
        continue;
      }
    }
    const int width = paint.bounds.width(), height = paint.bounds.height();
    const bool newPixels = !canvas.pixels || width > canvas.capacity.width() || height > canvas.capacity.height() ||
                           width * 2 + 128 < canvas.capacity.width() || height * 2 + 128 < canvas.capacity.height();
    if (newPixels) {
      const auto bucket = [](int v) { return ((v + 63) / 64) * 64; };
      ComPtr<IDCompositionSurface> pixels;
      if (FAILED(dcomp->CreateSurface(bucket(width), bucket(height), DXGI_FORMAT_B8G8R8A8_UNORM,
                                     DXGI_ALPHA_MODE_PREMULTIPLIED, &pixels))) continue;
      canvas.pixels = std::move(pixels);
      canvas.capacity = {0, 0, bucket(width), bucket(height)};
    }
    if (!PaintCanvas(canvas, paint, w, s, newPixels, ft.target) ||
        (newPixels && FAILED(canvas.visual->SetContent(canvas.pixels.Get())))) {
      // Reinitialize the entire surface on retry after a failed first draw.
      if (newPixels) canvas.pixels.Reset();
      continue;
    }
    changed.push_back({tracked.hwnd, &canvas, std::move(paint)});
  }
  for (auto it = canvases.begin(); it != canvases.end();) {
    if (it->second.seenFrame == frameNo) {
      ++it;
    } else {
      windows.Remove(it->first);
      it = canvases.erase(it);
    }
  }
  if (changed.empty() || deviceLost) return false;
  const HRESULT hr = dcomp->Commit();
  if (FAILED(hr)) {
    Log("engine: canvas composition commit failed 0x%08lx", static_cast<unsigned long>(hr));
    deviceLost = true;
    return false;
  }
  for (auto& [host, canvas, paint] : changed) {
    windows.Publish(host, canvas->hwnd, paint.bounds, paint.pileFrameWidth);
    canvas->paint = std::move(paint);
  }
  if (shared) InterlockedAdd64(&shared->canvasUpdates, static_cast<int64_t>(changed.size()));
  return true;
}

bool Engine::Impl::DrawSnowplow(const Snowplow& p, const RectI& viewport) {
  if (!p.active) return false;
  const RectI bounds(static_cast<int>(p.x - 76.f * p.scale), static_cast<int>(p.y - 50.f * p.scale),
                     static_cast<int>(p.x + 76.f * p.scale), static_cast<int>(p.y + 2.f * p.scale));
  if (!bounds.intersects(viewport)) return false;

  gfx::TransformScope tf(dc.Get());
  const D2D1_MATRIX_3X2_F local{p.direction * p.scale, 0, 0, p.scale, p.x, p.y};
  tf.set(local);
  const auto rect = [&](float l, float t, float r, float b, float rounding, UINT32 rgb, float a = 1.f) {
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(l, t, r, b), rounding, rounding),
                             brush(D2D1::ColorF(rgb, a)));
  };
  const auto ellipse = [&](float x, float y, float rx, float ry, UINT32 rgb, float a = 1.f) {
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), rx, ry), brush(D2D1::ColorF(rgb, a)));
  };
  const auto line = [&](float x, float y, float xx, float yy, UINT32 rgb, float width) {
    dc->DrawLine(D2D1::Point2F(x, y), D2D1::Point2F(xx, yy), brush(D2D1::ColorF(rgb)), width);
  };

  // Draw a soft-edged widening beam as a few translucent overlapping strokes.
  if (!c.reducedMotion) {
    auto* glow = brush(D2D1::ColorF(0xFFEAB1, 0.07f));
    for (int i = 0; i < 7; ++i) {
      const float y = (i - 2.f) * 3.f;
      dc->DrawLine(D2D1::Point2F(22, -18), D2D1::Point2F(66.f - std::fabs(y), -13.f + y), glow, 3.8f);
    }
    const float smoke = std::fmod(p.lightTime, 2.6f);
    for (int i = 0; i < 3; ++i) {
      const float age = smoke - i * 0.14f;
      if (age > 0 && age < 0.96f)
        ellipse(-22.f - 16.f * age, -29.f - 12.f * age, 2.6f + 4.f * age, 2.f + 3.f * age,
                0xA1AAB2, 0.32f * (1.f - age / 0.96f));
    }
  }

  rect(-24, -28, -21, -14, 1, 0x43434C);
  rect(-25, -28, -20, -26, 1, 0x696A73);
  rect(-18, -30, 5, -11, 3, 0x75320F);
  rect(-17, -29, 4, -12, 3, 0xFF9C24);
  rect(-13, -26, 1, -17, 1, 0x233D52);
  line(-11, -19, -5, -24, 0x9BC6CF, 1.1f);
  rect(-30, -19, 24, -5, 3, 0x49311C);
  rect(-29, -19, 23, -8, 3, 0xEF7718);
  rect(-28, -18, 22, -15, 1, 0xFFC750);
  rect(13, -14, 20, -11, 1, 0x775338);
  rect(21, -19, 25, -15, 1, 0xFFF5C1);
  const bool flash = c.reducedMotion || std::fmod(p.lightTime, 0.75f) < 0.22f;
  if (flash) ellipse(-7, -33, 7, 4, 0xFFAD38, 0.29f);
  rect(-10, -34, -4, -30, 1, flash ? 0xFFCC55 : 0xCB6418);

  for (float x : {-18.f, 14.f}) {
    ellipse(x, -7, 7, 7, 0x20242C);
    ellipse(x, -7, 4.8f, 4.8f, 0x5F6773);
    for (int i = 0; i < 4; ++i) {
      const float angle = p.wheelPhase + 1.5707963f * i;
      line(x, -7, x + 3.8f * std::cos(angle), -7.f + 3.8f * std::sin(angle), 0xB6BFCA, 1.f);
    }
    ellipse(x, -7, 1.5f, 1.5f, 0xE8ECF0);
  }

  line(21, -10, 28, -6, 0x423E3C, 3.4f);
  // Rounded, scooped blade. Slight edge highlights make the curvature legible.
  ellipse(29, -8, 5, 8, 0x544C42);
  ellipse(30, -8.5f, 3.6f, 7.3f, 0xA5ACB2);
  ellipse(31, -8.5f, 2, 6.2f, 0xF1B247);
  rect(26, -2, 34, 0, 1, 0xDAE7EF);
  return true;
}

bool Engine::Impl::RenderOverlay(Overlay& ov, const FrameTiming& ft) {
  if (!ov.bitmap) return false;
  dc->SetTarget(ov.bitmap.Get());
  dc->BeginDraw();
  // Never inherit a pile translation/scale or a blend/layer state from the
  // previous frame; a leaked transform is especially visible after fullscreen.
  dc->SetTransform(D2D1::Matrix3x2F::Identity());
  dc->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
  D2D1_MATRIX_3X2_F base =
      D2D1::Matrix3x2F::Translation(-static_cast<float>(ov.rect.left), -static_cast<float>(ov.rect.top));
  dc->SetTransform(base);
  bool content = false;
  // After a pause (fullscreen app closed, snow switched back on) the content
  // fades in instead of popping up.
  bool fading = false;
  if (ov.fadeStart > 0) {
    double u = (Now() - ov.fadeStart) / kFadeIn;
    if (u >= 1.0) {
      ov.fadeStart = 0;
    } else {
      fading = true;
      dc->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                           D2D1::IdentityMatrix(), static_cast<float>(std::max(0.0, u)), nullptr,
                                           D2D1_LAYER_OPTIONS1_NONE),
                    nullptr);
      content = true;  // the opacity changes every frame
    }
  }
  if (!opts.harness) {
    const auto f = DecorFrame(ov.scale, ft.target);
    double now = ft.target;
    // Paint the taskbar drift and snowplow on the desktop layer, before any
    // placed decorations. App windows and tray menus still occlude this layer.
    for (const WindowInput& w : inputs) {
      if (!w.isTaskbar) continue;
      auto drawTaskbar = [&]() {
        if (const Surface* s = world.surface(w.id)) {
          if (s->active && DrawPile(*s, s->rect, ov.rect, base)) content = true;
          if (s->snowplow.active && w.rect.left < ov.rect.right && w.rect.right > ov.rect.left) {
            // The rig enters/exits at this taskbar's edge, never across a
            // neighboring display with a different taskbar.
            dc->PushAxisAlignedClip(D2D1::RectF(static_cast<float>(w.rect.left), static_cast<float>(ov.rect.top),
                                              static_cast<float>(w.rect.right), static_cast<float>(ov.rect.bottom)),
                                    D2D1_ANTIALIAS_MODE_ALIASED);
            if (DrawSnowplow(s->snowplow, ov.rect)) content = true;
            dc->PopAxisAlignedClip();
          }
        }
      };
      if (menuRects.empty()) {
        drawTaskbar();
        continue;
      }
      const auto visible = SubtractCanvasOcclusion(ov.rect, menuRects);
      for (const auto& band : visible) {
        dc->PushAxisAlignedClip(D2D1::RectF(static_cast<float>(band.left), static_cast<float>(band.top),
                                          static_cast<float>(band.right), static_cast<float>(band.bottom)),
                                D2D1_ANTIALIAS_MODE_ALIASED);
        drawTaskbar();
        dc->PopAxisAlignedClip();
      }
    }
    // Desktop level: trees and snowmen without a window.
    for (const auto& t : d.trees) {
      for (const auto& it : layoutLocal) {
        if (!it.tree || it.id != t.id) continue;
        RectI box(static_cast<int>(it.left) - 30, static_cast<int>(it.top) - 30, static_cast<int>(it.right) + 30,
                  static_cast<int>(it.bottom) + 30);
        if (!box.intersects(ov.rect)) continue;
        TreeDecor td = t;
        auto g = treeGrow.find(t.id);
        td.grow = g == treeGrow.end() || g->second < 0 ? 1.f : clampf(static_cast<float>((now - g->second) / 1.5), 0.f, 1.f);
        // Tree artwork (including custom attachments) is owned by DecorRenderer.
        // Do not draw an external legacy tree body behind it.
        decorR.DrawTree(f, td, D2D1::Point2F(it.baseX, it.baseY), it.height, c.decorateMode && c.hoverId == t.id);
        content = true;
      }
    }
    // Free-standing decorations live on the desktop level, above trees? No:
    // drawn after the tree loop so they overlap trees when placed on top.
    for (const auto& fd : d.free) {
      for (const auto& it : layoutLocal) {
        if (it.cls != 2 || !it.visible || it.id != fd.id) continue;
        if (!ov.rect.containsF(it.baseX, it.baseY)) continue;
        if (IsFrostSlot(fd.frostSlot)) {
          dc->PushAxisAlignedClip(D2D1::RectF(float(ov.work.left),float(ov.work.top),float(ov.work.right),float(ov.work.bottom)),D2D1_ANTIALIAS_MODE_ALIASED);
          double epoch=frostEpoch;
          if(kFrostLayout[fd.frostSlot].art==FrostArt::Snowman) {
            if(const auto e=snowmanIdleEpoch.find(fd.id);e!=snowmanIdleEpoch.end())epoch=e->second;
          }
          if(IsFrostSnowman(fd)) {
            const auto itDraw=std::find_if(snowmenDraw.begin(),snowmenDraw.end(),[&](const auto& dr){return dr.sm->id==fd.id;});
            if(itDraw!=snowmenDraw.end())
              decorR.frost.draw(FrostArt::Snowman,std::max(0.,now-epoch),f.reducedMotion,it.baseX,it.baseY,
                                 SnowmanFrostScale(itDraw->height),0,false,false,fd.color);
            if(c.decorateMode && c.hoverId==fd.id)
              dc->DrawRectangle(D2D1::RectF(it.left,it.top,it.right,it.bottom),brush(D2D1::ColorF(0x8cd9ff,.8f)),ov.scale);
          } else decorR.frost.piece(fd,ov.work,ov.scale,std::max(0.,now-epoch),f.reducedMotion,c.decorateMode && c.hoverId==fd.id);
          dc->PopAxisAlignedClip();content=true;continue;
        }
        decorR.DrawFreeDecor(f, fd, D2D1::Point2F(it.baseX, it.baseY), it.height,
                             c.decorateMode && c.hoverId == fd.id);
        content = true;
      }
    }
    // Window-anchored snowmen still use the host edge for physics and placement.
    // Paint them here too: a native pile canvas sits above its own HWND and
    // would put the snowman over apps below that host in the z-order.
    for (const auto& dr : snowmenDraw) if(!FrostSource(dr.sm->id)) content = DrawSnowman(dr, ov.rect, f) || content;
    // The async UI handoff must never produce an empty frame between the
    // stack and its newly persisted snowman. Pending models are paint-only.
    for(const auto& pending:pendingSculpts.poses()) {
      const auto* support=world.surface(pending.surface);
      if(!support||!support->active)continue;
      const Vec2 base=pending.localBase+Vec2(float(support->rect.left),float(support->rect.top));
      const float h=SnowmanHeightPx(pending.figure.scale,support->scale);
      SnowmanDraw dr;dr.sm=&pending.figure;dr.base=base;dr.height=h;
      if(!SnowmanFootprint(dr,base,false).intersects(ov.rect))continue;
      decorR.DrawSnowman(f,pending.figure,D2D1::Point2F(base.x,base.y),h,0,0,false,0);
      content=true;
    }
    // Stack from bottom to top on every paint route. Vector order reflects
    // creation order, not necessarily which sphere supports its neighbour.
    struct BallPaintRef { const Ball* ball; uint64_t host; int tier; };
    std::vector<BallPaintRef> ordered;
    ordered.reserve(balls.size());
    for(const auto& b:balls)ordered.push_back({&b,BallCanvasHost(b),tower.tier(b.id)});
    std::stable_sort(ordered.begin(),ordered.end(),[](const auto& a,const auto& b){return a.tier<b.tier;});
    auto drawBalls=[&](uint64_t host) {
      for(const auto& ball:ordered)if(ball.host==host)content=DrawBall(*ball.ball,ov.rect,f)||content;
    };
    for (const auto& w : inputs) {
      if (!w.isTaskbar) continue;
      const auto drawTaskbarDecor = [&]() {
        drawBalls(w.id);
      };
      if (menuRects.empty()) drawTaskbarDecor();
      else for (const auto& band : SubtractCanvasOcclusion(ov.rect, menuRects)) {
        dc->PushAxisAlignedClip(D2D1::RectF(static_cast<float>(band.left), static_cast<float>(band.top),
                                          static_cast<float>(band.right), static_cast<float>(band.bottom)),
                                D2D1_ANTIALIAS_MODE_ALIASED);
        drawTaskbarDecor();
        dc->PopAxisAlignedClip();
      }
      if (content && w.rect.intersects(ov.rect)) ClearWindowRect(w.rect, w.cornerRadius);
      for (const auto& sp : world.sparkles())
        if (sp.surface == w.id) content = DrawSparkle(sp, ov.rect, now) || content;
    }
    if (DrawParticles(ov)) content = true;
    if (DrawPropDebris(ov, f)) content = true;
    if (DrawVehicleSnowmanImpacts(ov, f)) content = true;
    int idx = static_cast<int>(&ov - overlays.data());
    const bool crewHere = c.settings.extras.train && railCrew.visible() && railCrew.monitor() == idx;
    const auto& tr = actors.train();
    const bool trainHere = tr.active && tr.monitor == idx;
    if (crewHere || trainHere) {
      const auto& mon=monitors[static_cast<size_t>(idx)];
      const auto route=PlaceRailway(mon.railWork.value_or(ov.work.intersect(ov.rect)),
                                   mon.scale, trainHere ? tr.length : railCrew.length(), mon.railBottomBar);
      // The scene rides inside the top margin of the actual bottom taskbar.
      // Measured inset native controls are additionally protected wherever
      // they intrude on that lane; never clear or mask the desktop itself.
      for (const RectI& clip : RailwayVisibleRects(route,ov.railControls)) {
        dc->PushAxisAlignedClip(D2D1::RectF(float(clip.left), float(clip.top),
                                           float(clip.right), float(clip.bottom)),
                                D2D1_ANTIALIAS_MODE_ALIASED);
        if (crewHere) content = railArt.draw(dc.Get(), railCrew, ov.rect, route, c.reducedMotion) || content;
        if (trainHere) {
          if (sprites.train)
            DrawSprite(sprites.train.Get(), tr.x - tr.dir * tr.length * 0.5f, tr.groundY, 90.f * tr.scale, tr.dir < 0,
                       0.f, 1.f);
          else
            decorR.DrawTrain(f, tr);
          content = true;
        }
        dc->PopAxisAlignedClip();
      }
    }
    if (actors.yeti().active && actors.yeti().monitor == idx) {
      const YetiState& y = actors.yeti();
      decorR.DrawYeti(f, y);
      content = true;
    }
    if (actors.santa().active && actors.santa().monitor == idx) {
      const SantaState& s = actors.santa();
      decorR.DrawSanta(f, s);
      content = true;
    }
    drawBalls(0);
    auto drawDebris = [&](std::span<const BallDebris> particles, RectI clip) {
#ifdef SNOW_HAS_SPRITE_BATCH
      sprRects.clear();
      sprColors.clear();
#endif
      for (const auto& d : particles) {
        if (!d.kind || !CanvasObjectBounds(d.x, d.y, d.r, d.r, d.r).intersects(clip)) continue;
        const auto center = D2D1::Point2F(d.x, d.y);
        content = true;
#ifdef SNOW_HAS_SPRITE_BATCH
        if (batch && dc3 && flakeBmp) {
          sprRects.push_back(D2D1::RectF(d.x - d.r, d.y - d.r, d.x + d.r, d.y + d.r));
          sprColors.push_back(D2D1::ColorF(d.tint, d.alpha));
          continue;
        }
#endif
        decorR.DrawSnowGrain(f, center, d.r, d.tint, d.alpha);
      }
#ifdef SNOW_HAS_SPRITE_BATCH
      if (!sprRects.empty()) {
        const auto aa = dc->GetAntialiasMode();
        dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
        batch->Clear();
        batch->AddSprites(static_cast<UINT32>(sprRects.size()), sprRects.data(), nullptr, sprColors.data(), nullptr,
                          sizeof(D2D1_RECT_F), 0, sizeof(D2D1_COLOR_F), 0);
        dc3->DrawSpriteBatch(batch.Get(), flakeBmp.Get(), D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,
                             D2D1_SPRITE_OPTIONS_NONE);
        dc->SetAntialiasMode(aa);
      }
#endif
      for (const auto& d : particles) {
        if (d.kind || !CanvasObjectBounds(d.x, d.y, d.r * 2, d.r * 2, d.r * 2).intersects(clip)) continue;
        decorR.DrawSnowChunk(f, D2D1::Point2F(d.x, d.y), d.r, d.rot, d.tint, d.alpha);
        content = true;
      }
    };
    // All destruction effects (including impacts annotated with a physics host)
    // belong below app bodies. No draw following the mask may paint world objects.
    drawDebris(ballDebris, ov.rect);
    dc->SetTransform(base);
    // The main editor toolbar/help is desktop content, never foreground UI.
    // Clear the same live window pixels that the native catcher leaves open.
    if(c.decorateMode && DrawDesktopPalette(ov))content=true;
    gfx::ClearWindowBodies(dc.Get(), brush(D2D1::ColorF(0.f,0.f,0.f,0.f)), ov.rect, sceneMask);
    for (const auto& r : menuRects)
      if (r.intersects(ov.rect)) ClearWindowRect(r, 0.f);
    if (c.decorateMode && DrawDecorateUi(ov)) content = true;
  }
  if ((c.settings.debugOverlay || opts.debug) && !opts.harness && DrawDebug(ov, ft)) content = true;
  if (fading) dc->PopLayer();
  dc->SetTransform(D2D1::Matrix3x2F::Identity());
  HRESULT hr = dc->EndDraw();
  dc->SetTarget(nullptr);
  if (hr == static_cast<HRESULT>(D2DERR_RECREATE_TARGET)) {
    deviceLost = true;
    return false;
  }
  if (!content && !ov.hadContent) return false;  // nothing changed on screen: skip the present
  ov.hadContent = content;
  // Always sync interval 0: DWM composes this swap chain, so it can't tear, and
  // Pace() already times the frame. With interval 1 the frame-latency release
  // came one refresh after the frame's target, halving the frame rate (CI telemetry).
  // Single sync source: Pace() already waited on the frame-latency waitable, so
  // Present(0,0) never double-waits VSync (that trap halved the rate to 30).
  // While a window is being resized, never block on DWM at all.
  if (windowResizing_) {
    hr = ov.swap->Present(0, DXGI_PRESENT_DO_NOT_WAIT);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) hr = ov.swap->Present(0, 0);
  } else {
    hr = ov.swap->Present(0, 0);
  }
  if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
    Log("engine: device lost on present (0x%08lx)", static_cast<unsigned long>(hr));
    deviceLost = true;
    return false;
  }
  return true;
}


// ---------------------------------------------------------------- snowballs

void Engine::Impl::QueueSnowballClick(SnowballClick click) {
  {
    std::lock_guard<std::mutex> lock(clickMutex);
    clicks.push_back(std::move(click));
  }
  SetEvent(wake);
}

LRESULT CALLBACK Engine::Impl::MouseHookProc(int code, WPARAM w, LPARAM l) {
  auto* self = hookOwner;
  if (code < 0 || !self) return CallNextHookEx(nullptr, code, w, l);
  const auto* ms = reinterpret_cast<const MSLLHOOKSTRUCT*>(l);
  const Vec2 point(static_cast<float>(ms->pt.x), static_cast<float>(ms->pt.y));
  if (w == WM_MOUSEMOVE && self->swallowHookUp) self->history.sample(point, ms->time);
  if (w == WM_LBUTTONDOWN) {
    SetHookLeftButton(true);
    SnowballClick click{WM_LBUTTONDOWN, ms->pt};
    self->swallowHookUp = self->CanCaptureSnowballPress(ms->pt, click);
    if (self->swallowHookUp) {
      self->history.start(point, ms->time);
      self->mouseButton.capture(ms->time);
      self->QueueSnowballClick(click);
      return 1;
    }
  } else if (w == WM_LBUTTONUP) {
    SetHookLeftButton(false);
    if (self->mouseButton.release(ms->time)) {
      self->history.sample(point, ms->time);
      SnowballClick up{WM_LBUTTONUP, ms->pt};
      up.impulse = self->history.velocity(ms->time);
      self->QueueSnowballClick(up);
    }
    if (std::exchange(self->swallowHookUp, false)) return 1;
  }
  return CallNextHookEx(nullptr, code, w, l);
}

DWORD WINAPI Engine::Impl::HookThreadMain(LPVOID self) {
  auto* impl = static_cast<Impl*>(self);
  impl->mouseThreadId = GetCurrentThreadId();
  const HINSTANCE instance = GetModuleHandleW(nullptr);
  // Raw Input supplies an independent physical release if the low-level hook
  // misses UP. Async key state cannot see a DOWN swallowed by that hook.
  HWND input = CreateWindowExW(0, impl->className.c_str(), L"", 0, 0, 0, 0, 0,
                               HWND_MESSAGE, nullptr, instance, nullptr);
  RAWINPUTDEVICE mouseDevice{0x01, 0x02, RIDEV_INPUTSINK, input};
  const bool rawRegistered = input && RegisterRawInputDevices(&mouseDevice, 1, sizeof mouseDevice);
  if (!rawRegistered) Log("engine: snowball raw mouse registration failed (%lu)", GetLastError());
  impl->mouseHook = SetWindowsHookExW(WH_MOUSE_LL, &Impl::MouseHookProc, instance, 0);
  if (!impl->mouseHook) Log("engine: snowball mouse hook failed (%lu)", GetLastError());
  MSG msg{};
  PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
  if (impl->mouseReady) SetEvent(impl->mouseReady);
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    if (msg.hwnd == input && msg.message == WM_INPUT) {
      RAWINPUT data{};
      UINT size = sizeof data;
      if (GetRawInputData(reinterpret_cast<HRAWINPUT>(msg.lParam), RID_INPUT, &data, &size,
                          sizeof(RAWINPUTHEADER)) != UINT(-1) &&
          data.header.dwType == RIM_TYPEMOUSE && (data.data.mouse.usButtonFlags & RI_MOUSE_LEFT_BUTTON_UP) &&
          impl->mouseButton.release(msg.time)) {
        SetHookLeftButton(false);
        POINT point{};
        const bool valid = GetCursorPos(&point) != FALSE;
        SnowballClick up{WM_LBUTTONUP, valid ? std::optional<POINT>(point) : std::nullopt};
        if (valid) impl->history.sample({static_cast<float>(point.x), static_cast<float>(point.y)}, msg.time);
        up.impulse = impl->history.velocity(msg.time);
        impl->QueueSnowballClick(up);
      }
    }
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  if (impl->mouseHook) {
    UnhookWindowsHookEx(impl->mouseHook);
    impl->mouseHook = nullptr;
  }
  if (rawRegistered) {
    mouseDevice.dwFlags = RIDEV_REMOVE;
    mouseDevice.hwndTarget = nullptr;
    RegisterRawInputDevices(&mouseDevice, 1, sizeof mouseDevice);
  }
  if (input) DestroyWindow(input);
  SetHookLeftButton(false);
  return 0;
}

void Engine::Impl::ScanPopupMenus(double now) {
  if (now - menuScanAt < 0.12) return;  // cheap: a few times per second at most
  menuScanAt = now;
  menuRects.clear();
  struct Ctx {
    std::vector<RectI>* out;
  } ctx{&menuRects};
  EnumWindows(
      [](HWND h, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lp);
        if (!IsWindowVisible(h)) return TRUE;
        wchar_t cls[32] = L"";
        if (!GetClassNameW(h, cls, 32)) return TRUE;
        if (std::wcscmp(cls, L"#32768") != 0) return TRUE;  // MENU class
        RECT r;
        if (!GetWindowRect(h, &r)) return TRUE;
        c->out->push_back(RectI(r.left, r.top, r.right, r.bottom));
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&ctx));
}

namespace {

bool IsAbove(HWND candidate, HWND lower) {
  // The z-order can change during the walk, so bound the number of HWND reads.
  for (int i = 0; lower && i < 2048; ++i) {
    lower = GetWindow(lower, GW_HWNDPREV);
    if (lower == candidate) return true;
  }
  return false;
}

}  // namespace

void Engine::Impl::PublishSnowballHits() {
  if (opts.harness || c.decorateMode || c.paused) {
    snowballHits.store(nullptr);
    return;
  }
  auto hits = std::make_shared<SnowballHitSnapshot>();
  hits->visibleMonitors = visibleCanvasMonitors;
  hits->menus=menuRects;hits->bodies=sceneMask;
  for(const auto& w:inputs)if(w.isTaskbar)hits->taskbars.push_back(w.rect);
  for (const Surface* s : world.drawOrder()) {
    if (!s->isTaskbar) continue;
    if (c.settings.extras.snowballs && s->pile.peak() >= 2.f)
      hits->edges.push_back({s->rect, s->pile.width(), s->pile.step(), s->pile.heights()});
  }
  for (const auto& b : balls) {
    if(!c.settings.extras.snowballs)break;
    const uint64_t host = BallCanvasHost(b);
    const auto* support = world.surface(host);
    if (!host || (support && support->isTaskbar))
      hits->balls.push_back({b.id, DrawBallPosition(b, world.now()), b.radius, host});
  }
  // The packed preset is painted in the free-decoration pass, below the
  // ordinary snowmen; hit order must mirror the two draw passes.
  for(bool preset:{true,false}) for (const auto& dr : snowmenDraw) {
    if (!dr.sm || (FrostSource(dr.sm->id)!=nullptr)!=preset || dr.recovering || dr.build<.999f) continue;
    if (deadSnowmen.count(dr.sm->id) || VehicleSnowmanSuppressed(dr.sm->id)) continue; // no clickable ghost
    const float angle = c.reducedMotion || preset ? 0.f : dr.wobble;
    hits->snowmen.push_back({dr.sm->id,
                            MakeSnowmanHitShape(*dr.sm, dr.base, dr.height, angle, dr.build, dr.dress)});
  }
  for (const auto& w : inputs) {
    if(!c.settings.extras.snowballs)break;
    const auto host = reinterpret_cast<HWND>(static_cast<uintptr_t>(w.id));
    const auto canvas = canvases.find(host);
    if (canvas == canvases.end() || !canvas->second.hwnd || canvas->second.paint.bounds.empty()) continue;
    const auto& paint = canvas->second.paint;
    SnowballHitSnapshot::Local local{};
    local.canvas = canvas->second.hwnd;
    local.host = w.id;
    local.bounds = paint.bounds;
    const auto geometry = pileGeoms.find(w.id);
    if (geometry != pileGeoms.end() && paint.pileBuiltAt == geometry->second.builtAt && paint.pileWidth > 0) {
      const auto& g = geometry->second;
      local.pileWidth = std::min(paint.pileWidth, static_cast<float>(w.rect.width()));
      local.cornerRadius = g.radius;
      local.step = g.paintedStep * paint.pileWidth / g.width;
      local.heights = g.paintedHeights;
    }
    for (const auto& object : paint.objects)
      if (object.kind == CanvasObject::Kind::Ball)
        local.balls.push_back({object.id, object.local, object.size, w.id});
    if (!local.heights.empty() || !local.balls.empty()) hits->local.push_back(std::move(local));
  }
  snowballHits.store(std::move(hits));
}

bool Engine::Impl::CanCaptureSnowballPress(POINT pt, SnowballClick& click) const {
  const auto hits = snowballHits.load();
  if (!hits || std::none_of(hits->visibleMonitors.begin(), hits->visibleMonitors.end(),
                           [&](const RectI& r) { return r.contains(pt.x, pt.y); })) return false;

  const Vec2 point(static_cast<float>(pt.x), static_cast<float>(pt.y));
  const HWND underlying = GetAncestor(WindowFromPoint(pt), GA_ROOT);
  auto desktopCovered = [&](uint64_t support) {
    if (ForeignPopupAt(pt, support)) return true;
    if (!underlying) return false;
    const std::string cls = WindowClass(underlying);
    if (cls == "Progman" || cls == "WorkerW" || cls == "Shell_TrayWnd" || cls == "Shell_SecondaryTrayWnd") return false;
    const auto rect = ReadExtendedFrame(underlying);
    return rect && rect->contains(pt.x, pt.y);
  };
  if (const auto* ball = SnowballAt(hits->balls, point)) {
    if (!desktopCovered(ball->support)) {
      click.ball = ball->id;
      click.centerX = ball->center.x;
      return true;
    }
  }
  // The overlay itself is HTTRANSPARENT. The low-level hook claims presses
  // only on the drawn balls and compact hat, leaving gaps for native input.
  for (auto it=hits->snowmen.rbegin();it!=hits->snowmen.rend();++it) {
    if (!it->shape.contains(point)) continue;
    if (InsideDesktopBody(hits->bodies,pt.x,pt.y) ||
        std::any_of(hits->menus.begin(),hits->menus.end(),[&](RectI r){return r.contains(pt.x,pt.y);}) ||
        std::any_of(hits->taskbars.begin(),hits->taskbars.end(),[&](RectI r){return r.contains(pt.x,pt.y);}) ||
        desktopCovered(0)) break;
    click.snowman = it->id;
    return true;
  }

  HWND chosen = nullptr;
  for (const auto& entry : hits->local) {
    // Layered canvas HWNDs pass native input through. Mirror the painted snow's
    // coordinates using the native position, which may have moved this instant.
    const HWND host = reinterpret_cast<HWND>(static_cast<uintptr_t>(entry.host));
    if (GetPropW(entry.canvas, kCanvasHostProperty) != host || !IsWindowVisible(entry.canvas)) continue;
    const auto native = ReadWindowRect(entry.canvas);
    if (!native || native->width() != entry.bounds.width() || native->height() != entry.bounds.height() ||
        !native->contains(pt.x, pt.y)) continue;
    const Vec2 local(static_cast<float>(pt.x - native->left + entry.bounds.left),
                     static_cast<float>(pt.y - native->top + entry.bounds.top));
    const auto frame = ReadExtendedFrame(host);
    if (!frame || frame->contains(pt.x, pt.y)) continue;
    const SnowballSphere* ball = nullptr;
    for (auto it = entry.balls.rbegin(); it != entry.balls.rend(); ++it) {
      if ((local - it->center).length() > it->radius) continue;
      ball = &*it;
      break;
    }
    if (!ball && (pt.x < frame->left || pt.x >= frame->right ||
                  !CanvasPileHit(local, entry.pileWidth, entry.cornerRadius, entry.step, entry.heights))) continue;
    if ((underlying && IsAbove(underlying, entry.canvas)) || (chosen && !IsAbove(entry.canvas, chosen))) continue;
    chosen = entry.canvas;
    click.host = entry.host;
    click.local = local;
    click.ball = ball ? ball->id : 0;
    click.centerX = ball ? ball->center.x : 0.f;
  }
  if (chosen) return true;

  for (const RectI& taskbar : hits->taskbars)
    if (SnowballTaskbarBodyHit(taskbar, pt.x, pt.y)) return false;
  for (const auto& edge : hits->edges) {
    if (SnowballSurfaceHit(edge.rect, point.x, point.y, edge.width, edge.step, edge.heights))
      return !desktopCovered(0);
  }
  return false;
}

void Engine::Impl::ForwardRejectedSnowballClick(UINT msg, POINT pt) {
  // A candidate can disappear between the hook snapshot and this frame.
  if (msg == WM_LBUTTONDOWN) rejectedClickTarget = WindowFromPoint(pt);
  if (rejectedClickTarget && ScreenToClient(rejectedClickTarget, &pt))
    PostMessageW(rejectedClickTarget, msg, msg == WM_LBUTTONDOWN ? MK_LBUTTON : 0, MAKELPARAM(pt.x, pt.y));
  if (msg == WM_LBUTTONUP) rejectedClickTarget = nullptr;
}

Engine::Impl::Ball* Engine::Impl::FindBall(uint32_t id) {
  return const_cast<Ball*>(std::as_const(*this).FindBall(id));
}

const Engine::Impl::Ball* Engine::Impl::FindBall(uint32_t id) const {
  for (auto& b : balls)
    if (b.id == id) return &b;
  return nullptr;
}

uint64_t Engine::Impl::BallCanvasHost(const Ball& b) const {
  if (const uint32_t parentId = tower.parent(b.id)) {
    if (const Ball* parent = FindBall(parentId)) return BallCanvasHost(*parent);
  }
  return BallLayer(b.surface, b.held && b.lifted, b.falling);
}

Vec2 Engine::Impl::RestingBallOffset(const Ball& b, const Surface& surface) const {
  if (const uint32_t parentId = tower.parent(b.id)) {
    if (const Ball* parent = FindBall(parentId)) {
      const Vec2 p = RestingBallOffset(*parent, surface);
      return Vec2(p.x, p.y - StackedSnowballDistance(parent->radius,b.radius));
    }
  }
  const float y = -b.radius + b.sinkOffset;
  const float x = std::clamp(b.localX, 0.f, surface.pile.width());
  return {x, y + World::SurfaceY(surface, surface.rect.left + x) - surface.rect.top};
}

Vec2 Engine::Impl::BallPos(const Ball& b) const {
  if (const uint32_t parentId = tower.parent(b.id)) {
    if (const Ball* parent = FindBall(parentId)) {
      const Vec2 p = BallPos(*parent);
      return {p.x, p.y - StackedSnowballDistance(parent->radius,b.radius)};
    }
  }
  if (b.falling || (b.held && b.lifted)) return {b.flightX, b.y};
  const Surface* surface = world.surface(b.surface);
  if (!surface) return {b.flightX, b.y};
  return RestingBallOffset(b, *surface) + Vec2(static_cast<float>(surface->rect.left),
                                              static_cast<float>(surface->rect.top));
}

bool Engine::Impl::GrabSnowball(Ball& b, float pointerX, float centerX, float pointerY) {
  const Surface* support = world.surface(b.surface);
  const Vec2 grabbedPos = BallPos(b);
  const bool airborne = b.falling || b.lifted || tower.parent(b.id) != 0 || b.held || !support ||
                        !support->active || b.hitT0 >= 0;
  if (const uint32_t parentId = tower.parent(b.id)) b.localX = tower.localX(parentId);
  // Grabbing detaches the ball completely: nothing anchors it to the tower any
  // more, and every ball that rested above it drops straight down instead of
  // following the hand (or snapping back to the stack afterwards).
  std::vector<std::pair<Ball*, Vec2>> dropped;
  for (uint32_t aboveId : tower.above(b.id))
    if (Ball* child = FindBall(aboveId)) dropped.emplace_back(child, BallPos(*child));
  tower.detach(b.id);
  for (auto& [child, pos] : dropped) {
    child->falling = true;
    child->held = false;
    child->flightX = pos.x;
    child->y = pos.y;
    child->vx = child->vy = 0.f;
    child->sinkOffset = 0.f;
    child->hitT0 = -1;
  }
  b.held = true;
  b.falling = false;
  b.vx = b.vy = b.sinkOffset = 0.f;
  b.hitT0 = -1;
  b.grabOffsetX = centerX - pointerX;
  b.flightX = grabbedPos.x;
  b.y = grabbedPos.y;
  if (!airborne && support) {
    b.flightX = static_cast<float>(support->rect.left) + b.localX;
    b.y = BallSurfaceCenterY(static_cast<float>(support->rect.top), b.radius);
  }
  b.grabOffsetY = b.y - pointerY;
  b.lifted = airborne;
  sculpting = true;
  return true;
}

void Engine::Impl::MoveTowerPress(float pointerX) {
  if (!towerPressId || std::fabs(pointerX - pressPoint.x) < 4.f) return;
  if (Ball* picked = FindBall(std::exchange(towerPressId, 0)))
    GrabSnowball(*picked, static_cast<float>(pressPoint.x), towerPressCenterX, static_cast<float>(pressPoint.y));
}

bool Engine::Impl::OnSnowballMouse(const SnowballClick& click) {
  const auto pt = click.point;
  if (c.decorateMode || c.paused) return false;
  if (click.msg==WM_LBUTTONUP && ReleaseSnowman(click.impulse,pt)) return true;
  if (!click.snowman && !c.settings.extras.snowballs) return false;
  if (click.msg == WM_LBUTTONDOWN) {
    if (!pt) return false;
    if (click.snowman) return GrabSnowman(click.snowman, *pt);
    pressPoint = *pt;
    const Surface* host = click.host ? world.surface(click.host) : nullptr;
    if (click.host && (!host || !host->active)) return false;
    if (click.ball) {
      Ball* picked = FindBall(click.ball);
      if (!picked || (!host && ForeignPopupAt(*pt, picked->surface))) return false;
      const float centerX = host ? static_cast<float>(pt->x) + click.centerX - click.local.x : click.centerX;
      const float pointerY = host ? host->rect.top + click.local.y : static_cast<float>(pt->y);
      if (TowerRoot(picked)) {
        towerPressId = picked->id;
        towerPressCenterX = centerX;
        sculpting = true;
        return true;
      }
      return GrabSnowball(*picked, static_cast<float>(pt->x), centerX, pointerY);
    }

    const Surface* s = host;
    float lx = click.local.x;
    if (!s) {
      if (ForeignPopupAt(*pt)) return false;
      for (const Surface* candidate : world.drawOrder()) {
        if (!candidate->isTaskbar) continue;
        if (SnowballTaskbarBodyHit(candidate->rect, pt->x, pt->y)) return false;
        if (SnowballSurfaceHit(candidate->rect, static_cast<float>(pt->x), static_cast<float>(pt->y),
                               candidate->pile.width(), candidate->pile.step(), candidate->pile.heights())) {
          s = candidate;
          lx = static_cast<float>(pt->x - s->rect.left);
        }
      }
    }
    if (!s) return false;
    Ball b;
    b.id = nextBallId++;
    b.surface = s->id;
    b.radius0 = std::max(4.f, 5.f * s->scale);
    b.radius = b.radius0;
    b.localX = lx;
    b.flightX = static_cast<float>(pt->x);
    b.held = true;
    world.scoopSnowball(b, lx, lx);
    b.y = BallSurfaceCenterY(static_cast<float>(s->rect.top), b.radius);
    b.grabOffsetX = 0.f;
    b.grabOffsetY = b.y - static_cast<float>(pt->y);
    b.lifted = false;
    balls.push_back(b);
    tower.ensure(b.id, b.localX, b.radius);
    sculpting = true;
    // Keep the desk tidy: drop the oldest resting ball once there are too many.
    while (balls.size() > 32) {
      auto it = std::find_if(balls.begin(), balls.end(), [](const Ball& x) { return !x.held; });
      if (it == balls.end()) break;
      tower.forget(it->id);
      balls.erase(it);
    }
    return true;
  }
  if (click.msg != WM_LBUTTONUP) return false;
  if (towerPressId && pt) MoveTowerPress(static_cast<float>(pt->x));
  sculpting = false;
  // A carried snowman is released with the same flick the balls use: a gentle
  // drop falls straight down, a flick throws it.

  if (towerPressId != 0) {
    Ball* root = TowerRoot(FindBall(std::exchange(towerPressId, 0)));
    if (root && pt) {
      const float dx = static_cast<float>(pt->x - pressPoint.x);
      const float dy = static_cast<float>(pt->y - pressPoint.y);
      if (dx * dx + dy * dy < 16.f) SpawnSnowmanFromTower(*root, ballLastNow);
    }
    return true;
  }

  auto held = std::find_if(balls.begin(), balls.end(), [](const Ball& ball) { return ball.held; });
  if (held == balls.end()) return false;
  const auto pointerX = pt ? std::optional<float>(static_cast<float>(pt->x)) : std::nullopt;
  UpdateHeldSnowball(*held, pt);
  if (!held->held) return true;
  if (held->lifted || click.impulse.y < -120.f) {
    if (!held->lifted) held->y = BallPos(*held).y - held->sinkOffset;
    held->lifted = held->held = false;
    held->falling = true;
    held->vx = click.impulse.x;
    held->vy = click.impulse.y;
    held->sinkOffset = 0.f;
    return true;
  }
  held->held = false;
  const float traveledX = pointerX ? *pointerX - pressPoint.x : 0.f;
  if (std::fabs(traveledX) >= 4.f && tower.children(held->id) == 0) {
    // Rest the ball on the highest ball it hovers over: a tower grows upward,
    // so the drop lands on the top ball, never squeezed onto the base.
    Ball* best = nullptr;
    float bestY = 0.f;
    for (auto& host : balls) {
      if (&host == &*held || host.held || host.falling || host.hitT0 >= 0 ||
          host.surface != held->surface || tower.children(host.id) >= 2 ||
          !BallCanStackOnRoll(held->localX, held->radius, host.localX, host.radius)) continue;
      const float hostY = BallPos(host).y;
      if (!best || hostY < bestY) {
        best = &host;
        bestY = hostY;
      }
    }
    if (best && tower.attach(best->id, held->id, held->localX, held->radius)) {
      held->localX = best->localX;
      // The third ball completes the tower: turn it into a dressed snowman.
      if (tower.completesSnowman(best->id)) {
        if (Ball* root = TowerRoot(best)) SpawnSnowmanFromTower(*root, ballLastNow);
      }
      return true;
    }
  }
  held->vx = BallReleaseSpeed(click.impulse.x, true);
  world.pressPile(held->surface, held->localX, held->radius);
  return true;
}

void Engine::Impl::SpawnSnowmanFromTower(Ball& base, double now) {
  const Surface* s = world.surface(base.surface);
  if (!s) return;
  float midR = 0.f, topR = 0.f;
  uint32_t midId = 0, topId = 0;
  for (const auto& node : tower.nodes()) {
    if (node.id == base.id || tower.root(node.id) != base.id) continue;
    // Tier 1 = the middle ball, tier 2 = the top one, wherever it rests
    // (usually on the middle, sometimes directly on the base).
    const int tier = tower.tier(node.id);
    if (tier == 1) {
      midR = node.radius;
      midId = node.id;
    } else if (tier == 2) {
      topR = node.radius;
      topId = node.id;
    }
  }
  const int layers = topId != 0 ? 3 : 2;
  const float H = std::max(8.f, 5.f * base.radius);  // classic bottom = 0.2 * height
  SnowballSnowmanSpawn sp;
  sp.token=nextSculptToken++;
  const auto contact=BallPos(base)+Vec2{0,base.radius}; // true final contact incl. dent/corner
  const int mon=World::MonitorIndexAt(monitors,contact.x,contact.y-1.f);
  if(mon>=0)sp.monitor=monitors[static_cast<size_t>(mon)].id;
  sp.surface = base.surface;
  sp.relX = s->pile.width() > 1.f ? std::clamp(base.localX / s->pile.width(), 0.f, 1.f) : 0.5f;
  sp.scale = H / (92.f * std::max(0.1f, s->scale));
  sp.taskbar = s->isTaskbar;
  for(const Ball& part:balls) if(part.id==base.id || part.id==midId || part.id==topId) {
    sp.collectedSnow+=static_cast<float>(part.collectedVolume);
    sp.sweptSnow+=static_cast<float>(part.sweptVolume);
  }
  sp.layers = layers;
  sp.fBottom = base.radius / H;
  sp.fMiddle = layers == 3 ? midR / H : 0.f;
  sp.fTop = (layers == 3 ? topR : midR) / H;
  const Vec2 local=contact-Vec2(float(s->rect.left),float(s->rect.top));
  pendingSculpts.add({sp.token,sp.surface,local,
                       MakeSnowmanFromBalls(0,sp.scale,sp.relX,sp.fBottom,sp.fMiddle,sp.fTop,sp.layers,0,0),now});
  {
    std::lock_guard<std::mutex> lock(mu);
    spawns.push_back(sp);
  }
  if (notify) PostMessageW(notify, WM_APP_DECOR_UPDATE, 0, 0);
  const uint32_t bId = base.id, mId = midId, tId = topId;
  for (uint32_t gone : {bId, mId, tId}) {
    if (gone) tower.forget(gone);
  }
  balls.erase(std::remove_if(balls.begin(), balls.end(),
                             [&](const Ball& b) { return b.id == bId || b.id == mId || b.id == tId; }),
              balls.end());
}

bool Engine::Impl::ForeignPopupAt(POINT pt, uint64_t support) const {
  HWND h = WindowFromPoint(pt);
  if (!h) return false;
  HWND root = GetAncestor(h, GA_ROOT);
  if (!root) root = h;
  if (reinterpret_cast<uintptr_t>(root) == support) return false;
  DWORD pid = 0;
  GetWindowThreadProcessId(root, &pid);
  char cls[128] = {};
  GetClassNameA(root, cls, 128);
  const bool shellSurface = std::strcmp(cls, "Shell_TrayWnd") == 0 ||
                            std::strcmp(cls, "Shell_SecondaryTrayWnd") == 0 ||
                            std::strcmp(cls, "Progman") == 0 || std::strcmp(cls, "WorkerW") == 0;
  const LONG ex = GetWindowLongW(root, GWL_EXSTYLE);
  const LONG st = GetWindowLongW(root, GWL_STYLE);
  const bool popupOrTool =
      (ex & WS_EX_TOPMOST) != 0 || (ex & WS_EX_TOOLWINDOW) != 0 || (st & WS_POPUP) != 0;
  return SnowballPressBelongsToPopup(true, pid == GetCurrentProcessId(), shellSurface, popupOrTool);
}

Engine::Impl::Ball* Engine::Impl::TowerRoot(Ball* b) {
  if (!b) return nullptr;
  const uint32_t rootId = tower.root(b->id);
  if (!rootId || tower.children(rootId) == 0) return nullptr;
  return FindBall(rootId);
}

void Engine::Impl::EmitSpray(Ball& b, Vec2 start, Vec2 delta, Vec2 velocity, bool rolling) {
  const int n = SprayCount(b.spray, delta.length(), b.radius);
  for (int i = 0; i < n && ballDebris.size() < kBallDebrisLimit - 40; ++i) {
    spraySeed = spraySeed * 1664525u + 1013904223u;
    const Spray spray = MakeSpray(velocity, b.radius, rolling, spraySeed);
    const Vec2 pos = start + delta * ((i + 0.5f) / n);
    BallDebris d;
    d.kind = 1;
    d.x = pos.x;
    d.y = pos.y;
    d.vx = spray.velocity.x;
    d.vy = spray.velocity.y;
    d.r = spray.radius;
    d.maxLife = spray.life;
    ballDebris.push_back(d);
  }
}

void Engine::Impl::BurstBall(Ball& b, Vec2 impact) {
  world.breakSnowball(b, impact, {b.vx, b.vy}, b.id * 2654435761u, ballDebris);
  goneBalls.push_back(b.id);
}

void Engine::Impl::UpdateHeldSnowball(Ball& b, std::optional<POINT> pointer) {
  const auto point = pointer ? std::optional<Vec2>(Vec2(static_cast<float>(pointer->x), static_cast<float>(pointer->y)))
                             : std::nullopt;
  const float oldX = b.flightX;
  const bool lifted = b.lifted;
  const SnowballRoll roll = MoveHeldSnowball(world, b, point);
  if (roll != SnowballRoll::SupportLost && roll != SnowballRoll::Held && point) {
    // Keep capture across a window edge until the actual button-up event.
    b.lifted = true;
    b.flightX = point->x + b.grabOffsetX;
    b.y = point->y + b.grabOffsetY;
    return;
  }
  if (!lifted && !b.lifted) {
    const float dx = b.flightX - oldX;
    EmitSpray(b, {oldX, BallPos(b).y + b.radius}, {dx, 0}, {dx * 60.f, 0}, true);
  }
  if (roll == SnowballRoll::Held) return;
  b.held = false;
  b.falling = true;
  b.vx = 0.f;
  b.vy = 0.f;
  sculpting = false;
}

void Engine::Impl::UpdateSnowball(double now, float dt, std::optional<POINT> cursor) {
  ballLastNow = now;
  if (dt <= 0.f) dt = 1.f / 60.f;
  const auto pointerX = cursor ? std::optional<float>(static_cast<float>(cursor->x)) : std::nullopt;
  for (const auto& click : frameClicks) {
    if (click.msg == WM_LBUTTONDOWN) {
      rejectedClickTarget = nullptr;
      if (sculpting) OnSnowballMouse({WM_LBUTTONUP, std::nullopt});
    }
    if ((rejectedClickTarget || !OnSnowballMouse(click)) && click.point)
      ForwardRejectedSnowballClick(click.msg, *click.point);
    else if (click.msg == WM_LBUTTONUP) rejectedClickTarget = nullptr;
  }
  frameClicks.clear();
  if (!c.decorateMode && !c.paused) {
    UpdateSnowmanCarry(dt,cursor);
    UpdatePropDebris(dt);
    for (auto& d : ballDebris) AdvanceDebris(d,dt);
    std::erase_if(ballDebris,[](const BallDebris& d){return d.life>=d.maxLife;});
  }
  if (c.decorateMode || c.paused || !c.settings.extras.snowballs) {
    for (auto& b : balls) {
      b.held = false;
      if (!c.paused) b.falling = false;
    }
    if(c.decorateMode || c.paused) for(auto& entry:smRt)entry.second.carry={};
    towerPressId = 0;
    sculpting=std::any_of(smRt.begin(),smRt.end(),[](const auto& entry){return entry.second.carry.held;});
    return;
  }
  if (pointerX) MoveTowerPress(*pointerX);
  goneBalls.clear();
  uint32_t towerSpawn = 0;  // deferred: erasing balls inside the loop is unsafe
  for (auto& b : balls) {
    if (b.hitT0 >= 0 && now - b.hitT0 > kKnockDuration) b.hitT0 = -1;
    if (!b.held && !b.falling) {
      if (const Surface* s = world.surface(b.surface); s && s->isTaskbar &&
          s->snowplow.bladeHits(BallPos(b), b.radius)) {
        // Do not use the ordinary crater/deposition path: the blade carries
        // its snow away rather than depositing it back into the cleared lane.
        const Vec2 centre = BallPos(b);
        const auto& plow = s->snowplow;
        world.breakSnowball(b, centre, {plow.speed * plow.direction, -150.f * plow.scale},
                            b.id * 2654435761u, ballDebris, false);
        goneBalls.push_back(b.id);
        continue;
      }
    }
    if (tower.holds(b.id)) tower.ensure(b.id, b.localX, b.radius);  // rolling moves the anchor
    if (b.held) {
      UpdateHeldSnowball(b, cursor);
      continue;
    }
    const Surface* s = world.surface(b.surface);
    if (tower.parent(b.id)) continue;  // position comes from the ball underneath

    // A resting ball whose window vanished, minimised, slid away or no longer
    // holds its centre (narrow window / corner) falls again.
    if (!b.held && !b.falling) {
      bool lost = !s || !s->active;
      if (!lost) {
        const float centerX = static_cast<float>(s->rect.left) + b.localX;
        if (!BallOnEdgeSpan(centerX, static_cast<float>(s->rect.left), static_cast<float>(s->rect.right),
                            b.radius)) {
          lost = true;
        }
      }
      if (lost) {
        b.flightX = s ? static_cast<float>(s->rect.left) + b.localX : b.flightX;
        b.falling = true;
        b.vy = 0.f;
      }
    }

    if (b.falling) {
      if (monitors.empty()) continue;
      int monitor = World::MonitorIndexAt(monitors, b.flightX, b.y);
      if (monitor < 0) {
        // The centre can cross the bottom before the trailing edge leaves.
        monitor = World::MonitorIndexAt(monitors, b.flightX, b.y - b.radius);
        if (monitor < 0) {
          goneBalls.push_back(b.id);
          continue;
        }
      }
      if (world.monitorPaused(monitor)) continue;
      const RectI bounds = monitors[monitor].rect;
      // Keep each sweep shorter than a small ball, including on slow frames.
      const int steps = std::max(1, static_cast<int>(std::ceil(dt *
          (Vec2(b.vx, b.vy).length() + kBallGravity * dt) / 2.f)));
      for (int step = 0; step < steps && b.falling; ++step) {
        const Vec2 old(b.flightX, b.y);
        Vec2 pos = old, velocity(b.vx, b.vy);
        AdvanceBall(pos, velocity, b.spin, b.radius, bounds, dt / steps);
        EmitSpray(b, old, pos - old, velocity, false);
        b.flightX = pos.x;
        b.y = pos.y;
        b.vx = velocity.x;
        b.vy = velocity.y;
        if (b.y - b.radius > bounds.bottom) {
          goneBalls.push_back(b.id);
          break;
        }
        if (b.vy > 0.f && !BallShatters(b.vy)) {
          for (auto& host : balls) {
            if (&host == &b || host.held || host.falling ||
                host.hitT0 >= 0 || tower.children(host.id) >= 2) continue;
            const Vec2 hp = BallPos(host);
            if (old.y + b.radius > hp.y - host.radius || pos.y + b.radius < hp.y - host.radius) continue;
            const Surface* support = world.surface(host.surface);
            if (!support || !support->active || std::any_of(inputs.begin(), inputs.end(), [&](const WindowInput& w) {
                  return w.z < support->z && w.rect.containsF(hp.x, hp.y - host.radius);
                })) continue;
            if (!tower.attach(host.id, b.id, pos.x - static_cast<float>(support->rect.left), b.radius)) continue;
            b.surface = host.surface;
            b.localX = host.localX;
            b.flightX = hp.x;
            b.falling = false;
            b.vx = b.vy = 0.f;
            // The third ball completes the tower; spawn after the loop (the
            // spawn erases these balls and would invalidate the iterators).
            if (tower.completesSnowman(host.id)) towerSpawn = tower.root(host.id);
            break;
          }
        }
        if (!b.falling) break;
        const auto hit = FindBallContact(world, inputs, old, pos, b.radius);
        if (!hit.id) continue;
        const Surface* ns = world.surface(hit.id);
        const auto response = ResolveContact(velocity, hit.side);
        b.vx = velocity.x;
        b.vy = velocity.y;
        if (hit.side && response == BallResponse::Bounce) {
          b.flightX = old.x;
          continue;
        }
        b.surface = hit.id;
        b.localX = std::clamp(pos.x - ns->rect.left, 0.f, ns->pile.width());
        // Keep it airborne until removal so another ball cannot stack on it.
        BurstBall(b, {ns->rect.left + b.localX, hit.side ? pos.y : hit.top});
        break;
      }
      continue;
    }

    if (s) {
      b.vx *= std::exp(-3.6f * dt);
      if (std::fabs(b.vx) > 8.f) {
        const Vec2 start = BallPos(b);
        const float dx = b.vx * dt;
        b.localX += dx;
        b.spin += dx / b.radius;
        EmitSpray(b, {start.x, start.y + b.radius}, {dx, 0}, {b.vx, 0}, true);
      }
      b.flightX = s->rect.left + b.localX;
      if (s->isTaskbar && s->pile.width() > 2.f * b.radius) {
        const float x = std::clamp(b.localX, b.radius, s->pile.width() - b.radius);
        if (x != b.localX) b.vx *= -0.72f;
        b.localX = x;
        b.flightX = s->rect.left + x;
      }
      if (!BallOnEdgeSpan(b.flightX, s->rect.left, s->rect.right, b.radius)) {
        b.falling = true;
        b.vy = 0.f;
        continue;
      }
      world.pressPile(b.surface, b.localX, b.radius);
      b.y = BallPos(b).y;
    }
  }
  if (!goneBalls.empty()) {
    for (uint32_t gone : goneBalls) tower.forget(gone);
    balls.erase(std::remove_if(balls.begin(), balls.end(),
                               [&](const Ball& b) {
                                 return std::find(goneBalls.begin(), goneBalls.end(), b.id) != goneBalls.end();
                               }),
                balls.end());
  }
  // The deferred third-ball spawn runs once no iterator points into `balls`.
  if (towerSpawn) {
    if (Ball* base = FindBall(towerSpawn)) SpawnSnowmanFromTower(*base, now);
  }
}

void Engine::Impl::KnockBalls(double now, const TrainHitBox& hb) {
  for (auto& b : balls) {
    if (b.hitT0 >= 0 || b.held) continue;
    const Surface* s = world.surface(b.surface);
    if (!s || !s->isTaskbar) continue;  // the train runs along the taskbar edge
    if (!TrainHitsSnowman(hb, static_cast<float>(s->rect.left) + b.localX, static_cast<float>(s->rect.top))) continue;
    b.hitT0 = now;
    b.hitDir = hb.dir;
  }
}

void Engine::Impl::RefreshRailwayAreas() {
  if (opts.harness || (!c.settings.extras.train && !actors.train().active && !railCrew.visible())) return;
  // Only already-tracked shell HWNDs and autohide ownership handles, never
  // EnumWindows here. Read their *live* bounds every frame even during the
  // resize suppression of full tracker rebuilds.
  railTaskbars_.clear();
  if (snap)
    for (const auto& tw : snap->windows)
      if (tw.isTaskbar) railTaskbars_.push_back(tw.hwnd);
  for (auto& ov : overlays) {
    MONITORINFO current{};
    current.cbSize = sizeof(current);
    RectI work = ov.work;
    if (GetMonitorInfoW(ov.monitor, &current))
      work = {current.rcWork.left, current.rcWork.top, current.rcWork.right, current.rcWork.bottom};
    if (work != ov.lastRailWork) {
      ov.lastRailWork = work;
      ov.autoHideBars = AutoHideBars(ov.rect);
    }
    for (HWND owned : ov.autoHideBars)
      if (std::find(railTaskbars_.begin(), railTaskbars_.end(), owned)==railTaskbars_.end())
        railTaskbars_.push_back(owned);
  }
  struct Bar { RectI rect; HMONITOR owner; HWND hwnd; };
  std::vector<Bar> visibleBars;
  visibleBars.reserve(railTaskbars_.size());
  for (HWND hwnd : railTaskbars_) {
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd) || IsCloaked(hwnd)) continue;
    RECT raw{};
    // Shell taskbar frames have no resizable window border. GetWindowRect
    // captures the latest physical slide even while DWM frame metrics lag.
    if (!GetWindowRect(hwnd, &raw)) continue;
    const RectI rect{raw.left,raw.top,raw.right,raw.bottom};
    if (rect.empty()) continue;
    HMONITOR owner = nullptr;
    for (const auto& ov : overlays)
      if (std::find(ov.autoHideBars.begin(), ov.autoHideBars.end(), hwnd)!=ov.autoHideBars.end()) {
        owner = ov.monitor;
        break;
      }
    visibleBars.push_back({rect, owner, hwnd});
  }
  const bool railwayVisible = actors.train().active || railCrew.visible();
  const double sampledAt=railwayVisible ? Now() : 0.;
  // Cache local HWND control extents while the scene is visible. Unlike the
  // live outer bar frame, these need not be enumerated each render tick.
  if (!railwayVisible) railControlsSamples_.clear();
  else std::erase_if(railControlsSamples_,[&](const auto& entry) {
    return std::none_of(visibleBars.begin(),visibleBars.end(),
                       [&](const Bar& bar){return bar.hwnd==entry.first;});
  });
  for (size_t i=0; i<overlays.size(); ++i) {
    auto& ov=overlays[i];
    std::vector<RectI> bars;
    for (const auto& bar : visibleBars)
      if ((!bar.owner || bar.owner==ov.monitor) && bar.rect.intersects(ov.rect))
        bars.push_back(bar.rect);
    monitors[i].railWork = RailWorkArea(ov.rect,ov.lastRailWork,bars);
    monitors[i].railBottomBar = BottomRailTaskbar(ov.rect,*monitors[i].railWork,bars);
    ov.railControls.clear();
    if (!railwayVisible || !monitors[i].railBottomBar) continue;
    for (const Bar& bar:visibleBars) {
      if ((bar.owner && bar.owner!=ov.monitor) ||
          ov.rect.intersect(bar.rect)!=monitors[i].railBottomBar->visible) continue;
      auto& sample=railControlsSamples_[bar.hwnd];
      if (sample.at<0 || sampledAt-sample.at>=.25 || sample.width!=bar.rect.width() ||
          sample.height!=bar.rect.height()) {
        sample={bar.rect.width(),bar.rect.height(),sampledAt,RailShellControls(bar.hwnd,bar.rect)};
      }
      for (const auto& r:sample.local) ov.railControls.push_back(r.offset(bar.rect.left,bar.rect.top));
    }
  }
}

bool Engine::Impl::Frame(FrameTiming ft) {
  ++frameNo;
  drawTrace.clear();
  snap = tracker ? tracker->Snapshot() : nullptr;
  if (tracker && !snap) return false;
  {
    std::lock_guard<std::mutex> lock(clickMutex);
    frameClicks.swap(clicks);
  }
  BuildInputs(ft);
  RefreshRailwayAreas();
  if (tracker) {
    tracker->TakeDestroyed(destroyedTmp);
    for (HWND h : destroyedTmp) {
      world.windowDestroyed(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(h)));
      motion.erase(h);
      measuredRects.erase(h);
      if (h == moveCand_) {
        moveCand_ = nullptr;
        windowResizing_ = false;
      }
    }
  }
  POINT cp{};
  const bool cursorOk = GetCursorPos(&cp) != FALSE;
  world.setCursor(cursorOk ? Vec2(static_cast<float>(cp.x), static_cast<float>(cp.y)) : Vec2(), cursorOk);
  double dt = prevSimTime > 0 ? ft.target - prevSimTime : 1.0 / 60;
  const float simDt = static_cast<float>(clampd(dt, 0.0, 0.1));
  world.setSweepEnabled(!sculpting && std::none_of(frameClicks.begin(), frameClicks.end(),
                                               [](const SnowballClick& click) { return click.msg == WM_LBUTTONDOWN; }));
  if (!c.paused) {
    for (const auto& [hwnd, isTaskbar] : knownWindowState) {
      if (isTaskbar) continue;
      const bool alive = IsWindow(hwnd) != FALSE;
      if (!alive || IsIconic(hwnd) || !IsWindowVisible(hwnd) || IsCloaked(hwnd)) {
        world.windowMinimised(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(hwnd)));
        if (alive && tracker) tracker->RequestRescan();
      }
    }
  }
  knownWindowState.clear();
  for (const WindowInput& w : inputs)
    knownWindowState[reinterpret_cast<HWND>(static_cast<uintptr_t>(w.id))] = w.isTaskbar;
  world.update(ft.target, simDt, inputs);
  if (shared) shared->debris = world.stats().debris;
  UpdateSnowball(ft.target, simDt, cursorOk ? std::optional<POINT>(cp) : std::nullopt);
  UpdateVisualHeights(simDt);
  UpdateDecor(ft.target);
  UpdateKnocks(ft.target, simDt);
  ScanPopupMenus(ft.target);
  sceneMask.clear();
  if (!opts.harness && snap)
    for (const auto& body : snap->desktopBodies) AppendLiveSceneBody(body, sceneMask);
  prevSimTime = ft.target;

  const bool canvasPainted = RenderCanvases(ft);
  bool monitorPresented = false;
  for (auto& ov : overlays) {
    if (!ov.shown || deviceLost) continue;
    if (ov.stalledSince > 0) {
      ++stats.stalledSkips;
      continue;
    }
    bool did = RenderOverlay(ov, ft);
    if (did) {
      ++ov.pending;
      ++stats.presents;
      if (shared) InterlockedIncrement64(&shared->presents);
    }
    monitorPresented = did || monitorPresented;
  }
  const bool presented = monitorPresented || canvasPainted;
  const double submitted = Now();
  if (presented) frameCosts.record(submitted - ft.sample, submitted - ft.sample);
  if (!opts.harness) {
    std::lock_guard<std::mutex> lock(mu);
    layout = layoutLocal;
    if (publishedMask != sceneMask) {
      publishedMask = sceneMask;
      if (c.decorateMode && notify) PostMessageW(notify, WM_APP_SCENE_MASK, 0, 0);
    }
  }
  if (frameTrace && monitorPresented)
    std::fprintf(frameTrace, "%llu,%.4f\n", static_cast<unsigned long long>(frameNo), ft.sample * 1000.0);
  for (const auto& row : drawTrace) {
    std::fprintf(telemetry, "%llu,%.4f,%.4f,%s,%.3f,%p,%d,%d,%d,%d,%.1f,%.1f,%.3f\n",
                 static_cast<unsigned long long>(frameNo), row.sample * 1000.0, ft.target * 1000.0,
                 ft.latch ? "latch" : "vsync", (ft.target - row.sample) * 1000.0, static_cast<void*>(row.hwnd),
                 row.measured.left, row.measured.top, row.drawn.left, row.drawn.top, row.velocity.x, row.velocity.y,
                 lastCostMs);
  }
  lastCostMs = (submitted - ft.sample) * 1000.0;
  PublishSnowballHits();
  ++stats.frames;
  bool movingNow = !hot.empty() || opts.harness || moveCand_ != nullptr;
  if (movingNow) {
    ++stats.movingFrames;
    if (lastFrameMoving && lastFrameSample > 0 && ft.sample - lastFrameSample < 0.1)
      stats.movingSpan += ft.sample - lastFrameSample;
  }
  lastFrameMoving = movingNow;
  lastFrameSample = ft.sample;
  if (shared) InterlockedIncrement64(&shared->frames);
  ++fpsFrames;
  if (ft.sample - fpsWindowStart >= 1.0) {
    fps = fpsFrames / (ft.sample - fpsWindowStart);
    fpsShared.store(fps);
    fpsFrames = 0;
    fpsWindowStart = ft.sample;
  }
  const bool probeVisible = readyEvent && !readySignaled &&
      std::any_of(canvases.begin(), canvases.end(), [](const auto& entry) {
        return entry.second.hwnd && IsWindowVisible(entry.second.hwnd);
      });
  if (probeVisible) {
    SetEvent(readyEvent);
    readySignaled = true;
  }
  return presented;
}

void Engine::Impl::Run() {
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
  timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
  hiResTimer = timer != nullptr;
  if (!timer) {
    timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    timeBeginPeriod(1);
  }
  if (opts.harness) {
    std::wstring name = L"Local\\DesktopSnow." + opts.instance + L".Ready";
    readyEvent = CreateEventW(nullptr, TRUE, FALSE, name.c_str());
  }
  if (!opts.telemetryPath.empty()) {
    if (_wfopen_s(&telemetry, opts.telemetryPath.c_str(), L"wb") != 0) telemetry = nullptr;
    if (telemetry)
      std::fprintf(telemetry,
                   "frame,t_sample_ms,t_target_ms,mode,lead_ms,hwnd,raw_left,raw_top,drawn_left,drawn_top,vx,vy,"
                   "cost_ms\n");
  }
  if (!opts.frameTracePath.empty()) {
    if (_wfopen_s(&frameTrace, opts.frameTracePath.c_str(), L"wb") == 0 && frameTrace) {
      std::fprintf(frameTrace, "frame,t_sample_ms\n");
    } else {
      frameTrace = nullptr;
      Log("engine: cannot open frame trace %ls", opts.frameTracePath.c_str());
    }
  }
  OpenSharedStats();
  RegisterClass();
  hookOwner = this;
  mouseReady = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  mouseThread = std::thread([this] { HookThreadMain(this); });
  if (mouseReady) {
    WaitForSingleObject(mouseReady, 3000);
    CloseHandle(mouseReady);
    mouseReady = nullptr;
  }
  PullShared();
  world.seed(GetTickCount64());
  actors.seed(GetTickCount64() ^ 0x9E3779B97F4A7C15ULL);
  ConfigureWorld();
  int failures = 0;
  while (!stop && !CreateDevice()) {
    Log("engine: device creation failed, retrying");
    WaitForSingleObject(wake, std::min(5000, 250 << std::min(failures++, 4)));
  }
  RebuildOverlays();

  while (!stop) {
    PullShared();
    Pump();
    if (deviceLost) {
      // Display driver reset / TDR / removed adapter: rebuild everything.
      Log("engine: recreating device");
      DestroyOverlays();
      ReleaseDevice();
      if (!CreateDevice()) {
        WaitForSingleObject(wake, 1000);
        continue;
      }
      RebuildOverlays();
      continue;
    }
    ApplyVisibility();
    bool any = false;
    for (auto& ov : overlays) any = any || ov.shown;
    LogStats();
    if (!any) {
      snowballHits.store(nullptr);
      for(auto& entry:smRt)entry.second.carry={};
      {
        std::lock_guard<std::mutex> lock(clickMutex);
        clicks.clear(); // never apply a pre-lock/sleep grab on the next visible frame
      }
      towerPressId=0;
      sculpting=false;
      // Every overlay hidden (snow off, fullscreen app, locked): no simulation,
      // no drawing; wake on a config change or once a second.
      ++stats.hiddenWaits;
      if (shared) InterlockedIncrement64(&shared->hiddenWaits);
      HANDLE hs[1] = {wake};
      MsgWaitForMultipleObjectsEx(1, hs, 1000, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
      prevSimTime = 0;
      lastFrameSample = 0;
      if (moveCand_) motion.erase(moveCand_);
      windowResizing_ = false;
      continue;
    }
    // Finish the previous presents on all active monitors before sampling and drawing.
    WaitSwapChains(0.05);
    FrameTiming ft = Pace();
    if (stop) break;
    // Nothing on screen and nothing moving (e.g. "Nothing falling", no
    // decorations): back off instead of spinning at the refresh rate.
    if (Frame(ft) || !hot.empty() || opts.harness || actors.train().active) {
      idleFrames = 0;
    } else if (++idleFrames > 30) {
      HANDLE hs[1] = {wake};
      MsgWaitForMultipleObjectsEx(1, hs, 100, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
  }

  if (mouseThread.joinable()) {
    if (mouseThreadId) PostThreadMessageW(mouseThreadId, WM_QUIT, 0, 0);
    mouseThread.join();
  }
  hookOwner = nullptr;
  LogStats(true);
  DestroyOverlays();
  ReleaseDevice();
  if (telemetry) std::fclose(telemetry);
  if (frameTrace) std::fclose(frameTrace);
  if (readyEvent) CloseHandle(readyEvent);
  if (shared) UnmapViewOfFile(shared);
  if (sharedMap) CloseHandle(sharedMap);
  shared = nullptr;
  sharedMap = nullptr;
  if (timer) CloseHandle(timer);
  if (!hiResTimer) timeEndPeriod(1);
  UnregisterClassW(className.c_str(), GetModuleHandleW(nullptr));
  CoUninitialize();
}

}  // namespace snow::win
