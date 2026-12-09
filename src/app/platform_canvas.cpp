#include "platform_canvas.h"

#include "../core/drag_motion.h"
#include "../core/pacing.h"

#include <dwmapi.h>
#include <wingdi.h>
#include <winuser.h>

namespace snow::win {
namespace {

constexpr UINT kPositionFlags = SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOSENDCHANGING | SWP_DEFERERASE;
constexpr double kLatchRefreshSeconds = 0.25;  // DWM timing re-read interval

LRESULT CALLBACK CanvasProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
  switch (msg) {
    case WM_NCHITTEST: return HTTRANSPARENT;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND: return 1;
    case WM_DPICHANGED:
    case WM_CLOSE: return 0;
    case WM_NCDESTROY: RemovePropW(hwnd, kCanvasHostProperty); break;
    default: break;
  }
  return DefWindowProcW(hwnd, msg, w, l);
}

bool Topmost(HWND hwnd) {
  return (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
}

CanvasHostSample ReadHostSample(HWND host) {
  RECT raw{};
  if (!GetWindowRect(host, &raw)) return {};
  const auto dpi = GetDpiForWindow(host);
  const auto monitor = MonitorFromRect(&raw, MONITOR_DEFAULTTONEAREST);
  if (!dpi || !monitor) return {};
  return {{raw.left, raw.top, raw.right, raw.bottom}, static_cast<uint32_t>(GetWindowLongW(host, GWL_STYLE)),
          static_cast<uint32_t>(GetWindowLongW(host, GWL_EXSTYLE)), dpi, reinterpret_cast<uintptr_t>(monitor)};
}

}  // namespace

void CanvasWindows::Start() {
  WNDCLASSW cls{};
  cls.lpfnWndProc = CanvasProc;
  cls.hInstance = GetModuleHandleW(nullptr);
  cls.lpszClassName = kCanvasClass;
  RegisterClassW(&cls);
  MSG msg;
  PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
  std::lock_guard lock(mutex_);
  threadId_ = GetCurrentThreadId();
  WakeLocked();
}

void CanvasWindows::Stop() {
  {
    std::lock_guard lock(mutex_);
    threadId_ = 0;
    queued_ = false;
    requests_.clear();
  }
  for (const auto& entry : native_) DestroyWindow(entry.second.hwnd);
  native_.clear();
}

void CanvasWindows::WakeLocked() {
  if (!queued_ && threadId_) queued_ = PostThreadMessageW(threadId_, kSyncCanvasWindows, 0, 0) != FALSE;
}

HWND CanvasWindows::Request(HWND host, DWORD pid) {
  std::lock_guard lock(mutex_);
  auto [it, inserted] = requests_.try_emplace(host, RequestState{pid, nullptr, {}, 0});
  if (!inserted && it->second.pid != pid) {
    it->second = RequestState{pid, nullptr, {}, 0};
    inserted = true;
  }
  if (inserted || !it->second.canvas) WakeLocked();
  return it->second.canvas;
}

void CanvasWindows::Publish(HWND host, HWND canvas, RectI localBounds, int pileFrameWidth) {
  std::lock_guard lock(mutex_);
  auto it = requests_.find(host);
  if (it == requests_.end() || it->second.canvas != canvas) return;
  if (it->second.localBounds == localBounds && it->second.pileFrameWidth == pileFrameWidth) return;
  it->second.localBounds = localBounds;
  it->second.pileFrameWidth = pileFrameWidth;
  WakeLocked();
}

void CanvasWindows::Remove(HWND host) {
  std::lock_guard lock(mutex_);
  if (requests_.erase(host)) WakeLocked();
}

void CanvasWindows::Clear() {
  std::lock_guard lock(mutex_);
  requests_.clear();
  WakeLocked();
}

void CanvasWindows::SetVisibleMonitors(const std::vector<RectI>& monitors) {
  std::lock_guard lock(mutex_);
  if (requestedMonitors_ == monitors) return;
  requestedMonitors_ = monitors;
  WakeLocked();
}

bool CanvasWindows::HostAlive(HWND host, DWORD pid) const {
  DWORD current = 0;
  return GetWindowThreadProcessId(host, &current) && current == pid &&
         IsWindowVisible(host) && !IsIconic(host) && !IsCloaked(host);
}

void CanvasWindows::Place(HWND host, NativeCanvas& canvas) {
  constexpr UINT flags = kPositionFlags | SWP_NOMOVE | SWP_NOSIZE;
  // Changing bands can also change the host's predecessor. Take a fresh
  // reading before inserting the canvas within the destination band.
  for (int pass = 0; pass < 2; ++pass) {
    const HWND predecessor = GetWindow(host, GW_HWNDPREV);
    const auto order = PlaceCanvas(predecessor == canvas.hwnd, Topmost(canvas.hwnd), Topmost(host),
                                   predecessor != nullptr, predecessor && Topmost(predecessor));
    switch (order) {
      case CanvasZOrder::Keep: return;
      case CanvasZOrder::Promote:
      case CanvasZOrder::Demote: {
        const HWND band = order == CanvasZOrder::Promote ? HWND_TOPMOST : HWND_NOTOPMOST;
        if (!SetWindowPos(canvas.hwnd, band, 0, 0, 0, 0, flags)) return;
        break;
      }
      case CanvasZOrder::AfterPredecessor:
      case CanvasZOrder::TopOfBand: {
        // A real insert-after HWND can change the canvas's topmost style.
        // HWND_TOP raises it within its current band.
        const HWND insert = order == CanvasZOrder::AfterPredecessor ? predecessor : HWND_TOP;
        SetWindowPos(canvas.hwnd, insert, 0, 0, 0, 0, flags);
        return;
      }
    }
  }
}

void CanvasWindows::UpdateClip(NativeCanvas& canvas) {
  if (canvas.bounds.empty()) return;
  // Keep the last painted drift inside an edge that shrank before the next
  // render. Decorations may extend beyond the roof, so their canvas keeps its shape.
  const RectI content = ClipCanvasToShrunkFrame(canvas.bounds, canvas.frame, canvas.pileFrameWidth);
  if (visibleMonitors_.size() == 1 && visibleMonitors_[0].intersect(canvas.bounds) == canvas.bounds &&
      content == canvas.bounds && canvas.clip.empty() && canvas.shown) return;
  std::vector<RectI> clip;
  for (const RectI& monitor : visibleMonitors_) {
    const RectI part = content.intersect(monitor);
    if (!part.empty()) clip.push_back(CanvasLocalBounds(canvas.bounds, part));
  }
  if (clip.empty()) {
    if (canvas.shown) ShowWindow(canvas.hwnd, SW_HIDE);
    canvas.shown = false;
    return;
  }
  const bool full = clip.size() == 1 && clip[0] == RectI(0, 0, canvas.bounds.width(), canvas.bounds.height());
  if (full) clip.clear();
  if (clip != canvas.clip) {
    HRGN region = nullptr;
    for (const RectI& part : clip) {
      HRGN piece = CreateRectRgn(part.left, part.top, part.right, part.bottom);
      if (!region) region = piece;
      else if (piece) {
        CombineRgn(region, region, piece, RGN_OR);
        DeleteObject(piece);
      }
    }
    if ((!clip.empty() && !region) || !SetWindowRgn(canvas.hwnd, region, TRUE)) {
      if (region) DeleteObject(region);
      if (canvas.shown) ShowWindow(canvas.hwnd, SW_HIDE);
      canvas.shown = false;
      return;
    }
    canvas.clip = std::move(clip);
  }
  if (!canvas.shown) {
    canvas.shown = SetWindowPos(canvas.hwnd, nullptr, 0, 0, 0, 0,
                                kPositionFlags | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_SHOWWINDOW) != FALSE;
  }
}

void CanvasWindows::UpdatePosition(NativeCanvas& canvas, RectI frame, RectI localBounds) {
  if (localBounds.empty()) return;
  if (frame.empty()) frame = canvas.frame;
  if (frame.empty()) return;
  const bool sameLayout = localBounds == canvas.localBounds;
  const RectI bounds = sameLayout ? TranslateCanvas(canvas.bounds, canvas.frame, frame)
                                  : CanvasScreenBounds(frame, localBounds);
  if (bounds != canvas.bounds) {
    UINT flags = kPositionFlags | SWP_NOZORDER;
    if (sameLayout || (bounds.width() == canvas.bounds.width() && bounds.height() == canvas.bounds.height()))
      flags |= SWP_NOSIZE;
    if (!SetWindowPos(canvas.hwnd, nullptr, bounds.left, bounds.top, bounds.width(), bounds.height(), flags)) return;
    canvas.bounds = bounds;
  }
  canvas.localBounds = localBounds;
  canvas.frame = frame;
  UpdateClip(canvas);
}

std::optional<RectI> CanvasWindows::ReadHostFrame(HWND host, NativeCanvas& canvas, bool refresh) {
  const auto sample = ReadHostSample(host);
  const double now = Now();
  const auto cached = canvas.frameCache.Observe(sample, now);
  if (sample.raw.empty() || (cached && !(refresh && canvas.frameCache.Stable(now)))) return cached;

  const auto visible = ReadExtendedFrame(host);
  const auto after = ReadHostSample(host);
  return canvas.frameCache.Measure(sample, visible, after, Now());
}

void CanvasWindows::Sync() {
  std::unordered_map<HWND, RequestState> requests;
  {
    std::lock_guard lock(mutex_);
    queued_ = false;
    requests = requests_;
    visibleMonitors_ = requestedMonitors_;
  }
  for (auto it = native_.begin(); it != native_.end();) {
    auto req = requests.find(it->first);
    if (req != requests.end() && req->second.canvas == it->second.hwnd) {
      ++it;
    } else {
      DestroyWindow(it->second.hwnd);
      it = native_.erase(it);
    }
  }
  for (const auto& [host, req] : requests) {
    if (!HostAlive(host, req.pid)) {
      HostHidden(host);
      continue;
    }
    auto it = native_.find(host);
    if (it == native_.end()) {
      constexpr DWORD ex = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE |
                           WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP;
      HWND hwnd = CreateWindowExW(ex | (Topmost(host) ? WS_EX_TOPMOST : 0), kCanvasClass, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr,
                                  GetModuleHandleW(nullptr), nullptr);
      if (!hwnd) continue;
      SetPropW(hwnd, kCanvasHostProperty, host);
      if (!SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA)) {
        DestroyWindow(hwnd);
        continue;
      }
      {
        std::lock_guard lock(mutex_);
        auto current = requests_.find(host);
        if (current != requests_.end() && current->second.pid == req.pid && !current->second.canvas) {
          current->second.canvas = hwnd;
          auto& canvas = native_[host];
          canvas.hwnd = hwnd;
          canvas.pid = req.pid;
          continue;
        }
      }
      DestroyWindow(hwnd);
      continue;
    }
    auto& canvas = it->second;
    Place(host, canvas);
    canvas.pileFrameWidth = req.pileFrameWidth;
    canvas.layoutPending = canvas.localBounds != req.localBounds;
    if (canvas.localBounds == req.localBounds) {
      UpdateClip(canvas);
      continue;
    }
    const auto frame = ReadHostFrame(host, canvas, false);
    if (frame) {
      UpdatePosition(canvas, LeadFrame(canvas, *frame), req.localBounds);
      canvas.layoutPending = canvas.localBounds != req.localBounds;
    }
  }
}

