#include "gfx_frost_tree.h"
#include "../core/frost_thumbnail.h"
#include "../core/frost_tree.h"
#include <algorithm>
#include <cmath>
#include <wincodec.h>

namespace snow::gfx {
namespace {

struct TreeImage {
  UINT w=0,h=0;
  std::vector<unsigned char> rgba;

  TreeImage(int resource, UINT width, UINT height) {
    const auto module=GetModuleHandleW(nullptr);
    const auto res=FindResourceW(module,MAKEINTRESOURCEW(resource),RT_RCDATA);
    if(!res) return;
    auto* data=static_cast<BYTE*>(LockResource(LoadResource(module,res)));
    const DWORD bytes=SizeofResource(module,res);
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> img;
    ComPtr<IWICFormatConverter> converter;
    if(!data || FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,
                                        IID_PPV_ARGS(&wic))) ||
       FAILED(wic->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory(data,bytes)) ||
       FAILED(wic->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnLoad,&decoder)) ||
       FAILED(decoder->GetFrame(0,&img)) || FAILED(img->GetSize(&w,&h)) || w!=width || h!=height ||
       FAILED(wic->CreateFormatConverter(&converter)) ||
       FAILED(converter->Initialize(img.Get(),GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,
                                    nullptr,0,WICBitmapPaletteTypeCustom))) return;
    rgba.resize(size_t(w)*h*4);
    if(FAILED(converter->CopyPixels(nullptr,w*4,UINT(rgba.size()),rgba.data()))) rgba.clear();
  }
};

constexpr int kFull = 8;
constexpr TreeArtPart kFullPart{0,0,592,736,296,716};
const TreeImage& fullImage() { static const TreeImage image(4310,592,736); return image; }
const TreeImage& partsImage() {
  static const TreeImage image(4314,kTreePartsAtlasWidth,kTreePartsAtlasHeight);
  return image;
}
const TreeArtPart& geometry(int part) { return part == kFull ? kFullPart : kTreeArtParts[part]; }

// Both resources are ordinary straight-RGBA PNGs. Do not reuse the legacy tile
// dictionary's channel-reorder-only path: these pixels require exactly one
// premultiply before Direct2D's B8G8R8A8_UNORM PREMULTIPLIED format.
std::vector<unsigned char> pixels(int part,int tint) {
  const auto& image=part==kFull?fullImage():partsImage();
  if(image.rgba.empty()) return {};
  const auto& rect=geometry(part);
  std::vector<unsigned char> out(size_t(rect.w)*rect.h*4);
  const uint32_t rgb=DecorColorRgb(tint<0?0:tint);
  for(int y=0;y<rect.h;++y) for(int x=0;x<rect.w;++x) {
    const auto* src=image.rgba.data()+(size_t(rect.y+y)*image.w+rect.x+x)*4;
    auto* dst=out.data()+(size_t(y)*rect.w+x)*4;
    unsigned r=src[0],g=src[1],b=src[2],a=src[3];
    // Preserve ink, snow and ornaments on a foliage tint. Individual baubles
    // and topper instead tint their enamel, preserving dark ink/highlights.
    const bool foliage=part==0||part==kFull;
    const bool green=(g>r*1.2f && b>r*1.2f);
    const bool enamel=std::max({r,g,b})>100 &&
                      ((std::max({r,g,b})-std::min({r,g,b})>35) || part==3);
    if(tint>=0 && (foliage?green:enamel)) {
      const float shade=std::min(1.f,std::max({r,g,b})/(foliage?139.f:255.f));
      r=unsigned(((rgb>>16)&255)*shade+.5f);
      g=unsigned(((rgb>>8)&255)*shade+.5f);
      b=unsigned((rgb&255)*shade+.5f);
    }
    const auto premultiplied=TreePbgra(uint8_t(r),uint8_t(g),uint8_t(b),uint8_t(a));
    std::copy(premultiplied.begin(),premultiplied.end(),dst);
  }
  return out;
}

}  // namespace

void FrostTreeArtwork::reset(ID2D1DeviceContext* dc) { dc_=dc;cache_={}; }

bool FrostTreeArtwork::prepare(int part,int tint,Bitmap& bitmap) {
  const auto data=pixels(part,tint);
  if(data.empty()||!dc_) return false;
  const auto& s=geometry(part);
  const auto prop=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
  return SUCCEEDED(dc_->CreateBitmap({UINT(s.w),UINT(s.h)},data.data(),UINT32(s.w*4),&prop,&bitmap));
}

bool FrostTreeArtwork::draw(FrostArt art,float x,float y,float scale,float angle,bool mirror,bool centre,int tint) {
  if(!dc_||scale<=0.f) return false;
  const int part=art==FrostArt::Tree?kFull:0;
  tint=tint<0?-1:tint%kDecorColorCount;
  auto& bmp=cache_[part][tint+1];
  if(!bmp&&!prepare(part,tint,bmp)) return false;
  const auto& s=geometry(part);
  float ax=float(s.ax),ay=float(s.ay);
  if(centre) { ax=s.w*.5f;ay=s.h*.5f; }
  TransformScope tr(dc_);
  const float cs=std::cos(angle)*scale,sn=std::sin(angle)*scale,dir=mirror?-1.f:1.f;
  tr.set(D2D1::Matrix3x2F(dir*cs,dir*sn,-sn,cs,x,y));
  // Pixel footprint is four times the logical size. The destination preserves
  // the full 148x184 DIP frame and its (74,179) anchor, not the alpha bounds.
  dc_->DrawBitmap(bmp.Get(),D2D1::RectF(-ax*.25f,-ay*.25f,(s.w-ax)*.25f,(s.h-ay)*.25f),
                  1.f,D2D1_INTERPOLATION_MODE_LINEAR);
  return true;
}

bool FrostTreeArtwork::drawPart(int part,float x,float y,float scale,int tint) {
  if(!dc_||part<1||part>7||scale<=0.f) return false;
  tint=tint<0?-1:tint%kDecorColorCount;
  auto& bmp=cache_[part][tint+1];
  if(!bmp&&!prepare(part,tint,bmp)) return false;
  const auto& s=geometry(part);
  TransformScope tr(dc_);
  tr.set(D2D1::Matrix3x2F(scale,0,0,scale,x,y));
  dc_->DrawBitmap(bmp.Get(),D2D1::RectF(-s.ax*.25f,-s.ay*.25f,(s.w-s.ax)*.25f,(s.h-s.ay)*.25f),
                  1.f,D2D1_INTERPOLATION_MODE_LINEAR);
  return true;
}

std::vector<unsigned char> FrostTreeArtwork::thumbnailPixels(FrostArt art,int size) const {
  const int part=art==FrostArt::Tree?kFull:0;
  const auto& s=geometry(part);
  const auto src=pixels(part,-1);
  if(src.empty()) return {};
  return FrostThumbnail(src.data(),s.w,s.h,s.w*4,size);
}

}  // namespace snow::gfx
