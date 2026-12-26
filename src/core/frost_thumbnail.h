// Compact toolbar icons from the actual Frost artwork, not replacement art.
#pragma once
#include "frost_layout.h"
#include "decor.h"
#include <optional>
#include <vector>

namespace snow {
// Only decoration tools with matching authored artwork. UI-only tools remain
// their existing symbols; no pretend Frost eraser, checkmark or lights asset.
std::optional<FrostArt> FrostToolbarArt(Tool tool);

// Returns a side×side premultiplied BGRA thumbnail. Fit the alpha silhouette
// (not its transparent authored canvas) uniformly into the square. Integrate
// source pixel coverage instead of aliasing the high-resolution source when
// the toolbar is drawn at small physical sizes.
std::vector<unsigned char> FrostThumbnail(const unsigned char* bgra,
                                         int width,int height,int stride,int side);
}  // namespace snow
