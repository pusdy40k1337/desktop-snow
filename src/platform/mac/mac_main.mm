// Desktop Snow for macOS: menu bar agent, click-through overlay windows.
#import <Cocoa/Cocoa.h>
#import <Carbon/Carbon.h>

#include <QuartzCore/QuartzCore.h>

#include <algorithm>
#include <cmath>
#include <clocale>

#include "mac_engine.h"
#import "mac_settings.h"

using snow::UiStr;
using snow::UiTr;
using snowmac::E;

@interface SnowOverlayView : NSView
@property(nonatomic) NSInteger screenIndex;
@end

@implementation SnowOverlayView
- (BOOL)isFlipped {
  return YES;
}
- (BOOL)acceptsFirstMouse:(NSEvent*)event {
  (void)event;
  return YES;
}
- (void)drawRect:(NSRect)dirtyRect {
  (void)dirtyRect;
  E().DrawScreen(static_cast<int>(self.screenIndex));
}
- (void)mouseDown:(NSEvent*)event {
  const NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
  E().MouseDown(static_cast<int>(self.screenIndex), p);
}
- (void)mouseDragged:(NSEvent*)event {
  const NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
  E().MouseDragged(static_cast<int>(self.screenIndex), p);
}
- (void)mouseUp:(NSEvent*)event {
  const NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
  E().MouseUp(static_cast<int>(self.screenIndex), p);
}
@end

static NSString* Tr(const char* en, const char* ru, const char* uk) {
  switch (E().Lang()) {
    case snow::Lang::Ru: return [NSString stringWithUTF8String:ru];
    case snow::Lang::Uk: return [NSString stringWithUTF8String:uk];
    default: return [NSString stringWithUTF8String:en];
  }
}

static NSString* U(UiStr id) { return [NSString stringWithUTF8String:UiTr(id, E().Lang())]; }

@interface SnowAppDelegate : NSObject <NSApplicationDelegate>
@property(nonatomic, strong) NSMutableArray<NSWindow*>* overlays;
@property(nonatomic, strong) NSStatusItem* statusItem;
@property(nonatomic, strong) NSTimer* timer;
@property(nonatomic) double lastTick;
@end

static EventHotKeyRef gHotToggle = nullptr;
static EventHotKeyRef gHotDecor = nullptr;
static SnowAppDelegate* gDelegate = nil;

static OSStatus SnowHotKey(EventHandlerCallRef next, EventRef event, void* user) {
  (void)next;
  (void)user;
  EventHotKeyID id{};
  GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID, nullptr, sizeof(id), nullptr, &id);
  if (id.id == 1) [gDelegate toggleSnow:nil];
  if (id.id == 2) [gDelegate toggleDecor:nil];
  return noErr;
}

@implementation SnowAppDelegate

