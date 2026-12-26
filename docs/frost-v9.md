# Frost V9 (Windows)

In **Settings → Decorations**, press the **Frost** button alongside **Decorate** (not the colour theme). It adds the V9 arrangement to the primary work area without moving existing decorations or changing the theme. Each object remains independently movable, resizable and removable in Decorate mode. Selecting the preset again reuses existing slots and restores missing pieces, not duplicates. Side groups keep their margins in DIP; the thirteen top anchors follow monitor width. The monitor's work area clips the scene above the taskbar.

The preset requests one eight-second visit on the right when Santa is enabled and reduced motion is off; it does not start a repeating timer. Subsequent visits use the normal guest schedule. Ordinary left-side visits mirror the V9 frames. Reduced motion freezes the bird, snowman and pendulums, and suppresses the preset's Santa visit. Rolled/individually dressed snowmen retain the existing build, damage, restoration and custom accessory rendering.

## Native QA (does not modify the user's saved arrangement)

- `DesktopSnow.exe --instance frost-qa --frost-now --no-persist --no-pause --quit-after 12` exercises the real desktop overlay. Use a unique instance name for QA.
- `DesktopSnow.exe --render-frost C:\QA\Frost100 --frost-dpi 100` writes eight transparent Direct2D renders named `overlay-NNN.png` where NNN is the reference frame at 50 fps. Use 125 and 150 for equivalent larger physical targets. The parent directory must exist.
- The supplied kit's `checks/verify.cjs` can compare the 100% output to its untouched reference overlays. Static rasterization and antialiasing may differ between renderers.
- `snow_tests` includes preset deduplication/save/restore, negative monitor origins, 100/125/150 scale and reduced motion, frame sampling, and the one-shot actor schedule.

## Assets and runtime

Embedded Win32 resources 4301/4302 contain 15 transparent static artworks plus three complete 400-frame, 2× recordings of separate transparent actors (Santa, snowman, bird). No desktop image, scenic preview, simulated snow, MP4 or reference overlay is rendered or distributed. A separate editable bare tree is derived from the same SVG's trunk and three branch groups; the user's star, lights and ornaments can then be applied once. All 18 original sprite canvases retain their supplied transparent padding.

The packer premultiplies RGBA to BGRA once, shares identical 8×8 tiles and stores the tile dictionary losslessly. The runtime decodes the dictionary once, then assembles current/lookahead GPU textures from indexed tiles. Static artwork is cached per swatch; no per-frame file access or PNG decoding. GPU bitmaps are recreated with the Direct2D device. Python, Pillow, NumPy and PyMuPDF are only used by `scripts/pack_frost.py` when deliberately regenerating the committed resources from an authorized original kit; none is needed to build or run the program.

Regenerate from the repository root:

```
python scripts/pack_frost.py path/to/Frost-V9 res/frost_v9
```

