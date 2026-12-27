#pragma once
#include "gfx_common.h"
#include "../core/rail_crew.h"
#include "../core/rail_placement.h"

namespace snow::gfx {
// Device resources are decoded once. The sheet contains no locomotive pixels.
class RailCrewRenderer {
 public:
  void reset(ID2D1DeviceContext* dc);
  bool draw(ID2D1DeviceContext* dc, const RailCrewPass& pass, const RectI& rect, const RailPlacement& route, bool reduced) const;
 private:
  ComPtr<ID2D1Bitmap1> sheet_;
};
} // namespace snow::gfx
