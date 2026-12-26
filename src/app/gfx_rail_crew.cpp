#include "gfx_rail_crew.h"
#include "../../res/rail_crew_ids.h"
#include <wincodec.h>
#include <cmath>

namespace snow::gfx {
void RailCrewRenderer::reset(ID2D1DeviceContext* dc) {
  sheet_.Reset();
  if (!dc) return;
  HMODULE module = GetModuleHandleW(nullptr);
  HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(IDR_RAIL_CREW_ATLAS), MAKEINTRESOURCEW(10));
  if (!resource) return;
  const DWORD size = SizeofResource(module, resource);
  HGLOBAL loaded = LoadResource(module, resource);
  auto* bytes = static_cast<BYTE*>(loaded ? LockResource(loaded) : nullptr);
  if (!bytes || !size) return;
  ComPtr<IWICImagingFactory> wic;
  ComPtr<IWICStream> stream;
  ComPtr<IWICBitmapDecoder> decoder;
  ComPtr<IWICBitmapFrameDecode> frame;
  ComPtr<IWICFormatConverter> conv;
  if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
      FAILED(wic->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory(bytes, size)) ||
      FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) ||
      FAILED(decoder->GetFrame(0, &frame)) || FAILED(wic->CreateFormatConverter(&conv)) ||
      FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                              nullptr, 0., WICBitmapPaletteTypeCustom))) return;
  const auto bp = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
  dc->CreateBitmapFromWicBitmap(conv.Get(), &bp, &sheet_);
}

bool RailCrewRenderer::draw(ID2D1DeviceContext* dc, const RailCrewPass& pass, const RectI& rect, bool reduced) const {
  if (!dc || !sheet_ || !pass.visible()) return false;
  const auto r = pass.layout(rect, reduced);
  if (!r.count) return false;
  const float s = r.scale, floor = pass.groundY();
  // Clip the original sink/retreat to its route rather than drawing through
  // taskbar icons or a neighbouring display at a different scale.
  dc->PushAxisAlignedClip(D2D1::RectF(static_cast<float>(rect.left), static_cast<float>(rect.top),
      static_cast<float>(rect.right), std::min(static_cast<float>(rect.bottom), floor+12.5f*s)),
      D2D1_ANTIALIAS_MODE_ALIASED);
  {
    TransformScope xf(dc);
    auto paint = [&](D2D1_RECT_F dst, D2D1_RECT_F src, float opacity) {
      dc->DrawBitmap(sheet_.Get(), &dst, opacity, D2D1_INTERPOLATION_MODE_LINEAR, &src);
    };
    // Atlas contains 48 consecutive exact copies of the supplied 36x30 tile.
    // Paint long finished runs in bounded chunks; only the leading tile needs
    // an animated height/opacity. Endpoints snap to the same physical pixel.
    constexpr int copies = 48;
    constexpr float stripX = 2.f, stripY = 4.f*184.f+2.f;
    const int whole = static_cast<int>(r.ready);
    for (int side : {1,-1}) {
      const int origin = side > 0 ? rect.left : rect.right;
      xf.set(D2D1::Matrix3x2F::Scale(static_cast<float>(side), 1.f) *
             D2D1::Matrix3x2F::Translation(static_cast<float>(origin), floor));
      auto rail = [&](int first, int n, float u) {
        const int x0 = std::abs(r.boundary(side,first,rect)-origin);
        const int x1 = std::abs(r.boundary(side,first+n,rect)-origin);
        const float top = (-2.5f + (reduced ? 0.f : 4.f*(1.f-u)))*s;
        paint(D2D1::RectF(static_cast<float>(x0),top,static_cast<float>(x1),top+15.f*s),
              D2D1::RectF(stripX,stripY,stripX+36.f*n,stripY+30.f),u);
      };
      for (int i=0; i<whole; i+=copies) rail(i,std::min(copies,whole-i),1.f);
      if (whole<r.count && r.ready>whole) {
        const float u = r.ready-whole;
        rail(whole,1,u*u*(3.f-2.f*u));
      }
    }
    for (const auto& w : r.workers) {
      if (!(w.opacity > 0.f)) continue;
      const int row = static_cast<int>(w.pose);
      // Red carry samples already face left; green samples already face right.
      const int native = w.pose == CrewPose::RedCarry ? -1 : 1;
      xf.set(D2D1::Matrix3x2F::Scale(s*w.facing*native,s) *
             D2D1::Matrix3x2F::Translation(rect.left+w.x*s,floor+(-.5f+w.sink)*s));
      const float x = 2.f+172.f*w.frame, y = 2.f+184.f*row;
      paint(D2D1::RectF(-42.f,-86.f,42.f,4.f),D2D1::RectF(x,y,x+168.f,y+180.f),w.opacity);
    }
  }
  dc->PopAxisAlignedClip();
  return true;
}
} // namespace snow::gfx
