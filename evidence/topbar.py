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
    return np.frombuffer(data[i:i+w*h*3],dtype=np.uint8).reshape(h,w,3).astype(np.float32)
a=readppm(sys.argv[1]); b=readppm(sys.argv[2])
for name,img in ((sys.argv[1],a),(sys.argv[2],b)):
    top=img[0:64]  # panel strip physical
    print(f"{name.split('/')[-1]}: topbar mean rgb = {top.mean(axis=(0,1)).round(1)} alpha-ish mean={top.mean():.1f}")
