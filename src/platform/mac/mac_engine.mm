// macOS engine: the portable simulation from src/core driven by AppKit.
#import "mac_engine.h"

#import <CoreGraphics/CoreGraphics.h>
#include <QuartzCore/QuartzCore.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <memory>
#include <unistd.h>

#include "core/knock.h"
#include "core/snowball.h"

using snow::Lang;
using snow::UiStr;

namespace snowmac {
namespace {

NSString* NS(const std::string& s) { return [NSString stringWithUTF8String:s.c_str()]; }

NSColor* Rgb(uint32_t rgb, CGFloat a = 1.0) {
  return [NSColor colorWithSRGBRed:((rgb >> 16) & 0xFF) / 255.0
                             green:((rgb >> 8) & 0xFF) / 255.0
                              blue:(rgb & 0xFF) / 255.0
                             alpha:a];
}

void FillRound(NSRect r, CGFloat radius, NSColor* color) {
  [color setFill];
  [[NSBezierPath bezierPathWithRoundedRect:r xRadius:radius yRadius:radius] fill];
}

std::filesystem::path StatePath() {
  NSArray* dirs = NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES);
  std::filesystem::path base = dirs.count ? [[dirs objectAtIndex:0] UTF8String] : "/tmp";
  return base / "DesktopSnow" / "state.json";
}

NSRect DictRect(CFDictionaryRef d) {
  CGRect r = CGRectZero;
  CGRectMakeWithDictionaryRepresentation(d, &r);
  return NSMakeRect(r.origin.x, r.origin.y, r.size.width, r.size.height);
}

bool RectCovers(NSRect a, NSRect b, CGFloat tol) {
  return a.origin.x <= b.origin.x + tol && a.origin.y <= b.origin.y + tol &&
         NSMaxX(a) >= NSMaxX(b) - tol && NSMaxY(a) >= NSMaxY(b) - tol;
}

}  // namespace

Lang DetectLang() {
  NSString* code = [[NSLocale preferredLanguages] firstObject];
  if ([code hasPrefix:@"ru"]) return Lang::Ru;
  if ([code hasPrefix:@"uk"]) return Lang::Uk;
  return Lang::En;
}

Engine& E() {
  static Engine e;
  return e;
}

Engine::Engine() {
  store = std::make_unique<snow::StateStore>(StatePath());
  Load();
  RefreshScreens();
}

void Engine::Load() {
  state = snow::AppState{};
  store->load(state);
  decorColor = state.settings.decorColor >= 0 ? state.settings.decorColor : 0;
  debug = state.settings.debugOverlay;
  RefreshScreens();
  RefreshSurfaces();
}

void Engine::Save() { store->save(state); }

void Engine::ApplySettings() {
  snow::Sanitize(state.settings);
  snow::Sanitize(state.decor);
  decorColor = state.settings.decorColor >= 0 ? state.settings.decorColor : 0;
  debug = state.settings.debugOverlay;
  RefreshSurfaces();
  Save();
}

void Engine::SaveDecorSoon() { Save(); }

void Engine::RefreshScreens() {
  screens_.clear();
  NSArray<NSScreen*>* list = [NSScreen screens];
  if (list.count == 0) return;
  const CGFloat mainH = list[0].frame.size.height;
  for (NSScreen* s in list) {
    ScreenGeom g;
    g.frameCocoa = s.frame;
    g.topOffset = mainH - NSMaxY(s.frame);
    g.frameCG = NSMakeRect(s.frame.origin.x, g.topOffset, s.frame.size.width, s.frame.size.height);
    NSRect v = s.visibleFrame;
    g.visibleCG = NSMakeRect(v.origin.x, mainH - NSMaxY(v), v.size.width, v.size.height);
    screens_.push_back(g);
  }
  // Balls belong to a surface index; drop them when the layout changes.
  balls_.clear();
  flakes_.clear();
  RefreshSurfaces();
}

namespace {
int ScreenForPoint(const std::vector<ScreenGeom>& screens, NSPoint p) {
  for (size_t i = 0; i < screens.size(); ++i)
    if (NSPointInRect(p, screens[i].frameCG)) return static_cast<int>(i);
  return 0;
}
}  // namespace

void Engine::RefreshSurfaces() {
  if (screens_.empty()) return;
  std::vector<NSRect> windowsByScreen[8];
  std::vector<Surface> next;

  CFArrayRef arr = CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,
                                              kCGNullWindowID);
  const pid_t self = getpid();
  std::map<std::string, std::pair<snow::PileModel, std::vector<float>>> old;
  for (auto& s : surfaces_) old[s.key] = {s.pile, s.visual};

  if (arr) {
    CFIndex n = CFArrayGetCount(arr);
    for (CFIndex i = 0; i < n; ++i) {
      CFDictionaryRef d = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(arr, i));
      CFNumberRef layerN = static_cast<CFNumberRef>(CFDictionaryGetValue(d, kCGWindowLayer));
      int layer = 1;
      if (layerN) CFNumberGetValue(layerN, kCFNumberIntType, &layer);
      if (layer != 0) continue;
      CFNumberRef pidN = static_cast<CFNumberRef>(CFDictionaryGetValue(d, kCGWindowOwnerPID));
      int pid = 0;
      if (pidN) CFNumberGetValue(pidN, kCFNumberIntType, &pid);
      if (pid == self) continue;
      NSRect b = DictRect(d);
      if (b.size.width < 80 || b.size.height < 50) continue;
      const int sc = ScreenForPoint(screens_, NSMakePoint(NSMidX(b), NSMidY(b)));
      NSRect scr = screens_[sc].frameCG;
      if (!NSIntersectsRect(b, scr)) continue;
      if (b.size.height > scr.size.height - 8 || b.size.width > scr.size.width - 8) {
        windowsByScreen[std::min(sc, 7)].push_back(b);
        continue;  // fullscreen / maximised: pauses the monitor, no drift
      }
      windowsByScreen[std::min(sc, 7)].push_back(b);
      CFNumberRef numN = static_cast<CFNumberRef>(CFDictionaryGetValue(d, kCGWindowNumber));
      int num = 0;
      if (numN) CFNumberGetValue(numN, kCFNumberIntType, &num);
      Surface sf;
      sf.key = "w" + std::to_string(num);
      sf.screen = sc;
      sf.dock = false;
      sf.left = std::max(b.origin.x, NSMinX(scr));
      sf.right = std::min(NSMaxX(b), NSMaxX(scr));
      sf.topY = b.origin.y;
      if (sf.right - sf.left < 60) continue;
      next.push_back(sf);
    }
    CFRelease(arr);
  }

  // Dock: the band between the screen frame and the work area (bottom Dock only).
  for (size_t i = 0; i < screens_.size(); ++i) {
    const auto& g = screens_[i];
    const CGFloat dockH = g.visibleCG.origin.y - g.frameCG.origin.y;
    const CGFloat sideInset = (g.visibleCG.origin.x - g.frameCG.origin.x) +
                              (NSMaxX(g.frameCG) - NSMaxX(g.visibleCG));
    if (state.settings.piles.onTaskbar && dockH >= 20 && sideInset < 4) {
      Surface sf;
      sf.key = "dock" + std::to_string(i);
      sf.screen = static_cast<int>(i);
      sf.dock = true;
      sf.left = g.visibleCG.origin.x;
      sf.right = NSMaxX(g.visibleCG);
      sf.topY = g.visibleCG.origin.y;
      next.push_back(sf);
    }
  }

  snow::PileParams pp;
  pp.columnStep = 3.f;
  for (auto& sf : next) {
    pp.maxHeight = sf.dock ? state.settings.piles.taskbarMaxHeight : state.settings.piles.maxHeight;
    pp.cornerRadius = sf.dock ? 0.f : std::max(0.f, state.settings.piles.cornerRadius);
    const float w = static_cast<float>(sf.right - sf.left);
    auto it = old.find(sf.key);
    if (it != old.end()) {
      sf.pile = it->second.first;
      sf.visual = it->second.second;
      sf.pile.setParams(pp);
      if (std::fabs(sf.pile.width() - w) > 1.f) sf.pile.resize(0, sf.pile.width(), 0, w);
    } else {
      sf.pile.reset(w, pp);
      sf.visual = sf.pile.heights();
    }
    if (sf.visual.size() != sf.pile.heights().size()) sf.visual = sf.pile.heights();
  }
  surfaces_ = std::move(next);

  // Pause decision per screen: fullscreen window or >= 90 % work-area coverage.
  for (auto& sf : surfaces_) sf.paused = false;
  for (size_t i = 0; i < screens_.size(); ++i) {
    bool full = false;
    for (NSRect b : windowsByScreen[std::min<int>(static_cast<int>(i), 7)])
      if (RectCovers(b, screens_[i].frameCG, 3)) full = true;
    const NSRect vis = screens_[i].visibleCG;
    int covered = 0, total = 0;
    for (int gy = 0; gy < 9; ++gy) {
      for (int gx = 0; gx < 16; ++gx) {
        const NSPoint p = NSMakePoint(vis.origin.x + vis.size.width * (gx + 0.5) / 16.0,
                                      vis.origin.y + vis.size.height * (gy + 0.5) / 9.0);
        ++total;
        for (NSRect b : windowsByScreen[std::min<int>(static_cast<int>(i), 7)])
          if (NSPointInRect(p, b)) {
            ++covered;
            break;
          }
      }
    }
    const bool mostlyCovered = total > 0 && covered * 100 >= total * 90;
    const bool paused = (state.settings.pauseFullscreen && full) ||
                        (state.settings.pauseMaximized && (full || mostlyCovered));
    for (auto& sf : surfaces_)
      if (sf.screen == static_cast<int>(i)) sf.paused = paused;
    pauseByScreen_[static_cast<int>(i)] = paused;
  }
}

