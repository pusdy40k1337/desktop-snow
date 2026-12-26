// Event-driven top-level window tracker (SetWinEventHook on a dedicated thread).
#pragma once
#include "platform.h"
#include "platform_canvas.h"
#include "scene_windows.h"

#include "../core/resize.h"

#include <atomic>
#include <memory>
#include <optional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace snow::win {

struct TrackedWindow {
  HWND hwnd = nullptr;
  RECT frame{};          // DWMWA_EXTENDED_FRAME_BOUNDS (visible edges), physical px
  int z = 0;             // 0 = topmost
  bool holdsSnow = false;
  bool isTaskbar = false;
  float cornerRadius = 0;  // px
  float scale = 1;         // DPI scale of the monitor under the top edge
  std::optional<ShadowInset> inset;       // GetWindowRect -> visible DWM frame correction
  DWORD pid = 0;
  std::string process, className, title;
};

struct TrackerSnapshot {
  uint64_t seq = 0;
  double time = 0;
  std::vector<SceneBody> desktopBodies; // graphics only, never passed to World::update
  std::vector<TrackedWindow> windows;  // z-order, topmost first
};

struct HotWindow {
  HWND hwnd = nullptr;
  double lastEvent = 0;     // QPC seconds of the latest LOCATIONCHANGE
  double interval = 0;      // smoothed interval between LOCATIONCHANGE events
  bool moveSize = false;    // inside a user move/resize loop
};

class WindowTracker {
 public:
  WindowTracker() = default;
  ~WindowTracker() { Stop(); }
  bool Start(HWND notify, bool measurementMode);
  void Stop();
  std::shared_ptr<const TrackerSnapshot> Snapshot() const;
  // Windows that moved recently (or are being dragged): re-read every frame.
  void HotWindows(double now, std::vector<HotWindow>& out) const;
  void TakeDestroyed(std::vector<HWND>& out);
  void RequestRescan();
  // Assigned on the UI thread before the first ShowWindow. Never admit our
  // overlay, decoration, control or per-window canvas HWNDs into the scene.
  void SetSettingsWindow(HWND hwnd);
  CanvasWindows& Canvases() { return canvases_; }
  // While a window is really being resized the tracker does no EnumWindows pass
  // at all: it would only compete with Explorer's own DWM work.
  void SetResizing(bool on) { resizing_.store(on); }
 private:
  bool Describe(HWND hwnd, TrackedWindow& out) const;
  static void CALLBACK OnEvent(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD);
  static void CALLBACK OnSettingsEvent(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild,
                                       DWORD, DWORD eventTime);
  void ThreadMain();
  void Handle(DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD eventTime);
  void AddBodyDuringResize(HWND hwnd);
  void FullRebuild();
  void Publish(std::shared_ptr<TrackerSnapshot> snap);
  // Asks the app to re-check fullscreen (rate limited; a timer catches the rest).
  void PostFullscreenCheck();

  HWND notify_ = nullptr;
  std::atomic<HWND> settingsWindow_{nullptr};
  std::thread thread_;
  HANDLE stopEvent_ = nullptr;
  std::atomic<bool> running_{false};
  std::atomic<bool> resizing_{false};
  CanvasWindows canvases_;
  bool measurementMode_ = false;

  mutable std::mutex mu_;
  std::shared_ptr<const TrackerSnapshot> snap_;
  std::unordered_map<HWND, HotWindow> hot_;
  std::vector<HWND> destroyed_;
  uint64_t seq_ = 0;

  // tracker-thread only
  bool dirtyStructure_ = true;
  bool dirtyOrder_ = false;
  double lastRebuild_ = 0, lastFull_ = 0;
  double lastFsPost_ = 0;
  std::atomic<bool> rescan_{false};
};

}  // namespace snow::win
