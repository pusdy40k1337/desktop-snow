#include "tracker.h"

#include "../core/drag_motion.h"
#include "../core/fullscreen.h"

#include <dwmapi.h>
#include <synchapi.h>
#include <winuser.h>

#include <algorithm>

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace snow::win {

namespace {
WindowTracker* g_tracker = nullptr;  // WinEvent callbacks carry no user data
DWORD g_ownPid = 0;
constexpr double kSettleMargin = 0.0001;  // s past a canvas lead's settle time

float CornerRadiusFor(HWND hwnd, LONG style, float scale) {
  if (!IsWindows11() || IsZoomed(hwnd)) return 0.f;
  if (!(style & (WS_CAPTION | WS_THICKFRAME))) return 0.f;
  DWORD pref = 0;  // DWMWCP_DEFAULT
  if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &pref, sizeof(pref)))) pref = 0;
  if (pref == 1) return 0.f;           // DWMWCP_DONOTROUND
  if (pref == 3) return 4.f * scale;   // DWMWCP_ROUNDSMALL
  return 8.f * scale;                  // default / ROUND
}
}  // namespace

bool WindowTracker::Describe(HWND hwnd, TrackedWindow& out) const {
  if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return false;
  DWORD pid = 0;
  if (!GetWindowThreadProcessId(hwnd, &pid)) return false;
  if (pid == g_ownPid && hwnd != settingsWindow_.load()) return false;
  if (IsCloaked(hwnd)) return false;  // other virtual desktops, UWP ghost frames, suspended apps
  LONG style = GetWindowLongW(hwnd, GWL_STYLE);
  LONG ex = GetWindowLongW(hwnd, GWL_EXSTYLE);
  if (style & WS_CHILD) return false;
  std::string cls = WindowClass(hwnd);
  bool taskbar = cls == "Shell_TrayWnd" || cls == "Shell_SecondaryTrayWnd";
  // Desktop wallpaper hosts are not windows for snow purposes: they would sit
  // under the taskbar and swallow its clicks.
  if (!taskbar && (cls == "Progman" || cls == "WorkerW")) return false;
  if (!taskbar && IsShellPopupClass(cls)) return false;
  // Tray flyouts and context/popup surfaces never host snow: otherwise the
  // drift sits on them and dumps onto the taskbar when they close.
  if (!taskbar && (cls == "NotifyIconOverflowWindow" || cls == "#32768" ||
                   cls == "Windows.UI.Core.CoreWindow" || cls == "Xaml_WindowedPopupClass" ||
                   cls == "TopLevelWindowForOverflowXamlIsland"))
    return false;
  const bool measurementTarget = measurementMode_ && cls == "SnowHarnessTarget";
  if (!taskbar && !measurementTarget && (style & WS_POPUP) && (style & WS_CAPTION) != WS_CAPTION &&
      (style & WS_THICKFRAME) == 0)
    return false;
  // Floating tool windows without a title (shell previews, helper popups) must
  // never host snow: hovering taskbar icons used to tear the taskbar drift.
  if (!taskbar && (ex & WS_EX_TOOLWINDOW) && (style & WS_CAPTION) != WS_CAPTION) return false;
  if (!taskbar && (ex & WS_EX_TRANSPARENT) && (ex & WS_EX_LAYERED)) return false;  // click-through overlays
  if (ex & WS_EX_LAYERED) {
    BYTE alpha = 255;
    DWORD flags = 0;
    if (GetLayeredWindowAttributes(hwnd, nullptr, &alpha, &flags) && (flags & LWA_ALPHA) && alpha == 0) return false;
  }
  RECT raw{}, after{}, r{};
  const bool haveRaw = GetWindowRect(hwnd, &raw) != FALSE;
  const bool haveVisible = SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r));
  if (!haveRaw && !haveVisible) return false;
  if (haveVisible && haveRaw && GetWindowRect(hwnd, &after)) {
    out.inset = MeasuredFrameInset(RectI(raw.left, raw.top, raw.right, raw.bottom),
                                   RectI(r.left, r.top, r.right, r.bottom),
                                   RectI(after.left, after.top, after.right, after.bottom));
  }
  if (!haveVisible && haveRaw) r = raw;
  int w = r.right - r.left, h = r.bottom - r.top;
  if (w < 2 || h < 2) return false;

  out.hwnd = hwnd;
  out.frame = r;
  out.pid = pid;
  out.className = cls;
  out.isTaskbar = taskbar;
  POINT topMid{r.left + w / 2, r.top};
  HMONITOR mon = MonitorFromPoint(topMid, MONITOR_DEFAULTTONEAREST);
  MONITORINFO mi{};
  mi.cbSize = sizeof(mi);
  GetMonitorInfoW(mon, &mi);
  out.scale = MonitorScale(mon);
  out.cornerRadius = taskbar ? 0.f : CornerRadiusFor(hwnd, style, out.scale);

  if (taskbar) {
    // Snow only on a bottom taskbar that is actually showing (not auto-hidden).
    out.holdsSnow = w > h && r.bottom >= mi.rcMonitor.bottom - 2 && (mi.rcMonitor.bottom - r.top) > 20;
  } else {
    bool tool = (ex & WS_EX_TOOLWINDOW) != 0;
    HWND owner = GetWindow(hwnd, GW_OWNER);
    bool captioned = (style & WS_CAPTION) == WS_CAPTION;
    out.holdsSnow = !tool && (owner == nullptr || captioned) && w >= static_cast<int>(120 * out.scale) &&
                    h >= static_cast<int>(48 * out.scale) && !IsZoomed(hwnd) &&
                    r.top > mi.rcWork.top + 1;  // maximised / snapped to the top: no room for snow
  }
  out.process = ProcessName(pid);
  // GetWindowText on a same-process HWND synchronously calls the UI thread.
  // It may be waiting for us during shutdown. Use a stable anchor instead.
  out.title = pid == g_ownPid ? "Desktop Snow" : WindowTitle(hwnd);
  return true;
}