bool Engine::Paused() const {
  if (!state.settings.enabled) return true;
  if (pauseUntil_ > time_) return true;
  return false;
}

std::string Engine::StatusLine() const {
  const Lang lg = Lang();
  if (!state.settings.enabled) return snow::UiTr(UiStr::StatusSnowOff, lg);
  if (pauseUntil_ > time_) return snow::UiTr(UiStr::StatusPausedHour, lg);
  return snow::UiTr(UiStr::StatusSnowing, lg);
}

void Engine::ToggleEnabled() {
  state.settings.enabled = !state.settings.enabled;
  Save();
}

void Engine::ToggleDecorate() {
  decorate = !decorate;
  if (!decorate) tool = Tool::None;
}

void Engine::PauseHour() {
  if (pauseUntil_ > time_) {
    pauseUntil_ = 0;
  } else {
    pauseUntil_ = time_ + 3600;
  }
}

void Engine::ClearAllDecor() {
  snow::ClearAllDecorations(state.decor);
  ClearSnowballs();
  Save();
}

void Engine::ClearSnowmen() {
  snow::ClearSnowmenOnly(state.decor);
  ClearSnowballs();
  Save();
}

void Engine::ClearSnowballs() {
  balls_.clear();
  towerPress_ = 0;
}

void Engine::Tick(double now, double dt) {
  time_ = now;
  dt = std::clamp(dt, 0.0, 0.1);
  if (screens_.empty()) RefreshScreens();
  if (lastSurfaces_ < 0 || now - lastSurfaces_ > 0.45) {
    RefreshSurfaces();
    lastSurfaces_ = now;
  }

  // Cursor in global top-left points (Quartz), from AppKit's bottom-left.
  NSPoint m = [NSEvent mouseLocation];
  const CGFloat mainH = screens_.empty() ? 0 : screens_[0].frameCocoa.size.height;
  NSPoint curCG = NSMakePoint(m.x, mainH - m.y);
  const double mdx = curCG.x - prevMouseCG_.x, mdy = curCG.y - prevMouseCG_.y;
  const double speed = std::sqrt(mdx * mdx + mdy * mdy) / std::max(dt, 1e-3);
  mouseCG_ = curCG;
  mouseSpeed_ = speed;

  if (!Paused()) {
    SpawnFlakes(dt);
    SimulateFlakes(dt);
    SimulatePiles(dt);
    SimulateBalls(dt);
  }

  // Sweep: slow strokes clear the drift softly, fast strokes throw debris.
  for (auto& sf : surfaces_) {
    if (sf.paused || !state.settings.piles.enabled) continue;
    const double lx = curCG.x - sf.left, plx = prevMouseCG_.x - sf.left;
    const bool inSpan = lx > -8 && lx < sf.right - sf.left + 8;
    const double h = sf.pile.heightAt(static_cast<float>(lx));
    const bool inBand = curCG.y > sf.topY - h - 14 && curCG.y < sf.topY + 5;
    if (inSpan && inBand && std::fabs(lx - plx) > 0.5) {
      std::vector<snow::PileDebris> debris;
      const float frac = std::min(0.9f, static_cast<float>(dt) * (speed > 900 ? 26.f : 9.f));
      sf.pile.removeRange(static_cast<float>(std::min(lx, plx) - 5), static_cast<float>(std::max(lx, plx) + 5), frac,
                          4.f, speed > 900 ? 8 : 0, debris);
    }
    snow::SmoothHeights(sf.visual, sf.pile.heights(), std::min(1.f, static_cast<float>(dt) * 22.f));
  }

  // Train: rides a decorated edge and knocks snowmen on its way.
  if (state.settings.extras.train && !Paused()) {
    if (trainT_ < 0 && now >= nextTrain_) {
      if (!screens_.empty()) {
        trainScreen_ = static_cast<int>(now) % static_cast<int>(screens_.size());
        const auto& g = screens_[trainScreen_];
        float ground = static_cast<float>(NSMaxY(g.visibleCG));
        for (auto& sf : surfaces_)
          if (sf.screen == trainScreen_ && sf.dock) ground = static_cast<float>(sf.topY);
        trainGroundY_ = ground;
        trainDir_ = (static_cast<int>(now) / 7) % 2 ? -1 : 1;
        trainX_ = static_cast<float>(trainDir_ > 0 ? NSMinX(g.frameCG) - 220 : NSMaxX(g.frameCG) + 220);
        trainT_ = 0;
        nextTrain_ = now + 55.0;
      }
    }
    if (trainT_ >= 0) {
      trainT_ += dt;
      trainX_ += static_cast<float>(trainDir_) * static_cast<float>(dt) * 260.f;
      const EVERY = 80.f;
      for (auto& sm : state.decor.snowmen) {
        if (!sm.free) continue;
        const auto& g = screens_[std::min(trainScreen_, static_cast<int>(screens_.size()) - 1)];
        const double bx = g.visibleCG.origin.x + sm.nx * g.visibleCG.size.width;
        if (hitT_.count(sm.id) == 0 && std::fabs(bx - trainX_) < 70) hitT_[sm.id] = trainT_;
      }
      const auto& g = screens_[std::min(trainScreen_, static_cast<int>(screens_.size()) - 1)];
      if ((trainDir_ > 0 && trainX_ > NSMaxX(g.frameCG) + 260) || (trainDir_ < 0 && trainX_ < NSMinX(g.frameCG) - 260))
        trainT_ = -1;
    }
  }

  prevMouseCG_ = curCG;
}

