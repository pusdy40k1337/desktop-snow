#pragma once
#include "gfx_common.h"
#include "../core/desktop_mask.h"

namespace snow::gfx {
void ClearWindowBodies(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* clear,
                       RectI viewport, std::span<const MaskPart> parts);
}  // namespace snow::gfx
