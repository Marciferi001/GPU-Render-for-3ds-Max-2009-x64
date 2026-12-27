import struct,sys
def tab(f):
    S={};H=None
    for l in open(f):
        w=l.split()
        if w[0]=='S': cur=S[w[1]]={'size':int(w[2]),'f':{}}
        elif w[0]=='F': S[w[1]]['f'][w[2]]=(int(w[3]),int(w[4]))
        elif w[0]=='H': H=[int(x) for x in w[1:]]
        elif w[0]=='G': G=(int(w[1]),int(w[2]))
    return S,H,G
N,HN,GN=tab('new.txt'); O,HO,GO=tab('old.txt')
def load(p):
    b=open(p,'rb').read(); k=4*len(HN)
    assert list(struct.unpack('<%dI'%len(HN),b[:k]))==HN,'header'
    st=b[k:k+GN[0]]; k+=GN[0]; sc=b[k:k+N['RtScene']['size']]; k+=N['RtScene']['size']; A=[]
    for i in range(GN[1]):
        n,=struct.unpack('<Q',b[k:k+8]); k+=8; A.append(b[k:k+n]); k+=n
    return st,sc,A
def cv(s,b):
    o=bytearray(O[s]['size'])
    for n,(a,z) in O[s]['f'].items():
        if s=='RtScene' and n=='cam': o[a:a+z]=cv('RtCamera',b[N[s]['f'][n][0]:][:N[s]['f'][n][1]]); continue
        c,zz=N[s]['f'][n]; assert z==zz,(s,n,z,zz); o[a:a+z]=b[c:c+z]
    return bytes(o)
def many(s,b): z=N[s]['size']; return b''.join(cv(s,b[i:i+z]) for i in range(0,len(b),z))
def to21(p,q):
    st,sc,A=load(p); A[5]=many('RtMaterial',A[5]); A[6]=many('RtLight',A[6])
    with open(q,'wb') as f:
        f.write(struct.pack('<%dI'%len(HO),*HO)); f.write(st); f.write(cv('RtScene',sc))
        for a in A[:GO[1]]: f.write(struct.pack('<Q',len(a))); f.write(a)
def show(p):
    st,sc,A=load(p); F=N['RtScene']['f']; I=lambda n,t='i':struct.unpack('<'+t,sc[F[n][0]:F[n][0]+4])[0]
    print(p.split('/')[-1],{n:I(n) for n in('numTris','numLights','numMaterials','numInstances','numEmit','numAov','extra','lightSamples','giBounces','giMaxBounces','pathsPerSample','envMode','numLightMask','numLightTree','numVolumes','fireLit','sampler','numFogs')},{n:round(I(n,'f'),5) for n in('mediumDensity','indirectClamp','inkWidth','cloudCover','aoDist')})
    z=N['RtLight']['size']
    for i in range(0,len(A[6]),z):
        l=A[6][i:i+z]; f=N['RtLight']['f']; g=lambda n,t='i':struct.unpack('<'+t,l[f[n][0]:f[n][0]+4])[0]; print('  light',{n:g(n) for n in('type','shape','shadows','flags','excl','projTex','group','moving')},{n:g(n,'f') for n in('shDens','minDist')})
    z=N['RtMaterial']['size']; f=N['RtMaterial']['f']; print('  mat flags',sorted(set(struct.unpack('<i',A[5][i+f['flags'][0]:i+f['flags'][0]+4])[0] for i in range(0,len(A[5]),z))))
if __name__=='__main__':
    D=sys.argv[1]
    for s in('interior','wax','drink','clouds'): show(D+'/rs_%s_real.grs'%s); to21(D+'/rs_%s_real.grs'%s,D+'/cv21_%s.grs'%s)
    show(D+'/../data/gpurender_bench.grs'); to21(D+'/../data/gpurender_bench.grs',D+'/cv21_bench.grs')
