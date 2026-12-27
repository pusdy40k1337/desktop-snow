"""Pack the supplied pre-clipped Snowday tree into editable native-alpha layers.

The full supplied 4× PNG is kept byte-for-byte as tree.png for the curated preset;
the toolbar and ordinary tree use the bare body extracted below.
The SVG's first 20 paths are the body, followed by six 3-path balls and a 4-path
topper. No clipping or transforms remain. Preserve the full frame on the body,
and integer 4× pixel crop pivots on the removable parts.
"""
import copy
import io
import xml.etree.ElementTree as ET
from pathlib import Path

import pymupdf
from PIL import Image

root = Path(__file__).resolve().parents[1]
assets = root / 'res/snowday_decor'
svg = ET.parse(assets / 'tree.svg').getroot()
assert svg.attrib == {'viewBox':'0 0 148 184', 'width':'148', 'height':'184'}
assert len(svg) == 42 and all(e.tag.endswith('path') and 'clip-path' not in e.attrib
                              and 'transform' not in e.attrib for e in svg)
ET.register_namespace('', 'http://www.w3.org/2000/svg')

def raster(start,end):
    section = copy.deepcopy(svg)
    for i,node in enumerate(list(section)):
        if not start <= i < end:
            section.remove(node)
    with pymupdf.open('svg',ET.tostring(section)) as doc:
        png = doc[0].get_pixmap(matrix=pymupdf.Matrix(4,4),alpha=True).tobytes('png')
    image = Image.open(io.BytesIO(png)).convert('RGBA')
    assert image.size == (592,736)
    return image

body = raster(0,20)
# Fill the unobscured foliage/body using the same paths as the original illustration.
# Hit mask at DIP resolution uses the center pixel with nontrivial coverage:
# full body/trunk is clickable; foliage ends before the exposed lower trunk.
mask = []
a = body.getchannel('A')
for y in range(184):
    bits = 0
    for x in range(148):
        if a.getpixel((4*x+2,4*y+2)) >= 128: bits |= 1 << x
    mask.append([(bits >> (32*i)) & 0xffffffff for i in range(5)])

atlas = Image.new('RGBA',(592,920))
atlas.alpha_composite(body,(0,0))
records=[(0,0,592,736,296,716)]
# Exact centers from SVG circles; star pivot remains the authored topper center.
centers = [(50,147),(80,153),(111,141),(51,104),(87,107),(82,72),(69.5,22.5)]
xoffset=0
for i,(cx,cy) in enumerate(centers):
    first,last=(20+3*i,23+3*i) if i<6 else (38,42)
    im=raster(first,last)
    l,t,r,b=im.getchannel('A').getbbox()
    l=max(0,l-2);t=max(0,t-2);r=min(im.width,r+2);b=min(im.height,b+2)
    crop=im.crop((l,t,r,b))
    assert xoffset+crop.width<=atlas.width and 736+crop.height<=atlas.height
    atlas.alpha_composite(crop,(xoffset,736))
    records.append((xoffset,736,crop.width,crop.height,round(4*cx)-l,round(4*cy)-t))
    xoffset+=crop.width
atlas.save(assets/'tree-parts.png',compress_level=9)
lines=['#pragma once','// Generated from Snowday-Decor tree.svg; full frame and part pivots in 4x pixels.',
       '#include <cstdint>','namespace snow {',
       'struct TreeArtPart { int x,y,w,h,ax,ay; };',
       'inline constexpr int kTreePartsAtlasWidth=592, kTreePartsAtlasHeight=920;',
       'inline constexpr TreeArtPart kTreeArtParts[] = {']
for rec in records: lines.append('  {'+','.join(map(str,rec))+'},')
lines+=['};','inline constexpr uint32_t kTreeBodyMask[184][5] = {']
for words in mask: lines.append('  {'+','.join('0x%08xu'%w for w in words)+'},')
lines+=['};','} // namespace snow','']
(root/'src/core/frost_tree_parts.h').write_text('\n'.join(lines))
