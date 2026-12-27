#include "gfx_frost.h"
#include "../core/frost_thumbnail.h"
#include <wincodec.h>
#include <cmath>
#include <cstring>
#include <algorithm>
namespace snow::gfx {
namespace {
struct Bytes { BYTE* p; DWORD n; };
Bytes resource(int id) {
  HMODULE mod=GetModuleHandleW(nullptr);
  HRSRC r=FindResourceW(mod,MAKEINTRESOURCEW(id),RT_RCDATA);
  return r?Bytes{static_cast<BYTE*>(LockResource(LoadResource(mod,r))),SizeofResource(mod,r)}:Bytes{};
}
struct Track { uint32_t w,h,n,offset; };
struct Dictionary {
  std::vector<BYTE> pixels;
  const Track* tracks=nullptr;
  const uint32_t* tiles=nullptr;
  Dictionary() {
    auto b=resource(4301), png=resource(4302);
    if(!b.p || b.n<16+19*sizeof(Track) || !png.p) return;
    auto hdr=reinterpret_cast<const uint32_t*>(b.p);
    if(hdr[0]!=0x39565246 || hdr[1]!=19 || 16ull+19*sizeof(Track)+4ull*hdr[3]!=b.n) return;
    ComPtr<IWICImagingFactory> wic; ComPtr<IWICStream> stream; ComPtr<IWICBitmapDecoder> dec; ComPtr<IWICBitmapFrameDecode> img;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic))) ||
       FAILED(wic->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory(png.p,png.n)) ||
       FAILED(wic->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnLoad,&dec)) ||
       FAILED(dec->GetFrame(0,&img))) return;
    UINT w=0,h=0; img->GetSize(&w,&h);
    if(!w || !h || (uint64_t)w*h*4 < uint64_t(hdr[2])*256 || uint64_t(w)*h*4>128*1024*1024) return;
    // PNG reader natively supplies RGBA. Explicit conversion is a channel
    // reorder only: these bytes already contain packed PBGRA tile data.
    ComPtr<IWICFormatConverter> rgba;
    if(FAILED(wic->CreateFormatConverter(&rgba)) || FAILED(rgba->Initialize(img.Get(),GUID_WICPixelFormat32bppRGBA,
       WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))) return;
    pixels.resize(size_t(w)*h*4);
    if(FAILED(rgba->CopyPixels(nullptr,w*4,UINT(pixels.size()),pixels.data()))) { pixels.clear();return; }
    tracks=reinterpret_cast<const Track*>(hdr+4);
    tiles=reinterpret_cast<const uint32_t*>(tracks+19);
  }
};
const Dictionary& dict() { static const Dictionary d; return d; }
}
void FrostRenderer::reset(ID2D1DeviceContext* dc) {
  dc_=dc; cache_={}; static_={}; icons_={}; staging_.clear(); brush_.reset(dc); tree_.reset(dc);
  if(dc_) (void)dict();
}
bool FrostRenderer::prepare(FrostArt art,int frame,int tint,Slot& slot) {
  auto& d=dict(); if(!dc_ || !d.tracks) return false;
  auto tr=d.tracks[int(art)]; unsigned cols=(tr.w+7)/8,rows=(tr.h+7)/8;
  auto map=d.tiles+tr.offset+size_t(frame)*cols*rows;
  staging_.resize(size_t(cols)*rows*256);
  const size_t stride=cols*32u;
  for(unsigned y=0;y<rows;++y) for(unsigned x=0;x<cols;++x) {
    auto src=d.pixels.data()+size_t(map[y*cols+x])*256;
    auto dst=staging_.data()+size_t(y*8)*stride+x*32;
    for(unsigned j=0;j<8;++j) std::memcpy(dst+j*stride,src+j*32,32);
  }
  if(tint>=0) {
    auto rgb=DecorColorRgb(tint);
    for(size_t i=0;i<staging_.size();i+=4) {
      BYTE* p=staging_.data()+i; int hi=std::max({p[0],p[1],p[2]}), lo=std::min({p[0],p[1],p[2]});
      // Preserve ink, highlights and neutral fur. Only the saturated cloth
      // and enamel pigments receive the user's swatch.
      if(!p[3] || (hi-lo)*5<hi*2 || hi*3<p[3])continue;
      for(int c=0;c<3;++c)p[c]=BYTE(lo+(hi-lo)*((rgb>>(c*8))&255)/255);
    }
  }
  HRESULT hr;
  if(!slot.image) {
    auto prop=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
    hr=dc_->CreateBitmap({tr.w,tr.h},staging_.data(),UINT32(stride),&prop,&slot.image);
  } else hr=slot.image->CopyFromMemory(nullptr,staging_.data(),UINT32(stride));
  if(FAILED(hr)) return false;
  slot.frame=frame;slot.tint=tint;return true;
}
bool FrostRenderer::draw(FrostArt art,double t,bool still,float x,float y,float scale,float angle,bool mirror,bool centre,int tint) {
  // Never fall back to the stale V9 tree tiles: the clean, supplied resources
  // are the sole authoritative tree artwork on every render path.
  if(art==FrostArt::Tree || art==FrostArt::TreeBare)
    return tree_.draw(art,x,y,scale,angle,mirror,centre,tint);
  auto& d=dict(); if(!dc_ || !d.tracks)return false;
  const int a=int(art); const bool anim=d.tracks[a].n>1;
  const int index=anim?FrostFrame(t,still):0; auto& pair=cache_[a];
  tint=tint<0?-1:tint%kDecorColorCount;
  auto& current=anim?pair[index%2]:static_[a][tint+1];
  if((current.frame!=index || current.tint!=tint) && !prepare(art,index,tint,current))return false;
  if(anim&&!still) { int n=(index+1)%400; auto& next=pair[n%2]; if(next.frame!=n || next.tint!=tint) prepare(art,n,tint,next); }
  auto s=kFrostSprites[a];
  TransformScope state(dc_);
  const float cs=std::cos(angle)*scale, sn=std::sin(angle)*scale, dir=mirror?-1.f:1.f;
  state.set(D2D1::Matrix3x2F(dir*cs,dir*sn,-sn,cs,x,y));
  if(centre) {s.ax=s.w*.5f;s.ay=s.h*.5f;}
  dc_->DrawBitmap(current.image.Get(),D2D1::RectF(-s.ax,-s.ay,s.w-s.ax,s.h-s.ay),1,D2D1_INTERPOLATION_MODE_LINEAR);
  return true;
}
void FrostRenderer::piece(const FreeDecor& f,RectI work,float dpi,double t,bool still,bool highlight) {
  if(!IsFrostSlot(f.frostSlot) || !dc_)return;
  auto spec=kFrostLayout[f.frostSlot]; auto pose=PlaceFrost(f,work,dpi,t,still);
  if(spec.hook) {
    const float extra=spec.art==FrostArt::Cane?7.f:3.f, sn=std::sin(pose.sway)*dpi,cs=std::cos(pose.sway)*dpi;
    dc_->DrawLine({pose.hook.x+2*sn,pose.hook.y-2*cs},{pose.anchor.x-extra*sn,pose.anchor.y+extra*cs},
                  brush_(D2D1::ColorF(0xfae4bc,186.f/255)),1.1f*dpi);
  }
  draw(spec.art,t,still,pose.anchor.x,pose.anchor.y,pose.scale,pose.angle,false,false,f.color);
  if(highlight) {
    auto b=FrostBounds(f.frostSlot,pose);
    dc_->DrawRectangle(D2D1::RectF(float(b.left),float(b.top),float(b.right),float(b.bottom)),brush_(D2D1::ColorF(0x8cd9ff,.8f)),dpi);
  }
}
bool FrostRenderer::thumbnail(FrostArt art,float cx,float cy,float size) {
  auto& d=dict();
  const bool treeArt=art==FrostArt::Tree || art==FrostArt::TreeBare;
  if(!dc_ || (!treeArt && !d.tracks) || size<2.f) return false;
  const int a=int(art), side=std::clamp(static_cast<int>(std::lround(size)),2,256);
  auto& icons=icons_[a];
  auto found=std::find_if(icons.begin(),icons.end(),[&](const auto& icon){return icon.size==side && icon.image;});
  if(found==icons.end()) {
    // Use the same authored source as the placed decoration. Trees bypass
    // the old dictionary; other icons reconstruct only the requested frame.
    std::vector<unsigned char> pixels;
    if(treeArt) {
      pixels=tree_.thumbnailPixels(art,side);
    } else {
      const auto tr=d.tracks[a];
      const unsigned cols=(tr.w+7)/8,rows=(tr.h+7)/8;
      const int frame=tr.n>1?FrostFrame(0,true):0;
      auto map=d.tiles+tr.offset+size_t(frame)*cols*rows;
      const size_t stride=cols*32u;
      std::vector<unsigned char> src(size_t(cols)*rows*256);
      for(unsigned y=0;y<rows;++y) for(unsigned x=0;x<cols;++x) {
        auto tile=d.pixels.data()+size_t(map[y*cols+x])*256;
        auto dest=src.data()+size_t(y*8)*stride+x*32;
        for(unsigned j=0;j<8;++j) std::memcpy(dest+j*stride,tile+j*32,32);
      }
      pixels=FrostThumbnail(src.data(),int(tr.w),int(tr.h),int(stride),side);
    }
    if(pixels.empty()) return false;
    const auto prop=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
    ComPtr<ID2D1Bitmap1> bitmap;
    if(FAILED(dc_->CreateBitmap({UINT(side),UINT(side)},pixels.data(),UINT32(side*4),&prop,&bitmap))) return false;
    // Four-entry MRU covers multiple monitors and constrained-width toolbars.
    std::rotate(icons.rbegin(),icons.rbegin()+1,icons.rend());
    icons.front()={side,std::move(bitmap)};
  } else if(found!=icons.begin()) {
    std::rotate(icons.begin(),found,found+1);
  }
  // Physical pixel edges: live overlay uses integer screen-origin translation.
  // Do not filter the already area-filtered thumbnail again at fractional offset.
  const float x=std::round(cx-side*.5f), y=std::round(cy-side*.5f);
  dc_->DrawBitmap(icons.front().image.Get(),D2D1::RectF(x,y,x+side,y+side),1,
                  D2D1_INTERPOLATION_MODE_LINEAR);
  return true;
}

}

