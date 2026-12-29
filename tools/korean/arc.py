# SPDX-License-Identifier: GPL-3.0-only
# 다크 소울 자료 묶음(BHD5/BDT, DCX, BND3, FMG)을 읽는 도구
import struct, zlib, os
def H(p):
    h=0
    for c in p.lower().replace('\\','/'): h=(h*37+ord(c))&0xFFFFFFFF
    return h
class Arc:
    def __init__(s,root):
        s.root=root; s.idx={}
        for i in range(4):
            f=os.path.join(root,'dvdbnd%d.bhd5'%i)
            if not os.path.exists(f): continue
            b=open(f,'rb').read(); assert b[:4]==b'BHD5'
            e='>' if b[4]==0 else '<'; s.e=e
            n,off=struct.unpack(e+'II',b[16:24])
            for q in range(n):
                c,o=struct.unpack_from(e+'II',b,off+q*8)
                for j in range(c):
                    h,z,a=struct.unpack_from(e+'IIQ',b,o+j*16); s.idx[h]=(i,a,z)
    def has(s,p): return s.idx.get(H(p))
    def raw(s,p):
        t=s.has(p)
        if not t: return None
        with open(os.path.join(s.root,'dvdbnd%d.bdt'%t[0]),'rb') as f: f.seek(t[1]); return f.read(t[2])
    def get(s,p):
        r=s.raw(p); return None if r is None else undcx(r)
def undcx(r):
    if r[:3]!=b'DCX': return r
    u,c=struct.unpack('>II',r[0x1C:0x24]); d=zlib.decompress(r[0x4C:0x4C+c]); assert len(d)==u; return d
def redcx(old,d):
    z=zlib.compress(d,9); h=bytearray(old[:0x4C]); struct.pack_into('>II',h,0x1C,len(d),len(z)); return bytes(h)+z
def bnd(raw):
    assert raw[:4]==b'BND3',raw[:8]
    fmt=raw[0x0C]; e='>' if raw[0x0D] else '<'; n,_=struct.unpack_from(e+'iI',raw,0x10); L=[]
    es=24 if fmt&0x20 else 20
    for i in range(n):
        a=0x20+i*es; fl,sz,off,fid,no=struct.unpack_from(e+'IIIiI',raw,a)
        L.append(dict(fl=fl,id=fid,name=raw[no:raw.index(b'\0',no)].decode('shift_jis','replace'),data=raw[off:off+sz],at=a,off=off))
    return e,fmt,L
def fmg(b):
    e='>' if b[9] else '<'; g,n,so=struct.unpack_from(e+'iii',b,0x0C); G=[];M={}
    for i in range(g):
        x,f,l=struct.unpack_from(e+'iii',b,0x1C+i*12); G.append((x,f,l))
        for k in range(l-f+1):
            o=struct.unpack_from(e+'i',b,so+(x+k)*4)[0]
            if o==0: M[f+k]=None
            else:
                q=o
                while b[q:q+2]!=b'\0\0': q+=2
                M[f+k]=b[o:q].decode('utf-16-be' if e=='>' else 'utf-16-le')
    return e,G,M