bool WindowTracker::Start(HWND notify, bool measurementMode) {
  if (running_) return true;
  notify_ = notify;
  measurementMode_ = measurementMode;
  g_tracker = this;
  g_ownPid = GetCurrentProcessId();
  stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  running_ = true;
  thread_ = std::thread([this] { ThreadMain(); });
  return true;
}

void WindowTracker::Stop() {
  if (!running_) return;
  running_ = false;
  SetEvent(stopEvent_);
  if (thread_.joinable()) thread_.join();
  CloseHandle(stopEvent_);
  stopEvent_ = nullptr;
  g_tracker = nullptr;
}

std::shared_ptr<const TrackerSnapshot> WindowTracker::Snapshot() const {
  std::lock_guard<std::mutex> lock(mu_);
  return snap_;
}

void WindowTracker::HotWindows(double now, std::vector<HotWindow>& out) const {
  out.clear();
  std::lock_guard<std::mutex> lock(mu_);
  for (const auto& [h, w] : hot_)
    if (w.moveSize || now - w.lastEvent < 0.35) out.push_back(w);
}

void WindowTracker::TakeDestroyed(std::vector<HWND>& out) {
  std::lock_guard<std::mutex> lock(mu_);
  out.swap(destroyed_);
  destroyed_.clear();
}

void WindowTracker::RequestRescan() { rescan_ = true; }

void WindowTracker::SetSettingsWindow(HWND hwnd) {
  settingsWindow_.store(hwnd);
  RequestRescan();
}

void CALLBACK WindowTracker::OnSettingsEvent(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild,
                                            DWORD, DWORD eventTime) {
  if (g_tracker && hwnd && hwnd == g_tracker->settingsWindow_.load())
    g_tracker->Handle(event, hwnd, idObject, idChild, eventTime);
}

void CALLBACK WindowTracker::OnEvent(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD,
                                     DWORD eventTime) {
  if (g_tracker) g_tracker->Handle(event, hwnd, idObject, idChild, eventTime);
}

void WindowTracker::PostFullscreenCheck() {
  double now = Now();
  if (!notify_ || now - lastFsPost_ < 0.05) return;
  lastFsPost_ = now;
  PostMessageW(notify_, WM_APP_FS_CHECK, 0, 0);
}

