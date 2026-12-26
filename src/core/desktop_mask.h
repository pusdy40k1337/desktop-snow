#pragma once

#include "geom.h"
#include <span>
#include <string_view>
#include <vector>

namespace snow {

// All rectangles are physical desktop pixels, not monitor-local DIPs.
struct MaskPart {
  RectI rect;
  float radius = 0;
  bool operator==(const MaskPart&) const = default;
};
bool DesktopBodyClass(std::string_view cls);
bool InsideDesktopBody(std::span<const MaskPart> parts, int x, int y);
void AddDesktopMask(std::vector<MaskPart>& out, RectI frame, RectI raw,
                    bool shaped, std::span<const RectI> localRegion, float corner);

}  // namespace snow
