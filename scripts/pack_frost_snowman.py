"""Extract the supplied V9 figure's actual vector layers. Run only to repack committed art.
Reference frame: t=3.08. Keep canonical origin (84,180) and all original transforms.
"""
import argparse, copy, xml.etree.ElementTree as ET
from pathlib import Path
import resvg_py, io
from PIL import Image
ET.register_namespace('', 'http://www.w3.org/2000/svg')
N='{http://www.w3.org/2000/svg}'
parser=argparse.ArgumentParser();parser.add_argument('kit',type=Path);parser.add_argument('out',type=Path)
args=parser.parse_args(); svg=ET.parse(args.kit/'assets/svg/snowman.svg').getroot()
assert len(svg)==54
# Each crop is expressed in canonical raw source DIP. The anchors all derive
# from the corresponding original V9 body, head, shoulder or garment pivot.
parts=[
 ('BottomBall',list(range(4,9)),(0,-36)),
 ('HeadBall',list(range(12,17)),(2,-93)),
 ('Hat',list(range(17,32)),(-6,-117)),
 ('Scarf',list(range(39,54)),(0,-67)),
 ('ArmLeft',[2,3],(-26,-55)),
 ('ArmRight',[0,1],(26,-55)),
 ('Carrot',[35,36,37],(12,-93)),
 ('Coal',[],(0,0)),
 ('Face',[32,33,34,38],(2,-93)),
 ('Buttons',[9,10,11],(0,-36)),
 ('MiddleBall',list(range(4,9)),(0,-36)),
 ('HatBeanie',[],(-6,-117)),
 ('HatBucket',[],(-6,-117)),
 ('FaceBlink',[34,38],(2,-93)),
 ('ScarfBack',list(range(39,44)),(-19,-65)),
 ('ScarfBand',list(range(44,47)),(0,-67)),
 ('ScarfTail',list(range(47,54)),(-20,-65)),
]
# Optional legacy clothing variants retain their identity; they are crafted
# from the V9 palette and outline in the same source coordinate system.
extras={
 'Coal': '<ellipse cx="84" cy="180" rx="3.8" ry="3.8" fill="#352331"/>',
 'HatBeanie': '<g transform="translate(86 87) rotate(-4.2)"><path d="M-28 -20Q-32 -49 -6 -51Q16 -52 25 -23L24 -17L-27 -17Z" fill="#DF3F36" stroke="#352331" stroke-width="2.1" stroke-linejoin="round"/><path d="M-16 -44Q-20 -34 -18 -23M-5 -49Q-7 -34 -6 -23M8 -47Q15 -35 13 -23" fill="none" stroke="#9C2736" stroke-width="2"/><path d="M-30 -24Q-8 -20 25 -25L26 -16Q-1 -11 -29 -17Z" fill="#FFF5DB" stroke="#352331" stroke-width="2"/><circle cx="-7" cy="-51" r="8" fill="#FFF5DB" stroke="#352331" stroke-width="2"/></g>',
 'HatBucket':'<g transform="translate(86 87) rotate(-4.2)"><path d="M-25 -20L-31 -45Q-2 -51 25 -45L20 -20Z" fill="#829EBD" stroke="#352331" stroke-width="2.2" stroke-linejoin="round"/><path d="M-28 -41L-25 -25L-15 -25L-19 -41Z" fill="#C5D8DF"/><path d="M-30 -45Q-3 -53 25 -45Q-1 -39 -30 -45Z" fill="#394565" stroke="#352331" stroke-width="2"/><path d="M-27 -30Q-1 -28 23 -31L22 -24Q-3 -21 -25 -25Z" fill="#DF3F36" stroke="#352331" stroke-width="1.4"/><path d="M-27 -37Q-40 -11 11 -19" stroke="#352331" stroke-width="2" fill="none" stroke-linecap="round"/></g>',
 'FaceBlink':'<g transform="matrix(0.997291 -0.0735613 0.0735613 0.997291 86 87)" fill="none" stroke="#352331" stroke-width="2.4" stroke-linecap="round"><path d="M-3 -6q3 -2 6 0M18 -6q3 -2 6 0"/></g>'
}
arg=args.out;arg.mkdir(parents=True,exist_ok=True)
atlas=Image.new('RGBA',(336*4,384*5))
rows=[]
for i,(name,ids,pos) in enumerate(parts):
 root=ET.Element(svg.tag,svg.attrib)
 for j in ids: root.append(copy.deepcopy(svg[j]))
 if name in extras:
  extra=ET.fromstring('<svg xmlns="http://www.w3.org/2000/svg">'+extras[name]+'</svg>')
  root.extend(extra)
 bmp=Image.open(io.BytesIO(resvg_py.svg_to_bytes(svg_string=ET.tostring(root,encoding="unicode"),zoom=2))).convert("RGBA")
 box=bmp.getbbox(); assert box and bmp.width==336 and bmp.height==384
 x=(i%4)*336+box[0];y=(i//4)*384+box[1]
 atlas.paste(bmp.crop(box),(x,y))
 w=box[2]-box[0];h=box[3]-box[1];ax=(84+pos[0])*2-box[0];ay=(180+pos[1])*2-box[1]
 rows.append(f'  {{{x},{y},{w},{h},{ax},{ay}}}, // {name}')
# Crop each of the three original button shapes independently; retain the exact
# atlas pixels (no duplicate asset, no synthesized texture).
import re
bm = re.search(r'\{(\d+),(\d+),(\d+),(\d+),(-?\d+),(-?\d+)\}', rows[9])
bx,by,bw,bh,_,_ = map(int,bm.groups())
for name,dx,dy in [('ButtonTop',0,0),('ButtonMiddle',6,36),('ButtonBottom',0,72)]:
 rows.append(f'  {{{bx+dx},{by+dy},16,16,8,8}}, // {name}')
atlas.save(arg/'parts.png',compress_level=9)
(Path(__file__).parents[1]/'src/app/frost_snowman_atlas.h').write_text('#pragma once\n// Generated from V9 SVG layers. Anchors in 2x pixel units.\nnamespace snow::gfx {\nstruct FrostSnowmanAtlasItem { int x,y,w,h,ax,ay; };\nconstexpr FrostSnowmanAtlasItem kSnowmanAtlas[] = {\n'+'\n'.join(rows)+'\n};\n}\n',encoding='utf8')

