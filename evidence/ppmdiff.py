#!/usr/bin/python3
# PPM A/B probe: per-pixel |a-b| stats + changed-fraction + bbox of change.
import sys
import numpy as np
def readppm(p):
    with open(p,'rb') as f: data=f.read()
    assert data[:2]==b'P6', p
    i=2; fields=[]
    while len(fields)<3:
        while i<len(data) and data[i:i+1].isspace(): i+=1
        if data[i:i+1]==b'#':
            while data[i:i+1]!=b'\n': i+=1
            continue
        j=i
        while data[j:j+1].isdigit(): j+=1
        fields.append(int(data[i:j])); i=j
    i+=1
    w,h,mx=fields
    a=np.frombuffer(data[i:i+w*h*3],dtype=np.uint8).reshape(h,w,3).astype(np.int16)
    return a
a=readppm(sys.argv[1]); b=readppm(sys.argv[2])
if a.shape!=b.shape:
    print(f"shape-diff {a.shape} vs {b.shape}"); sys.exit(0)
d=np.abs(a-b).max(axis=2)
changed=d>8
frac=changed.mean()
if changed.any():
    ys,xs=np.nonzero(changed)
    print(f"changed={changed.sum()}/{changed.size} ({frac:.4%}) bbox=x{xs.min()}-{xs.max()} y{ys.min()}-{ys.max()} maxdiff={d.max()} meandiff={d[d>0].mean():.1f}")
else:
    print(f"changed=0 maxdiff={d.max()}")