void WindowTracker::Handle(DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD eventTime) {
  if (event == EVENT_OBJECT_REORDER) {
    if (!hwnd || idChild != CHILDID_SELF) return;
    // The desktop container can report a change to its top-level children.
    // Client-object reorders inside application windows concern their controls.
    if (hwnd == GetDesktopWindow()) {
      if (idObject != OBJID_WINDOW && idObject != OBJID_CLIENT) return;
    } else if (idObject != OBJID_WINDOW || GetAncestor(hwnd, GA_ROOT) != hwnd) {
      return;
    }
    dirtyOrder_ = dirtyStructure_ = true;
    return;
  }
  // Explorer generates dozens of LOCATIONCHANGE events for its child controls
  // while a window is resized: drop everything that is not a top-level window
  // before doing any work at all.
  if (idObject != OBJID_WINDOW || idChild != CHILDID_SELF) return;
  const HWND ancestor = hwnd ? GetAncestor(hwnd, GA_ROOT) : nullptr;
  if (!WindowEventIsTopLevel(idObject == OBJID_WINDOW, idChild == CHILDID_SELF, ancestor && ancestor != hwnd))
    return;
  switch (event) {
    case EVENT_OBJECT_LOCATIONCHANGE: {
      if (!hwnd || ancestor != hwnd) return;
      canvases_.LocationChanged(hwnd);
      const double now = Now() - static_cast<DWORD>(GetTickCount() - eventTime) / 1000.0;
      {
        std::lock_guard<std::mutex> lock(mu_);
        HotWindow& h = hot_[hwnd];
        if (h.hwnd && now > h.lastEvent && now - h.lastEvent < 0.1) {
          double iv = now - h.lastEvent;
          h.interval = h.interval > 0 ? h.interval * 0.8 + iv * 0.2 : iv;
        }
        h.hwnd = hwnd;
        h.lastEvent = std::max(h.lastEvent, now);
      }
      if (!resizing_.load() && hwnd == GetForegroundWindow()) PostFullscreenCheck();
      return;
    }
    case EVENT_SYSTEM_MOVESIZESTART:
    case EVENT_SYSTEM_MOVESIZEEND: {
      if (!hwnd) return;
      {
        std::lock_guard<std::mutex> lock(mu_);
        HotWindow& h = hot_[hwnd];
        h.hwnd = hwnd;
        h.moveSize = event == EVENT_SYSTEM_MOVESIZESTART;
        h.lastEvent = Now();
        dirtyStructure_ = true;
      }
      if (event == EVENT_SYSTEM_MOVESIZEEND) {
        canvases_.LocationChanged(hwnd);
        PostFullscreenCheck();
      }
      return;
    }
    case EVENT_OBJECT_DESTROY: {
      if (!hwnd || idObject != OBJID_WINDOW || idChild != CHILDID_SELF) return;
      canvases_.HostHidden(hwnd);
      bool tracked = false;
      {
        std::lock_guard<std::mutex> lock(mu_);
        hot_.erase(hwnd);
        if (snap_) {
          for (const auto& w : snap_->windows) {
            if (w.hwnd == hwnd) {
              destroyed_.push_back(hwnd);
              dirtyStructure_ = true;
              tracked = true;
              break;
            }
          }
        }
      }
      if (tracked) PostFullscreenCheck();
      return;
    }
    case EVENT_OBJECT_CREATE:
    case EVENT_OBJECT_SHOW:
    case EVENT_OBJECT_HIDE:
    case EVENT_OBJECT_CLOAKED:
    case EVENT_OBJECT_UNCLOAKED: {
      if (!hwnd || idObject != OBJID_WINDOW || idChild != CHILDID_SELF) return;
      const bool root = ancestor == hwnd;
      if (!root && event != EVENT_OBJECT_HIDE) return;
      if (event == EVENT_OBJECT_HIDE || event == EVENT_OBJECT_CLOAKED) canvases_.HostHidden(hwnd);
      else if (event == EVENT_OBJECT_SHOW || event == EVENT_OBJECT_UNCLOAKED) {
        canvases_.RepairOrder();
        AddBodyDuringResize(hwnd);
      }
      dirtyStructure_ = true;
      if (root && event != EVENT_OBJECT_CREATE) PostFullscreenCheck();
      return;
    }
    case EVENT_SYSTEM_FOREGROUND:
      canvases_.RepairOrder();
      dirtyStructure_ = true;
      if (notify_) PostMessageW(notify_, WM_APP_FOREGROUND, 0, 0);
      return;
    case EVENT_SYSTEM_MINIMIZESTART:
    case EVENT_SYSTEM_MINIMIZEEND:
      if (event == EVENT_SYSTEM_MINIMIZESTART) canvases_.HostHidden(hwnd);
      else AddBodyDuringResize(hwnd);
      dirtyStructure_ = true;
      PostFullscreenCheck();
      return;
    case EVENT_SYSTEM_DESKTOPSWITCH:
      canvases_.Refresh();
      dirtyStructure_ = true;
      return;
    default:
      return;
  }
}

