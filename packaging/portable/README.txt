Desktop Snow - Win64 portable ZIP
=================================

Extract all five files into one writable folder. Run START.cmd or
DesktopSnow.exe from there. No installation or administrator access is
required. The launcher scripts identify this folder as portable; leave them
next to DesktopSnow.exe. The default instance saves state.json and logs\
in this same folder, so it can run from a USB stick.

START.cmd             Run the portable desktop overlay.
TEST.cmd              Run a five-second offline startup/shutdown smoke test.
                      Read TEST-log.txt next to the script for diagnostics.
FULLSCREEN-CHECK.cmd  Capture pause diagnostics for 30 seconds. Open and
                      close a fullscreen window, then read
                      FULLSCREEN-CHECK-log.txt next to the script.

These checks run the actual app with a separate instance and don't modify
your saved settings. They don't require a separate benchmark executable.
Quit the default instance from its tray menu before replacing its files.

Older ZIP upgrade (including 1.3.0)
----------------------------------
The old in-app updater only accepts the old three-file ZIP. To move to this
five-file edition, quit Desktop Snow and extract this ZIP over the old
portable folder once. Keep state.json and logs\. Future releases using
either supported ZIP layout can be staged by the updated portable app.

Remove by closing the app and deleting the extracted folder.
