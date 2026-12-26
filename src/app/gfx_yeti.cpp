#include "gfx_yeti.h"
#include "yeti_art.h"
#include "../core/yeti_animation.h"
#include <algorithm>
#include <wincodec.h>

namespace snow::gfx {
namespace {
ComPtr<ID2D1Bitmap1> ResourcePng(ID2D1DeviceContext* dc, int id) {
  HMODULE mod = GetModuleHandleW(nullptr);
  HRSRC res = FindResourceW(mod, MAKEINTRESOURCEW(id), RT_RCDATA);
  if (!res) return {};
  HGLOBAL global = LoadResource(mod,res);
  auto* data = static_cast<BYTE*>(global ? LockResource(global) : nullptr);
  DWORD len = SizeofResource(mod,res);
  if (!data || !len) return {};
  ComPtr<IWICImagingFactory> wic;
  ComPtr<IWICStream> bytes;
  ComPtr<IWICBitmapDecoder> decoder;
  ComPtr<IWICBitmapFrameDecode> frame;
  ComPtr<IWICFormatConverter> conv;
  ComPtr<ID2D1Bitmap1> bitmap;
  if (FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(wic.GetAddressOf()))) ||
      FAILED(wic->CreateStream(&bytes)) || FAILED(bytes->InitializeFromMemory(data,len)) ||
      FAILED(wic->CreateDecoderFromStream(bytes.Get(),nullptr,WICDecodeMetadataCacheOnLoad,&decoder)) ||
      FAILED(decoder->GetFrame(0,&frame)) || FAILED(wic->CreateFormatConverter(&conv)) ||
      FAILED(conv->Initialize(frame.Get(),GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,
                              nullptr,0,WICBitmapPaletteTypeCustom))) return {};
  const auto prop = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
  if (FAILED(dc->CreateBitmapFromWicBitmap(conv.Get(),&prop,&bitmap))) return {};
  return bitmap;
}
}  // namespace

void YetiPainter::Reset() {
  for (auto& p : pages_) { p.image.Reset(); p.id = -1; }
  shadow_.Reset();
}

bool YetiPainter::Draw(ID2D1DeviceContext* dc, const YetiState& y, bool reducedMotion) {
  using namespace yeti_art;
  if (!dc) return false;
  const int side = y.dir < 0 ? 1 : 0;
  const int slot = kFrameSlot[side][YetiPoseFrame(y,reducedMotion)];
  const int page = slot/kSlotsPerPage;
  const int id = kFirstPage + side*kLeftPageOffset + page;
  auto& cached = pages_[page % pages_.size()];
  if (cached.id != id || !cached.image) {
    cached.image = ResourcePng(dc,id);
    cached.id = id;
  }
  if (!shadow_) shadow_ = ResourcePng(dc,kShadow);
  if (!cached.image || !shadow_) return false;

  const float scale = y.scale > 0 ? y.scale : 1.f;
  // Frame density 2.2 px/logical point. A resting pose is ~117 source
  // logical points tall; keep the existing visitor at its native 110 DIP.
  const float k = (110.f/117.f) * scale / 2.2f;
  const float lift = std::max(0.f,y.lift);
  const float sh = k/(1.f + 1.5f*lift/(110.f*scale));
  const auto shadow = D2D1::RectF(y.x-95*sh,y.groundY-13*sh,y.x+95*sh,y.groundY+13*sh);
  dc->DrawBitmap(shadow_.Get(),&shadow,1.f,D2D1_INTERPOLATION_MODE_LINEAR);

  const float x = y.x-kAnchorX*k, top = y.groundY-lift-kAnchorY*k;
  const auto dst = D2D1::RectF(x,top,x+kWidth*k,top+kHeight*k);
  const int cell = slot%kSlotsPerPage;
  const float u = static_cast<float>((cell%kCols)*kWidth), v = static_cast<float>((cell/kCols)*kHeight);
  const auto src = D2D1::RectF(u,v,u+kWidth,v+kHeight);
  dc->DrawBitmap(cached.image.Get(),&dst,1.f,D2D1_INTERPOLATION_MODE_LINEAR,&src);
  return true;
}
}  // namespace snow::gfx
