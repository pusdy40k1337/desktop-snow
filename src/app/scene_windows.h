#pragma once
#include "platform.h"
#include "../core/desktop_mask.h"

namespace snow::win {

// Independent of snow-surface eligibility: this has no name/title or physics.
struct SceneBody {
  HWND hwnd = nullptr;
  DWORD pid = 0;
  RectI frame, raw;
  bool shaped = false;
  std::vector<RectI> region; // relative to GetWindowRect, as returned by USER32
  float corner = 0.f;
};

bool MeasureSceneBody(HWND hwnd, DWORD ownPid, HWND settings, SceneBody& result);
void AppendLiveSceneBody(const SceneBody& body, std::vector<MaskPart>& out);
// A native regional hole routes input to other processes (HTTRANSPARENT alone
// only searches the same thread). The caller owns the returned HRGN.
HRGN DesktopInputRegion(RectI monitor, RectI work, std::span<const MaskPart> bodies, std::span<const RectI> ui);
}  // namespace snow::win
