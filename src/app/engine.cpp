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
#include "../core/drag_motion.h"
#include "../core/motion.h"
#include "../core/pacing.h"
#include "../core/shared_stats.h"
#include "../core/theme.h"
#include "../core/train_visibility.h"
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
  std::string device;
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
  enum class Kind { Ball, Snowman, Sparkle };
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
};

struct SnowmanDraw {
  const SnowmanDecor* sm = nullptr;
  uint64_t surfaceId = 0;  // window it stands on (0 = desktop ground)
  Vec2 base;
  Vec2 local;
  float height = 0;
  float build = 1, wobble = 0, lift = 0;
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
  std::vector<SnowmanUpdate> updates;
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
  std::wstring hintText;
  Lang labelsLang = static_cast<Lang>(-1);

  std::vector<Overlay> overlays;
  std::vector<MonitorInfo> monitors;
  World world;
  ActorSystem actors;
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
    ComPtr<ID2D1Bitmap1> tree, snowman, santa, train, yeti;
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
  std::vector<DecorLayoutItem> layoutLocal;
  // Train hit: snowman id -> (time of the hit, train direction). The tumble math
  // is in core/knock.h; entries vanish when the snowman is back on its feet.
  struct KnockRun {
    double t0 = 0;
    int dir = 1;
    uint32_t seed = 0;  // per-snowman variation, keeps the row from moving in lockstep
  };
  std::unordered_map<uint32_t, KnockRun> knockedAt;
  std::vector<HWND> destroyedTmp;

  // Snowballs: a ball rolled out of a drift stays on the edge after the mouse
  // is released, can be picked up again and stacked into a snowman.
  struct Ball : SnowballRollState {
    uint32_t id = 0;
    float vy = 0;       // falling speed after release in the air
    float vx = 0;       // horizontal speed in flight / sliding after a landing
    bool falling = false;
    bool held = false;
    uint32_t atopOf = 0;  // ball id this one rests on (0 = on the edge)
    int stack = 0;        // how many balls rest on this one
    int tierIndex = 0;    // 1 = middle ball, 2 = top ball of the tower
    double hitT0 = -1;    // train knock start time, < 0 = not hit
    int hitDir = 1;
    float sinkOffset = 1.5f;  // how deep the ball sits in its own dent
    double squashT0 = -1;  // impact squash start; burst when it elapses
    float burstVx = 0, burstVy = 0, burstSpeed = 0;
  };
  std::vector<Ball> balls;
  uint32_t nextBallId = 1;
  std::vector<SnowballSnowmanSpawn> spawns;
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
    std::vector<Local> local;
    std::vector<RectI> visibleMonitors;
  };
  std::atomic<std::shared_ptr<const SnowballHitSnapshot>> snowballHits;
  struct SnowballClick {
    UINT msg;
    std::optional<POINT> point;
    uint32_t ball = 0;
    float centerX = 0.f;
    uint64_t host = 0;
    Vec2 local{};
  };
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
  // Horizontal pointer velocity at the most recent render sample.
  std::optional<float> previousPointerX;
  // True while a ball is held/sculpted: the cursor must not erase the drift.
  bool sculpting = false;
  struct BallDebris {
    int kind = 0;  // 0 = irregular chunk, 1 = cold grain
    float x = 0, y = 0, vx = 0, vy = 0, r = 2.f;
    float px = 0, py = 0;  // previous position: motion streaks
    float rot = 0, vr = 0;
    uint32_t tint = 0xFFFFFF;
    float craterX = 0, craterR = 0;
    float life = 0, maxLife = 1.2f, alpha = 1.f;
    float settleT = -1.f;  // >= 0: sinking into the drift while fading
    double nextShed = 0;   // chunks shed grains on this schedule
  };
  std::vector<BallDebris> ballDebris;
  std::vector<BallEdge> BallEdges() const;
  void UpdateBallDebris(double now, float dt);
  void BurstBall(Ball& b, double now);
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
  void UpdateKnocks(double now);
  RectI SnowmanFootprint(const SnowmanDraw& dr, Vec2 base, bool flying) const;
  bool DrawSnowman(const SnowmanDraw& dr, const RectI& viewport, const gfx::DecorFrame& f);
  Vec2 DrawBallPosition(const Ball& b, double now) const;
  bool DrawBall(const Ball& b, const RectI& viewport, const gfx::DecorFrame& f);
  bool DrawSparkle(const Sparkle& sp, const RectI& viewport, double now);
  void DrawHarnessOutline(const RectI& rect);
  PileGeom* PreparePileGeom(const Surface& s);
  bool DrawPile(const Surface& s, const RectI& rect, const RectI& viewport, const D2D1_MATRIX_3X2_F& base);
  void BuildPileGeom(const Surface& s, PileGeom& g);
  bool DrawParticles(const Overlay& ov);
  bool DrawDebug(const Overlay& ov, const FrameTiming& ft);
  bool DrawDecorateUi(const Overlay& ov);
  // Snowball rolling: press on a snow drift, drag to scoop it up and grow.
  static LRESULT CALLBACK MouseHookProc(int code, WPARAM w, LPARAM l);
  bool OnSnowballMouse(const SnowballClick& click, float dt);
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

