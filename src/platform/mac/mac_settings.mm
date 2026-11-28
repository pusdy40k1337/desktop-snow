// Native macOS settings window: sidebar + grouped cards, AppKit only.
#import "mac_settings.h"
#import "mac_engine.h"

#import <ServiceManagement/ServiceManagement.h>

#include <algorithm>
#include <string>

using snow::Lang;
using snow::UiStr;
using snow::UiTr;

// Keeps a block alive as a target/action receiver for one control.
@interface SnowAction : NSObject
@property(nonatomic, copy) void (^block)(void);
- (void)fire:(id)sender;
@end
@implementation SnowAction
- (void)fire:(id)sender {
  (void)sender;
  if (self.block) self.block();
}
@end

static NSString* Tr(const char* en, const char* ru, const char* uk) {
  switch (snowmac::E().Lang()) {
    case Lang::Ru: return [NSString stringWithUTF8String:ru];
    case Lang::Uk: return [NSString stringWithUTF8String:uk];
    default: return [NSString stringWithUTF8String:en];
  }
}

static NSString* U(UiStr id) { return [NSString stringWithUTF8String:UiTr(id, snowmac::E().Lang())]; }

@interface SnowSettingsController () {
  NSWindow* _window;
  NSView* _content;
  NSInteger _tab;
}
@property(nonatomic, strong) NSMutableArray<SnowAction*>* actions;
@property(nonatomic, strong) NSMutableArray<NSButton*>* sidebarButtons;
@end

@implementation SnowSettingsController

+ (instancetype)shared {
  static SnowSettingsController* c;
  if (!c) c = [[SnowSettingsController alloc] init];
  return c;
}

- (instancetype)init {
  self = [super init];
  if (self) {
    _actions = [NSMutableArray array];
    _sidebarButtons = [NSMutableArray array];
    _tab = 0;
  }
  return self;
}

- (void)show {
  if (!_window) [self build];
  [self rebuild];
  [NSApp activateIgnoringOtherApps:NO];
  [_window makeKeyAndOrderFront:nil];
}

- (SnowAction*)action:(void (^)(void))block {
  SnowAction* a = [[SnowAction alloc] init];
  a.block = block;
  [self.actions addObject:a];
  return a;
}

- (NSTextField*)label:(NSString*)text {
  NSTextField* l = [NSTextField labelWithString:text];
  l.font = [NSFont systemFontOfSize:13];
  l.lineBreakMode = NSLineBreakByTruncatingTail;
  return l;
}

- (NSTextField*)small:(NSString*)text {
  NSTextField* l = [NSTextField labelWithString:text];
  l.font = [NSFont systemFontOfSize:11];
  l.textColor = [NSColor secondaryLabelColor];
  l.lineBreakMode = NSLineBreakByWordWrapping;
  l.maximumNumberOfLines = 3;
  return l;
}

