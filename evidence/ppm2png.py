#!/usr/bin/python3
# ppm2png.py IN.ppm OUT.png [x y w h] — crop (physical px) and write a PNG (stdlib zlib).
import sys, zlib, struct
def readppm(p):
    with open(p,'rb') as f: data=f.read()
    assert data[:2]==b'P6', p
    i=2; fields=[]
    while len(fields)<3:
        while data[i:i+1].isspace(): i+=1
        if data[i:i+1]==b'#':
            while data[i:i+1]!=b'\n': i+=1
            continue
        j=i
        while data[j:j+1].isdigit(): j+=1
        fields.append(int(data[i:j])); i=j
    i+=1
    w,h,_=fields
    return w,h,data[i:i+w*h*3]
w,h,px=readppm(sys.argv[1])
if len(sys.argv)>=6:
    x,y,cw,ch=map(int,sys.argv[2:6])
    x=max(0,min(x,w)); y=max(0,min(y,h)); cw=max(1,min(cw,w-x)); ch=max(1,min(ch,h-y))
    rows=[]
    for r in range(ch):
        off=((y+r)*w+x)*3
        rows.append(b'\x00'+px[off:off+cw*3])
    w,h=cw,ch
else:
    rows=[b'\x00'+px[r*w*3:(r+1)*w*3] for r in range(h)]
raw=b''.join(rows)
def chunk(t,d):
    c=t+d; return struct.pack('>I',len(d))+c+struct.pack('>I',zlib.crc32(c)&0xffffffff)
png=b'\x89PNG\r\n\x1a\n'
png+=chunk(b'IHDR',struct.pack('>IIBBBBB',w,h,8,2,0,0,0))
png+=chunk(b'IDAT',zlib.compress(raw,6))
png+=chunk(b'IEND',b'')
open(sys.argv[-1],'wb').write(png)
print(f"{sys.argv[-1]} {w}x{h}")
