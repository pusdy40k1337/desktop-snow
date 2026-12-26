#pragma once
#include "gfx_common.h"
#include "../core/actors.h"
#include <array>

namespace snow::gfx {
// Tiny bounded device cache. No I/O, per-frame WIC allocation or per-visit
// creation once the active stride is cached; no legacy-art fallback.
class YetiPainter {
 public:
  void Reset();
  bool Draw(ID2D1DeviceContext* dc, const YetiState& state, bool reducedMotion);
 private:
  struct Page { int id = -1; ComPtr<ID2D1Bitmap1> image; };
  std::array<Page,4> pages_{};
  ComPtr<ID2D1Bitmap1> shadow_;
};
}  // namespace snow::gfx
