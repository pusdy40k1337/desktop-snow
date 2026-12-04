#pragma once
// Frame-pacing and cheap-rect helpers for interactive window resize.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <string>

#include "geom.h"

namespace snow {

// Difference between GetWindowRect and the visible DWMWA_EXTENDED_FRAME_BOUNDS:
// while a window is being resized we can rebuild the visible rect from the fast
// GetWindowRect call plus this cached inset instead of asking DWM every frame.
struct ShadowInset {
  int left = 0, top = 0, right = 0, bottom = 0;
};

inline ShadowInset ShadowInsetFrom(RectI windowRect, RectI dwmRect) {
  ShadowInset s;
  s.left = dwmRect.left - windowRect.left;
  s.top = dwmRect.top - windowRect.top;
  s.right = windowRect.right - dwmRect.right;
  s.bottom = windowRect.bottom - dwmRect.bottom;
  return s;
}

inline RectI ApplyShadowInset(RectI windowRect, ShadowInset inset) {
  return RectI(windowRect.left + inset.left, windowRect.top + inset.top,
               windowRect.right - inset.right, windowRect.bottom - inset.bottom);
}

// Explorer's custom frame may delay or skip EVENT_SYSTEM_MOVESIZESTART, so the
// GUI thread flag (plus a held left button) is the reliable signal.
inline bool ResizeLoopActive(bool guiInMoveSize, bool leftButtonDown) {
  return guiInMoveSize && leftButtonDown;
}

// GUI_INMOVESIZE also fires while a window is merely dragged by its title bar.
// Only a real size change is a resize; a move keeps the full frame rate.
inline bool IsRealResize(bool sameWindow, int width, int height, int prevWidth, int prevHeight) {
  return sameWindow && (width != prevWidth || height != prevHeight);
}

inline bool ResizeEconomyActive(bool guiInMoveSize, bool sameWindow, int width, int height, int prevWidth,
                                int prevHeight) {
  return guiInMoveSize && IsRealResize(sameWindow, width, height, prevWidth, prevHeight);
}

// Resizing must never slow the snow down: the frame interval stays at the
// native rate; only heavy work (EnumWindows, path rebuilds) is deferred.
inline double FrameIntervalFor(bool resizing, double normalInterval) {
  (void)resizing;
  return normalInterval;
}

// The low-level hook owns the physical left-button state: when it swallows a
// click Windows does not set GetAsyncKeyState(VK_LBUTTON), so sculpting must
// use this flag instead of the OS key state.
struct HookButtonState {
  std::atomic<bool> down{false};
  void onDown() { down.store(true); }
  void onUp() { down.store(false); }
  bool held() const { return down.load(); }
};

inline bool HoldUsesHookFlag(bool hookDown) { return hookDown; }

// At most one pile-path tessellation per this interval while a window is being
// resized; the final rebuild is forced when the drag ends.
constexpr double kResizeGeometryRebuildSeconds = 0.120;

// Moving window: GetWindowRect + cached shadow inset, read right before drawing,
// plus half of the last frame's motion to compensate DWM's composition lag.
inline RectI LeadRect(RectI current, RectI previous, float lead = 0.5f) {
  const int dx = current.left - previous.left;
  const int dy = current.top - previous.top;
  return RectI(current.left + static_cast<int>(std::lround(dx * lead)),
               current.top + static_cast<int>(std::lround(dy * lead)),
               current.right + static_cast<int>(std::lround(dx * lead)),
               current.bottom + static_cast<int>(std::lround(dy * lead)));
}

inline RectI LateVisibleRect(RectI raw, ShadowInset inset, RectI previousRaw) {
  return LeadRect(ApplyShadowInset(raw, inset), ApplyShadowInset(previousRaw, inset));
}

// Only Explorer's DirectUI windows need the DWM present to be slowed down; every
// other app keeps 60+ FPS while resizing.
inline bool IsExplorerResizeClass(const std::wstring& cls) {
  return cls == L"CabinetWClass" || cls == L"ExploreWClass";
}

// At most one presented overlay frame per 75 ms while Explorer is resized.
constexpr double kExplorerResizePresentInterval = 0.075;
inline bool ExplorerPresentDue(bool explorerResizing, double now, double lastPresent) {
  return !explorerResizing || now - lastPresent >= kExplorerResizePresentInterval;
}

}  // namespace snow
