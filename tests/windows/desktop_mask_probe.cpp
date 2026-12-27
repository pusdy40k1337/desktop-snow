// No screen capture, SendInput, settings or real application windows. All HWNDs
// live on a new, never-switched-to desktop; pixels are from our WARP texture.
#include "app/scene_composite.h"
#include "app/scene_windows.h"

#include <d3d11.h>
#include <dxgi.h>
#include <cstdio>
#include <thread>

using namespace snow;
using namespace snow::win;
using Microsoft::WRL::ComPtr;

namespace {
int fails = 0, checks = 0;
void Check(bool b, const char* msg) {
  ++checks;
  if (!b) { ++fails; std::printf("FAIL: %s (Win32 %lu)\n", msg, GetLastError()); }
}

void Pixels(std::span<const MaskPart> mask, RectI screen, RectI app) {
  ComPtr<ID3D11Device> gpu;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                              nullptr, 0, D3D11_SDK_VERSION, &gpu, nullptr, nullptr))) {
    Check(false, "D3D WARP"); return;
  }
  ComPtr<IDXGIDevice> dx;
  ComPtr<ID2D1Factory1> fac;
  ComPtr<ID2D1Device> dev;
  ComPtr<ID2D1DeviceContext> dc;
  if (FAILED(gpu.As(&dx)) || FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, fac.GetAddressOf())) ||
      FAILED(fac->CreateDevice(dx.Get(), &dev)) || FAILED(dev->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc))) {
    Check(false, "D2D WARP context"); return;
  }
  ComPtr<ID2D1Bitmap1> target, cpu;
  const auto format = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
  const auto size = D2D1::SizeU(UINT32(screen.width()), UINT32(screen.height()));
  const auto targetProps = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, format);
  const auto readProps = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, format);
  if (FAILED(dc->CreateBitmap(size, nullptr, 0, targetProps, &target)) ||
      FAILED(dc->CreateBitmap(size, nullptr, 0, readProps, &cpu))) { Check(false, "offscreen bitmaps"); return; }
  gfx::SolidBrush ink;
  ink.reset(dc.Get());
  dc->SetTarget(target.Get()); dc->BeginDraw();
  dc->Clear(D2D1::ColorF(1.f, 0.f, 0.f, 1.f)); // synthetic scene marker
  dc->SetTransform(D2D1::Matrix3x2F::Translation(float(-screen.left), float(-screen.top)));
  // Paint desktop toolbar (blue) and its hint (yellow) across the window's
  // left edge, just as the real palette pass precedes ClearWindowBodies.
  dc->FillRectangle(D2D1::RectF(float(app.left-20),float(app.top+6),float(app.left+40),float(app.top+15)),
      ink(D2D1::ColorF(0,0,1,1)));
  dc->FillRectangle(D2D1::RectF(float(app.left-15),float(app.top+26),float(app.left+30),float(app.top+36)),
      ink(D2D1::ColorF(1,1,0,1)));
  gfx::ClearWindowBodies(dc.Get(),ink(D2D1::ColorF(0.f,0.f,0.f,0.f)),screen,mask);
  // The separate selected-object inspector remains a post-mask foreground control.
  const auto x=app.left+7,y=app.top+7;
  dc->FillRectangle(D2D1::RectF(float(x),float(y),float(x+5),float(y+5)),ink(D2D1::ColorF(0,1,0,1)));
  dc->FillRectangle(D2D1::RectF(float(x),float(app.top-2),float(x+20),float(app.top)),ink(D2D1::ColorF(1,1,1,1)));
  Check(SUCCEEDED(dc->EndDraw()), "draw complete"); dc->SetTarget(nullptr);
  D2D1_MAPPED_RECT m{};
  if (FAILED(cpu->CopyFromBitmap(nullptr, target.Get(), nullptr)) || FAILED(cpu->Map(D2D1_MAP_OPTIONS_READ, &m))) {
    Check(false, "read offscreen pixels"); return;
  }
  const auto at = [&](int sx, int sy, int ch) {
    return int(m.bits[(sy - screen.top) * m.pitch + (sx - screen.left) * 4 + ch]);
  };
  Check(at(app.left+20, app.top+20, 3)==0, "covered object fully absent");
  Check(at(app.left-1, app.top+20, 3)==255, "partial object survives one pixel outside");
  Check(at(app.left-5,app.top+10,0)==255 && at(app.left-5,app.top+10,3)==255,
        "uncovered toolbar pixel visible");
  Check(at(app.left+22,app.top+10,3)==0,"covered toolbar pixel absent");
  Check(at(app.left-5,app.top+31,1)==255 && at(app.left-5,app.top+31,3)==255,
        "uncovered hint pixel visible");
  Check(at(app.left+22,app.top+31,3)==0,"covered hint pixel absent");
  Check(at(x+1,y+1,1)==255 && at(x+1,y+1,3)==255,"selected-object inspector remains visible");
  Check(at(x+1, app.top-1, 0)==255 && at(x+1,app.top,3)==0, "ledge survives exactly above window");
  cpu->Unmap();
}