void Engine::SetDecor(const DecorState& decor) {
  Impl& m = *impl_;
  {
    std::lock_guard<std::mutex> lock(m.mu);
    m.decor = decor;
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

void Engine::GetDecorLayout(std::vector<DecorLayoutItem>& out) {
  std::lock_guard<std::mutex> lock(impl_->mu);
  out = impl_->layout;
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

namespace {
// Where overlays go in the z-order: the top of the topmost band, or right under
// our settings window while that is topmost (it is while the user works in it).
HWND OverlayInsertAfter(HWND keepAbove) {
  if (keepAbove && IsWindowVisible(keepAbove) && (GetWindowLongW(keepAbove, GWL_EXSTYLE) & WS_EX_TOPMOST))
    return keepAbove;
  return HWND_TOPMOST;
}
}  // namespace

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
  sprites.tree = LoadPng(dir + L"tree.png");
  sprites.snowman = LoadPng(dir + L"snowman.png");
  sprites.santa = LoadPng(dir + L"santa.png");
  sprites.train = LoadPng(dir + L"train.png");
  sprites.yeti = LoadPng(dir + L"yeti.png");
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
      SetWindowPos(ov.hwnd, OverlayInsertAfter(c.keepAbove), 0, 0, 0, 0,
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
      seenDecor = decorVer;
      decorChanged = true;
    }
    local.swap(cmds);
  }
  if (cfgChanged) ConfigureWorld();
  if (decorChanged) {
    double now = Now();
    // Items present in the first decor state were loaded from disk: no build animation.
    for (const auto& t : d.trees)
      if (!treeGrow.count(t.id)) treeGrow[t.id] = decorLoaded ? now : -100.0;
    for (const auto& s : d.snowmen) {
      bool known = smRt.count(s.id) != 0;
      auto& rt = smRt[s.id];
      if (!known && decorLoaded) rt.buildStart = now;  // newly built snowman
      if (rt.anchorHwnd != ~0ull && (rt.anchorHwnd != s.anchor.hwnd || rt.anchorTaskbar != s.anchor.taskbar))
        rt.bound = nullptr;  // moved to another window in decorate mode
      rt.anchorHwnd = s.anchor.hwnd;
      rt.anchorTaskbar = s.anchor.taskbar;
      rt.lastSnapSeq = 0;  // re-resolve the anchor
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
        {
          std::lock_guard<std::mutex> lock(mu);
          spawns.clear();
        }
        break;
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
            SetWindowPos(ov.hwnd, OverlayInsertAfter(c.keepAbove), 0, 0, 0, 0,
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
  snowmenDraw.clear();
  layoutLocal.clear();
  if (opts.harness) return;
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
    const float size = FreeDecorBaseSize(fd.kind) * fd.scale * m->scale;
    const float halfW = 0.5f * size * FreeDecorAspect(fd.kind);
    const float halfH = 0.5f * size;
    const float cx = static_cast<float>(m->work.left) + fd.nx * m->work.width();
    const float cy = static_cast<float>(m->work.top) + fd.ny * m->work.height();
    DecorLayoutItem it;
    it.id = fd.id;
    it.cls = 2;
    it.left = cx - halfW;
    it.top = cy - halfH;
    it.right = cx + halfW;
    it.bottom = cy + halfH;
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
    SnowmanRt& rt = smRt[sm.id];
    if (sm.free) {
      const MonitorInfo* m = monitorFor(sm.monitor);
      if (!m) continue;
      float h = SnowmanHeightPx(sm.scale, m->scale);
      SnowmanDraw dr;
      dr.sm = &sm;
      dr.base = Vec2(static_cast<float>(m->work.left) + sm.nx * m->work.width(),
                     static_cast<float>(m->work.top) + sm.ny * m->work.height());
      dr.height = h;
      dr.build = 1.f;
      dr.surfaceId = 0;
      snowmenDraw.push_back(dr);
      SnowmanBox b = SnowmanBounds(dr.base, h);
      DecorLayoutItem it;
      it.id = sm.id;
      it.cls = 1;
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
    if (edge.width() < 0.6f * h) h = std::max(24.f, static_cast<float>(edge.width()) / 0.6f);
    float rel = sm.relX;
    float lift = 0;
    if (now - rt.hopStart < 0.6) {
      float u = static_cast<float>((now - rt.hopStart) / 0.6);
      rel = lerpf(rt.hopFrom, rt.hopTo, easeInOut(u));
      lift = std::sin(u * kPi) * 0.45f * h;
    }
    float half = 0.3f * h;
    const float x = clampf(rel * edge.width(), half, std::max(half, edge.width() - half));
    // The base sits on the window/taskbar edge with a fixed 2.5 px bite into the
    // snow, independent of how deep the drift has grown: a growing pile must not
    // lift the snowman off its sill and leave it floating.
    const float embed = 2.5f * scale;
    dr.local = Vec2(x, embed - lift);
    dr.base = dr.local + Vec2(static_cast<float>(edge.left), static_cast<float>(edge.top));
    dr.height = h;
    dr.build = rt.buildStart > 0 ? clampf(static_cast<float>((now - rt.buildStart) / 2.0), 0.f, 1.f) : 1.f;
    if (const Surface* s = world.surface(dr.surfaceId)) dr.wobble = s->wobble;
    dr.lift = lift;
    snowmenDraw.push_back(dr);
    SnowmanBox b = SnowmanBounds(dr.base, h);
    DecorLayoutItem it;
    it.id = sm.id;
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

  // Visitors.
  std::vector<SnowmanSpot> spots;
  for (const auto& dr : snowmenDraw)
    spots.push_back({dr.sm->id, dr.base, World::MonitorIndexAt(monitors, dr.base.x, dr.base.y - 1)});
  actors.update(now, static_cast<float>(std::min(0.1, now - prevSimTime)), monitors, spots);
  uint32_t scaredId;
  float dir;
  if (actors.popSnowmanScare(scaredId, dir)) {
    for (const auto& sm : d.snowmen) {
      if (sm.id != scaredId) continue;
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
  dc->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
  D2D1_RECT_F r = D2D1::RectF(static_cast<float>(rect.left), static_cast<float>(rect.top),
                              static_cast<float>(rect.right), static_cast<float>(rect.bottom));
  if (cornerRadius > 0.5f) {
    dc->FillRoundedRectangle(D2D1::RoundedRect(r, cornerRadius, cornerRadius),
                             brush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f)));
  } else {
    dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
    dc->FillRectangle(r, brush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f)));
    dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
  }
  dc->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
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
    if (!p.sourceSurface || p.x < l || p.x > r || p.y < t || p.y > b) continue;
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
      if (p.sourceSurface || p.kind == ParticleKind::Confetti || p.x < l || p.x > r || p.y < t || p.y > b) continue;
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
    if (p.sourceSurface || p.x < l || p.x > r || p.y < t || p.y > b) continue;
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
                     Str::ToolSnowman, Str::ToolHat, Str::ToolScarf,  Str::ToolErase,      Str::ToolDone};
  for (Str s : ids) toolLabels.push_back(Widen(Tr(s, c.lang)));
  hintText = Widen(Tr(Str::TipDecorateHint, c.lang));
}

bool Engine::Impl::DrawDecorateUi(const Overlay& ov) {
  EnsureLabels();
  PaletteLayout pal = LayoutPalette(ov.work, ov.scale, c.paletteLeft, c.paletteTop);
  const wchar_t* labels[static_cast<int>(Tool::Count)];
  for (int i = 0; i < static_cast<int>(Tool::Count); ++i) labels[i] = toolLabels[static_cast<size_t>(i)].c_str();
  gfx::DecorFrame f;
  f.time = Now();
  f.reducedMotion = c.reducedMotion;
  f.theme = &CurTheme();
  f.night = c.night;
  f.dpiScale = ov.scale;
  IDWriteTextFormat* lf = Format(fmtLabel, L"Segoe UI", 11.f, ov.scale, true);
  decorR.DrawPalette(f, pal, c.activeTool, labels, lf);
  if (c.pickerOpen && ov.work.contains(c.pickerX, c.pickerY)) {
    ColorPickerLayout cp = LayoutColorPicker(c.pickerX, c.pickerY, ov.work, ov.scale);
    decorR.DrawColorPicker(f, cp, c.pickerSelected);
  }
  IDWriteTextFormat* hf = Format(fmtHint, L"Segoe UI", 13.f, ov.scale, false);
  if (hf) {
    const RectI hint = HintRect(ov.work, pal.bar, ov.scale);
    const float padX = 12.f * ov.scale, padY = 5.f * ov.scale;
    const float maxW = static_cast<float>(hint.width()) - 2.f * padX;
    ComPtr<IDWriteTextLayout> layout;
    DWRITE_TEXT_METRICS tm{};
    float boxH = static_cast<float>(hint.height());
    if (dwrite && SUCCEEDED(dwrite->CreateTextLayout(hintText.c_str(), static_cast<UINT32>(hintText.size()), hf,
                                                     maxW, 1024.f * ov.scale, layout.GetAddressOf())) &&
        layout && SUCCEEDED(layout->GetMetrics(&tm)))
      boxH = std::max(boxH, tm.height + 2.f * padY);  // the plate grows with the wrapped text
    float top = static_cast<float>(hint.top);
    if (top + boxH > static_cast<float>(ov.work.bottom))
      top = std::max(static_cast<float>(ov.work.top), static_cast<float>(ov.work.bottom) - boxH);
    const D2D1_RECT_F box = D2D1::RectF(static_cast<float>(hint.left), top, static_cast<float>(hint.right), top + boxH);
    dc->FillRoundedRectangle(D2D1::RoundedRect(box, 8 * ov.scale, 8 * ov.scale), brush(D2D1::ColorF(0, 0, 0, 0.6f)));
    if (layout)
      dc->DrawTextLayout(D2D1::Point2F(box.left + padX, top + padY), layout.Get(),
                         brush(D2D1::ColorF(1, 1, 1, 0.95f)));
    else
      dc->DrawText(hintText.c_str(), static_cast<UINT32>(hintText.size()), hf,
                   D2D1::RectF(box.left + padX, top + padY, box.right - padX, box.bottom), brush(D2D1::ColorF(1, 1, 1, 0.95f)));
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

void Engine::Impl::UpdateKnocks(double now) {
  const TrainState& train = actors.train();
  if (!train.active) {
    knockedAt.clear();
    return;
  }
  if (!c.settings.extras.train || !c.settings.extras.trainKnocksSnowmen) return;
  const TrainHitBox hit{train.x, train.length, train.dir, train.groundY};
  for (const auto& dr : snowmenDraw) {
    if (TrainHitsSnowman(hit, dr.base.x, dr.base.y))
      knockedAt.try_emplace(dr.sm->id, KnockRun{now, train.dir, dr.sm->id});
  }
  KnockBalls(now, hit);
}

RectI Engine::Impl::SnowmanFootprint(const SnowmanDraw& dr, Vec2 base, bool flying) const {
  const float throwMargin = flying ? 240.f : 0.f;
  const auto sprite = sprites.snowman ? sprites.snowman->GetSize() : D2D1::SizeF(0.f, 0.f);
  const float spriteHalf = sprite.height > 0.f ? sprite.width / sprite.height * 0.5f : 0.f;
  const float halfWidth = dr.height * (std::max(0.65f, spriteHalf) + std::abs(std::sin(dr.wobble))) + 8.f;
  return CanvasObjectBounds(base.x, base.y, halfWidth + throwMargin,
                            dr.height * 1.25f + 8.f + throwMargin, dr.height * 0.5f + 8.f);
}

bool Engine::Impl::DrawSnowman(const SnowmanDraw& dr, const RectI& viewport, const gfx::DecorFrame& f) {
  const auto knock = knockedAt.find(dr.sm->id);
  const double age = knock == knockedAt.end() ? kKnockDuration : f.time - knock->second.t0;
  const bool flying = age < kKnockDuration;
  if (!SnowmanFootprint(dr, dr.base, flying).intersects(viewport)) return false;
  const auto p = D2D1::Point2F(dr.base.x, dr.base.y);
  if (flying) {
    decorR.DrawSnowmanBroken(f, *dr.sm, p, dr.height, age, knock->second.dir, knock->second.seed);
  } else if (sprites.snowman) {
    DrawSprite(sprites.snowman.Get(), dr.base.x, dr.base.y, dr.height * easeOutCubic(dr.build), false, dr.wobble, 1.f);
  } else {
    decorR.DrawSnowman(f, *dr.sm, p, dr.height, dr.build, dr.wobble, c.decorateMode && c.hoverId == dr.sm->id);
  }
  return true;
}

Vec2 Engine::Impl::DrawBallPosition(const Ball& b, double now) const {
  Vec2 offset;
  if (b.hitT0 >= 0 && b.squashT0 < 0) {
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
  if (b.squashT0 >= 0) {
    const BallSquash sq = BallSquashScale(static_cast<float>(f.time - b.squashT0));
    decorR.DrawSnowballSquash(f, center, b.radius, b.spin, sq.sx, sq.sy);
  } else {
    decorR.DrawSnowball(f, center, b.radius, b.spin);
  }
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
  for (size_t i = 0; i < snowmenDraw.size(); ++i) {
    const SnowmanDraw& dr = snowmenDraw[i];
    if (dr.surfaceId != window.id) continue;
    const auto knock = knockedAt.find(dr.sm->id);
    const double age = knock == knockedAt.end() ? kKnockDuration : now - knock->second.t0;
    paint.bounds = UnionCanvasBounds(paint.bounds, SnowmanFootprint(dr, dr.local, age < kKnockDuration));
    paint.objects.push_back({CanvasObject::Kind::Snowman, i, dr.sm->id, dr.local, dr.height,
                             dr.build, dr.wobble, std::min(age, kKnockDuration)});
    paint.decorVersion = seenDecor;
    paint.hover = c.decorateMode ? c.hoverId : 0;
  }
  if (surface && surface->active) {
    for (size_t i = 0; i < balls.size(); ++i) {
      const Ball& b = balls[i];
      if (BallCanvasHost(b) != window.id || b.radius <= 0.5f) continue;
      Vec2 p = RestingBallOffset(b, *surface);
      if (b.hitT0 >= 0 && b.squashT0 < 0) {
        const KnockPose kp = KnockAt(now - b.hitT0, b.hitDir, b.id);
        p = p + Vec2(kp.dx, kp.dy);
      }
      const float extent = std::ceil(b.radius * 1.5f);
      paint.bounds = UnionCanvasBounds(paint.bounds, CanvasObjectBounds(p.x, p.y, extent, extent, extent));
      paint.objects.push_back({CanvasObject::Kind::Ball, i, b.id, p, b.radius, b.spin, 0.f,
                               b.squashT0 >= 0 ? now - b.squashT0 : -1.0});
    }
  }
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
        case CanvasObject::Kind::Snowman: DrawSnowman(snowmenDraw[object.index], viewport, f); break;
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
        gfx::DecorFrame tf = f;
        if (sprites.tree) {
          float k = easeOutCubic(td.grow);
          DrawSprite(sprites.tree.Get(), it.baseX, it.baseY, it.height * k, false, 0.f, 1.f);
          tf.treeBodyFromSprite = true;
        }
        decorR.DrawTree(tf, td, D2D1::Point2F(it.baseX, it.baseY), it.height, c.decorateMode && c.hoverId == t.id);
        content = true;
      }
    }
    // Free-standing decorations live on the desktop level, above trees? No:
    // drawn after the tree loop so they overlap trees when placed on top.
    for (const auto& fd : d.free) {
      for (const auto& it : layoutLocal) {
        if (it.cls != 2 || it.id != fd.id) continue;
        if (!ov.rect.containsF(it.baseX, it.baseY)) continue;
        decorR.DrawFreeDecor(f, fd, D2D1::Point2F(it.baseX, it.baseY), it.height,
                             c.decorateMode && c.hoverId == fd.id);
        content = true;
      }
    }
    for (const auto& dr : snowmenDraw)
      if (!dr.surfaceId) content = DrawSnowman(dr, ov.rect, f) || content;
    // The taskbar's pile (and snowmen standing on the taskbar) belongs to the
    // desktop level: windows drawn below clear it where they are, so it never
    // covers the bottom rows of a maximised or low window (status bars, input
    // fields), only shows where the desktop is behind it.
    for (const WindowInput& w : inputs) {
      if (!w.isTaskbar) continue;
      auto drawTaskbar = [&]() {
        if (const Surface* s = world.surface(w.id)) {
          if (s->active && DrawPile(*s, s->rect, ov.rect, base)) content = true;
        }
        for (const auto& dr : snowmenDraw)
          if (dr.surfaceId == w.id) content = DrawSnowman(dr, ov.rect, f) || content;
        for (const auto& ball : balls)
          if (BallCanvasHost(ball) == w.id) content = DrawBall(ball, ov.rect, f) || content;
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
    for (const auto& w : inputs) {
      if (!w.isTaskbar) continue;
      if (content && w.rect.intersects(ov.rect)) ClearWindowRect(w.rect, w.cornerRadius);
      for (const auto& sp : world.sparkles())
        if (sp.surface == w.id) content = DrawSparkle(sp, ov.rect, now) || content;
    }
    if (DrawParticles(ov)) content = true;
    int idx = static_cast<int>(&ov - overlays.data());
    if (actors.train().active && actors.train().monitor == idx) {
      const TrainState& tr = actors.train();
      const float spriteHeight = 90.f * tr.scale;
      const float height = sprites.train ? spriteHeight : gfx::DecorRenderer::TrainHeight(tr);
      const RectI strip(ov.rect.left, std::max(ov.rect.top, static_cast<int>(std::floor(tr.groundY - height))),
                        ov.rect.right, std::min(ov.rect.bottom, static_cast<int>(tr.groundY)));
      if (!strip.empty()) {
        const auto drag = std::find_if(inputs.begin(), inputs.end(), [&](const WindowInput& w) {
          return w.id == reinterpret_cast<uintptr_t>(moveCand_);
        });
        const auto windows = TrainWindowCoverage(strip, moveCand_, drag != inputs.end() ? &drag->rect : nullptr);
        // The train is part of the shared guest layer above this block.
        if (sprites.train)
          DrawSprite(sprites.train.Get(), tr.x - tr.dir * tr.length * 0.5f, tr.groundY, spriteHeight, tr.dir < 0,
                     0.f, 1.f);
        else
          decorR.DrawTrain(f, tr);
        content = true;
      }
    }
    if (actors.yeti().active && actors.yeti().monitor == idx) {
      const YetiState& y = actors.yeti();
      if (sprites.yeti)
        DrawSprite(sprites.yeti.Get(), y.x, y.groundY - y.lift, 110.f * y.scale, y.dir < 0, 0.f, 1.f);
      else
        decorR.DrawYeti(f, y);
      content = true;
    }
    if (actors.santa().active && actors.santa().monitor == idx) {
      const SantaState& s = actors.santa();
      if (sprites.santa) {
        float h = 150.f * s.scale;
        D2D1_SIZE_F sz = sprites.santa->GetSize();
        float w = sz.height > 0 ? h * sz.width / sz.height : h;
        float cx = s.fromRight ? s.edgeX + w * 0.5f - s.peek * w * 0.75f : s.edgeX - w * 0.5f + s.peek * w * 0.75f;
        DrawSprite(sprites.santa.Get(), cx, s.y + h * 0.5f, h, !s.fromRight, 0.f, 1.f);
      } else {
        decorR.DrawSanta(f, s);
      }
      content = true;
    }
    for (const auto& b : balls)
      if (!BallCanvasHost(b)) content = DrawBall(b, ov.rect, f) || content;
    for (const auto& d : ballDebris) {
      if (!ov.rect.containsF(d.x, d.y) || d.r <= 0.2f) continue;
      const D2D1_POINT_2F c = D2D1::Point2F(d.x, d.y);
      if (d.kind == 0) {
        decorR.DrawSnowChunk(f, c, d.r, d.rot, d.tint, d.alpha);
      } else {
        const float sp = std::sqrt(d.vx * d.vx + d.vy * d.vy);
        if (sp > 260.f) {
          const float len = std::min(22.f, sp * 0.02f);
          const D2D1_POINT_2F from = D2D1::Point2F(d.x - d.vx / sp * len, d.y - d.vy / sp * len);
          decorR.DrawSnowStreak(f, from, c, std::max(0.7f, d.r * 1.1f), d.tint);
        } else {
          decorR.DrawSnowGrain(f, c, d.r, d.tint, d.alpha);
        }
      }
      content = true;
    }
    // Desktop-level content is painted behind the measured visible window bodies.
    for (const auto& w : inputs)
      if (!w.isTaskbar && w.rect.intersects(ov.rect)) ClearWindowRect(w.rect, w.cornerRadius);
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
  if (w == WM_LBUTTONDOWN) {
    SetHookLeftButton(true);
    SnowballClick click{WM_LBUTTONDOWN, ms->pt};
    self->swallowHookUp = self->CanCaptureSnowballPress(ms->pt, click);
    if (self->swallowHookUp) {
      self->mouseButton.capture(ms->time);
      self->QueueSnowballClick(click);
      return 1;
    }
  } else if (w == WM_LBUTTONUP) {
    SetHookLeftButton(false);
    if (self->mouseButton.release(ms->time)) self->QueueSnowballClick({WM_LBUTTONUP, ms->pt});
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
        impl->QueueSnowballClick({WM_LBUTTONUP, valid ? std::optional<POINT>(point) : std::nullopt});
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
  if (opts.harness || c.decorateMode || c.paused || !c.settings.extras.snowballs) {
    snowballHits.store(nullptr);
    return;
  }
  auto hits = std::make_shared<SnowballHitSnapshot>();
  hits->visibleMonitors = visibleCanvasMonitors;
  for (const Surface* s : world.drawOrder()) {
    if (!s->isTaskbar) continue;
    hits->taskbars.push_back(s->rect);
    if (s->pile.peak() >= 2.f)
      hits->edges.push_back({s->rect, s->pile.width(), s->pile.step(), s->pile.heights()});
  }
  for (const auto& b : balls) {
    const uint64_t host = BallCanvasHost(b);
    const auto* support = world.surface(host);
    if (!host || (support && support->isTaskbar))
      hits->balls.push_back({b.id, DrawBallPosition(b, world.now()), b.radius, host});
  }
  for (const auto& w : inputs) {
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
  if (b.atopOf) {
    if (const Ball* parent = FindBall(b.atopOf)) return BallCanvasHost(*parent);
  }
  return b.held || b.falling ? 0 : b.surface;
}

Vec2 Engine::Impl::RestingBallOffset(const Ball& b, const Surface& surface) const {
  if (b.atopOf) {
    if (const Ball* parent = FindBall(b.atopOf)) {
      const Vec2 p = RestingBallOffset(*parent, surface);
      return Vec2(p.x, p.y - parent->radius * 0.92f - b.radius * 0.92f);
    }
  }
  const float y = b.squashT0 >= 0 ? -b.radius * 0.45f : -b.radius + b.sinkOffset;
  return {std::clamp(b.localX, 0.f, surface.pile.width()), y};
}

Vec2 Engine::Impl::BallPos(const Ball& b) const {
  if (b.atopOf) {
    if (const Ball* parent = FindBall(b.atopOf)) {
      const Vec2 p = BallPos(*parent);
      return {p.x, p.y - parent->radius * 0.92f - b.radius * 0.92f};
    }
  }
  if ((b.falling || b.held) && !b.atopOf) return {b.flightX, b.y};
  const Surface* surface = world.surface(b.surface);
  if (!surface) return {b.flightX, b.y};
  return RestingBallOffset(b, *surface) + Vec2(static_cast<float>(surface->rect.left),
                                              static_cast<float>(surface->rect.top));
}

bool Engine::Impl::GrabSnowball(Ball& b, float pointerX, float centerX, float pointerY) {
  const Surface* support = world.surface(b.surface);
  const Vec2 grabbedPos = BallPos(b);
  const bool airborne = b.falling || b.lifted || b.atopOf != 0 || b.held || !support || !support->active ||
                        b.squashT0 >= 0 || b.hitT0 >= 0;
  if (Ball* parent = FindBall(b.atopOf)) {
    b.localX = parent->localX;
    --parent->stack;
    for (auto& sibling : balls)
      if (sibling.atopOf == parent->id && sibling.tierIndex > b.tierIndex) --sibling.tierIndex;
  }
  b.atopOf = 0;
  b.tierIndex = 0;
  b.held = true;
  b.falling = false;
  b.vx = b.vy = b.sinkOffset = 0.f;
  b.squashT0 = -1;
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

bool Engine::Impl::OnSnowballMouse(const SnowballClick& click, float dt) {
  const auto pt = click.point;
  if (c.decorateMode || c.paused || !c.settings.extras.snowballs) return false;
  if (click.msg == WM_LBUTTONDOWN) {
    if (!pt) return false;
    pressPoint = *pt;
    previousPointerX = static_cast<float>(pt->x);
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
    b.radius = world.scoopSnowball(s->id, lx, lx, b.radius, b.radius0, b.area);
    b.y = BallSurfaceCenterY(static_cast<float>(s->rect.top), b.radius);
    b.grabOffsetX = 0.f;
    b.grabOffsetY = b.y - static_cast<float>(pt->y);
    b.lifted = false;
    balls.push_back(b);
    sculpting = true;
    // Keep the desk tidy: drop the oldest resting ball once there are too many.
    while (balls.size() > 32) {
      auto it = std::find_if(balls.begin(), balls.end(), [](const Ball& x) { return !x.held; });
      if (it == balls.end()) break;
      balls.erase(it);
    }
    return true;
  }
  if (click.msg != WM_LBUTTONUP) return false;
  if (towerPressId && pt) MoveTowerPress(static_cast<float>(pt->x));
  sculpting = false;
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
  if (held->lifted) {
    held->lifted = false;
    held->held = false;
    held->falling = true;
    const float dx = pointerX && previousPointerX ? *pointerX - *previousPointerX : 0.f;
    held->vx = std::clamp(dx / std::max(1e-3f, dt) * 0.9f, -kBallMaxThrow, kBallMaxThrow);
    held->vy = 0.f;
    held->sinkOffset = 0.f;
    sculpting = false;
    return true;
  }
  held->held = false;
  const float traveledX = pointerX ? *pointerX - pressPoint.x : 0.f;
  if (std::fabs(traveledX) >= 4.f && !held->stack) {
    for (auto& host : balls) {
      if (&host == &*held || host.held || host.falling || host.hitT0 >= 0 || host.squashT0 >= 0 ||
          host.surface != held->surface || host.atopOf || host.stack >= 2 ||
          !BallCanStackOnRoll(held->localX, held->radius, host.localX, host.radius)) continue;
      held->atopOf = host.id;
      held->localX = host.localX;
      held->tierIndex = ++host.stack;
      if (host.stack >= 2) SpawnSnowmanFromTower(host, ballLastNow);
      return true;
    }
  }
  // Release preserves horizontal momentum. Pointer Y never lifts the ball.
  const float dx = pointerX && previousPointerX ? *pointerX - *previousPointerX : 0.f;
  held->vx = BallThrowSpeed(BallReleaseSpeed(dx / dt, true), 0.9f) * 0.9f;
  world.pressPile(held->surface, held->localX, held->radius);
  return true;
}

void Engine::Impl::SpawnSnowmanFromTower(Ball& base, double now) {
  (void)now;
  const Surface* s = world.surface(base.surface);
  if (!s) return;
  float midR = 0.f, topR = 0.f;
  uint32_t midId = 0, topId = 0;
  for (const auto& b : balls) {
    if (b.atopOf != base.id) continue;
    if (b.tierIndex == 1) {
      midR = b.radius;
      midId = b.id;
    } else if (b.tierIndex == 2) {
      topR = b.radius;
      topId = b.id;
    }
  }
  const int layers = topId != 0 ? 3 : 2;
  const float H = std::max(8.f, 5.f * base.radius);  // classic bottom = 0.2 * height
  SnowballSnowmanSpawn sp;
  sp.surface = base.surface;
  sp.relX = s->pile.width() > 1.f ? std::clamp(base.localX / s->pile.width(), 0.f, 1.f) : 0.5f;
  sp.scale = H / (92.f * std::max(0.1f, s->scale));
  sp.taskbar = s->isTaskbar;
  sp.layers = layers;
  sp.fBottom = base.radius / H;
  sp.fMiddle = layers == 3 ? midR / H : 0.f;
  sp.fTop = (layers == 3 ? topR : midR) / H;
  {
    std::lock_guard<std::mutex> lock(mu);
    spawns.push_back(sp);
  }
  if (notify) PostMessageW(notify, WM_APP_DECOR_UPDATE, 0, 0);
  const uint32_t bId = base.id, mId = midId, tId = topId;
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
  while (b->atopOf) {
    Ball* parent = FindBall(b->atopOf);
    if (!parent) break;
    b = parent;
  }
  return b->stack >= 1 ? b : nullptr;
}

std::vector<BallEdge> Engine::Impl::BallEdges() const {
  std::vector<BallEdge> edges;
  edges.reserve(world.surfaces().size());
  for (const Surface* s : world.drawOrder()) {
    if (!s || !s->active || s->isTaskbar) continue;
    edges.push_back(BallEdge{s->id, static_cast<float>(s->rect.left), static_cast<float>(s->rect.right),
                             static_cast<float>(s->rect.top), s->z, true, false});
  }
  std::sort(edges.begin(), edges.end(), [](const BallEdge& a, const BallEdge& b) { return a.z < b.z; });
  for (const Surface* s : world.drawOrder()) {
    if (!s || !s->active || !s->isTaskbar) continue;
    edges.push_back(BallEdge{s->id, static_cast<float>(s->rect.left), static_cast<float>(s->rect.right),
                             static_cast<float>(s->rect.top), 1 << 20, true, true});
  }
  return edges;
}

// Shatter pieces fall back onto the drift and melt into the pile where they land.
void Engine::Impl::BurstBall(Ball& b, double now) {
  (void)now;
  b.squashT0 = -1;
  const Surface* ns = world.surface(b.surface);
  if (!ns) {
    goneBalls.push_back(b.id);
    return;
  }
  const float burst = std::max(b.burstSpeed, kBallShatterSpeed);
  const float impactVx = b.burstVx;
  const float top = static_cast<float>(ns->rect.top);
  const uint32_t seed = b.id * 2654435761u;
  const int dir = impactVx >= 0.f ? 1 : -1;
  const float flightX = static_cast<float>(ns->rect.left) + b.localX;
  const float scale = ns->scale;

  BurstChunk chunks[12];
  const int nc = BallBurstChunks(burst, impactVx, seed ^ 0x51ED270Bu, chunks, 12);
  for (int i = 0; i < nc; ++i) {
    BallDebris d;
    d.kind = 0;
    d.x = d.px = flightX + chunks[i].vx * 0.004f;
    d.y = d.py = top - chunks[i].r * scale * 0.9f;
    d.vx = chunks[i].vx * scale;
    d.vy = chunks[i].vy * scale;
    d.r = chunks[i].r * scale;
    d.rot = chunks[i].rot;
    d.vr = chunks[i].vr;
    d.tint = (i % 3 == 0) ? 0xEEF5FF : 0xFFFFFF;
    d.craterX = flightX;
    d.craterR = b.radius * 1.6f;
    d.maxLife = 0.9f + static_cast<float>(i % 4) * 0.18f;
    d.nextShed = 0.0;
    ballDebris.push_back(d);
  }
  BurstGrain grains[96];
  const int ng = BallBurstGrains(burst, impactVx, seed ^ 0x9E3779B9u, grains, 96);
  static const uint32_t kTint[3] = {0xFFFFFF, 0xEEF5FF, 0xDCE9FF};
  for (int i = 0; i < ng; ++i) {
    BallDebris d;
    d.kind = 1;
    d.x = d.px = flightX + grains[i].vx * 0.0025f;
    d.y = d.py = top - grains[i].r * scale;
    d.vx = grains[i].vx * scale;
    d.vy = grains[i].vy * scale;
    d.r = grains[i].r * scale;
    d.tint = kTint[grains[i].tint % 3];
    d.craterX = flightX;
    d.craterR = b.radius * 1.6f;
    d.maxLife = 0.8f + static_cast<float>(i % 5) * 0.14f;
    ballDebris.push_back(d);
  }
  // Directed crater with pronounced ridges, depth scaled to the local drift.
  const float localH = ns->pile.heightAt(std::clamp(b.localX, 0.f, ns->pile.width()));
  world.craterPile(ns->id, b.localX, b.radius * 1.3f,
                   BallImpactDentDepth(b.radius, b.burstSpeed, localH), dir);
  goneBalls.push_back(b.id);
}

void Engine::Impl::UpdateBallDebris(double now, float dt) {
  (void)now;
  if (ballDebris.empty()) return;
  const std::vector<BallEdge> edges = BallEdges();
  static const uint32_t kTint[3] = {0xFFFFFF, 0xEEF5FF, 0xDCE9FF};
  static uint32_t shedSeed = 0x1234567u;
  std::vector<BallDebris> born;
  born.reserve(64);
  for (auto& d : ballDebris) {
    d.life += dt;
    if (d.settleT >= 0.f) {
      // Sinking into the drift: 2-3 px down while alpha goes to zero.
      d.settleT += dt;
      d.y += 16.f * dt;
      d.alpha = std::max(0.f, 1.f - d.settleT / 0.15f);
      if (d.settleT >= 0.15f) d.r = 0.f;
      continue;
    }
    d.alpha = ParticleFadeAlpha(d.life, d.maxLife);
    d.px = d.x;
    d.py = d.y;
    const bool grain = d.kind == 1;
    if (!grain && static_cast<double>(d.life) >= d.nextShed && ballDebris.size() < 420) {
      // Chunks crumble in flight: 1-2 grains every 25-35 ms leave a trail.
      BurstGrain shed[2];
      shedSeed ^= static_cast<uint32_t>(d.x * 7.f) + 0x9E3779B9u;
      const int nshed = BallChunkShed(shedSeed, d.vx, d.vy, shed, 2);
      for (int k = 0; k < nshed; ++k) {
        BallDebris g;
        g.kind = 1;
        g.x = g.px = d.x + static_cast<float>(k) * 2.f;
        g.y = g.py = d.y + 1.f;
        g.vx = shed[k].vx * 0.22f + d.vx * 0.10f;
        g.vy = shed[k].vy * 0.22f + d.vy * 0.08f;
        g.r = shed[k].r * std::max(0.6f, d.r * 0.12f);
        g.tint = kTint[shed[k].tint % 3];
        g.maxLife = 0.7f + static_cast<float>(k) * 0.2f;
        born.push_back(g);
      }
      shedSeed = shedSeed * 1664525u + 1013904223u;
      d.nextShed = static_cast<double>(d.life) + 0.025 + static_cast<double>(shedSeed % 11u) * 0.001;
    }
    // Quadratic air drag: fast spray brakes hard, slow crumbs drift down.
    const float speed = std::sqrt(d.vx * d.vx + d.vy * d.vy);
    const float k = grain ? 0.0030f : 0.0012f;
    d.vx -= d.vx * speed * k * dt;
    d.vy += (grain ? 1250.f : 1650.f) * dt - d.vy * speed * k * dt;
    d.x += d.vx * dt;
    d.y += d.vy * dt;
    d.rot += d.vr * dt;

    int best = -1, bestZ = 0;
    for (int i = 0; i < static_cast<int>(edges.size()); ++i) {
      const BallEdge& e = edges[i];
      if (!e.active || d.x < e.left || d.x > e.right) continue;
      if (d.y < e.topY) continue;
      if (best < 0 || e.z < bestZ) {
        best = i;
        bestZ = e.z;
      }
    }
    if (best >= 0) {
      const BallEdge& e = edges[best];
      const Surface* sf = world.surface(e.id);
      if (sf && sf->pile.width() > 0.f) {
        const float depositX = AvoidCraterDepositX(d.x, d.craterX, d.craterR);
        const float lx = std::clamp(depositX - static_cast<float>(sf->rect.left), 0.f, sf->pile.width());
        const float top = static_cast<float>(sf->rect.top);
        if (!grain) {
          // A chunk does not bounce like rubber: it cracks into 2-3 grains and
          // soaks into the drift on the spot.
          const int split = 2 + static_cast<int>(d.tint % 2);
          for (int k2 = 0; k2 < split; ++k2) {
            BallDebris g;
            g.kind = 1;
            g.x = g.px = d.x + (static_cast<float>(k2) - 0.5f) * d.r * 0.8f;
            g.y = g.py = top - 1.f;
            g.vx = d.vx * 0.35f + (static_cast<float>(k2) - 1.f) * 40.f;
            g.vy = -60.f - static_cast<float>(k2) * 25.f;
            g.r = std::max(0.8f, d.r * 0.35f);
            g.tint = kTint[static_cast<size_t>(k2) % 3];
            g.maxLife = 0.8f;
            born.push_back(g);
          }
          world.depositPile(e.id, lx, d.r * 0.45f);
        } else {
          world.depositPile(e.id, lx, std::max(0.4f, d.r * 0.4f));
        }
        d.y = top - 1.f;
        d.vx = 0.f;
        d.vy = 0.f;
        d.settleT = 0.f;
      }
      continue;
    } else if (d.y > 4000.f) {
      d.r = 0.f;
    }
  }
  ballDebris.insert(ballDebris.end(), born.begin(), born.end());
  ballDebris.erase(std::remove_if(ballDebris.begin(), ballDebris.end(), [](const BallDebris& d) { return d.r <= 0.f; }),
                   ballDebris.end());
}

void Engine::Impl::UpdateHeldSnowball(Ball& b, std::optional<POINT> pointer) {
  const auto point = pointer ? std::optional<Vec2>(Vec2(static_cast<float>(pointer->x), static_cast<float>(pointer->y)))
                             : std::nullopt;
  const SnowballRoll roll = MoveHeldSnowball(world, b, point);
  if (roll == SnowballRoll::Held) return;
  b.held = false;
  b.falling = true;
  b.vx = roll == SnowballRoll::FellLeft ? -140.f : roll == SnowballRoll::FellRight ? 140.f : 0.f;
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
      if (sculpting) OnSnowballMouse({WM_LBUTTONUP, std::nullopt}, dt);
    }
    if ((rejectedClickTarget || !OnSnowballMouse(click, dt)) && click.point)
      ForwardRejectedSnowballClick(click.msg, *click.point);
    else if (click.msg == WM_LBUTTONUP) rejectedClickTarget = nullptr;
  }
  frameClicks.clear();
  previousPointerX = pointerX;
  if (c.decorateMode || c.paused || !c.settings.extras.snowballs) {
    for (auto& b : balls) {
      b.held = false;
      b.falling = false;
    }
    towerPressId = 0;
    sculpting = false;
    return;
  }
  if (pointerX) MoveTowerPress(*pointerX);

  // Landing candidates: active windows topmost first, the taskbar last.
  const std::vector<BallEdge> edges = BallEdges();

  goneBalls.clear();
  for (auto& b : balls) {
    if (b.hitT0 >= 0 && now - b.hitT0 > kKnockDuration) b.hitT0 = -1;
    if (b.held) {
      UpdateHeldSnowball(b, cursor);
      continue;
    }
    const Surface* s = world.surface(b.surface);
    if (b.squashT0 >= 0) {
      if (now - b.squashT0 >= 0.042) BurstBall(b, now);
      continue;  // frozen mid-squash
    }
    if (b.atopOf) continue;  // position comes from the ball underneath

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
        b.vx = 0.f;
        b.vy = 0.f;
      }
    }

    if (b.falling) {
      const float prevBottom = b.y + b.radius;
      b.vy += kBallGravity * dt;
      b.vx *= std::exp(-0.7f * dt);
      b.flightX += b.vx * dt;
      b.y += b.vy * dt;
      const float currBottom = b.y + b.radius;
      bool onBall = false;
      if (b.vy > 0.f) {
        for (auto& host : balls) {
          if (&host == &b || host.held || host.falling || host.squashT0 >= 0 || host.hitT0 >= 0) continue;
          if (host.stack >= 2) continue;
          const Vec2 hp = BallPos(host);
          if (std::fabs(b.flightX - hp.x) > host.radius * 0.9f) continue;
          const float hostTop = hp.y - host.radius;
          if (prevBottom <= hostTop && currBottom >= hostTop) {
            b.atopOf = host.id;
            b.surface = host.surface;
            b.localX = host.localX;
            b.tierIndex = ++host.stack;
            b.flightX = hp.x;
            b.falling = false;
            b.vx = 0.f;
            b.vy = 0.f;
            onBall = true;
            break;
          }
        }
      }
      if (onBall) continue;
      const float landTol = 2.5f * (s ? s->scale : 1.f);
      int hit = BallLandingEdgeTol(prevBottom, currBottom, b.flightX, edges.data(),
                                   static_cast<int>(edges.size()), landTol);
      if (hit < 0) {
        // The taskbar is an unconditional floor: a ball already a couple of
        // pixels into the drift must not sink through it.
        const int floorHit = BallTaskbarClamp(currBottom, b.flightX, edges.data(), static_cast<int>(edges.size()));
        if (floorHit >= 0) hit = floorHit;
      }
      if (hit >= 0 && !edges[hit].taskbar &&
          !BallOnEdgeSpan(b.flightX, edges[hit].left, edges[hit].right, b.radius)) {
        hit = -1;  // near a corner there is nothing to rest on: it falls past
      }
      if (hit >= 0) {
        const BallEdge& e = edges[hit];
        const Surface* ns = world.surface(e.id);
        if (ns) {
          const uint64_t prevSurface = b.surface;
          b.surface = e.id;
          b.localX = std::clamp(b.flightX - static_cast<float>(ns->rect.left), 0.f,
                                std::max(0.f, ns->pile.width()));
          const float impact = std::fabs(b.vy);
          const bool fromWindow = prevSurface != e.id;
          const bool shatter = BallShatters(impact) ||
                               (e.taskbar && fromWindow && impact >= kBallForceShatterTaskbar);
          if (shatter) {
            // Squash for ~40 ms first: the ball flattens against the surface
            // (2-3 frames), then the burst is released from its centre.
            b.squashT0 = now;
            b.burstVx = b.vx;
            b.burstVy = b.vy;
            b.burstSpeed = impact;
            b.falling = false;
            b.vy = 0.f;
            b.vx = 0.f;
            b.localX = b.flightX - static_cast<float>(ns->rect.left);
            b.flightX = static_cast<float>(ns->rect.left) + b.localX;
            b.y = static_cast<float>(ns->rect.top) - b.radius * 0.45f;
            continue;
          }
          // A soft landing still presses a visible dent: depth from the radius
          // and the vertical impact, centre sinks ~28 % into it.
          const float localH = ns->pile.heightAt(std::clamp(b.localX, 0.f, ns->pile.width()));
          const float dent = BallImpactDentDepth(b.radius, impact, localH);
          world.craterPile(ns->id, b.localX, b.radius * 1.1f, dent, b.vx >= 0.f ? 1 : -1);
          b.sinkOffset = BallSinkOffset(dent);
          b.y = static_cast<float>(ns->rect.top) - b.radius + b.sinkOffset;
          b.vy = BallBounceSpeed(impact);
          b.falling = b.vy != 0.f;  // soft hit: it stays lying on the edge
          if (!b.falling) b.vx *= 0.2f;
          if (b.falling) b.vx *= 0.6f;
        }
      }
      continue;
    }

    // Lying on its edge: rolling friction, a dent under the ball, and it rides
    // the window when the window moves.
    if (s) {
      b.vx *= std::exp(-6.f * dt);
      if (std::fabs(b.vx) > 8.f) {
        b.localX = std::clamp(b.localX + b.vx * dt, 0.f, std::max(0.f, s->pile.width()));
      }
      world.pressPile(b.surface, b.localX, b.radius);
      b.y = BallSurfaceCenterY(static_cast<float>(s->rect.top), b.radius) + b.sinkOffset;
      b.flightX = static_cast<float>(s->rect.left) + b.localX;
    }
  }
  UpdateBallDebris(now, dt);
  if (!goneBalls.empty()) {
    balls.erase(std::remove_if(balls.begin(), balls.end(),
                               [&](const Ball& b) {
                                 return std::find(goneBalls.begin(), goneBalls.end(), b.id) != goneBalls.end();
                               }),
                balls.end());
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
  UpdateKnocks(ft.target);
  ScanPopupMenus(ft.target);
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
