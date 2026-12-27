#include "gfx_frost_snowman.h"
#include "frost_snowman_atlas.h"
#include <algorithm>
#include <cmath>
#include <wincodec.h>
#include <vector>
namespace snow::gfx {
namespace {
struct Atlas {
  std::vector<BYTE> rgba;
  UINT w=0,h=0;
  Atlas(){
    HMODULE mod=GetModuleHandleW(nullptr);
    HRSRC res=FindResourceW(mod,MAKEINTRESOURCEW(4303),RT_RCDATA);
    if(!res)return;
    BYTE* data=static_cast<BYTE*>(LockResource(LoadResource(mod,res)));
    DWORD bytes=SizeofResource(mod,res);
    ComPtr<IWICImagingFactory> wic; ComPtr<IWICStream> stream; ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> img;ComPtr<IWICFormatConverter> converter;
    if(!data || FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic))) ||
     FAILED(wic->CreateStream(&stream))||FAILED(stream->InitializeFromMemory(data,bytes))||
     FAILED(wic->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnLoad,&dec))||
     FAILED(dec->GetFrame(0,&img))||FAILED(img->GetSize(&w,&h))||w!=1344||h!=1920||
     FAILED(wic->CreateFormatConverter(&converter))||
     FAILED(converter->Initialize(img.Get(),GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom)))return;
    rgba.resize(size_t(w)*h*4);
    if(FAILED(converter->CopyPixels(nullptr,w*4,UINT(rgba.size()),rgba.data())))rgba.clear();
  }
};
const Atlas& atlas(){static const Atlas a;return a;}
bool canTint(FrostSnowmanPart p){
  return p==FrostSnowmanPart::Hat||p==FrostSnowmanPart::HatBeanie||p==FrostSnowmanPart::HatBucket||
   p==FrostSnowmanPart::Scarf||p==FrostSnowmanPart::ScarfBack||p==FrostSnowmanPart::ScarfBand||p==FrostSnowmanPart::ScarfTail;
}
}
void FrostSnowmanArt::reset(ID2D1DeviceContext* dc){dc_=dc;images_={};sculptImages_={};if(dc_)(void)atlas();}
bool FrostSnowmanArt::prepare(FrostSnowmanPart part,int palette,Bitmap& image){
 const auto& at=atlas();if(!dc_||at.rgba.empty())return false;
 const auto& s=kSnowmanAtlas[int(part)];std::vector<BYTE> bgra(size_t(s.w)*s.h*4);
 const auto color=DecorColorRgb(palette<0?0:palette);
 for(int y=0;y<s.h;++y)for(int x=0;x<s.w;++x){
   auto src=at.rgba.data()+(size_t(s.y+y)*at.w+s.x+x)*4;auto dst=bgra.data()+(size_t(y)*s.w+x)*4;
   UINT r=src[0],g=src[1],b=src[2],a=src[3];
   // Recolour only the scarlet and wine pigments, preserving gold stripes,
   // navy hat, snow trim, holly and ink outlines.
   if(palette>0 && canTint(part) && r>g*1.55f && r>b*1.55f && r>95 && std::abs(int(g)-int(b))<40){
     const float shade=float(r)/223.f; auto c=[&](int v){return UINT(std::clamp(float((color>>v)&255)*shade,0.f,255.f));};
     r=c(16);g=c(8);b=c(0);
   }
   dst[0]=BYTE((b*a+127)/255);dst[1]=BYTE((g*a+127)/255);dst[2]=BYTE((r*a+127)/255);dst[3]=BYTE(a);
 }
 auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
 return SUCCEEDED(dc_->CreateBitmap({UINT(s.w),UINT(s.h)},bgra.data(),UINT32(s.w*4),&props,&image));
}
bool FrostSnowmanArt::prepareSculpt(SculptSnowArt kind,Bitmap& image) {
 const auto& a=SculptSnowAssetFor(kind);
 HMODULE mod=GetModuleHandleW(nullptr);
 HRSRC res=FindResourceW(mod,MAKEINTRESOURCEW(4311+static_cast<int>(kind)),RT_RCDATA);
 if(!dc_||!res)return false;
 auto* data=static_cast<BYTE*>(LockResource(LoadResource(mod,res)));
 DWORD bytes=SizeofResource(mod,res);
 ComPtr<IWICImagingFactory> wic;ComPtr<IWICStream> stream;ComPtr<IWICBitmapDecoder> dec;
 ComPtr<IWICBitmapFrameDecode> frame;ComPtr<IWICFormatConverter> converter;
 UINT w=0,h=0;
 if(!data || FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic))) ||
    FAILED(wic->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory(data,bytes)) ||
    FAILED(wic->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnLoad,&dec)) ||
    FAILED(dec->GetFrame(0,&frame)) || FAILED(frame->GetSize(&w,&h)) ||
    w!=UINT(a.width*4)||h!=UINT(a.height*4)||FAILED(wic->CreateFormatConverter(&converter)) ||
    // The source PNGs use straight RGBA. WIC performs the sole alpha
    // premultiplication; Direct2D consumes these premultiplied BGRA bytes.
    FAILED(converter->Initialize(frame.Get(),GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom)))return false;
 std::vector<BYTE> pixels(size_t(w)*h*4);
 if(FAILED(converter->CopyPixels(nullptr,w*4,UINT(pixels.size()),pixels.data())))return false;
 const auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                   D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
 return SUCCEEDED(dc_->CreateBitmap({w,h},pixels.data(),w*4,&props,&image));
}
bool FrostSnowmanArt::drawSculpt(SculptSnowArt kind,Vec2 center,float radius,float angle,float alpha) {
 const auto i=static_cast<size_t>(kind);
 if(!dc_||i>=sculptImages_.size()||radius<=0.f||alpha<=.001f)return false;
 auto& image=sculptImages_[i];if(!image&&!prepareSculpt(kind,image))return false;
 const auto a=SculptSnowArtRect(kind,radius);
 TransformScope tr(dc_);tr.set(D2D1::Matrix3x2F(cosf(angle),sinf(angle),-sinf(angle),cosf(angle),center.x,center.y));
 dc_->DrawBitmap(image.Get(),D2D1::RectF(a.left,a.top,a.right,a.bottom),clampf(alpha,0,1),D2D1_INTERPOLATION_MODE_LINEAR);
 return true;
}
bool FrostSnowmanArt::draw(FrostSnowmanPart part,Vec2 pivot,float scale,float angle,int palette,float alpha,bool sculpted){
 int i=int(part);if(i<0||i>=int(FrostSnowmanPart::Count)||!dc_||scale<.0001f||alpha<=.001f)return false;
 if(sculpted && (part==FrostSnowmanPart::BottomBall||part==FrostSnowmanPart::MiddleBall||part==FrostSnowmanPart::HeadBall)) {
   const bool head=part==FrostSnowmanPart::HeadBall;
   if(drawSculpt(head?SculptSnowArt::Head:SculptSnowArt::Body,pivot,scale*(head?32.f:43.f),angle,alpha))return true;
 }
 if(!canTint(part)||palette<=0)palette=-1;else palette%=kDecorColorCount;
 auto& image=images_[i][palette+1];if(!image&&!prepare(part,palette,image))return false;
 const auto& s=kSnowmanAtlas[i];
 TransformScope tr(dc_); float c=cosf(angle)*scale,z=sinf(angle)*scale;
 const float sy=FrostSnowmanStretchY(part,sculpted);
 tr.set(D2D1::Matrix3x2F(c,z,-z*sy,c*sy,pivot.x,pivot.y));
 dc_->DrawBitmap(image.Get(),D2D1::RectF(-s.ax*.5f,-s.ay*.5f,(s.w-s.ax)*.5f,(s.h-s.ay)*.5f),clampf(alpha,0,1),D2D1_INTERPOLATION_MODE_LINEAR);
 return true;
}
}