void Fixtures(HDESK isolated) {
  if (!SetThreadDesktop(isolated)) { Check(false, "isolated desktop selection"); return; }
  SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  WNDCLASSW wc{};
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpfnWndProc = DefWindowProcW;
  wc.lpszClassName = L"SnowIsolatedBorderless";
  if (!RegisterClassW(&wc)) { Check(false,"fixture class"); return; }
  HWND h = CreateWindowExW(WS_EX_NOACTIVATE,wc.lpszClassName,L"",WS_POPUP,70,71,120,80,nullptr,nullptr,wc.hInstance,nullptr);
  if (!h) { Check(false,"fixture HWND"); return; }
  ShowWindow(h,SW_SHOWNOACTIVATE);
  SceneBody body;
  Check(!MeasureSceneBody(h,GetCurrentProcessId(),nullptr,body), "ignore own editor/overlay HWNDs");
  const bool accepted = MeasureSceneBody(h,GetCurrentProcessId(),h,body);
  Check(accepted, "visible borderless popup, including the settings exception");
  if (!accepted) { DestroyWindow(h); return; }
  const RectI screen{0,0,400,320};
  std::vector<MaskPart> mask;
  AppendLiveSceneBody(body,mask);
  Check(InsideDesktopBody(mask,100,100) && !InsideDesktopBody(mask,69,100), "initial coverage");
  Pixels(mask,screen,body.frame);
  const RectI inspector(92,122,106,136);
  // The main toolbar/hint aren't foreground exceptions.
  HRGN input=DesktopInputRegion(screen,{0,0,400,300},mask,{&inspector,1});
  Check(input && !PtInRegion(input,119,104) && !PtInRegion(input,100,100) && PtInRegion(input,65,100),
        "both covered toolbar/hint pass through, uncovered part hits desktop editor");
  Check(input && PtInRegion(input,100,128),"independent object inspector remains interactive");
  Check(input && !PtInRegion(input,100,312), "taskbar/tray keeps native input");
  HWND catcher = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOPMOST,wc.lpszClassName,L"",WS_POPUP,
                                  0,0,screen.width(),screen.height(),nullptr,nullptr,wc.hInstance,nullptr);
  if (catcher && input && SetWindowRgn(catcher,input,FALSE)) {
    input=nullptr; // transferred
    SetWindowPos(catcher, HWND_TOPMOST, 0,0,screen.width(),screen.height(),SWP_NOACTIVATE|SWP_SHOWWINDOW);
    Check(WindowFromPoint({119,104}) == h, "native hit through editor hole reaches app HWND");
    Check(WindowFromPoint({100,100}) == h,"covered toolbar reaches app HWND");
    Check(WindowFromPoint({65,100}) == catcher,"uncovered toolbar reaches editor HWND");
    Check(WindowFromPoint({100,128}) == catcher,"object inspector reaches editor HWND");
  } else Check(false, "create synthetic editor catcher");
  if (input) DeleteObject(input);
  auto refreshInput=[&] {
    if(!catcher)return false;
    HRGN r=DesktopInputRegion(screen,{0,0,400,300},mask,{&inspector,1});
    if(!r)return false;
    if(!SetWindowRgn(catcher,r,FALSE)){DeleteObject(r);return false;}
    return true;
  };
  SetWindowPos(h,nullptr,180,103,120,80,SWP_NOZORDER|SWP_NOACTIVATE);
  mask.clear(); AppendLiveSceneBody(body,mask);
  Check(!InsideDesktopBody(mask,100,100) && InsideDesktopBody(mask,190,113), "move without rebuilding tracker snapshot");
  Check(refreshInput() && WindowFromPoint({100,100})==catcher && WindowFromPoint({190,113})==h,
        "native hole follows moving window without re-raising editor");
  SetWindowPos(h,nullptr,180,103,57,34,SWP_NOZORDER|SWP_NOACTIVATE);
  mask.clear(); AppendLiveSceneBody(body,mask);
  Check(InsideDesktopBody(mask,186,112) && !InsideDesktopBody(mask,239,115), "shrink removes stale coverage");
  ShowWindow(h,SW_MINIMIZE);
  mask.clear(); AppendLiveSceneBody(body,mask);
  Check(mask.empty(), "minimize immediately reveals scene");
  Check(refreshInput() && WindowFromPoint({190,113})==catcher,"minimize reveals native editor hit again");
  ShowWindow(h,SW_SHOWNOACTIVATE);
  ShowWindow(h,SW_RESTORE);
  mask.clear(); AppendLiveSceneBody(body,mask);
  Check(!mask.empty(), "restore re-applies coverage");
  Check(refreshInput() && WindowFromPoint({190,113})==h,"restore closes native editor hit again");
  HRGN rr = CreateRectRgn(0,0,47,10), leg=CreateRectRgn(0,10,11,31);
  CombineRgn(rr,rr,leg,RGN_OR); DeleteObject(leg);
  if (!SetWindowRgn(h,rr,FALSE)) DeleteObject(rr);
  Check(MeasureSceneBody(h,0,nullptr,body) && body.shaped, "real nonrectangular HWND");
  mask.clear(); AppendLiveSceneBody(body,mask);
  Check(InsideDesktopBody(mask,body.raw.left+5,body.raw.top+20) && !InsideDesktopBody(mask,body.raw.left+23,body.raw.top+20),
        "shaped body leaves actual cutout visible");
  ShowWindow(h,SW_HIDE);
  mask.clear(); AppendLiveSceneBody(body,mask);
  Check(mask.empty() && !MeasureSceneBody(h,0,nullptr,body), "hidden app ignored");
  if(catcher)DestroyWindow(catcher);
  DestroyWindow(h);
  mask.clear(); AppendLiveSceneBody(body,mask);
  Check(mask.empty(), "destroyed app ignored");
}
} // namespace

int main() {
  std::wstring name = L"DesktopSnow.MaskProbe." + std::to_wstring(GetCurrentProcessId());
  HDESK desk = CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
  if (!desk) { std::puts("Isolated desktop unavailable"); return 1; }
  std::thread worker([&] { Fixtures(desk); }); worker.join();
  CloseDesktop(desk);
  std::printf("%d checks, %d failures (isolated HWND + offscreen WARP)\n",checks,fails);
  return fails ? 1 : 0;
}
