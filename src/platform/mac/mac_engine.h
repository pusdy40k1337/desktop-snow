// macOS engine: portable simulation (core/) plus an AppKit overlay renderer.
// One Engine drives every screen; views ask it to draw their own slice.
#pragma once
#import <Cocoa/Cocoa.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/decor.h"
#include "core/pile.h"
#include "core/settings.h"
#include "core/ui_strings.h"

namespace snowmac {

enum class Tool : int { None, Tree, Bauble, Candy, Star, Snowman, Hat, Scarf };

struct ScreenGeom {
  NSRect frameCG{};    // top-left origin, points
  NSRect visibleCG{};  // work area without the Dock/menu bar
  NSRect frameCocoa{};
  double topOffset = 0;  // CG y of the screen top minus its own top margin
};

struct Flake {
  int screen = 0;
  float x = 0, y = 0, vx = 0, vy = 0;
  float r = 2.f, a = 0.8f, phase = 0.f;
};

// One decorated edge: a window top or the Dock band.
struct Surface {
  std::string key;
  int screen = 0;
  bool dock = false;
  double left = 0, right = 0, topY = 0;
  snow::PileModel pile;
  std::vector<float> visual;  // smoothed heights for drawing
  bool paused = false;
};

struct Ball {
  uint32_t id = 0;
  int surface = -1;
  float localX = 0, y = 0, radius = 6.f, mass = 0;
  bool held = false, falling = false;
  float vy = 0;
  uint32_t atopOf = 0;
  int stack = 0, tier = 0;
};

class Engine {
 public:
  Engine();

  void Load();
  void Save();
  void ApplySettings();  // sanitise, rebuild piles, persist

  snow::AppState state;
  bool decorate = false;
  Tool tool = Tool::None;
  int decorColor = 0;
  bool debug = false;

  // Screens are cached here and refreshed on tick/displays change.
  void RefreshScreens();
  int ScreenCount() const { return static_cast<int>(screens_.size()); }
  const ScreenGeom& Screen(int i) const { return screens_[i]; }

  void Tick(double now, double dt);
  void DrawScreen(int screen);

  bool WantsMouse(int screen, NSPoint local) const;
  bool MouseDown(int screen, NSPoint local);
  void MouseDragged(int screen, NSPoint local);
  void MouseUp(int screen, NSPoint local);

  void ToggleEnabled();
  void ToggleDecorate();
  void PauseHour();
  bool Paused() const;
  std::string StatusLine() const;

  void ClearAllDecor();
  void ClearSnowmen();
  void ClearSnowballs();
  snow::Lang Lang() const;

  // Screen recording permission (window snow needs it on modern macOS).
  bool WindowAccessGranted() const;
  void RequestWindowAccess();
  void OpenPrivacySettings();

  void SaveDecorSoon();

  std::unique_ptr<snow::StateStore> store;

 private:
  void RefreshSurfaces();
  void SpawnFlakes(double dt);
  void SimulateFlakes(double dt);
  void SimulatePiles(double dt);
  void SimulateBalls(double dt);
  void ConvertTower(Ball& base);
  int SurfaceAt(double gx, double gy, double* localX, double* height) const;
  int FindBall(uint32_t id) const;
  void DrawPile(const Surface& sf, const ScreenGeom& sc) const;
  void DrawFlakes(int screen, const ScreenGeom& sc) const;
  void DrawSnowman(const snow::SnowmanDecor& sm, double baseX, double baseY, double height) const;
  void DrawTree(const snow::TreeDecor& t, double cx, double baseY, double height) const;
  void DrawFree(const snow::FreeDecor& f, double cx, double cy) const;
  void DrawTrain(const ScreenGeom& sc) const;
  void DrawToolbar(const ScreenGeom& sc);
  void DrawHud(int screen, const ScreenGeom& sc) const;

  std::vector<ScreenGeom> screens_;
  std::map<int, bool> pauseByScreen_;
  std::map<uint32_t, double> hitT_;
  NSPoint mouseCG_{}, prevMouseCG_{};
  double mouseSpeed_ = 0;
  std::vector<Surface> surfaces_;
  std::vector<Flake> flakes_;
  std::vector<Ball> balls_;

  double time_ = 0;
  double nextTrain_ = 0;
  double trainT_ = -1;
  int trainScreen_ = 0;
  int trainDir_ = 1;
  float trainX_ = 0, trainGroundY_ = 0;
  double pauseUntil_ = 0;
  double nextFlakeRefill_ = 0;
  double lastSurfaces_ = -1;
  uint32_t nextBallId_ = 1;
  uint32_t towerPress_ = 0;
  NSPoint towerPressPt_{};
  bool towerPressMoved_ = false;

  // Toolbar hit areas in screen-local flipped coordinates (main screen).
  NSRect toolbarRect_{};
  NSRect toolbarDone_{};
  NSRect toolbarSwatch_[10]{};
  NSRect toolbarTool_[8]{};
  int toolbarDrag_ = 0;  // 0 none, 1 dragging the panel
  NSPoint toolbarDragLast_{};
  NSPoint toolbarDragPt_{};
};

Engine& E();
snow::Lang DetectLang();

}  // namespace snowmac
