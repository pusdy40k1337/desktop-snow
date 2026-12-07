#pragma once

#include "platform.h"

#include "../core/canvas_lead.h"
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
  // A canvas that leads its host returns to the measured frame once the host
  // misses a due step. NextSettle() is the earliest such time, 0 when none.
  double NextSettle() const;
  void Settle(double now);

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
    RectI measured;  // last measured visible host frame; `frame` adds the lead
    CanvasLead lead;
    CanvasLeadOffset leadOffset;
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
  RectI LeadFrame(NativeCanvas& canvas, RectI measured);
  double NextLatch(double now);
  bool HostAlive(HWND host, DWORD pid) const;

  std::mutex mutex_;
  DWORD threadId_ = 0;
  bool queued_ = false;
  std::unordered_map<HWND, RequestState> requests_;
  std::vector<RectI> requestedMonitors_;

  std::unordered_map<HWND, NativeCanvas> native_;
  std::vector<RectI> visibleMonitors_;
  double latchVBlank_ = 0, latchPeriod_ = 0, latchReadAt_ = 0;
};

}  // namespace snow::win