int Engine::SurfaceAt(double gx, double gy, double* localX, double* height) const {
  for (size_t i = 0; i < surfaces_.size(); ++i) {
    const auto& sf = surfaces_[i];
    if (sf.paused || !state.settings.piles.enabled) continue;
    if (gx < sf.left - 10 || gx > sf.right + 10) continue;
    const double lx = gx - sf.left;
    const double h = sf.pile.heightAt(static_cast<float>(lx));
    const double reach = snow::SnowballReach(static_cast<float>(h), 1.f);
    if (gy <= sf.topY + 5 && gy >= sf.topY - h - reach) {
      if (localX) *localX = lx;
      if (height) *height = h;
      return static_cast<int>(i);
    }
  }
  return -1;
}

int Engine::FindBall(uint32_t id) const {
  for (size_t i = 0; i < balls_.size(); ++i)
    if (balls_[i].id == id) return static_cast<int>(i);
  return -1;
}

bool Engine::WantsMouse(int screen, NSPoint local) const {
  if (decorate) return true;
  const auto& sc = screens_[screen];
  const NSPoint g = NSMakePoint(local.x + sc.frameCG.origin.x, local.y + sc.frameCG.origin.y);
  if (SurfaceAt(g.x, g.y, nullptr, nullptr) >= 0) return true;
  for (const auto& b : balls_) {
    const auto& sf = surfaces_[b.surface];
    const double bx = sf.left + b.localX, by = b.y;
    if ((g.x - bx) * (g.x - bx) + (g.y - by) * (g.y - by) < (b.radius + 6) * (b.radius + 6)) return true;
  }
  return false;
}

bool Engine::MouseDown(int screen, NSPoint local) {
  const auto& sc = screens_[screen];
  NSPoint g = NSMakePoint(local.x + sc.frameCG.origin.x, local.y + sc.frameCG.origin.y);

  if (decorate) {
    if (NSPointInRect(g, toolbarDone_)) {
      decorate = false;
      tool = Tool::None;
      return true;
    }
    for (int i = 0; i < 8; ++i)
      if (NSPointInRect(g, toolbarTool_[i])) {
        tool = static_cast<Tool>(i + 1);
        return true;
      }
    for (int i = 0; i < snow::kDecorColorCount; ++i)
      if (NSPointInRect(g, toolbarSwatch_[i])) {
        decorColor = i;
        state.settings.decorColor = i;
        Save();
        return true;
      }
    if (NSPointInRect(g, toolbarRect_)) return true;
    if (tool != Tool::None) {
      const auto& vis = sc.visibleCG;
      const float nx = static_cast<float>((g.x - vis.origin.x) / std::max(1.0, vis.size.width));
      const float ny = static_cast<float>((g.y - vis.origin.y) / std::max(1.0, vis.size.height));
      if (tool == Tool::Tree) {
        if (static_cast<int>(state.decor.trees.size()) < snow::kMaxTrees) {
          snow::TreeDecor t;
          t.id = state.decor.nextId++;
          t.monitor = "mac:" + std::to_string(screen);
          t.nx = std::clamp(nx, 0.05f, 0.95f);
          t.ny = std::clamp(ny, 0.08f, 0.98f);
          t.star = true;
          t.lights = true;
          state.decor.trees.push_back(t);
        }
      } else if (tool == Tool::Snowman) {
        if (static_cast<int>(state.decor.snowmen.size()) < snow::kMaxSnowmen) {
          snow::SnowmanDecor sm;
          sm.id = state.decor.nextId++;
          sm.free = true;
          sm.monitor = "mac:" + std::to_string(screen);
          sm.nx = std::clamp(nx, 0.04f, 0.96f);
          sm.ny = std::clamp(ny, 0.12f, 0.98f);
          sm.hat = 1;
          sm.hatColor = decorColor;
          sm.scarf = decorColor;
          state.decor.snowmen.push_back(sm);
        }
      } else {
        if (static_cast<int>(state.decor.free.size()) < snow::kMaxFreeDecor) {
          snow::FreeDecor f;
          f.id = state.decor.nextId++;
          f.monitor = "mac:" + std::to_string(screen);
          f.nx = std::clamp(nx, 0.03f, 0.97f);
          f.ny = std::clamp(ny, 0.05f, 0.95f);
          f.color = decorColor;
          switch (tool) {
            case Tool::Bauble: f.kind = snow::FreeKind::Bauble; break;
            case Tool::Candy: f.kind = snow::FreeKind::CandyCane; break;
            case Tool::Star: f.kind = snow::FreeKind::Star; break;
            case Tool::Hat: f.kind = snow::FreeKind::Hat; break;
            default: f.kind = snow::FreeKind::Scarf; break;
          }
          state.decor.free.push_back(f);
        }
      }
      Save();
      return true;
    }
  }

  // A notification menu or another app's window on top keeps its click.
  if (Paused()) return false;

  // Click on a resting ball: a stacked tower converts into a snowman.
  for (size_t i = 0; i < balls_.size(); ++i) {
    auto& b = balls_[i];
    const auto& sf = surfaces_[b.surface];
    const double bx = sf.left + b.localX;
    if ((g.x - bx) * (g.x - bx) + (g.y - b.y) * (g.y - b.y) <= (b.radius + 4) * (b.radius + 4)) {
      uint32_t rootId = b.id;
      for (int guard = 0; guard < 8; ++guard) {
        int root = FindBall(rootId);
        if (root < 0 || balls_[root].atopOf == 0) break;
        rootId = balls_[root].atopOf;
      }
      const int root = FindBall(rootId);
      if (root >= 0 && balls_[root].stack >= 1) {
        towerPress_ = rootId;
        towerPressPt_ = g;
        towerPressMoved_ = false;
        return true;
      }
      b.held = true;
      b.falling = false;
      return true;
    }
  }

  double lx = 0, h = 0;
  const int si = SurfaceAt(g.x, g.y, &lx, &h);
  if (si < 0) return false;

  Ball b;
  b.id = nextBallId_++;
  b.surface = si;
  b.localX = static_cast<float>(lx);
  b.radius = 8.f;
  b.held = true;
  b.y = static_cast<float>(std::min<double>(g.y, surfaces_[si].topY - b.radius));
  balls_.push_back(b);
  return true;
}

