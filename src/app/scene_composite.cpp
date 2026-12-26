#include "scene_composite.h"

namespace snow::gfx {
void ClearWindowBodies(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* clear,
                       RectI viewport, std::span<const MaskPart> parts) {
  if (!clear || parts.empty()) return;
  const auto blend = dc->GetPrimitiveBlend();
  const auto aa = dc->GetAntialiasMode();
  dc->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
  for (const auto& body : parts) {
    const auto& r = body.rect;
    if (!r.intersects(viewport)) continue;
    const auto box = D2D1::RectF(float(r.left), float(r.top), float(r.right), float(r.bottom));
    if (body.radius > .5f) {
      dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
      dc->FillRoundedRectangle(D2D1::RoundedRect(box, body.radius, body.radius), clear);
    } else {
      dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
      dc->FillRectangle(box, clear);
    }
  }
  dc->SetAntialiasMode(aa);
  dc->SetPrimitiveBlend(blend);
}
}  // namespace snow::gfx
