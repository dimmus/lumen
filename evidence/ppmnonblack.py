import sys
import numpy as np
def readppm(p):
    with open(p,'rb') as f: data=f.read()
    i=2; fields=[]
    while len(fields)<3:
        while data[i:i+1].isspace(): i+=1
        if data[i:i+1]==b'#':
            while data[i:i+1]!=b'\n': i+=1
            continue
        j=i
        while data[j:j+1].isdigit(): j+=1
        fields.append(int(data[i:j])); i=j
    i+=1; w,h,_=fields
    return w,h,np.frombuffer(data[i:i+w*h*3],dtype=np.uint8).reshape(h,w,3)
w,h,a=readppm(sys.argv[1])
m=a.max(axis=2)>24
ys,xs=np.nonzero(m)
print(f"{sys.argv[1].split('/')[-1]}: {m.sum()} px non-black")
if m.any():
    print(f"  bbox x{xs.min()}-{xs.max()} y{ys.min()}-{ys.max()}")
    # row bands of 100px: where content sits
    for y0 in range(0,h,200):
        band=m[y0:y0+200].sum()
        if band: print(f"  rows {y0}-{y0+200}: {band}")