void Engine::MouseDragged(int screen, NSPoint local) {
  const auto& sc = screens_[screen];
  NSPoint g = NSMakePoint(local.x + sc.frameCG.origin.x, local.y + sc.frameCG.origin.y);
  if (towerPress_ != 0) {
    const float dx = static_cast<float>(g.x - towerPressPt_.x), dy = static_cast<float>(g.y - towerPressPt_.y);
    if (dx * dx + dy * dy > 16.f) towerPressMoved_ = true;
  }
  for (auto& b : balls_) {
    if (!b.held) continue;
    auto& sf = surfaces_[b.surface];
    const double lx = g.x - sf.left;
    b.localX = static_cast<float>(std::clamp(lx, 6.0, sf.right - sf.left - 6.0));
    b.y = static_cast<float>(std::min<double>(g.y, sf.topY - b.radius));
    // Rolling over the drift scoops snow into the ball.
    const double h = sf.pile.heightAt(static_cast<float>(b.localX));
    if (g.y >= sf.topY - h - 8 && g.y <= sf.topY + 4) {
      const float carved = sf.pile.carveRange(static_cast<float>(b.localX - b.radius * 0.6),
                                              static_cast<float>(b.localX + b.radius * 0.6));
      b.mass += carved;
      b.radius = std::min(34.f, std::sqrt(b.radius * b.radius + carved * 0.45f));
      b.y = static_cast<float>(std::min<double>(g.y, sf.topY - b.radius));
    }
  }
}

void Engine::MouseUp(int screen, NSPoint local) {
  const auto& sc = screens_[screen];
  NSPoint g = NSMakePoint(local.x + sc.frameCG.origin.x, local.y + sc.frameCG.origin.y);
  if (towerPress_ != 0) {
    const int root = FindBall(towerPress_);
    const float dx = static_cast<float>(g.x - towerPressPt_.x), dy = static_cast<float>(g.y - towerPressPt_.y);
    if (root >= 0 && !towerPressMoved_ && dx * dx + dy * dy < 20.f) ConvertTower(balls_[root]);
    towerPress_ = 0;
    return;
  }
  for (auto& b : balls_) {
    if (!b.held) continue;
    b.held = false;
    auto& sf = surfaces_[b.surface];
    uint32_t host = 0;
    for (auto& o : balls_) {
      if (&o == &b || o.held || o.atopOf != 0 || o.stack >= 2) continue;
      const auto& osf = surfaces_[o.surface];
      if (o.surface != b.surface) continue;
      const double ox = osf.left + o.localX;
      const double bx = sf.left + b.localX;
      if (std::fabs(ox - bx) < o.radius * 0.85 && g.y < o.y + o.radius * 0.2 && b.radius <= o.radius) {
        host = o.id;
        break;
      }
    }
    if (host != 0) {
      int hi = FindBall(host);
      b.atopOf = host;
      b.tier = balls_[hi].stack + 1;
      b.localX = balls_[hi].localX;
      b.y = balls_[hi].y - balls_[hi].radius - b.radius * 0.8f;
      ++balls_[hi].stack;
      if (balls_[hi].stack >= 2) ConvertTower(balls_[hi]);
    } else {
      b.falling = true;
      b.vy = 0;
    }
  }
}

void Engine::ConvertTower(Ball& base) {
  const int si = base.surface;
  if (si < 0 || si >= static_cast<int>(surfaces_.size())) return;
  const auto& sf = surfaces_[si];
  float mid = 0, top = 0;
  uint32_t midId = 0, topId = 0;
  for (const auto& b : balls_) {
    if (b.atopOf != base.id) continue;
    if (b.tier == 1) {
      mid = b.radius;
      midId = b.id;
    } else if (b.tier == 2) {
      top = b.radius;
      topId = b.id;
    }
  }
  const int layers = topId ? 3 : 2;
  const float H = std::max(20.f, 5.f * base.radius);
  const auto& g = screens_[sf.screen];
  snow::SnowmanDecor sm = snow::MakeSnowmanFromBalls(state.decor.nextId++, H / 92.f,
                                                     static_cast<float>((sf.left + base.localX - g.visibleCG.origin.x) /
                                                                        std::max(1.0, g.visibleCG.size.width)),
                                                     base.radius / H, layers == 3 ? mid / H : 0.f,
                                                     (layers == 3 ? top : mid) / H, layers, decorColor, decorColor);
  sm.free = true;
  sm.monitor = "mac:" + std::to_string(sf.screen);
  sm.ny = static_cast<float>((sf.topY - g.visibleCG.origin.y) / std::max(1.0, g.visibleCG.size.height));
  state.decor.snowmen.push_back(sm);

  const uint32_t ids[3] = {base.id, midId, topId};
  balls_.erase(std::remove_if(balls_.begin(), balls_.end(),
                              [&](const Ball& b) { return b.id == ids[0] || b.id == ids[1] || b.id == ids[2]; }),
               balls_.end());
  Save();
}

void Engine::SpawnFlakes(double dt) {
  const int targetBase = static_cast<int>(state.settings.snow.density * 1.7f * (state.settings.intensity / 100.f));
  for (size_t i = 0; i < screens_.size(); ++i) {
    const auto& g = screens_[i];
    int have = 0;
    for (const auto& f : flakes_) have += f.screen == static_cast<int>(i);
    const int target = std::clamp(static_cast<int>(targetBase * (g.frameCG.size.width * g.frameCG.size.height) / (1440.0 * 900.0)),
                                  12, 520);
    if (have >= target) continue;
    const int add = std::min(target - have, 6);
    for (int k = 0; k < add; ++k) {
      Flake f;
      f.screen = static_cast<int>(i);
      f.x = static_cast<float>(g.frameCG.origin.x + (rand() % 10000) / 10000.0 * g.frameCG.size.width);
      f.y = static_cast<float>(g.frameCG.origin.y - 10 - (rand() % 100));
      f.r = state.settings.snow.flakeMin + (rand() % 1000) / 1000.f * (state.settings.snow.flakeMax - state.settings.snow.flakeMin);
      f.a = 0.45f + (rand() % 1000) / 1000.f * 0.5f;
      f.vy = 30.f + state.settings.snow.fallSpeed * (0.7f + (rand() % 1000) / 1000.f * 0.6f) / 60.f;
      f.vx = state.settings.snow.windSpeed * 4.f;
      f.phase = (rand() % 628) / 100.f;
      flakes_.push_back(f);
    }
  }
}

