// Deterministic offscreen QA. This is the production actor and the production
// Direct2D painter on an isolated surface; never opens an overlay or user state.
#include "snapshot_yeti.h"
#include "gfx_decor.h"
#include "../core/yeti_animation.h"
#include <d3d11.h>
#include <wincodec.h>
#include <cwchar>
#include <filesystem>
#include <fstream>

namespace snow::win {
namespace {
using gfx::ComPtr;
struct Device {
  ComPtr<ID2D1DeviceContext> dc;
  ComPtr<ID2D1Factory1> fac;
  ComPtr<IWICImagingFactory2> wic;
  ComPtr<IWICImageEncoder> encode;
  bool hardware = false;
  bool Init() {
    ComPtr<ID3D11Device> d3d;
    for (auto mode : {D3D_DRIVER_TYPE_HARDWARE,D3D_DRIVER_TYPE_WARP}) {
      if (SUCCEEDED(D3D11CreateDevice(nullptr,mode,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                      nullptr,0,D3D11_SDK_VERSION,&d3d,nullptr,nullptr))) {
        hardware = mode == D3D_DRIVER_TYPE_HARDWARE;
        break;
      }
    }
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<ID2D1Device> dev;
    D2D1_FACTORY_OPTIONS opts{};
    return d3d && SUCCEEDED(d3d.As(&dxgi)) &&
      SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,__uuidof(ID2D1Factory1),
                                  &opts,reinterpret_cast<void**>(fac.GetAddressOf()))) &&
      SUCCEEDED(fac->CreateDevice(dxgi.Get(),&dev)) &&
      SUCCEEDED(dev->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,&dc)) &&
      SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory2,nullptr,CLSCTX_INPROC_SERVER,
                                 IID_PPV_ARGS(wic.GetAddressOf()))) &&
      SUCCEEDED(wic->CreateImageEncoder(dev.Get(),&encode));
  }
  bool Save(ID2D1Bitmap1* image, const std::filesystem::path& path) {
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> frame;
    return SUCCEEDED(wic->CreateStream(&stream)) &&
      SUCCEEDED(stream->InitializeFromFilename(path.c_str(),GENERIC_WRITE)) &&
      SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng,nullptr,&enc)) &&
      SUCCEEDED(enc->Initialize(stream.Get(),WICBitmapEncoderNoCache)) &&
      SUCCEEDED(enc->CreateNewFrame(&frame,nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) &&
      SUCCEEDED(encode->WriteFrame(image,frame.Get(),nullptr)) &&
      SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit());
  }
};
bool Cycle(Device& device,const std::filesystem::path& dir,int percent) {
  std::error_code ec;
  std::filesystem::create_directories(dir,ec);
  if (ec) return false;
  std::ofstream csv(dir/"poses.csv");
  if (!csv) return false;
  csv<<"tick,phase,source_frame,dir,x,ground,lift,scare,landing,driver\n";
  auto* dc = device.dc.Get();
  const float scale = percent/100.f;
  const UINT w=static_cast<UINT>(520*scale), h=static_cast<UINT>(320*scale);
  ComPtr<ID2D1Bitmap1> target;
  const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
  if (FAILED(dc->CreateBitmap(D2D1::SizeU(w,h),nullptr,0,&props,&target))) return false;
  dc->SetDpi(96,96);
  dc->SetUnitMode(D2D1_UNIT_MODE_PIXELS);
  gfx::SolidBrush brush;
  brush.reset(dc);
  gfx::DecorRenderer art;
  art.Reset(dc,device.fac.Get());
  const int facing = percent==125 ? -1 : 1;
  MonitorInfo mon;
  // Exercise a negative virtual-desktop origin as well as a scaled target.
  mon.rect = RectI(-980,0,-980+static_cast<int>(w),static_cast<int>(h));
  mon.work = mon.rect;
  mon.work.bottom -= static_cast<int>(24*scale);
  mon.scale = scale;
  const std::vector<MonitorInfo> monitors{mon};
  const float targetX = mon.rect.left+(facing>0 ? .42f : .58f)*w;
  const std::vector<SnowmanSpot> spots{{7,Vec2(targetX,mon.work.bottom-92*scale),0}};
  ActorSystem a;
  for (int seed=0;seed<256;++seed) {
    a = ActorSystem();
    a.seed(seed);
    if (a.trigger(ActorKind::Yeti,0,monitors,spots) && a.yeti().dir==facing) break;
  }
  if (!a.yeti().active || a.yeti().dir != facing) return false;
  int scares=0, landings=0, tick=0;
  for (;tick<400 && a.yeti().active;++tick) {
    if (tick) {
      for (int sub=1;sub<=3;++sub) a.update(((tick-1)*3+sub)/60.,1.f/60,monitors,spots);
    }
    const auto& y=a.yeti();
    uint32_t id; float d; Vec2 landingAt;
    const bool scare=a.popSnowmanScare(id,d), land=a.popLanding(landingAt);
    scares += scare; landings += land;
    csv<<tick<<','<<y.phase<<','<<YetiPoseFrame(y,false)<<','<<y.dir<<','<<y.x<<','<<y.groundY<<','
       <<y.lift<<','<<scare<<','<<land<<','<<(device.hardware?"hardware":"WARP")<<'\n';
    dc->SetTarget(target.Get());
    dc->BeginDraw();
    dc->Clear(D2D1::ColorF(.09f,.14f,.21f));
    dc->SetTransform(D2D1::Matrix3x2F::Translation(static_cast<float>(-mon.rect.left),0));
    dc->FillRectangle(D2D1::RectF(static_cast<float>(mon.rect.left),static_cast<float>(mon.work.bottom),
                                  static_cast<float>(mon.rect.right),static_cast<float>(mon.rect.bottom)),
                      brush(D2D1::ColorF(.27f,.35f,.42f)));
    gfx::DecorFrame f;
    f.dpiScale=scale;
    f.time=tick/20.;
    const bool drawn = !y.active || art.DrawYeti(f,y);
    const auto hr=dc->EndDraw();
    dc->SetTarget(nullptr);
    if (!drawn || FAILED(hr)) return false;
    wchar_t filename[48]{};
    std::swprintf(filename,48,L"frame-%03d.png",tick);
    if (!device.Save(target.Get(),dir/filename)) return false;
  }
  return !a.yeti().active && scares==1 && landings==1 && tick>0;
}
}  // namespace

int RenderYetiSnapshots(const std::wstring& dir) {
  Device device;
  if (!device.Init()) return 2;
  for (int pct : {100,125,150})
    if (!Cycle(device,std::filesystem::path(dir)/std::to_wstring(pct),pct)) return 1;
  return 0;
}
}  // namespace snow::win
