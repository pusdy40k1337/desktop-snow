from pathlib import Path
import re,math
from PIL import Image
root=Path(__file__).resolve().parents[1]
a=Image.open(root/'res/frost_snowman/parts.png').convert('RGBA').getchannel('A')
meta=(root/'src/app/frost_snowman_atlas.h').read_text(encoding='utf-8-sig')
rows=[]
for m in re.finditer(r'\{(\d+),(\d+),(\d+),(\d+),(-?\d+),(-?\d+)\}, // (\w+)',meta):
    x,y,w,h,ax,ay=map(int,m.groups()[:6]);name=m.group(7)
    crop=a.crop((x,y,x+w,y+h));p=crop.load()
    pts=[((i+.5-ax)*.5,(j+.5-ay)*.5) for j in range(h) for i in range(w) if p[i,j]>=48]
    samples=[]
    for k in range(32):
        ang=k*math.tau/32
        samples.append(math.ceil(max(u*math.sin(ang)+v*math.cos(ang) for u,v in pts)*2))
    rows.append('  {'+', '.join(map(str,samples))+'}, // '+name)
assert len(rows)==17
(root/'src/core/frost_snowman_contact.h').write_text(
    '#pragma once\n// Maximum downward support of actual V9 alpha silhouette, 32 orientations.\n'
    '// Generated from res/frost_snowman/parts.png, relative to original part pivots.\n'
    'namespace snow {\nconstexpr short kFrostPartGroundReach[][32]={\n'+'\n'.join(rows)+'\n};\n}\n',encoding='utf8')


