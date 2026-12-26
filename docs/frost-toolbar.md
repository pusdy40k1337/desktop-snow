# Frost V9 decorate toolbar

The existing Windows decorate toolbar uses the embedded scene's **Frost V9 tree, ornament ball, candy cane, star, snowman, hat, scarf, red gift, wreath, stocking and bell**. The icon lookup lives in `src/core/frost_thumbnail.cpp`; `FrostRenderer` shares the normal scene's tile dictionary and freezes the snowman to its authored reference pose. No separate set of copied or approximate PNG assets is needed.

All eleven icons fill the same nominal square by their nontransparent artwork bounds, with original aspect ratio and colours. Downsampling integrates exact source pixel coverage in premultiplied BGRA and caches the small result per artwork and physical size. The standard panel layout, labels, selection, button fill, drag, hit-testing and accessibility of the controls are unchanged. Lights, Erase and Done keep their existing pictograms because there is no equivalent standalone Frost art for these controls.

## Verify

`DesktopSnow.exe --render-toolbar <existing-or-new-directory>` writes a native screenshot for every selected tool (and a no-selection QA reference) at 100%, 125% and 150% DPI. It uses the production Direct2D toolbar and DirectWrite label renderers, not a mock interface; no desktop overlay or user settings are opened. The output snapshots use Russian labels and a neutral opaque background so the control states and edges can be inspected.
