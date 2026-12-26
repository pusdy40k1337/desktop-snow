"""Check DesktopSnow.exe --render-yeti output against the shipped source poses.
Usage: python scripts/check_yeti_capture.py DIR   (requires Pillow, NumPy)
Checks the *decoded app frames*, not the original sprites or a mock render.
"""
import csv
import re
import sys
from functools import lru_cache
from pathlib import Path
import numpy as np
from PIL import Image

repo = Path(__file__).resolve().parent.parent
lut = list(map(int, re.findall(r'\d+', (repo/'src/app/yeti_art.h').read_text().split('= {')[-1])))
assert len(lut)==296

@lru_cache(maxsize=16)
def page(side, index):
    return Image.open(repo / f'res/yeti/{side}-{index:02}.png').convert('RGBA')

def compare(dir, pct):
    scale = pct/100; k=(110/117)*scale/2.2
    with (dir/'poses.csv').open() as f:
        rows = list(csv.DictReader(f))
    assert len(rows)==len(list(dir.glob('frame-*.png'))) and len(rows)>60
    assert sum(int(r['scare']) for r in rows)==sum(int(r['landing']) for r in rows)==1
    assert set(int(r['phase']) for r in rows)=={0,1,2,4,5}
    worst, edge, compared = 1., 0, 0
    for r in rows:
        frame = int(r['source_frame']); left = int(r['dir'])<0
        slot=lut[left*148+frame]; cell=slot%10; u,v=(cell%5)*342,(cell//5)*290
        sprite=page('left' if left else 'right',slot//10).crop((u,v,u+342,v+290)).convert('RGBa')
        im=Image.open(dir/f"frame-{int(r['tick']):03}.png").convert('RGB')
        x=float(r['x'])+980-171*k; y=float(r['ground'])-float(r['lift'])-273*k
        # Whole sprite lies inside this ROI even during a step or landing.
        x0,y0=max(0,int(x)-3),max(0,int(y)-3)
        x1,y1=min(im.width,int(x+342*k)+4),min(im.height,int(y+290*k)+4)
        if x1<=x0 or y1<=y0: continue
        box=(x0,y0,x1,y1)
        actual=np.asarray(im.crop(box)).min(axis=-1)>180
        art=sprite.transform((x1-x0,y1-y0),Image.Transform.AFFINE,
                             (1/k,0,(x0-x)/k,0,1/k,(y0-y)/k),
                             resample=Image.Resampling.BILINEAR).convert('RGBA')
        bg=Image.new('RGB',art.size,im.getpixel((im.width//2,0)))
        bg.paste(art,mask=art.getchannel('A'))
        want=np.asarray(bg).min(axis=-1)>180
        overlap=(want&actual).sum(); union=(want|actual).sum()
        if union<150: continue
        worst=min(worst,overlap/union); compared+=1
        assert overlap/union>.94, (pct,r['tick'],frame,round(overlap/union,3))
        def bounds(mask):
            yy,xx=np.nonzero(mask)
            return np.array([xx.min(),yy.min(),xx.max(),yy.max()])
        edge=max(edge,int(np.abs(bounds(actual)-bounds(want)).max()))
    assert compared>60 and edge<=2, (pct,compared,edge)
    return f"{pct}%: {len(rows)} app frames, {compared} with substantial foreground; minimum silhouette IoU={worst:.4f}; largest boundary difference={edge}px; one scare + landing ({rows[0]['driver']})"
if __name__=='__main__':
    for dpi in (100,125,150):
        print(compare(Path(sys.argv[1])/str(dpi),dpi))
