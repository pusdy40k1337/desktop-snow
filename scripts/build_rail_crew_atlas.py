"""Rebuild the embedded sheet from the provided Snow-Train-Assets.zip; not needed to build or run."""
import argparse
import hashlib
import io
import json
import zipfile
from pathlib import Path

from PIL import Image

p = argparse.ArgumentParser()
p.add_argument("archive", type=Path)
p.add_argument("output", type=Path)
args = p.parse_args()
with zipfile.ZipFile(args.archive) as z:
    prefix = "Snow-Train-Assets/"
    hashes = json.loads(z.read(prefix + "SHA256.json"))

    def asset(name, size):
        key = "assets/parts/" + name + ".png"
        data = z.read(prefix + key)
        if hashlib.sha256(data).hexdigest() != hashes[key]:
            raise ValueError("Reference checksum mismatch: " + key)
        im = Image.open(io.BytesIO(data)).convert("RGBA")
        if im.size != size:
            raise ValueError("Unexpected asset dimensions: " + key)
        return im

    sheet = Image.new("RGBA", (12 * 172, 4 * 184 + 34))
    for row, pose in enumerate(("elf_green_hammer", "elf_red_carry", "elf_green_flag", "elf_green_carry")):
        for i in range(12):
            sheet.paste(asset(f"{pose}_{i:02d}", (168, 180)), (2 + 172*i, 2 + 184*row))
    tile = asset("rail_segment", (36, 30))
    for i in range(48):
        sheet.paste(tile, (2 + i*36, 4*184 + 2))
    # Repeat horizontally into the filter gutter of the outer tiles.
    sheet.paste(tile.crop((34, 0, 36, 30)), (0, 4*184 + 2))
    sheet.paste(tile.crop((0, 0, 2, 30)), (2 + 48*36, 4*184 + 2))
    sheet.save(args.output, optimize=True)