void CanvasWindows::LocationChanged(HWND host) {
  auto it = native_.find(host);
  if (it == native_.end()) return;
  auto& canvas = it->second;
  if (!IsWindowVisible(host) || IsIconic(host)) {
    HostHidden(host);
    return;
  }
  TrackFrame(host, canvas, false);
}

void CanvasWindows::TrackFrame(HWND host, NativeCanvas& canvas, bool refresh) {
  if (const auto visibleFrame = ReadHostFrame(host, canvas, refresh)) {
    UpdatePosition(canvas, LeadFrame(canvas, *visibleFrame), canvas.localBounds);
    if (canvas.layoutPending) {
      std::lock_guard lock(mutex_);
      WakeLocked();
    }
  }
  Place(host, canvas);
}

RectI CanvasWindows::LeadFrame(NativeCanvas& canvas, RectI measured) {
  // A size change is a resize, not a drag: never lead an edge that moves alone.
  if (!canvas.measured.empty() && FrameSizeChanged(canvas.measured, measured)) canvas.lead.Reset();
  canvas.measured = measured;
  const double now = Now();
  canvas.lead.Observe(now, measured.left, measured.top);
  canvas.leadOffset = canvas.lead.Offset(NextLatch(now), now);
  return measured.offset(canvas.leadOffset.dx, canvas.leadOffset.dy);
}