void Engine::SimulateFlakes(double dt) {
  const float breeze = state.settings.breezePercent / 100.f;
  const float mdx = static_cast<float>(mouseCG_.x - prevMouseCG_.x);
  const float mdy = static_cast<float>(mouseCG_.y - prevMouseCG_.y);
  for (auto& f : flakes_) {
    f.phase += static_cast<float>(dt) * 1.7f;
    f.vx += (state.settings.snow.windSpeed * 5.f + std::sin(f.phase) * state.settings.snow.sway * 0.9f) * static_cast<float>(dt);
    if (breeze > 0.001f) {
      const float dx = f.x - static_cast<float>(mouseCG_.x), dy = f.y - static_cast<float>(mouseCG_.y);
      const float d2 = dx * dx + dy * dy;
      const float R = 120.f;
      if (d2 < R * R) {
        const float d = std::sqrt(d2) + 0.001f;
        const float falloff = 1.f - d / R;
        const float push = falloff * falloff * 260.f * breeze;
        f.vx += (dx / d) * push * static_cast<float>(dt) + mdx * 0.6f * falloff;
        f.vy += (dy / d) * push * static_cast<float>(dt) + mdy * 0.45f * falloff;
      }
    }
    f.vx = std::clamp(f.vx, -260.f, 260.f);
    f.vy = std::clamp(f.vy, -60.f, 420.f);
    f.x += f.vx * static_cast<float>(dt);
    f.y += f.vy * static_cast<float>(dt);
    const auto& g = screens_[std::min<int>(f.screen, static_cast<int>(screens_.size()) - 1)];
    const int si = f.screen;
    bool landed = false;
    for (const auto& sf : surfaces_) {
      if (sf.screen != si || sf.paused) continue;
      if (f.x >= sf.left && f.x <= sf.right) {
        const float h = sf.pile.heightAt(static_cast<float>(f.x - sf.left));
        if (f.y > sf.topY - h) {
          if (state.settings.piles.enabled) sf.pile.deposit(static_cast<float>(f.x - sf.left), f.r * 0.05f * state.settings.piles.growth);
          landed = true;
          break;
        }
      }
    }
    if (landed || f.y > NSMaxY(g.frameCG) + 20 || f.x < NSMinX(g.frameCG) - 40 || f.x > NSMaxX(g.frameCG) + 40) {
      f.y = static_cast<float>(NSMinX(g.frameCG) - 20);
      f.x = static_cast<float>(g.frameCG.origin.x + (rand() % 10000) / 10000.0 * g.frameCG.size.width);
      f.vx = state.settings.snow.windSpeed * 4.f;
      f.vy = 30.f + state.settings.snow.fallSpeed * 0.8f / 60.f;
    }
  }
}

void Engine::SimulatePiles(double dt) {
  for (auto& sf : surfaces_) {
    if (!sf.paused && state.settings.piles.enabled) {
      // Ambient settling: drifting snow slowly piles up along the edge.
      const float per = state.settings.piles.growth * static_cast<float>(dt) * 1.2f;
      sf.pile.deposit(static_cast<float>((rand() % 10000) / 10000.0) * sf.pile.width(), per);
    }
    snow::SmoothHeights(sf.visual, sf.pile.heights(), std::min(1.f, static_cast<float>(dt) * 22.f));
  }
}

void Engine::SimulateBalls(double dt) {
  for (auto& b : balls_) {
    if (b.held) continue;
    auto& sf = surfaces_[std::min<int>(b.surface, static_cast<int>(surfaces_.size()) - 1)];
    if (b.falling) {
      b.vy += 1500.f * static_cast<float>(dt);
      b.y += b.vy * static_cast<float>(dt);
      const float floorY = static_cast<float>(sf.topY - b.radius);
      if (b.y >= floorY) {
        b.y = floorY;
        b.falling = false;
        b.vy = 0;
      }
    } else if (b.atopOf == 0) {
      b.y = static_cast<float>(sf.topY - b.radius);
    }
  }
}


// ---------------------------------------------------------------------------
// Drawing (AppKit; flipped view coordinates: y grows downwards)
// ---------------------------------------------------------------------------

snow::Lang Engine::Lang() const {
  const std::string& l = state.settings.language;
  if (l == "ru") return snow::Lang::Ru;
  if (l == "uk") return snow::Lang::Uk;
  if (l == "en") return snow::Lang::En;
  return DetectLang();
}

bool Engine::WindowAccessGranted() const { return CGPreflightScreenCaptureAccess() != 0; }

void Engine::RequestWindowAccess() {
  if (!CGPreflightScreenCaptureAccess()) CGRequestScreenCaptureAccess();
}

void Engine::OpenPrivacySettings() {
  NSURL* url = [NSURL URLWithString:@"x-apple.systempreferences:com.apple.preference.security?Privacy_ScreenCapture"];
  [[NSWorkspace sharedWorkspace] openURL:url];
}

void Engine::DrawScreen(int screen) {
  if (screen < 0 || screen >= static_cast<int>(screens_.size())) return;
  const auto& sc = screens_[screen];
  for (const auto& sf : surfaces_)
    if (sf.screen == screen && !sf.paused) DrawPile(sf, sc);
  DrawFlakes(screen, sc);

  for (const auto& b : balls_) {
    const auto& sf = surfaces_[std::min<int>(b.surface, static_cast<int>(surfaces_.size()) - 1)];
    if (sf.screen != screen) continue;
    const double x = sf.left + b.localX - sc.frameCG.origin.x;
    const double y = b.y - sc.frameCG.origin.y;
    [Rgb(0xF7FAFF, 0.97) setFill];
    [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(x - b.radius, y - b.radius, b.radius * 2, b.radius * 2)] fill];
    [Rgb(0x9FB6D8, 0.75) setStroke];
    NSBezierPath* ring = [NSBezierPath bezierPathWithOvalInRect:NSMakeRect(x - b.radius, y - b.radius, b.radius * 2, b.radius * 2)];
    ring.lineWidth = 1;
    [ring stroke];
    [Rgb(0xFFFFFF, 0.5) setFill];
    [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(x - b.radius * 0.55, y - b.radius * 0.6, b.radius * 0.5, b.radius * 0.45)] fill];
  }

  for (const auto& t : state.decor.trees) {
    if (t.monitor != "mac:" + std::to_string(screen)) continue;
    const auto& g = screens_[screen];
    const double gx = g.visibleCG.origin.x + t.nx * g.visibleCG.size.width;
    const double gy = g.visibleCG.origin.y + t.ny * g.visibleCG.size.height;
    DrawTree(t, gx - sc.frameCG.origin.x, gy - sc.frameCG.origin.y, 130.0 * t.scale);
  }
  for (const auto& f : state.decor.free) {
    if (f.monitor != "mac:" + std::to_string(screen)) continue;
    const auto& g = screens_[screen];
    const double gx = g.visibleCG.origin.x + f.nx * g.visibleCG.size.width;
    const double gy = g.visibleCG.origin.y + f.ny * g.visibleCG.size.height;
    DrawFree(f, gx - sc.frameCG.origin.x, gy - sc.frameCG.origin.y);
  }
  for (const auto& sm : state.decor.snowmen) {
    if (!sm.free || sm.monitor != "mac:" + std::to_string(screen)) continue;
    const auto& g = screens_[screen];
    const double gx = g.visibleCG.origin.x + sm.nx * g.visibleCG.size.width;
    const double gy = g.visibleCG.origin.y + sm.ny * g.visibleCG.size.height;
    const auto hit = hitT_.find(sm.id);
    const double ht = (hit == hitT_.end()) ? -1 : hit->second;
    const double localBaseY = gy - sc.frameCG.origin.y;
    const double localX = gx - sc.frameCG.origin.x;
    if (ht >= 0 && time_ - ht < 2.4) {
      const float h = 92.f * sm.scale;
      const snow::SnowmanParts pr = snow::SnowmanProportions(sm);
      const double t = time_ - ht;
      for (int i = 0; i < 3; ++i) {
        const snow::KnockPart part = i == 0 ? snow::KnockPart::Bottom
                                            : (i == 1 ? snow::KnockPart::Middle : snow::KnockPart::Top);
        const float r = i == 0 ? pr.rb : (i == 1 ? pr.rm : pr.rh);
        if (r <= 0.002f) continue;
        const snow::PartPose pose = snow::KnockPartAt(t, 1, static_cast<uint32_t>(sm.id), part, static_cast<float>(h));
        const double cy = localBaseY + (i == 0 ? pr.cbY : (i == 1 ? pr.cmY : pr.chY)) * h + pose.dy;
        [Rgb(0xF7FAFF, 0.97) setFill];
        [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(localX + pose.dx - r * h, cy - r * h, r * h * 2, r * h * 2)] fill];
      }
      const snow::PartPose hat = snow::KnockPartAt(t, 1, static_cast<uint32_t>(sm.id), snow::KnockPart::Hat,
                                                   static_cast<float>(h));
      [Rgb(0x25252D) setFill];
      const double hx = localX + 0.09 * h + hat.dx, hy = localBaseY + pr.chY * h + hat.dy;
      [[NSBezierPath bezierPathWithRect:NSMakeRect(hx - 0.063 * h, hy - 0.995 * h, 0.126 * h, 0.129 * h)] fill];
    } else {
      DrawSnowman(sm, localX, localBaseY, 92.0 * sm.scale);
    }
  }

  if (trainT_ >= 0 && trainScreen_ == screen) DrawTrain(sc);
  if (decorate && screen == 0) DrawToolbar(sc);
  if (screen == 0) DrawHud(screen, sc);
}

