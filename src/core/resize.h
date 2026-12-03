#pragma once
// Frame-pacing and cheap-rect helpers for interactive window resize.
#include <algorithm>
#include <cmath>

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

// While a window is being resized the overlay drops to 15-20 FPS (>= 50 ms)
// so DWM and the resizing app keep the GPU.
inline double FrameIntervalFor(bool resizing, double normalInterval) {
  if (!resizing) return normalInterval;
  return std::max(0.090, normalInterval);  // 10-12 FPS
}

inline int ResizeFpsCap(int normalCap) { return std::min(std::max(10, normalCap), 12); }

}  // namespace snow
