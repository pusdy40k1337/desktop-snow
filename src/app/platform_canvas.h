#pragma once

#include "platform.h"

#include "../core/window_canvas.h"

#include <mutex>
#include <optional>
#include <unordered_map>

namespace snow::win {

inline constexpr UINT kSyncCanvasWindows = WM_APP + 6;
inline constexpr wchar_t kCanvasClass[] = L"DesktopSnowCanvas";
inline constexpr wchar_t kCanvasHostProperty[] = L"DesktopSnow.CanvasHost";

// Only the tracker thread owns HWNDs. The renderer publishes local bounds
// after committing pixels and never holds a lock across the tracker's Win32 calls.
class CanvasWindows {
 public:
  void Start();
  void Stop();
  HWND Request(HWND host, DWORD pid);
  void Publish(HWND host, HWND canvas, RectI localBounds, int pileFrameWidth);
  void Remove(HWND host);
  void Clear();
  void SetVisibleMonitors(const std::vector<RectI>& monitors);

  void Sync();
  void LocationChanged(HWND host);
  void HostHidden(HWND host);
  void RepairOrder();
  void Refresh();

 private:
  struct RequestState {
    DWORD pid;
    HWND canvas = nullptr;
    RectI localBounds;
    int pileFrameWidth = 0;
  };
  struct NativeCanvas {
    HWND hwnd = nullptr;
    DWORD pid = 0;
    RectI frame, bounds, localBounds;
    CanvasFrameCache frameCache;
    int pileFrameWidth = 0;
    bool layoutPending = false;
    bool shown = false;
    std::vector<RectI> clip;
  };
  void WakeLocked();
  void Place(HWND host, NativeCanvas& canvas);
  void TrackFrame(HWND host, NativeCanvas& canvas, bool refresh);
  std::optional<RectI> ReadHostFrame(HWND host, NativeCanvas& canvas, bool refresh);
  void UpdateClip(NativeCanvas& canvas);
  void UpdatePosition(NativeCanvas& canvas, RectI frame, RectI localBounds);
  bool HostAlive(HWND host, DWORD pid) const;

  std::mutex mutex_;
  DWORD threadId_ = 0;
  bool queued_ = false;
  std::unordered_map<HWND, RequestState> requests_;
  std::vector<RectI> requestedMonitors_;

  std::unordered_map<HWND, NativeCanvas> native_;
  std::vector<RectI> visibleMonitors_;
};

}  // namespace snow::win