void Engine::DrawPile(const Surface& sf, const ScreenGeom& sc) const {
  if (sf.visual.empty()) return;
  const double ox = sf.left - sc.frameCG.origin.x;
  const double baseY = sf.topY - sc.frameCG.origin.y;
  NSBezierPath* p = [NSBezierPath bezierPath];
  [p moveToPoint:NSMakePoint(ox, baseY)];
  for (int i = 0; i < static_cast<int>(sf.visual.size()); ++i) {
    const double x = ox + (i + 0.5) * sf.pile.step();
    const double y = baseY - sf.visual[i];
    [p lineToPoint:NSMakePoint(x, y)];
  }
  [p lineToPoint:NSMakePoint(ox + sf.pile.width(), baseY)];
  [p closePath];
  [Rgb(0xFAFCFF, 0.96) setFill];
  [p fill];
  [Rgb(0xB8CBE6, 0.55) setStroke];
  p.lineWidth = 0.8;
  [p stroke];
}

void Engine::DrawFlakes(int screen, const ScreenGeom& sc) const {
  for (const auto& f : flakes_) {
    if (f.screen != screen) continue;
    const double x = f.x - sc.frameCG.origin.x, y = f.y - sc.frameCG.origin.y;
    [Rgb(0xFFFFFF, f.a) setFill];
    [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(x - f.r * 0.5, y - f.r * 0.5, f.r, f.r)] fill];
  }
}

void Engine::DrawSnowman(const snow::SnowmanDecor& sm, double baseX, double baseY, double height) const {
  if (height < 8) return;
  const snow::SnowmanParts pr = snow::SnowmanProportions(sm);
  auto ball = [&](double cy, double r) {
    if (r <= 0.002) return;
    const NSRect rect = NSMakeRect(baseX - r * height, baseY + cy * height - r * height, r * height * 2, r * height * 2);
    NSGradient* grad = [[NSGradient alloc] initWithStartingColor:Rgb(0xFFFFFF) endingColor:Rgb(0xE4EEFB)];
    [grad drawInBezierPath:[NSBezierPath bezierPathWithOvalInRect:rect] relativeCenterPosition:NSMakePoint(-0.25, -0.35)];
    [Rgb(0x93A9C9, 0.85) setStroke];
    NSBezierPath* ring = [NSBezierPath bezierPathWithOvalInRect:rect];
    ring.lineWidth = 1;
    [ring stroke];
  };
  ball(pr.cbY, pr.rb);
  if (pr.layers == 3) ball(pr.cmY, pr.rm);
  ball(pr.chY, pr.rh);

  const uint32_t hatRgb = snow::DecorColorRgb(std::clamp(sm.hatColor, 0, snow::kDecorColorCount - 1));
  const uint32_t scarfRgb = snow::DecorColorRgb(std::clamp(sm.scarf, 0, snow::kDecorColorCount - 1));
  const double h = height;
  const double topY = baseY + pr.chY * h;
  const double neckY = baseY + (pr.chY + pr.rh) * h;
  [Rgb(scarfRgb) setFill];
  [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(baseX - 0.115 * h, neckY - 0.026 * h, 0.23 * h, 0.05 * h)
                                    xRadius:0.02 * h
                                    yRadius:0.02 * h] fill];
  [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(baseX + 0.03 * h, neckY, 0.055 * h, 0.15 * h)
                                    xRadius:0.012 * h
                                    yRadius:0.012 * h] fill];

  [Rgb(0x24242C) setFill];
  for (int side = -1; side <= 1; side += 2) {
    const double ex = baseX + 0.04 * h * side;
    [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(ex - 0.012 * h, topY - 0.016 * h, 0.024 * h, 0.022 * h)] fill];
  }
  for (int i = 0; i < 5; ++i) {
    const double u = (i - 2) / 2.0;
    const double px = baseX + 0.0225 * h * (i - 2);
    const double py = topY + 0.044 * h + 0.013 * h * (1 - u * u);
    [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(px - 0.0075 * h, py - 0.006 * h, 0.015 * h, 0.012 * h)] fill];
  }
  [Rgb(0xF28A25) setFill];
  {
    NSBezierPath* carrot = [NSBezierPath bezierPath];
    const double nx = baseX + 0.005 * h, ny = topY + 0.006 * h;
    [carrot moveToPoint:NSMakePoint(nx, ny)];
    [carrot lineToPoint:NSMakePoint(nx + 0.09 * h, ny + 0.012 * h)];
    [carrot lineToPoint:NSMakePoint(nx, ny + 0.028 * h)];
    [carrot closePath];
    [carrot fill];
  }
  [Rgb(0x24242C) setFill];
  const double bodyCy = baseY + (pr.layers == 3 ? pr.cmY : pr.cbY) * h;
  for (int i = -1; i <= 1; ++i) {
    const double by = bodyCy + 0.047 * h * i;
    [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(baseX - 0.0155 * h, by - 0.0155 * h, 0.031 * h, 0.031 * h)] fill];
  }
  [Rgb(0x6A4426) setStroke];
  NSBezierPath* arms = [NSBezierPath bezierPath];
  arms.lineWidth = std::max(1.0, 0.014 * h);
  [arms moveToPoint:NSMakePoint(baseX - 0.135 * h, bodyCy - 0.005 * h)];
  [arms lineToPoint:NSMakePoint(baseX - 0.25 * h, bodyCy - 0.08 * h)];
  [arms moveToPoint:NSMakePoint(baseX + 0.135 * h, bodyCy - 0.005 * h)];
  [arms lineToPoint:NSMakePoint(baseX + 0.25 * h, bodyCy - 0.12 * h)];
  [arms stroke];
  if (sm.hat != 0) {
    [Rgb(0x2F2F38) setFill];
    [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(baseX - 0.108 * h, topY - 0.115 * h, 0.216 * h, 0.034 * h)] fill];
    [Rgb(0x25252D) setFill];
    [[NSBezierPath bezierPathWithRect:NSMakeRect(baseX - 0.063 * h, topY - 0.248 * h, 0.126 * h, 0.129 * h)] fill];
    [Rgb(hatRgb) setFill];
    [[NSBezierPath bezierPathWithRect:NSMakeRect(baseX - 0.063 * h, topY - 0.149 * h, 0.126 * h, 0.024 * h)] fill];
  }
}