- (void)applicationDidFinishLaunching:(NSNotification*)note {
  (void)note;
  gDelegate = self;
  self.overlays = [NSMutableArray array];
  [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
  [self buildMenuBar];
  [self rebuildOverlays];
  [self startTimer];
  [self installHotKeys];
  [[NSNotificationCenter defaultCenter] addObserver:self
                                           selector:@selector(screensChanged:)
                                               name:NSApplicationDidChangeScreenParametersNotification
                                             object:nil];
  E().Load();
  E().RefreshScreens();
}

- (void)applicationWillTerminate:(NSNotification*)note {
  (void)note;
  E().Save();
  if (self.timer) [self.timer invalidate];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)app {
  (void)app;
  return NO;
}

- (void)buildMenuBar {
  self.statusItem = [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
  NSImage* img = [NSImage imageWithSystemSymbolName:@"snowflake" accessibilityDescription:@"Desktop Snow"];
  img = [img imageWithSymbolConfiguration:[NSImageSymbolConfiguration configurationWithPointSize:15 weight:NSFontWeightRegular]];
  [img setTemplate:YES];
  self.statusItem.button.image = img;
  self.statusItem.button.toolTip = @"Desktop Snow";

  NSMenu* menu = [[NSMenu alloc] init];
  NSMenuItem* snow = [[NSMenuItem alloc] initWithTitle:Tr("Snow is on", "Снег включён", "Сніг увімкнено")
                                                action:@selector(toggleSnow:)
                                         keyEquivalent:@"s"];
  snow.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagOption;
  snow.target = self;
  [menu addItem:snow];

  NSMenuItem* decor = [[NSMenuItem alloc] initWithTitle:Tr("Decorate the desktop", "Украсить рабочий стол", "Прикрасити робочий стіл")
                                                 action:@selector(toggleDecor:)
                                          keyEquivalent:@"d"];
  decor.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagOption;
  decor.target = self;
  [menu addItem:decor];
  [menu addItem:[NSMenuItem separatorItem]];

  NSMenuItem* settings = [[NSMenuItem alloc] initWithTitle:Tr("Settings…", "Настройки…", "Налаштування…")
                                                    action:@selector(openSettings:)
                                             keyEquivalent:@","];
  settings.target = self;
  [menu addItem:settings];

  NSMenuItem* pause = [[NSMenuItem alloc] initWithTitle:Tr("Pause for 1 hour", "Пауза на 1 час", "Пауза на 1 годину")
                                                 action:@selector(pauseHour:)
                                          keyEquivalent:@""];
  pause.target = self;
  [menu addItem:pause];
  [menu addItem:[NSMenuItem separatorItem]];

  NSMenuItem* quit = [[NSMenuItem alloc] initWithTitle:Tr("Quit", "Выход", "Вихід")
                                                action:@selector(terminate:)
                                         keyEquivalent:@"q"];
  quit.target = NSApp;
  [menu addItem:quit];
  self.statusItem.menu = menu;
}

- (void)installHotKeys {
  EventTypeSpec type = {kEventClassKeyboard, kEventHotKeyPressed};
  InstallEventHandler(GetApplicationEventTarget(), NewEventHandlerUPP(SnowHotKey), 1, &type, nullptr, nullptr);
  const OSType sig = 'DSnw';
  EventHotKeyID a{sig, 1};
  EventHotKeyID b{sig, 2};
  RegisterEventHotKey(kVK_ANSI_S, cmdKey | optionKey, a, GetApplicationEventTarget(), 0, &gHotToggle);
  RegisterEventHotKey(kVK_ANSI_D, cmdKey | optionKey, b, GetApplicationEventTarget(), 0, &gHotDecor);
}

- (void)rebuildOverlays {
  for (NSWindow* w in self.overlays) [w orderOut:nil];
  [self.overlays removeAllObjects];
  E().RefreshScreens();
  for (int i = 0; i < E().ScreenCount(); ++i) {
    const auto& g = E().Screen(i);
    NSWindow* w = [[NSWindow alloc] initWithContentRect:g.frameCocoa
                                              styleMask:NSWindowStyleMaskBorderless
                                                backing:NSBackingStoreBuffered
                                                  defer:NO];
    w.opaque = NO;
    w.backgroundColor = [NSColor clearColor];
    w.hasShadow = NO;
    w.level = NSStatusWindowLevel - 3;  // above the Dock and app windows, below the menu bar
    w.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary |
                           NSWindowCollectionBehaviorIgnoresCycle | NSWindowCollectionBehaviorStationary;
    w.ignoresMouseEvents = YES;
    w.releasedWhenClosed = NO;
    SnowOverlayView* view = [[SnowOverlayView alloc] initWithFrame:NSMakeRect(0, 0, g.frameCocoa.size.width,
                                                                              g.frameCocoa.size.height)];
    view.screenIndex = i;
    w.contentView = view;
    [w orderFrontRegardless];
    [self.overlays addObject:w];
  }
}

- (void)startTimer {
  self.lastTick = CACurrentMediaTime();
  self.timer = [NSTimer timerWithTimeInterval:1.0 / 60.0
                                       target:self
                                     selector:@selector(tick:)
                                     userInfo:nil
                                      repeats:YES];
  [[NSRunLoop mainRunLoop] addTimer:self.timer forMode:NSRunLoopCommonModes];
}

- (void)tick:(NSTimer*)timer {
  (void)timer;
  const double now = CACurrentMediaTime();
  double dt = now - self.lastTick;
  self.lastTick = now;
  if (dt > 0.25) dt = 1.0 / 60.0;

  static int capCounter = 0;
  const int cap = std::max(20, E().state.settings.fpsCap);
  if (cap < 60 && ++capCounter % std::max(1, 60 / cap) != 0) return;

  if (static_cast<int>(self.overlays.count) != E().ScreenCount()) [self rebuildOverlays];
  E().Tick(now, dt);

  NSPoint m = [NSEvent mouseLocation];
  const CGFloat mainH = E().ScreenCount() ? E().Screen(0).frameCocoa.size.height : 0;
  const NSPoint g = NSMakePoint(m.x, mainH - m.y);
  for (NSUInteger i = 0; i < self.overlays.count; ++i) {
    NSWindow* w = self.overlays[i];
    const auto& sc = E().Screen(static_cast<int>(i));
    const NSPoint local = NSMakePoint(g.x - sc.frameCG.origin.x, g.y - sc.frameCG.origin.y);
    const BOOL wants = E().WantsMouse(static_cast<int>(i), local) ? YES : NO;
    if (w.ignoresMouseEvents == wants) w.ignoresMouseEvents = !wants;
    [w.contentView setNeedsDisplay:YES];
  }
}

- (void)screensChanged:(NSNotification*)note {
  (void)note;
  [self rebuildOverlays];
}

- (void)toggleSnow:(id)sender {
  (void)sender;
  E().ToggleEnabled();
}

- (void)toggleDecor:(id)sender {
  (void)sender;
  E().ToggleDecorate();
}

- (void)pauseHour:(id)sender {
  (void)sender;
  E().PauseHour();
}

- (void)openSettings:(id)sender {
  (void)sender;
  [[SnowSettingsController shared] show];
}

@end

int main(int argc, const char* argv[]) {
  (void)argc;
  (void)argv;
  @autoreleasepool {
    std::setlocale(LC_NUMERIC, "C");  // JSON numbers always use '.'
    NSApplication* app = [NSApplication sharedApplication];
    SnowAppDelegate* delegate = [[SnowAppDelegate alloc] init];
    app.delegate = delegate;
    [app run];
  }
  return 0;
}
