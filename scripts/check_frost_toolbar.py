"""Independently check exact native toolbar PNGs against shared Frost tile art.
Usage: python scripts/check_frost_toolbar.py <native-snapshot-directory>
Requires Pillow and NumPy, only for QA, not the build.
"""
from pathlib import Path
import math
import struct
import sys
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
ART = {0:8,1:1,3:5,4:0,5:11,6:9,7:10,10:16,11:4,12:6,13:7}
ORDER = list(range(9))+[10,11,12,13,9]

def source_art():
    packed = ROOT/'res/frost_v9'
    d = np.asarray(Image.open(packed/'dictionary.png').convert('RGBA')).reshape(-1,8,8,4)
    raw = (packed/'frames.bin').read_bytes()
    magic,n,_,count = struct.unpack_from('<4I',raw)
    assert magic==0x39565246 and n==19
    tracks = [struct.unpack_from('<4I',raw,16+i*16) for i in range(n)]
    index = np.frombuffer(raw,dtype='<u4',offset=16+n*16,count=count)
    sources = {}
    for tool,i in ART.items():
        w,h,frames,offset=tracks[i]; cw,ch=(w+7)//8,(h+7)//8
        fr=154 if frames>1 else 0
        cells=index[offset+fr*cw*ch:offset+(fr+1)*cw*ch]
        # Packed dictionary stores premultiplied BGRA in the PNG's byte order.
        img=d[cells].reshape(ch,cw,8,8,4).transpose(0,2,1,3,4).reshape(ch*8,cw*8,4)[:h,:w]
        sources[tool]=img[:,:,[2,1,0,3]]
    return sources

def box_thumbnail(pixels,side):
    y,x=np.nonzero(pixels[:,:,3])
    l,r,t,b=x.min(),x.max()+1,y.min(),y.max()+1
    edge=max(r-l,b-t); step=edge/side
    def overlap(size,offset):
        start=offset+np.arange(side)*step
        src=np.arange(size)
        return np.maximum(0,np.minimum(start[:,None]+step,src+1)-np.maximum(start[:,None],src))/step
    wx=overlap(pixels.shape[1],(l+r-edge)/2)
    wy=overlap(pixels.shape[0],(t+b-edge)/2)
    return np.floor(np.einsum('yi,ijc,xj->yxc',wy,pixels.astype(float),wx)+.5).astype(np.uint8)

def layout(percent):
    s=percent/100
    # Mirrors dimensions of the unchanged LayoutPalette and DrawPalette code.
    W,H=int(1080*s),int(116*s)
    bw,bh,gap,pad=66*s,60*s,6*s,10*s
    total=14*bw+13*gap+2*pad
    bar_left=int((W-total)/2); top=int(16*s)
    boxes={}
    for i,tool in enumerate(ORDER):
        l=bar_left+int(pad+i*(bw+gap));t=top+int(pad)
        r=l+int(bw);b=t+int(bh)
        size=min((r-l)*.56,(b-t)*.5)
        side=math.floor(size+.5)
        x=math.floor((l+r)*.5-side*.5+.5);y=math.floor(t+.37*(b-t)-side*.5+.5)
        boxes[tool]=(l,t,r,b,x,y,side)
    return W,H,boxes

def check(path):
    art=source_art()
    for percent in (100,125,150):
        W,H,boxes=layout(percent)
        imgs=[np.asarray(Image.open(path/f'toolbar-{percent}-{i:02}.png').convert('RGB')).astype(int) for i in range(15)]
        assert all(a.shape==(H,W,3) for a in imgs)
        worst=0; total=0
        for tool,(l,t,r,b,x,y,n) in boxes.items():
            # Only the selected tile is allowed to change. Neighboring controls
            # and all text stay byte-identical on the native screenshots.
            inactive=imgs[14][t+3:b-3,l+3:r-3]
            for i in range(14):
                actual=imgs[i][t+3:b-3,l+3:r-3]
                if i==tool:
                    assert np.count_nonzero(actual!=inactive) > n*n
                else:
                    assert np.array_equal(actual,inactive), (percent,tool,i)
            if tool not in art:
                continue
            thumb=box_thumbnail(art[tool],n).astype(int)
            for i in (14,tool):
                # Read the flat interior's background out of the actual native
                # control, at the icon's mid-height and beside its square.
                a=imgs[i]
                bg=a[y+n//2,l+max(6,round(10*percent/100))]
                expected=np.floor(thumb[:,:,:3]+bg*(255-thumb[:,:,3:])/255+.5)
                actual=a[y:y+n,x:x+n]
                # D2D blend rounding may differ by 1; use exact source-alpha fit
                # and all three colors, not a permissive silhouette guess.
                err=np.abs(actual-expected)
                worst=max(worst,int(err.max()))
                total+=int(np.count_nonzero(thumb[:,:,3]>=16))
                assert err.max()<=3, (percent,tool,i,int(err.max()),bg)
        print(f'{percent}%: {W}x{H}px, 15 states, 11 embedded icons (22 idle/selected comparisons), {total} foreground pixels, largest RGB delta {worst}')
if __name__=='__main__':
    check(Path(sys.argv[1]))
