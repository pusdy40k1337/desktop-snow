Desktop Snow for macOS
======================

1. Unzip DesktopSnow-macOS-universal.zip and move "Desktop Snow.app" to /Applications.
2. First launch: right-click the app -> Open -> Open (the build is ad-hoc signed,
   so Gatekeeper asks once). If it still refuses:
       xattr -dr com.apple.quarantine "/Applications/Desktop Snow.app"
3. The app lives in the menu bar (snowflake icon), not in the Dock.
   Menu: Snow on/off (Cmd+Opt+S), Decorate (Cmd+Opt+D), Settings (Cmd+,), Pause 1 hour, Quit.
4. Snow on other apps' windows needs Screen Recording:
   System Settings -> Privacy & Security -> Screen Recording -> enable Desktop Snow.
   Without it the snow still falls on the desktop and the Dock.
5. Settings window follows macOS System Settings: sidebar sections General, Snow,
   Decorations, Monitors, Performance, Diagnostics, About. Language is Auto/EN/RU/UK
   and follows the system language by default.
6. Launch at login uses SMAppService (macOS 13+), toggle it in General.
7. Uninstall: quit from the menu, delete the app; settings live in
   ~/Library/Application Support/DesktopSnow/state.json
