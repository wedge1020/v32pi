import glob,sys
import numpy as np
from PIL import Image
ups={'logo':'90b65ece','menu':'d51f97f0','game':'3c8b3a84'}
X0,Y0=112,139
def native(p):
    a=np.asarray(Image.open(p).convert('RGB')).astype(int)
    # content bounds: first/last rows/cols that are not window chrome; use known geometry
    x0,x1,y0,y1=X0,X0+2560,Y0,Y0+1440
    xs=x0+(np.arange(640)+0.5)*(x1-x0)/640; ys=y0+(np.arange(360)+0.5)*(y1-y0)/360
    return a[np.ix_(ys.astype(int),xs.astype(int))]
def ppm(p):
    d=open(p,'rb').read(); parts=d.split(b'\n',3)
    return np.frombuffer(parts[3],np.uint8).reshape(360,640,3).astype(int)
pi={int(f.split('_')[1].split('.')[0]):f for f in glob.glob('pi/frame_*.ppm')}
sim={int(f[3:-4]):f for f in glob.glob('sim*.png')}
def score(a,b): return (np.abs(a-b).max(axis=2)>8).mean()
for k,v in ups.items():
    n=native(glob.glob('/mnt/user-data/uploads/'+v+'*')[0])
    Image.fromarray(n.astype(np.uint8)).save(f'user_{k}.png')
    best=sorted((score(n,ppm(f)),i) for i,f in pi.items())[:2]
    bs=sorted((score(n,np.asarray(Image.open(f).convert('RGB')).astype(int)),i) for i,f in sim.items())[:2]
    print(k,'pi',best,'sim(cart frame)',bs)
print('--- menu text region y250-345')
n=native(glob.glob('/mnt/user-data/uploads/d51f97f0*')[0])
R=(slice(245,350),slice(180,460))
def sc(a,b): return (np.abs(a[R]-b[R]).max(axis=2)>8).mean()
print('pi',sorted((sc(n,ppm(f)),i) for i,f in pi.items())[:3])
print('sim',sorted((sc(n,np.asarray(Image.open(f).convert('RGB')).astype(int)),i) for i,f in sim.items())[:3])
print('--- logo detail')
n=native(glob.glob('/mnt/user-data/uploads/90b65ece*')[0])
b=ppm(pi[130]); d=np.abs(n-b).max(axis=2)
print('mismatch px',(d>8).sum(),'max',d.max(),'mean over mismatches',d[d>8].mean())
ys,xs=np.where(d>8); print('bbox',xs.min(),xs.max(),ys.min(),ys.max())
Image.fromarray(np.hstack([n,b]).astype(np.uint8)).save('logo_cmp.png')
