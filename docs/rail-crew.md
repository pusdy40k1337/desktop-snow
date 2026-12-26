# Windows railway crew

The rolling stock is still the original `TrainState`, `DecorRenderer::DrawTrain`, or existing user PNG override. The track and crew are a separate layer behind it, subject to the same monitor and desktop/window clipping. No train visuals from the asset kit or its full-scene PNGs are loaded. No tunnel, replacement lamp, engine clock, or new collision mechanic is added.

**Art.** `res/rail_crew.png` embeds native RGBA pixels from `Snow-Train-Assets.zip`: all twelve poses of green hammer, green signal flag, green cleanup carry, red carry, and one repeating rail segment. Every input is checked against the provided SHA256 manifest by the optional `scripts/build_rail_crew_atlas.py` tool. The normal app build needs neither Python nor the external kit; the 96-DPI WIC bitmap is embedded into the EXE via RCDATA 941 and recreated after device loss. Red carry already faces left. The original 2x frame pivot (84,172) and rail head y=5 px are retained.

**Timing adaptation.** The source Dock begins construction from both ends, signals, waits until 4.35 s to move, and clears the track in reverse after the last wagon. Windows already moves immediately upon activation, at 120 DIP/s across the monitor. The scene therefore opens with **no installed track**. The foremost native wheel enters about 104 ms after the nose. The first joint seats during that free travel; additional ties and the two workers emerge over the next half-second. The crew does not hold or reschedule the train. The reference's 3.46 s build front is bounded from below by the actual nose position and crew clearance. Section placement, tool strokes and opposite-end retreat share the same frontier; no missed frame events are replayed. Once both fronts meet, the flag is raised and the crew clears. The cleanup clock starts only on observing the original full-train exit and shrinks sections from the midpoint back toward the edges over the original 2.95 s cleanup interval. Disablement, interruption, missing monitor and a new visit cancel the previous scene. The reduced-motion path removes pose cycling and vertical movement.

**Verification.** `tests/test_rail_crew.cpp` checks all eight native wheel contact centres, adjacent-section closure at odd pixel widths, DPI scales 1, 1.25 and 1.5, left/right and negative monitor origins, time skips, frozen input, reduction, cleanup, consecutive passes and cancellation. The runtime never relies on those tests or on a separately distributed asset folder.

## Taskbar clearance (Windows)

The original native wheel line was exactly rcWork.bottom. The RGBA track
tile has a 15-unit height with rail-head anchor 2.5 units below its top;
the ties and snowy bed therefore extended 12.5 art units below that wheel
line. A lowering partial joint added another 4. The renderer's safety clip
also extended below the same taskbar boundary and clipped the partial
joint and retreating worker before they reached their full positions.

RailWorkArea intersects physical monitor/work rectangles and reserves the
actual visible shell-taskbar bands. Auto-hide ownership is queried via
ABM_GETAUTOHIDEBAREX during configuration updates; native taskbar rectangles
are sampled live even when rcWork is full height. A hidden bar outside its
monitor does not reserve phantom height. PlaceRailway sets the shared wheel
line high enough for the entire 16.5-art-unit animated lower envelope,
plus three DPI-scaled DIPs and one physical pixel of filter/AA headroom.
The rail-head origin remains exactly 2.5 art units below the tile's top.
The crew keeps its timing, frame cycle and opacity; downward emergence/
retreat is bounded to that envelope instead of truncating it as before.
Construction, train pass and cleanup use the same floor calculation. A
shared work-area clip is precautionary, not the source of the clearance.

At 100%, 125% and 150%, offsets from the effective work area's bottom are
25, 31 and 37 physical pixels, independently of monitor origin or actual
taskbar height. The final settled tie bottoms keep roughly 9.4, 11.5 and
13.6 px of clearance; even the lowest partial construction frame preserves
at least the requested DPI-scaled gap plus AA headroom. The train's original
120 DIP/s, stock art and wheel rotation remain unchanged. Monitor relocation,
DPI changes and reorder preserve travelled DIPs; crew cleanup re-resolves its
original monitor and current work area.

Only the railway scene uses the live reserved work rectangle; the physics
world, taskbar snow drifts and existing application-window layering retain
their previous geometry. The train's collision checks use its raised visual
body while destroyed parts land on the true support (not the raised wheel
line). The reverse-motion safety guard includes the new settling stage.
test_rail_placement.cpp tests all phases at 60 Hz, three DPI scales, both
directions, reduced motion, live auto-hide/config changes and collisions.
