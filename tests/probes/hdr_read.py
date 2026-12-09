import numpy as np
def read_hdr(path):
    f=open(path,'rb'); data=f.read(); f.close()
    i=0; header=[]
    while True:
        j=data.index(b'\n',i); line=data[i:j]; i=j+1
        if line==b'': break
        header.append(line)
    j=data.index(b'\n',i); res=data[i:j].split(); i=j+1
    H=int(res[1]); W=int(res[3]); flipy = res[0]==b'+Y'
    img=np.zeros((H,W,4),np.uint8); p=i
    for y in range(H):
        if W>=8 and W<32768 and data[p]==2 and data[p+1]==2 and (data[p+2]<<8|data[p+3])==W:
            p+=4
            for c in range(4):
                x=0
                while x<W:
                    n=data[p]; p+=1
                    if n>128:
                        n-=128; img[y,x:x+n,c]=data[p]; p+=1
                    else:
                        img[y,x:x+n,c]=np.frombuffer(data[p:p+n],np.uint8); p+=n
                    x+=n
        else:
            img[y]=np.frombuffer(data[p:p+W*4],np.uint8).reshape(W,4); p+=W*4
    e=img[...,3].astype(np.int32)
    f=np.where(e>0, np.ldexp(1.0, e-136), 0.0)
    rgb=img[...,:3].astype(np.float64)*f[...,None]
    return rgb[::-1] if flipy else rgb
