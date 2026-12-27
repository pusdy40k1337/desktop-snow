"""Verify shipped Snowday snow layers against their original full-frame geometry.
Requires Pillow. These checks are asset inspection, not a native runtime capture.
Optional argument: the supplied Snowday-Decor/assets directory.
"""
from pathlib import Path
import hashlib
import sys

from PIL import Image

res = Path(__file__).resolve().parents[1] / "res" / "snowday_snow"
source = Path(sys.argv[1]) if len(sys.argv) > 1 else None
assets = {
    "snowball": ((68, 68), (34, 34), (33, 33)),
    "snow-body": ((88, 82), (44, 41), (43, 40)),
    "snow-head": ((66, 62), (33, 31), (32, 30)),
}
pigments = {(255, 245, 219, 255), (197, 216, 223, 255), (53, 35, 49, 255)}
for name, (dims, origin, outer) in assets.items():
    png = res / (name + ".png")
    if source:
        assert png.read_bytes() == (source / "4x" / png.name).read_bytes(), name
    im = Image.open(png).convert("RGBA")
    size = tuple(4 * x for x in dims)
    alpha = im.getchannel("A")
    # Threshold matches the visible ink edge rather than padded dimensions.
    expected = (4 * (origin[0] - outer[0]), 4 * (origin[1] - outer[1]),
                4 * (origin[0] + outer[0]), 4 * (origin[1] + outer[1]))
    assert im.size == size, name
    assert alpha.point(lambda x: 255 if x >= 128 else 0).getbbox() == expected, name
    assert alpha.getpixel((0, 0)) == alpha.getpixel((size[0]-1, size[1]-1)) == 0, name
    palette = {c for _, c in im.getcolors(im.width * im.height)}
    assert pigments <= palette, name
    print(name, im.size, expected, hashlib.sha256(png.read_bytes()).hexdigest())
