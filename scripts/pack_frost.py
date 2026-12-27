"""Repack the supplied Frost V9 transparent sprites (authoring only; python + Pillow).
Identical 8x8 premultiplied BGRA tiles are shared across all 1200 frames.
The executable memory-maps these resources: no per-frame disk I/O or PNG decode.
"""
import argparse, json, struct
from pathlib import Path
from PIL import Image
import numpy as np

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("kit", type=Path)
    parser.add_argument("out", type=Path)
    args = parser.parse_args()
    kit, out = args.kit, args.out
    layout = json.loads((kit / 'assets/layout.json').read_text(encoding='utf8'))
    # Tree art now uses the separate Snowday RCDATA resources in the native
    # renderer. Preserve the old 19-track dictionary ABI but never reintroduce
    # the V9 MuPDF raster of the original clipped SVG: its shadow masks were
    # discarded and left dark rectangular blocks. Use the corrected body
    # layer from the pre-clipped authored SVG instead (pack_snowday_tree.py).
    snowday = Path(__file__).parents[1]/'res/snowday_decor'
    with Image.open(snowday/'tree-parts.png') as atlas:
        editable = atlas.crop((0,0,592,736)).resize((296,368),Image.Resampling.LANCZOS)
    with Image.open(snowday/'tree.png') as full:
        full_tree = full.resize((296,368),Image.Resampling.LANCZOS)
    layout['items']['tree-bare']=dict(layout['items']['tree'])
    names = list(layout['items'])
    tiles, indexes, tracks = {}, [], []
    T = 8
    for name, item in layout['items'].items():
        count = item['frames']
        width, height = [v*2 for v in item['size']]
        tracks.append((width,height,count,len(indexes)))
        for n in range(count):
            path = (kit/'assets'/'animation'/name/f'{n:03}.png' if count>1 else kit/'assets/png/2x'/f'{name}.png')
            if name in ('tree','tree-bare'):
                img = full_tree if name=='tree' else editable
                assert img.size == (width,height)
                raw = img.convert('RGBA').convert('RGBa').tobytes('raw','BGRa')
            else:
                with Image.open(path) as img:
                    assert img.size == (width,height)
                    raw = img.convert('RGBA').convert('RGBa').tobytes('raw','BGRa')
            pixels = np.frombuffer(raw, np.uint8).reshape(height,width,4)
            padded = np.pad(pixels,((0,(-height)%T),(0,(-width)%T),(0,0)))
            for tile in padded.reshape(padded.shape[0]//T,T,padded.shape[1]//T,T,4).transpose(0,2,1,3,4).reshape(-1,T*T*4):
                key = tile.tobytes()
                indexes.append(tiles.setdefault(key,len(tiles)))
    # Pack dictionary as a PNG *byte container*; WIC reads RGBA unchanged, so
    # the BGRA data inside undergoes no colour transform or second premultiply.
    tw=128*T
    stream=b''.join(tiles)
    th=(len(stream)//4+tw-1)//tw
    png=Image.frombytes("RGBA",(tw,th),stream.ljust(tw*th*4,b'\0'))
    out.mkdir(exist_ok=True,parents=True)
    png.save(out/'dictionary.png',compress_level=7)
    with (out/'frames.bin').open('wb') as f:
        f.write(struct.pack('<4I',0x39565246,len(tracks),len(tiles),len(indexes)))
        for tr in tracks: f.write(struct.pack('<4I',*tr))
        f.write(np.array(indexes,dtype='<u4').tobytes())
    print(f'{len(tracks)} objects, {len(tiles)} unique tiles; dictionary {len(stream)/2**20:.1f} MiB')
    def fl(v): return f'{float(v):.7f}f'
    def enum(s): return s.title().replace('-','')
    lines=['// Generated from the supplied Frost V9 assets/layout.json.','namespace snow {',
           'enum class FrostArt : int { '+', '.join(map(enum,names))+' };',
           'struct FrostSprite { float w,h,ax,ay; };','constexpr FrostSprite kFrostSprites[] = {']
    for n in names:
        i=layout['items'][n];lines.append('  {'+', '.join(map(fl,i['size']+i['anchor']))+'},')
    lines+=['};','struct FrostPlacement { FrostArt art; float x, distance, angle, scale; bool hook; };','constexpr FrostPlacement kFrostLayout[] = {']
    for x,y,n,a,z in layout['hooks']:
        lines.append('  {FrostArt::'+enum(n)+', '+', '.join(map(fl,[x,y,a,z]))+', true},')
    for n,x,y,a,z in layout['base']:
        lines.append('  {FrostArt::'+enum(n)+', '+', '.join(map(fl,[x,y,a,z]))+', false},')
    lines+=['};','}  // namespace snow','']
    (Path(__file__).parents[1]/'src/core/frost_layout.h').write_text('#pragma once\n'+'\n'.join(lines),encoding='utf8')

if __name__=='__main__': main()