- (NSView*)spacer {
  NSView* v = [[NSView alloc] init];
  [v setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
  [v setContentCompressionResistancePriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
  return v;
}

- (NSView*)row:(NSString*)title control:(NSView*)control desc:(NSString*)desc {
  NSStackView* row = [[NSStackView alloc] init];
  row.orientation = NSUserInterfaceLayoutOrientationHorizontal;
  row.alignment = NSLayoutAttributeCenterY;
  row.spacing = 12;
  NSStackView* texts = [[NSStackView alloc] init];
  texts.orientation = NSUserInterfaceLayoutOrientationVertical;
  texts.alignment = NSLayoutAttributeLeading;
  texts.spacing = 1;
  [texts addArrangedSubview:[self label:title]];
  if (desc.length) [texts addArrangedSubview:[self small:desc]];
  [row addArrangedSubview:texts];
  [row addArrangedSubview:[self spacer]];
  if (control) [row addArrangedSubview:control];
  [row.heightAnchor constraintGreaterThanOrEqualToConstant:desc.length ? 46 : 32].active = YES;
  return row;
}

- (NSBox*)card:(NSString*)title rows:(NSArray<NSView*>*)rows {
  NSBox* box = [[NSBox alloc] init];
  box.boxType = NSBoxCustom;
  box.borderType = NSLineBorder;
  box.borderColor = [NSColor separatorColor];
  box.fillColor = [NSColor controlBackgroundColor];
  box.cornerRadius = 10;
  box.titlePosition = NSNoTitle;
  NSStackView* stack = [[NSStackView alloc] init];
  stack.orientation = NSUserInterfaceLayoutOrientationVertical;
  stack.alignment = NSLayoutAttributeLeading;
  stack.spacing = 10;
  stack.edgeInsets = NSEdgeInsetsMake(12, 14, 12, 14);
  stack.translatesAutoresizingMaskIntoConstraints = NO;
  if (title.length) {
    NSTextField* t = [NSTextField labelWithString:title];
    t.font = [NSFont systemFontOfSize:11 weight:NSFontWeightSemibold];
    t.textColor = [NSColor secondaryLabelColor];
    [stack addArrangedSubview:t];
  }
  for (NSView* r in rows) {
    [stack addArrangedSubview:r];
    r.translatesAutoresizingMaskIntoConstraints = NO;
    [r.widthAnchor constraintEqualToAnchor:stack.widthAnchor constant:-28].active = YES;
  }
  [box.contentView addSubview:stack];
  [NSLayoutConstraint activateConstraints:@[
    [stack.leadingAnchor constraintEqualToAnchor:box.contentView.leadingAnchor],
    [stack.trailingAnchor constraintEqualToAnchor:box.contentView.trailingAnchor],
    [stack.topAnchor constraintEqualToAnchor:box.contentView.topAnchor],
    [stack.bottomAnchor constraintEqualToAnchor:box.contentView.bottomAnchor],
  ]];
  return box;
}

- (NSSwitch*)sw:(BOOL)on action:(void (^)(BOOL))block {
  NSSwitch* s = [[NSSwitch alloc] init];
  s.state = on ? NSControlStateValueOn : NSControlStateValueOff;
  SnowAction* a = [self action:^{
    block(s.state == NSControlStateValueOn);
    snowmac::E().ApplySettings();
  }];
  s.target = a;
  s.action = @selector(fire:);
  return s;
}

- (NSSlider*)slider:(double)value min:(double)min max:(double)max action:(void (^)(double))block {
  NSSlider* s = [NSSlider sliderWithValue:value minValue:min maxValue:max target:nil action:nil];
  s.continuous = YES;
  [s.widthAnchor constraintEqualToConstant:200].active = YES;
  SnowAction* a = [self action:^{
    block(s.doubleValue);
    snowmac::E().ApplySettings();
  }];
  s.target = a;
  s.action = @selector(fire:);
  return s;
}

- (NSPopUpButton*)popup:(NSArray<NSString*>*)items index:(NSInteger)idx action:(void (^)(NSInteger))block {
  NSPopUpButton* p = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
  [p addItemsWithTitles:items];
  p.font = [NSFont systemFontOfSize:12];
  if (idx >= 0 && idx < (NSInteger)items.count) [p selectItemAtIndex:idx];
  SnowAction* a = [self action:^{
    block(p.indexOfSelectedItem);
    snowmac::E().ApplySettings();
  }];
  p.target = a;
  p.action = @selector(fire:);
  return p;
}

- (NSButton*)button:(NSString*)title action:(void (^)(void))block {
  NSButton* b = [NSButton buttonWithTitle:title target:nil action:nil];
  b.bezelStyle = NSBezelStyleRounded;
  SnowAction* a = [self action:block];
  b.target = a;
  b.action = @selector(fire:);
  return b;
}

- (void)build {
  NSRect frame = NSMakeRect(0, 0, 820, 640);
  _window = [[NSWindow alloc] initWithContentRect:frame
                                        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                  NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
                                          backing:NSBackingStoreBuffered
                                            defer:NO];
  _window.title = U(UiStr::WindowTitle);
  _window.minSize = NSMakeSize(720, 520);
  [_window center];

  NSView* root = _window.contentView;
  NSVisualEffectView* sidebar = [[NSVisualEffectView alloc] init];
  sidebar.material = NSVisualEffectMaterialSidebar;
  sidebar.blendingMode = NSVisualEffectBlendingModeBehindWindow;
  sidebar.state = NSVisualEffectStateActive;
  sidebar.translatesAutoresizingMaskIntoConstraints = NO;
  [root addSubview:sidebar];

  _content = [[NSView alloc] init];
  _content.translatesAutoresizingMaskIntoConstraints = NO;
  [root addSubview:_content];

  NSStackView* nav = [[NSStackView alloc] init];
  nav.orientation = NSUserInterfaceLayoutOrientationVertical;
  nav.alignment = NSLayoutAttributeLeading;
  nav.spacing = 2;
  nav.edgeInsets = NSEdgeInsetsMake(16, 10, 16, 10);
  nav.translatesAutoresizingMaskIntoConstraints = NO;
  [sidebar addSubview:nav];

  [NSLayoutConstraint activateConstraints:@[
    [sidebar.leadingAnchor constraintEqualToAnchor:root.leadingAnchor],
    [sidebar.topAnchor constraintEqualToAnchor:root.topAnchor],
    [sidebar.bottomAnchor constraintEqualToAnchor:root.bottomAnchor],
    [sidebar.widthAnchor constraintEqualToConstant:196],
    [nav.leadingAnchor constraintEqualToAnchor:sidebar.leadingAnchor constant:8],
    [nav.trailingAnchor constraintEqualToAnchor:sidebar.trailingAnchor constant:-8],
    [nav.topAnchor constraintEqualToAnchor:sidebar.topAnchor constant:14],
    [_content.leadingAnchor constraintEqualToAnchor:sidebar.trailingAnchor constant:1],
    [_content.trailingAnchor constraintEqualToAnchor:root.trailingAnchor],
    [_content.topAnchor constraintEqualToAnchor:root.topAnchor constant:1],
    [_content.bottomAnchor constraintEqualToAnchor:root.bottomAnchor],
  ]];

  NSArray* titles = @[
    U(UiStr::SecGeneral), U(UiStr::SecSnow), U(UiStr::SecDecorations), U(UiStr::SecMonitors),
    U(UiStr::SecPerformance), U(UiStr::SecDiagnostics), U(UiStr::SecAbout)
  ];
  NSArray* symbols = @[
    @"gearshape", @"snowflake", @"sparkles", @"display", @"speedometer", @"stethoscope", @"info.circle"
  ];
  for (NSInteger i = 0; i < 7; ++i) {
    NSButton* b = [NSButton buttonWithTitle:titles[i] target:self action:@selector(pickTab:)];
    b.tag = i;
    b.bezelStyle = NSBezelStyleInline;
    b.bordered = NO;
    b.alignment = NSTextAlignmentLeft;
    b.font = [NSFont systemFontOfSize:13 weight:i == _tab ? NSFontWeightSemibold : NSFontWeightRegular];
    NSImage* img = [NSImage imageWithSystemSymbolName:symbols[i] accessibilityDescription:nil];
    img = [img imageWithSymbolConfiguration:[NSImageSymbolConfiguration configurationWithPointSize:13 weight:NSFontWeightMedium]];
    b.image = img;
    b.imagePosition = NSImageLeading;
    b.contentTintColor = (i == _tab) ? [NSColor controlAccentColor] : [NSColor secondaryLabelColor];
    b.translatesAutoresizingMaskIntoConstraints = NO;
    [b.widthAnchor constraintEqualToConstant:180].active = YES;
    [b.heightAnchor constraintEqualToConstant:30].active = YES;
    [nav addArrangedSubview:b];
    [self.sidebarButtons addObject:b];
  }
  if (!snowmac::E().WindowAccessGranted()) {
    NSTextField* warn = [self small:Tr("Window snow needs Screen Recording.",
                                       "Снег на окнах требует доступ к записи экрана.",
                                       "Сніг на вікнах потребує доступу до запису екрана.")];
    warn.maximumNumberOfLines = 4;
    warn.translatesAutoresizingMaskIntoConstraints = NO;
    [warn.widthAnchor constraintEqualToConstant:170].active = YES;
    [nav addArrangedSubview:warn];
  }
  [self rebuild];
}

- (void)pickTab:(NSButton*)sender {
  _tab = sender.tag;
  [self rebuild];
}

- (void)rebuild {
  if (!_content) return;
  for (NSView* v in _content.subviews) [v removeFromSuperview];
  [self.actions removeAllObjects];
  for (NSButton* b in self.sidebarButtons) {
    b.font = [NSFont systemFontOfSize:13 weight:b.tag == _tab ? NSFontWeightSemibold : NSFontWeightRegular];
    b.contentTintColor = (b.tag == _tab) ? [NSColor controlAccentColor] : [NSColor secondaryLabelColor];
  }

  NSScrollView* scroll = [[NSScrollView alloc] init];
  scroll.hasVerticalScroller = YES;
  scroll.drawsBackground = NO;
  scroll.translatesAutoresizingMaskIntoConstraints = NO;
  [_content addSubview:scroll];
  [NSLayoutConstraint activateConstraints:@[
    [scroll.leadingAnchor constraintEqualToAnchor:_content.leadingAnchor],
    [scroll.trailingAnchor constraintEqualToAnchor:_content.trailingAnchor],
    [scroll.topAnchor constraintEqualToAnchor:_content.topAnchor],
    [scroll.bottomAnchor constraintEqualToAnchor:_content.bottomAnchor],
  ]];

  NSStackView* stack = [[NSStackView alloc] init];
  stack.orientation = NSUserInterfaceLayoutOrientationVertical;
  stack.alignment = NSLayoutAttributeLeading;
  stack.spacing = 14;
  stack.edgeInsets = NSEdgeInsetsMake(22, 24, 22, 24);
  stack.translatesAutoresizingMaskIntoConstraints = NO;

  NSView* doc = [[NSView alloc] init];
  [doc addSubview:stack];
  [NSLayoutConstraint activateConstraints:@[
    [stack.leadingAnchor constraintEqualToAnchor:doc.leadingAnchor],
    [stack.trailingAnchor constraintEqualToAnchor:doc.trailingAnchor],
    [stack.topAnchor constraintEqualToAnchor:doc.topAnchor],
    [stack.bottomAnchor constraintEqualToAnchor:doc.bottomAnchor],
    [doc.widthAnchor constraintEqualToAnchor:scroll.contentView.widthAnchor],
  ]];
  scroll.documentView = doc;

  auto& st = snowmac::E().state.settings;
  NSMutableArray<NSView*>* views = [NSMutableArray array];

  NSTextField* heading = [NSTextField labelWithString:@[
    U(UiStr::SecGeneral), U(UiStr::SecSnow), U(UiStr::SecDecorations), U(UiStr::SecMonitors),
    U(UiStr::SecPerformance), U(UiStr::SecDiagnostics), U(UiStr::SecAbout)
  ][_tab]];
  heading.font = [NSFont systemFontOfSize:22 weight:NSFontWeightBold];
  [views addObject:heading];

  if (_tab == 0) {
    [views addObject:[self card:nil rows:@[
      [self row:U(UiStr::SettingEnabled)
        control:[self sw:st.enabled action:^(BOOL v) { snowmac::E().state.settings.enabled = v; }]
           desc:U(UiStr::DescEnabled)],
      [self row:U(UiStr::SettingLanguage)
        control:[self popup:@[@"Auto", @"English", @"Русский", @"Українська"]
                      index:st.language == "en" ? 1 : st.language == "ru" ? 2 : st.language == "uk" ? 3 : 0
                     action:^(NSInteger i) {
                       static const char* kLang[] = {"auto", "en", "ru", "uk"};
                       snowmac::E().state.settings.language = kLang[std::clamp<int>(static_cast<int>(i), 0, 3)];
                       dispatch_async(dispatch_get_main_queue(), ^{
                         [[SnowSettingsController shared] rebuild];
                       });
                     }]
           desc:U(UiStr::DescLanguage)],
      [self row:U(UiStr::SettingStartup)
        control:[self sw:st.launchAtStartup action:^(BOOL v) {
          snowmac::E().state.settings.launchAtStartup = v;
          if (@available(macOS 13.0, *)) {
            NSError* err = nil;
            SMAppService* svc = [SMAppService mainAppService];
            if (v) [svc registerAndReturnError:&err];
            else [svc unregisterAndReturnError:&err];
          }
        }]
           desc:U(UiStr::DescStartup)],
      [self row:U(UiStr::SettingBattery)
        control:[self sw:st.pauseOnBattery action:^(BOOL v) { snowmac::E().state.settings.pauseOnBattery = v; }]
           desc:U(UiStr::DescBattery)],
      [self row:U(UiStr::SettingHotkeyToggle) control:[self label:@"⌘⌥S"] desc:U(UiStr::DescHotkey)],
      [self row:U(UiStr::SettingHotkeyDecorate) control:[self label:@"⌘⌥D"] desc:nil],
    ]]];
  } else if (_tab == 1) {
    [views addObject:[self card:U(UiStr::SecSnow) rows:@[
      [self row:Tr("Intensity", "Интенсивность", "Інтенсивність")
        control:[self slider:st.intensity min:25 max:200 action:^(double v) { snowmac::E().state.settings.intensity = (int)v; }]
           desc:nil],
      [self row:Tr("Density", "Плотность", "Щільність")
        control:[self slider:st.snow.density min:0 max:100 action:^(double v) { snowmac::E().state.settings.snow.density = (int)v; }]
           desc:nil],
      [self row:Tr("Fall speed", "Скорость падения", "Швидкість падіння")
        control:[self slider:st.snow.fallSpeed min:20 max:300 action:^(double v) { snowmac::E().state.settings.snow.fallSpeed = (float)v; }]
           desc:nil],
      [self row:Tr("Sway", "Качание", "Хитання")
        control:[self slider:st.snow.sway min:0 max:100 action:^(double v) { snowmac::E().state.settings.snow.sway = (float)v; }]
           desc:nil],
      [self row:Tr("Cursor breeze", "Ветерок от курсора", "Вітерець від курсора")
        control:[self slider:st.breezePercent min:0 max:100 action:^(double v) { snowmac::E().state.settings.breezePercent = (int)v; }]
           desc:Tr("Strength of the draught around the pointer, %.",
                   "Сила воздушного потока вокруг курсора, %.",
                   "Сила потоку навколо курсора, %.")],
    ]]];
    [views addObject:[self card:Tr("Snow drifts", "Сугробы", "Сугроби") rows:@[
      [self row:Tr("Accumulate", "Накопление снега", "Накопичення снігу")
        control:[self sw:st.piles.enabled action:^(BOOL v) { snowmac::E().state.settings.piles.enabled = v; }]
           desc:nil],
      [self row:Tr("Drift height", "Высота сугробов", "Висота кучугур")
        control:[self slider:st.piles.maxHeight min:10 max:80 action:^(double v) {
          snowmac::E().state.settings.piles.maxHeight = (float)v;
          snowmac::E().state.settings.piles.taskbarMaxHeight = (float)v;
        }]
           desc:nil],
      [self row:Tr("Growth", "Скорость роста", "Швидкість росту")
        control:[self slider:st.piles.growth min:0.25 max:4 action:^(double v) { snowmac::E().state.settings.piles.growth = (float)v; }]
           desc:nil],
      [self row:Tr("Dock drift", "Сугроб на Dock", "Кучугура на Dock")
        control:[self sw:st.piles.onTaskbar action:^(BOOL v) { snowmac::E().state.settings.piles.onTaskbar = v; }]
           desc:nil],
    ]]];
  } else if (_tab == 2) {
    NSMutableArray* colorRow = [NSMutableArray array];
    for (int i = 0; i < snow::kDecorColorCount; ++i) {
      NSButton* b = [NSButton buttonWithTitle:@"" target:nil action:nil];
      b.bordered = NO;
      b.wantsLayer = YES;
      b.layer.backgroundColor = [NSColor colorWithSRGBRed:((snow::DecorColorRgb(i) >> 16) & 0xFF) / 255.0
                                                     green:((snow::DecorColorRgb(i) >> 8) & 0xFF) / 255.0
                                                      blue:(snow::DecorColorRgb(i) & 0xFF) / 255.0
                                                     alpha:1]
                                    .CGColor;
      b.layer.cornerRadius = 9;
      b.translatesAutoresizingMaskIntoConstraints = NO;
      [b.widthAnchor constraintEqualToConstant:18].active = YES;
      [b.heightAnchor constraintEqualToConstant:18].active = YES;
      [b setButtonType:NSButtonTypeMomentaryChange];
      SnowAction* a = [self action:^{
        snowmac::E().decorColor = i;
        snowmac::E().state.settings.decorColor = i;
        snowmac::E().Save();
        [[SnowSettingsController shared] rebuild];
      }];
      b.target = a;
      b.action = @selector(fire:);
      if (i == snowmac::E().decorColor) {
        b.layer.borderColor = [NSColor labelColor].CGColor;
        b.layer.borderWidth = 2;
      }
      [colorRow addObject:b];
    }
    NSStackView* swatches = [[NSStackView alloc] initWithViews:colorRow];
    swatches.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    swatches.spacing = 6;
    [views addObject:[self card:Tr("Decoration colour", "Цвет украшений", "Колір прикрас") rows:@[
      [self row:Tr("Palette", "Палитра", "Палітра") control:swatches desc:nil],
    ]]];
    [views addObject:[self card:nil rows:@[
      [self row:Tr("Decorate the desktop", "Украсить рабочий стол", "Прикрасити робочий стіл")
        control:[self button:snowmac::E().decorate ? Tr("Done", "Готово", "Готово") : Tr("Open", "Открыть", "Відкрити")
                     action:^{
                       snowmac::E().ToggleDecorate();
                       [[SnowSettingsController shared] rebuild];
                     }]
           desc:Tr("Toolbar with trees, baubles, candy canes, stars and snowmen.",
                   "Панель с ёлками, шарами, леденцами, звёздами и снеговиками.",
                   "Панель з ялинками, кулями, цукерками, зірками та сніговиками.")],
      [self row:Tr("Remove all decorations", "Убрать все украшения", "Прибрати всі прикраси")
        control:[self button:Tr("Remove", "Убрать", "Прибрати") action:^{
          snowmac::E().ClearAllDecor();
          [[SnowSettingsController shared] rebuild];
        }]
           desc:Tr("Trees, snowmen and free pieces disappear at once.",
                   "Ёлки, снеговики и свободные украшения исчезнут сразу.",
                   "Ялинки, сніговики та вільні прикраси зникнуть одразу.")],
      [self row:Tr("Remove snowmen", "Убрать снеговиков", "Прибрати сніговиків")
        control:[self button:Tr("Remove", "Убрать", "Прибрати") action:^{
          snowmac::E().ClearSnowmen();
          [[SnowSettingsController shared] rebuild];
        }]
           desc:Tr("Only snowmen and rolled snowballs go away.",
                   "Удалить всех снеговиков и слепленные снежки.",
                   "Видалити всіх сніговиків і зліплені сніжки.")],
      [self row:Tr("Snowballs", "Снежки", "Сніжки")
        control:[self sw:st.extras.snowballs action:^(BOOL v) { snowmac::E().state.settings.extras.snowballs = v; }]
           desc:nil],
    ]]];
  } else if (_tab == 3) {
    NSMutableArray* rows = [NSMutableArray array];
    for (int i = 0; i < snowmac::E().ScreenCount(); ++i) {
      NSString* name = [NSString stringWithFormat:Tr("Display %d", "Монитор %d", "Монітор %d"), i + 1];
      const std::string key = "mac:" + std::to_string(i);
      const bool disabled = std::find(st.disabledMonitors.begin(), st.disabledMonitors.end(), key) !=
                            st.disabledMonitors.end();
      [rows addObject:[self row:name
                       control:[self sw:!disabled action:^(BOOL on) {
                         auto& l = snowmac::E().state.settings.disabledMonitors;
                         const std::string k = "mac:" + std::to_string(i);
                         l.erase(std::remove(l.begin(), l.end(), k), l.end());
                         if (!on) l.push_back(k);
                       }]
                          desc:Tr("Snow on this display", "Снег на этом мониторе", "Сніг на цьому моніторі")]];
    }
    [rows addObject:[self row:Tr("Pause on fullscreen", "Пауза в полноэкранном режиме", "Пауза в повноекранному режимі")
                      control:[self sw:st.pauseFullscreen action:^(BOOL v) { snowmac::E().state.settings.pauseFullscreen = v; }]
                         desc:Tr("Hide instantly in a fullscreen Space.", "Мгновенно скрывать в полноэкранном Space.",
                                 "Миттєво ховати в повноекранному Space.")]];
    [rows addObject:[self row:Tr("Pause when covered", "Пауза при перекрытии", "Пауза при перекритті")
                      control:[self sw:st.pauseMaximized action:^(BOOL v) { snowmac::E().state.settings.pauseMaximized = v; }]
                         desc:Tr("Pause when windows cover 90% or more of the work area.",
                                 "Пауза, когда окна закрывают ≥ 90 % рабочей области.",
                                 "Пауза, коли вікна закривають ≥ 90 % робочої області.")]];
    [views addObject:[self card:U(UiStr::SecMonitors) rows:rows]];
  } else if (_tab == 4) {
    [views addObject:[self card:U(UiStr::SecPerformance) rows:@[
      [self row:Tr("Frame rate cap", "Ограничение FPS", "Обмеження FPS")
        control:[self popup:@[@"30", @"60", @"120"]
                      index:st.fpsCap <= 30 ? 0 : st.fpsCap >= 120 ? 2 : 1
                     action:^(NSInteger i) {
                       snowmac::E().state.settings.fpsCap = i == 0 ? 30 : i == 2 ? 120 : 60;
                     }]
           desc:Tr("The overlay timer follows this cap.", "Таймер оверлея следует этому лимиту.",
                   "Таймер оверлею дотримується цього ліміту.")],
      [self row:Tr("Battery saver", "Экономия батареи", "Економія батареї")
        control:[self sw:st.batterySaver action:^(BOOL v) { snowmac::E().state.settings.batterySaver = v; }]
           desc:nil],
      [self row:Tr("Reduced motion", "Уменьшение движения", "Зменшення руху")
        control:[self popup:@[@"Auto", @"On", @"Off"]
                      index:st.reducedMotion == "on" ? 1 : st.reducedMotion == "off" ? 2 : 0
                     action:^(NSInteger i) {
                       static const char* k[] = {"auto", "on", "off"};
                       snowmac::E().state.settings.reducedMotion = k[std::clamp<int>((int)i, 0, 2)];
                     }]
           desc:nil],
    ]]];
  } else if (_tab == 5) {
    NSString* perm = snowmac::E().WindowAccessGranted()
                         ? Tr("Granted", "Разрешено", "Дозволено")
                         : Tr("Not granted", "Не разрешено", "Не дозволено");
    [views addObject:[self card:U(UiStr::SecDiagnostics) rows:@[
      [self row:Tr("Screen Recording", "Запись экрана", "Запис екрана")
        control:[self label:perm]
           desc:Tr("Needed to attach snow to other apps' windows.",
                   "Нужен, чтобы цеплять сугробы к окнам других приложений.",
                   "Потрібен, щоб чіпляти кучугури до вікон інших програм.")],
      [self row:Tr("Privacy settings", "Настройки приватности", "Налаштування приватності")
        control:[self button:Tr("Open", "Открыть", "Відкрити") action:^{ snowmac::E().OpenPrivacySettings(); }]
           desc:nil],
      [self row:Tr("Debug overlay", "Отладочный оверлей", "Налагоджувальний оверлей")
        control:[self sw:st.debugOverlay action:^(BOOL v) { snowmac::E().state.settings.debugOverlay = v; snowmac::E().debug = v; }]
           desc:nil],
      [self row:Tr("Open data folder", "Открыть папку данных", "Відкрити теку даних")
        control:[self button:Tr("Show", "Показать", "Показати") action:^{
          NSString* p = [NSHomeDirectory() stringByAppendingPathComponent:@"Library/Application Support/DesktopSnow"];
          [[NSWorkspace sharedWorkspace] openURL:[NSURL fileURLWithPath:p]];
        }]
           desc:nil],
      [self row:Tr("Status", "Состояние", "Стан") control:[self label:[NSString stringWithUTF8String:snowmac::E().StatusLine().c_str()]] desc:nil],
    ]]];
  } else {
    [views addObject:[self card:U(UiStr::SecAbout) rows:@[
      [self row:@"Desktop Snow" control:[self label:[NSString stringWithFormat:@"%@ (%@)",
                                                                   [[NSBundle mainBundle] objectForInfoDictionaryKey:@"CFBundleShortVersionString"],
#if defined(SNOW_BUILD_ID)
                                                                   @SNOW_BUILD_ID
#else
                                                                   @"dev"
#endif
                                                                   ]]
           desc:Tr("Snow on your desktop, windows and Dock.",
                   "Снег на рабочем столе, окнах и Dock.",
                   "Сніг на робочому столі, вікнах і Dock.")],
      [self row:Tr("Reset settings", "Сбросить настройки", "Скинути налаштування")
        control:[self button:Tr("Reset", "Сбросить", "Скинути") action:^{
          snow::ResetToDefaults(snowmac::E().state.settings);
          snowmac::E().ApplySettings();
          [[SnowSettingsController shared] rebuild];
        }]
           desc:Tr("Every setting goes back to its default.",
                   "Все настройки вернутся к значениям по умолчанию.",
                   "Усі налаштування повернуться до типових.")],
    ]]];
  }

  float lastWidth = 0;
  for (NSView* v in views) {
    [stack addArrangedSubview:v];
    v.translatesAutoresizingMaskIntoConstraints = NO;
    if (lastWidth > 0) [v.widthAnchor constraintEqualToAnchor:stack.widthAnchor constant:-48].active = YES;
    lastWidth = 1;
  }
  [stack.widthAnchor constraintGreaterThanOrEqualToConstant:520].active = YES;
}

@end
