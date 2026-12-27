# Assets

The app includes authored art in the executable. Optional PNG files placed here
(copied next to the exe into `dist\assets\`) may replace individual items:

| File | Replaces | Placement |
|---|---|---|
| `snowman.png` | whole snowman | bottom centre = feet on the window edge; scaled to ≈92 px at 100%. |
| `santa.png` | Santa peeking in | facing left (he leans in from the right edge); mirrored for the left edge; scaled to ≈150 px tall. |
| `train.png` | the whole gift train | facing right (locomotive at the right); mirrored for leftward trips; bottom = rails (taskbar top); ≈90 px tall. |

The Snowday tree is embedded as the supplied 4× PNG and independent SVG-derived editable layers, preserving the full 148 × 184 DIP frame and (74,179) anchor. The ordinary Tree tool and its toolbar icon use the bare body; balls, topper and lights are added manually. The separately curated Frost scene keeps its decorated tree. An old external `tree.png` is no longer loaded, so it cannot mask the corrected artwork or duplicate the decorations.

The animated yeti is embedded in the executable, not overridden by an external PNG. See `docs/yeti-art.md`.

Transparent PNG (32-bit RGBA) works best; any size, scaled with the aspect ratio kept.

The original project mentions an `Assets` folder of about 40 items. It was not in
the repository when this was written. Once it is committed, each file will be
mapped to a feature here instead of guessing names.