void Engine::DrawTree(const snow::TreeDecor& t, double cx, double baseY, double height) const {
  (void)t;
  const double w = height * 0.62;
  [Rgb(0x5A3A22) setFill];
  [[NSBezierPath bezierPathWithRect:NSMakeRect(cx - w * 0.07, baseY - height * 0.22, w * 0.14, height * 0.22)] fill];
  for (int layer = 0; layer < 3; ++layer) {
    const double top = baseY - height + height * 0.18 * layer;
    const double bottom = baseY - height * 0.18 - height * 0.20 * layer;
    const double half = w * (0.28 + 0.12 * layer);
    NSBezierPath* tri = [NSBezierPath bezierPath];
    [tri moveToPoint:NSMakePoint(cx, top)];
    [tri lineToPoint:NSMakePoint(cx - half, bottom)];
    [tri lineToPoint:NSMakePoint(cx + half, bottom)];
    [tri closePath];
    [Rgb(layer % 2 ? 0x14563A : 0x186B47) setFill];
    [tri fill];
  }
  [Rgb(0xF3C64B) setFill];
  NSBezierPath* star = [NSBezierPath bezierPath];
  for (int i = 0; i < 10; ++i) {
    const double rr = (i % 2 == 0) ? height * 0.055 : height * 0.022;
    const double a = -M_PI / 2 + i * M_PI / 5;
    const NSPoint pt = NSMakePoint(cx + rr * cos(a), baseY - height + height * 0.04 + rr * sin(a));
    if (i == 0) [star moveToPoint:pt];
    else [star lineToPoint:pt];
  }
  [star closePath];
  [star fill];
  for (int i = 0; i < 6; ++i) {
    const double bx = cx + (((i * 37) % 100) / 100.0 - 0.5) * w * 0.7;
    const double by = baseY - height * 0.25 - ((i * 23) % 100) / 100.0 * height * 0.55;
    [Rgb(snow::DecorColorRgb(i + 1), 0.95) setFill];
    [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(bx - height * 0.018, by - height * 0.018, height * 0.036,
                                                       height * 0.036)] fill];
  }
}

void Engine::DrawFree(const snow::FreeDecor& f, double cx, double cy) const {
  const uint32_t rgb = snow::DecorColorRgb(f.color);
  const double s = 16.0 * f.scale;
  switch (f.kind) {
    case snow::FreeKind::Bauble:
      [Rgb(rgb) setFill];
      [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(cx - s, cy - s, s * 2, s * 2)] fill];
      [Rgb(0xFFFFFF, 0.5) setFill];
      [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(cx - s * 0.5, cy - s * 0.6, s * 0.5, s * 0.4)] fill];
      break;
    case snow::FreeKind::CandyCane: {
      [Rgb(0xF4F4F4) setStroke];
      NSBezierPath* p = [NSBezierPath bezierPath];
      p.lineWidth = s * 0.35;
      [p moveToPoint:NSMakePoint(cx, cy + s)];
      [p lineToPoint:NSMakePoint(cx, cy - s * 0.4)];
      [p appendBezierPathWithArcWithCenter:NSMakePoint(cx + s * 0.4, cy - s * 0.4) radius:s * 0.4 startAngle:180 endAngle:0];
      [p stroke];
      break;
    }
    case snow::FreeKind::Star: {
      [Rgb(0xF3C64B) setFill];
      NSBezierPath* st = [NSBezierPath bezierPath];
      for (int i = 0; i < 10; ++i) {
        const double rr = (i % 2 == 0) ? s : s * 0.42;
        const double a = -M_PI / 2 + i * M_PI / 5;
        const NSPoint pt = NSMakePoint(cx + rr * cos(a), cy + rr * sin(a));
        if (i == 0) [st moveToPoint:pt];
        else [st lineToPoint:pt];
      }
      [st closePath];
      [st fill];
      break;
    }
    case snow::FreeKind::Hat:
      [Rgb(0x25252D) setFill];
      [[NSBezierPath bezierPathWithRect:NSMakeRect(cx - s * 0.7, cy - s, s * 1.4, s * 1.4)] fill];
      [Rgb(rgb) setFill];
      [[NSBezierPath bezierPathWithRect:NSMakeRect(cx - s * 0.7, cy - s * 0.1, s * 1.4, s * 0.3)] fill];
      break;
    case snow::FreeKind::Scarf:
      [Rgb(rgb) setFill];
      [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(cx - s, cy - s * 0.4, s * 2, s * 0.7) xRadius:s * 0.2 yRadius:s * 0.2]
          fill];
      break;
  }
}

void Engine::DrawTrain(const ScreenGeom& sc) const {
  const double x = trainX_ - sc.frameCG.origin.x;
  const double y = trainGroundY_ - sc.frameCG.origin.y;
  const int dir = trainDir_;
  [Rgb(0x9A2E2E) setFill];
  [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(dir > 0 ? x - 70 : x + 10, y - 46, 60, 40) xRadius:6 yRadius:6] fill];
  [Rgb(0x2E2E36) setFill];
  [[NSBezierPath bezierPathWithRect:NSMakeRect(dir > 0 ? x - 60 : x + 20, y - 62, 18, 18)] fill];
  [Rgb(0xE8C24A) setFill];
  [[NSBezierPath bezierPathWithRect:NSMakeRect(dir > 0 ? x - 66 : x + 16, y - 34, 52, 6)] fill];
  for (int i = 1; i <= 3; ++i) {
    const double ox = dir > 0 ? x + 8 + (i - 1) * 74 : x - 8 - (i - 1) * 74;
    const double wx = dir > 0 ? ox : ox - 64;
    [Rgb(0x2F5E3A) setFill];
    [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(wx, y - 40, 64, 34) xRadius:5 yRadius:5] fill];
    [Rgb(0xD8323C) setFill];
    [[NSBezierPath bezierPathWithRect:NSMakeRect(wx + 10, y - 52, 16, 14)] fill];
    [Rgb(0x3C7BD8) setFill];
    [[NSBezierPath bezierPathWithRect:NSMakeRect(wx + 34, y - 50, 14, 12)] fill];
    [Rgb(0xE8C24A) setFill];
    [[NSBezierPath bezierPathWithRect:NSMakeRect(wx + 40, y - 56, 14, 14)] fill];
  }
  [Rgb(0x1E1E24) setFill];
  for (int i = 0; i < 8; ++i) {
    const double wx = dir > 0 ? x - 60 + i * 30 : x + 44 - i * 30;
    [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(wx, y - 10, 12, 12)] fill];
  }
}