double CanvasWindows::NextLatch(double now) {
  if (latchReadAt_ <= 0 || now - latchReadAt_ >= kLatchRefreshSeconds) {
    latchReadAt_ = now;
    DWM_TIMING_INFO timing{};
    timing.cbSize = static_cast<UINT32>(sizeof timing);
    if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &timing)) && timing.qpcRefreshPeriod > 0) {
      latchPeriod_ = QpcToSeconds(static_cast<int64_t>(timing.qpcRefreshPeriod));
      latchVBlank_ = QpcToSeconds(static_cast<int64_t>(timing.qpcVBlank));
    }
  }
  // DWM picks up the host's and the canvas's positions at the same vblank.
  // Without timing the latch is now, and no step is ever due before it.
  return latchPeriod_ > 0 ? UpcomingComposition(latchVBlank_, now, latchPeriod_) : now;
}

double CanvasWindows::NextSettle() const {
  double next = 0;
  for (const auto& entry : native_) {
    const NativeCanvas& canvas = entry.second;
    if (canvas.leadOffset.zero()) continue;
    const double settle = canvas.lead.SettleTime();
    if (next == 0 || settle < next) next = settle;
  }
  return next;
}

void CanvasWindows::Settle(double now) {
  for (auto& [host, canvas] : native_) {
    if (canvas.leadOffset.zero() || now <= canvas.lead.SettleTime()) continue;
    TrackFrame(host, canvas, false);
    if (!canvas.leadOffset.zero() && Now() > canvas.lead.SettleTime()) {
      // No fresh frame: return to the last measured one instead of keeping a stale lead.
      canvas.leadOffset = {};
      UpdatePosition(canvas, canvas.measured, canvas.localBounds);
    }
  }
}

void CanvasWindows::HostHidden(HWND host) {
  {
    std::lock_guard lock(mutex_);
    requests_.erase(host);
  }
  auto it = native_.find(host);
  if (it == native_.end()) return;
  DestroyWindow(it->second.hwnd);
  native_.erase(it);
}

void CanvasWindows::RepairOrder() {
  for (auto& [host, canvas] : native_)
    if (IsWindow(host)) Place(host, canvas);
}

void CanvasWindows::Refresh() {
  for (auto it = native_.begin(); it != native_.end();) {
    const HWND host = it->first;
    auto& canvas = (it++)->second;
    if (!HostAlive(host, canvas.pid)) HostHidden(host);
    else TrackFrame(host, canvas, true);
  }
}

}  // namespace snow::win
