# Snowday-Decor · sculpting
The old `DecorRenderer::DrawSnowball` used a radial white ellipse with gray ring,
spin-dependent crust dots, and an independent shine. Every loose/held/rolling/
stacked ball in both overlay and local edge-canvas paths uses that one function.
It now draws the matching supplied transparent 4x Snowday PNG (resources
4311-4313). Only the cloth/face layers of completed sculpted snowmen use the
existing V9 atlas; their snow tiers and the corresponding vehicle fragments use
the same new body/head PNGs. Tool/preset snowmen and ordinary drift, particles,
throw/destruction/reassembly trajectories and snow collection are unchanged.

`SculptSnowAssetFor` preserves the full-frame layout origin and fill radii.
The one-DIP radial outline adds to the visible radius; dimensions are measured
using alpha >=128. The painted outer extents are 33/33, 43/40, 32/30 DIP,
respectively, not the full padded texture extents. Circular sculpted tiers and
loose balls scale both outer axes to their current physical radius. The loose
shadow remains bottom-left even when the physics spin changes. WIC converts
straight PNG samples to premultiplied BGRA exactly once. Per-device bitmap
caches are cleared on renderer reset. A lost asset falls back to V9 snow art,
never the old white gradient.

After conversion, a pending visual anchors to the last actual physical contact
(including the support's corner/dent). Accepted IDs travel atomically with the
new roster. Each matching pending visual retires before its persisted object is
rendered, and only the clothing builds while the base eases to its normal
anchor over 450 ms. Nothing transient enters settings or gameplay physics.
Rejected tokens, clear and stop retire pending visuals; positions on hidden/
inactive supports aren't drawn. A stale unresolved token has a 10 s limit.
Both local and overlay stack paints follow bottom-to-top order.

## Checks
Run `python3 scripts/check_sculpt_art.py /path/to/Snowday-Decor/assets` to
verify the original supplied bytes, alpha bounds, dimensions and pigments. The
portable sculpt-art tests verify geometry at 100%, 125%, 150% and 200%, actual
unequal radii and centres, first undressed pose and independent pending removal.

Native acceptance: while accumulated snow is on a window/taskbar and Snowballs
is enabled, hold the left mouse button and roll across the drift to make a
ball, release on the support and repeat with a smaller ball. Roll the second
onto the first (or gently release above it). Click the two-ball tower without
dragging to dress it. Create a second tower with noticeably different radii.
Capture the actual program before/after and during the entire sequence;
a static asset/pose reconstruction is not that evidence.