void Engine::DrawToolbar(const ScreenGeom& sc) {
  const double w = 600, h = 108;
  double gx = state.settings.paletteLeft >= 0 ? state.settings.paletteLeft : NSMidX(sc.visibleCG) - w / 2;
  double gy = state.settings.paletteTop >= 0 ? state.settings.paletteTop : sc.visibleCG.origin.y + 12;
  gx = std::clamp(gx, sc.visibleCG.origin.x + 8.0, NSMaxX(sc.visibleCG) - w - 8.0);
  gy = std::clamp(gy, sc.visibleCG.origin.y + 8.0, NSMaxY(sc.visibleCG) - h - 8.0);
  toolbarRect_ = NSMakeRect(gx, gy, w, h);
  const NSRect r = NSMakeRect(gx - sc.frameCG.origin.x, gy - sc.frameCG.origin.y, w, h);

  FillRound(NSMakeRect(r.origin.x + 2, r.origin.y + 4, r.size.width, r.size.height), 16,
            [NSColor colorWithWhite:0 alpha:0.18]);
  FillRound(r, 16, [NSColor colorWithWhite:0.09 alpha:0.92]);
  [Rgb(0xFFFFFF, 0.10) setStroke];
  NSBezierPath* border = [NSBezierPath bezierPathWithRoundedRect:r xRadius:16 yRadius:16];
  border.lineWidth = 1;
  [border stroke];

  for (int i = 0; i < 8; ++i) {
    const NSRect cell = NSMakeRect(r.origin.x + 14 + i * 54, r.origin.y + 12, 46, 46);
    toolbarTool_[i] = NSMakeRect(cell.origin.x + sc.frameCG.origin.x, cell.origin.y + sc.frameCG.origin.y, 46, 46);
    const bool active = (i < 7 && static_cast<int>(tool) == i + 1);
    FillRound(cell, 10, active ? Rgb(0x3C7BD8, 0.95) : [NSColor colorWithWhite:1 alpha:0.08]);
    [Rgb(0xEAF2FF, 0.9) setStroke];
    NSBezierPath* glyph = [NSBezierPath bezierPath];
    glyph.lineWidth = 1.6;
    const double cx = NSMidX(cell), cy = NSMidY(cell);
    if (i == 0) {
      [glyph moveToPoint:NSMakePoint(cx, cy - 12)];
      [glyph lineToPoint:NSMakePoint(cx - 9, cy + 10)];
      [glyph lineToPoint:NSMakePoint(cx + 9, cy + 10)];
      [glyph closePath];
    } else if (i == 1) {
      glyph = [NSBezierPath bezierPathWithOvalInRect:NSMakeRect(cx - 9, cy - 9, 18, 18)];
    } else if (i == 2) {
      [glyph moveToPoint:NSMakePoint(cx, cy + 10)];
      [glyph lineToPoint:NSMakePoint(cx, cy - 2)];
      [glyph appendBezierPathWithArcWithCenter:NSMakePoint(cx + 4, cy - 2) radius:4 startAngle:180 endAngle:0];
    } else if (i == 3) {
      for (int k = 0; k < 10; ++k) {
        const double rr = k % 2 ? 4 : 10;
        const double a = -M_PI / 2 + k * M_PI / 5;
        const NSPoint pt = NSMakePoint(cx + rr * cos(a), cy + rr * sin(a));
        if (k == 0) [glyph moveToPoint:pt];
        else [glyph lineToPoint:pt];
      }
      [glyph closePath];
    } else if (i == 4) {
      [glyph appendBezierPathWithOvalInRect:NSMakeRect(cx - 8, cy + 1, 16, 14)];
      [glyph appendBezierPathWithOvalInRect:NSMakeRect(cx - 6, cy - 10, 12, 11)];
    } else if (i == 5) {
      [glyph appendBezierPathWithRect:NSMakeRect(cx - 8, cy - 9, 16, 12)];
      [glyph appendBezierPathWithRect:NSMakeRect(cx - 10, cy + 3, 20, 3)];
    } else if (i == 6) {
      [glyph appendBezierPathWithRoundedRect:NSMakeRect(cx - 10, cy - 4, 20, 7) xRadius:3 yRadius:3];
    } else {
      [glyph moveToPoint:NSMakePoint(cx - 7, cy)];
      [glyph lineToPoint:NSMakePoint(cx - 1, cy + 6)];
      [glyph lineToPoint:NSMakePoint(cx + 8, cy - 7)];
    }
    [glyph stroke];
  }
  for (int i = 0; i < snow::kDecorColorCount; ++i) {
    const NSRect sw = NSMakeRect(r.origin.x + 14 + i * 26, r.origin.y + 70, 20, 20);
    toolbarSwatch_[i] = NSMakeRect(sw.origin.x + sc.frameCG.origin.x, sw.origin.y + sc.frameCG.origin.y, 20, 20);
    [Rgb(snow::DecorColorRgb(i)) setFill];
    [[NSBezierPath bezierPathWithOvalInRect:sw] fill];
    if (i == decorColor) {
      [Rgb(0xFFFFFF) setStroke];
      NSBezierPath* ring = [NSBezierPath bezierPathWithOvalInRect:NSInsetRect(sw, -2, -2)];
      ring.lineWidth = 2;
      [ring stroke];
    }
  }
}

void Engine::DrawHud(int screen, const ScreenGeom& sc) const {
  (void)screen;
  (void)sc;
  NSDictionary* attrs = @{
    NSFontAttributeName : [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular],
    NSForegroundColorAttributeName : Rgb(0xEAF2FF, 0.75)
  };
  NSString* line = NS(StatusLine());
  [line drawAtPoint:NSMakePoint(14, 12) withAttributes:attrs];
  if (debug) {
    int paused = 0;
    for (const auto& s : surfaces_)
      if (s.paused) ++paused;
    NSString* dbg = [NSString stringWithFormat:@"surfaces=%d paused=%d flakes=%d balls=%d", static_cast<int>(surfaces_.size()),
                                               paused, static_cast<int>(flakes_.size()), static_cast<int>(balls_.size())];
    [dbg drawAtPoint:NSMakePoint(14, 28) withAttributes:attrs];
  }
}

}  // namespace snowmac
