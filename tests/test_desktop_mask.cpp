#include "core/desktop_mask.h"
#include "test.h"

using namespace snow;

TEST(desktop_bodies_not_limited_to_snow_supports) {
  for (auto cls : {"Chrome_WidgetWin_1", "CabinetWClass", "MozillaWindowClass", "#32770",
                    "ApplicationFrameWindow", "DesktopSnowSettings", "#32768"})
    CHECK(DesktopBodyClass(cls));
  for (auto cls : {"WorkerW", "Progman", "Shell_TrayWnd", "Shell_SecondaryTrayWnd", "DesktopSnowCanvas",
                    "DesktopSnowOverlay.main", "DesktopSnowDecorate.test", "DesktopSnowControl.main"})
    CHECK(!DesktopBodyClass(cls));
}

TEST(shaped_window_holes_and_remote_monitor_coordinates) {
  std::vector<MaskPart> mask;
  const RectI bands[] = {{0,0,60,20},{0,20,20,70}};
  AddDesktopMask(mask, {-198, -39, -140, 29}, {-200,-40,-140,30}, true, bands, 8.f);
  CHECK(mask.size() == 2);
  CHECK(InsideDesktopBody(mask,-180,-32));
  CHECK(!InsideDesktopBody(mask,-180,0));
  CHECK(InsideDesktopBody(mask,-181,0));
  CHECK(!InsideDesktopBody(mask,-199,-32)); // invisible resize margin
  CHECK(!InsideDesktopBody(mask,-140,-32));
  mask.clear();
  AddDesktopMask(mask, {-80,10,70,90}, {-80,10,70,90}, true, {}, 0);
  CHECK(mask.empty());
  AddDesktopMask(mask, {-80,10,70,90}, {-80,10,70,90}, false, {}, 8);
  CHECK(!InsideDesktopBody(mask,-80,10));
  CHECK(InsideDesktopBody(mask,-72,10));
  CHECK(!InsideDesktopBody(mask,0,9)); // preserve the ledge above the window
  CHECK(InsideDesktopBody(mask,0,10));
}