void WindowTracker::Publish(std::shared_ptr<TrackerSnapshot> snap) {
  std::lock_guard<std::mutex> lock(mu_);
  snap->seq = ++seq_;
  snap->time = Now();
  snap_ = std::move(snap);
  // Forget hot entries that have gone quiet.
  double now = snap_->time;
  for (auto it = hot_.begin(); it != hot_.end();) {
    if (!it->second.moveSize && now - it->second.lastEvent > 5.0) it = hot_.erase(it);
    else ++it;
  }
}

// During a drag the engine deliberately suspends full snow-surface scans.
// Admit a newly shown/restored body from its event without enumerating every
// window or changing snow physics. Hidden/destroyed HWNDs fail the live check.
void WindowTracker::AddBodyDuringResize(HWND hwnd) {
  if (measurementMode_ || !resizing_.load() || !hwnd) return;
  const auto prev = Snapshot();
  if (!prev) return;
  SceneBody b;
  if (!MeasureSceneBody(hwnd, g_ownPid, settingsWindow_.load(), b)) return;
  auto next = std::make_shared<TrackerSnapshot>(*prev);
  const auto existing = std::find_if(next->desktopBodies.begin(), next->desktopBodies.end(),
                                     [hwnd](const SceneBody& item) { return item.hwnd == hwnd; });
  if (existing == next->desktopBodies.end()) next->desktopBodies.push_back(std::move(b));
  else *existing = std::move(b);
  Publish(std::move(next));
}

void WindowTracker::FullRebuild() {
  canvases_.Refresh();
  auto snap = std::make_shared<TrackerSnapshot>();
  struct Ctx {
    const WindowTracker* tracker;
    TrackerSnapshot* snap;
    int z;
  } ctx{this, snap.get(), 0};
  EnumWindows(
      [](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lp);
        SceneBody body;
        if (!c->tracker->measurementMode_ &&
            MeasureSceneBody(hwnd, g_ownPid, c->tracker->settingsWindow_.load(), body))
          c->snap->desktopBodies.push_back(std::move(body));
        TrackedWindow w;
        if (c->tracker->Describe(hwnd, w)) {
          w.z = c->z++;
          c->snap->windows.push_back(std::move(w));
        }
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&ctx));
  if (const auto previous = Snapshot()) {
    for (auto& window : snap->windows) {
      if (window.inset) continue;
      const auto old = std::find_if(previous->windows.begin(), previous->windows.end(),
                                    [&](const TrackedWindow& w) { return w.hwnd == window.hwnd && w.pid == window.pid; });
      if (old != previous->windows.end()) window.inset = old->inset;
    }
  }
  Publish(std::move(snap));
  dirtyStructure_ = false;
  lastFull_ = lastRebuild_ = Now();
}

