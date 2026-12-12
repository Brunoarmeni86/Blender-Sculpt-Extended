"""Detached analytical model; not Blender execution. No external dependencies."""
from collections import Counter
from math import ceil

def indices(side, skip, flat, grids, hidden):
    stride = 4*(side-1)**2 if flat else side**2
    out=[]
    for g in range(grids):
        for y in range(0,side-skip,skip):
            for x in range(0,side-skip,skip):
                if (g,x,y) in hidden: continue
                if flat:
                    a=4*(y*(side-1)+x)
                    b=4*(y*(side-1)+x+skip-1)+1
                    c=4*((y+skip-1)*(side-1)+x+skip-1)+2
                    d=4*((y+skip-1)*(side-1)+x)+3
                else:
                    a=y*side+x; b=a+skip; c=b+skip*side; d=a+skip*side
                o=g*stride
                out.extend((o+a,o+c,o+b,o+a,o+d,o+c))
    return out

def pattern_reuse(side,skip,flat,grids,hidden):
    stride=4*(side-1)**2 if flat else side**2
    local=indices(side,skip,flat,1,set())
    out=[]
    for g in range(grids):
        for j,(y,x) in enumerate((y,x) for y in range(0,side-skip,skip) for x in range(0,side-skip,skip)):
            if (g,x,y) not in hidden:
                out.extend(v+g*stride for v in local[6*j:6*j+6])
    return out

def test():
    checks=0
    for side in (2,3,5,9,17,33,65):
        for skip in (1, (side-1)) if side>2 else (1,):
            for flat in (False,True):
                for grids in (1,2,5):
                    for mode in ('none','partial','all'):
                        h={(g,x,y) for g in range(grids) for y in range(0,side-skip,skip) for x in range(0,side-skip,skip) if mode=='all' or mode=='partial' and (g+2*x+3*y)%3==0}
                        a=indices(side,skip,flat,grids,h);b=pattern_reuse(side,skip,flat,grids,h)
                        assert a==b
                        assert all(0<=v<grids*(4*(side-1)**2 if flat else side**2) for v in a)
                        checks+=1
    print('Exact index sequence cases:',checks)

def budget(side=65, target=300_000_000):
    g=ceil(target/side**2); n=g*side**2; q=g*(side-1)**2
    gib=lambda b: b/2**30
    print('grids',g,'samples',n,'quads',q)
    for key,bytes_ in [('CPU position',12*n),('CPU normals',12*n),('CPU mask',4*n),('GPU smooth pos+normals',20*n),('GPU smooth mask',4*n),('GPU flat pos+normals',80*q),('indices uint16',12*q),('indices uint32',24*q),('visibility bitset lower bound',ceil(n/8))]:
        print(key, f'{gib(bytes_):.4f} GiB')
    for frac in (0.25,0.5,0.75,1.0): print('GPU smooth pos+normal+mask residency',frac,f'{gib(24*n*frac):.4f} GiB')
    # Illustrative homogeneous 1-grid leaves (not an actual PBVH histogram).
    print('one-grid shared index pattern bytes uint16',6*(side-1)**2*2)
if __name__=='__main__': test();budget()