void WindowTracker::ThreadMain() {
  canvases_.Start();
  // Hook only the event ranges we need; out-of-context, skipping our own process.
  const DWORD flags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
  const DWORD ranges[][2] = {
      {EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND},
      {EVENT_SYSTEM_MOVESIZESTART, EVENT_SYSTEM_MOVESIZEEND},
      {EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND},
      {EVENT_SYSTEM_DESKTOPSWITCH, EVENT_SYSTEM_DESKTOPSWITCH},
      {EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE},
      {EVENT_OBJECT_REORDER, EVENT_OBJECT_REORDER},
      {EVENT_OBJECT_CREATE, EVENT_OBJECT_HIDE},  // CREATE, DESTROY, SHOW, HIDE
      {EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED},
  };
  // The global hooks must skip our process: moving a canvas must not feed
  // back into its tracker. Listen separately on the window-owning UI thread
  // and dispatch only the exact, lazily created settings HWND.
  const DWORD uiThread = notify_ && !measurementMode_ ? GetWindowThreadProcessId(notify_, nullptr) : 0;
  std::vector<HWINEVENTHOOK> hooks;
  for (const auto& r : ranges) {
    HWINEVENTHOOK h = SetWinEventHook(r[0], r[1], nullptr, &WindowTracker::OnEvent, 0, 0, flags);
    if (h) hooks.push_back(h);
    else Log("tracker: SetWinEventHook(0x%lx..0x%lx) failed: %lu", r[0], r[1], GetLastError());
    if (uiThread && r[0] != EVENT_SYSTEM_DESKTOPSWITCH) {
      h = SetWinEventHook(r[0], r[1], nullptr, &WindowTracker::OnSettingsEvent, g_ownPid, uiThread,
                          WINEVENT_OUTOFCONTEXT);
      if (h) hooks.push_back(h);
      else Log("tracker: settings hook (0x%lx..0x%lx) failed: %lu", r[0], r[1], GetLastError());
    }
  }
  Log("tracker: %zu hooks installed", hooks.size());
  FullRebuild();
  // Wakes the loop when an applied canvas lead must settle on its host frame.
  HANDLE settleTimer =
      CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
  if (!settleTimer) settleTimer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);

  constexpr double orderRepairInterval = 1.0;
  double lastOrderRepair = lastFull_;
  while (running_) {
    double now = Now();
    DWORD timeout = 1000;
    if (!resizing_.load() && (dirtyStructure_ || rescan_)) {
      double wait = lastRebuild_ + 0.004 - now;  // coalesce bursts, at most ~250 Hz
      timeout = wait <= 0 ? 0 : static_cast<DWORD>(wait * 1000.0) + 1;
    } else if (!resizing_.load()) {
      double wait = lastFull_ + 1.0 - now;
      timeout = wait <= 0 ? 0 : static_cast<DWORD>(wait * 1000.0) + 1;
    }
    const double orderWait = lastOrderRepair + orderRepairInterval - now;
    timeout = std::min(timeout, orderWait <= 0 ? DWORD{0} : static_cast<DWORD>(orderWait * 1000.0) + 1);
    if (const double settle = canvases_.NextSettle(); settle > 0) {
      const double wait = settle + kSettleMargin - now;
      if (wait <= 0) {
        timeout = 0;
      } else {
        timeout = std::min(timeout, static_cast<DWORD>(wait * 1000.0) + 1);
        if (settleTimer) {
          LARGE_INTEGER due{};
          due.QuadPart = -std::max<LONGLONG>(1, static_cast<LONGLONG>(wait * 1e7));  // relative, 100 ns
          SetWaitableTimer(settleTimer, &due, 0, nullptr, nullptr, FALSE);
        }
      }
    }
    const HANDLE waits[] = {stopEvent_, settleTimer};
    DWORD rc = MsgWaitForMultipleObjectsEx(settleTimer ? 2 : 1, waits, timeout, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    if (rc == WAIT_OBJECT_0) break;
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {  // WinEvent callbacks run in here
      if (!msg.hwnd && msg.message == kSyncCanvasWindows) {
        canvases_.Sync();
        continue;
      }
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    canvases_.Settle(Now());
    now = Now();
    if (rescan_.exchange(false)) dirtyStructure_ = true;
    bool resizeLoop = false;
    {
      std::lock_guard<std::mutex> lock(mu_);
      for (const auto& [h, w] : hot_)
        if (w.moveSize) {
          resizeLoop = true;
          break;
        }
    }
    // The engine samples the moving window directly during the loop.
    if (DwmReadAllowed(resizeLoop || resizing_.load()) && now - lastRebuild_ >= 0.004 &&
        (dirtyStructure_ || now - lastFull_ >= 1.0)) {
      dirtyOrder_ = false;
      FullRebuild();
      lastOrderRepair = lastFull_;
    } else if (dirtyOrder_ || now - lastOrderRepair >= orderRepairInterval) {
      // Some z-order changes arrive without a WinEvent. Repair without DWM
      // reads even while move/resize suppresses a full tracker rebuild.
      dirtyOrder_ = false;
      canvases_.RepairOrder();
      lastOrderRepair = Now();
    }
  }
  if (settleTimer) CloseHandle(settleTimer);
  for (HWINEVENTHOOK h : hooks) UnhookWinEvent(h);
  canvases_.Stop();
  Log("tracker: hooks removed");
}

}  // namespace snow::win
