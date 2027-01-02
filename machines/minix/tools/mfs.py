#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Read a MINIX V1/V2/V3 file system (little or big endian) in an image file.
usage: mfs.py IMG[@OFFSET] ls [PATH] | cat PATH | tree | get PATH OUT | df | parts | zero
  OFFSET: bytes, or sN = sector N; zero writes 0 into every free zone (V1/V2/V3)
"""
import sys,struct,os,stat
class FS:
    def __init__(s,f,off):
        s.f,s.off=f,off; b=s.rd(1024,1024)
        for e in '<>':
            m,=struct.unpack_from(e+'H',b,16); m3,=struct.unpack_from(e+'H',b,24)
            if m in(0x137F,0x138F): s.v=1;break
            if m in(0x2468,0x2478): s.v=2;break
            if m3==0x4D5A: s.v=3;break
        else: raise SystemExit('no MINIX file system')
        s.e=e; s.bs=1024; s.dl=14
        if s.v==3:
            s.ni,_,s.ib,s.zb,s.fz,lz,_,mx,s.nz=struct.unpack_from(e+'IHHHHHHII',b,0); s.bs,=struct.unpack_from(e+'H',b,28); s.dl=60; s.lz=lz
        else:
            s.ni,nz,s.ib,s.zb,s.fz,s.lz,mx=struct.unpack_from(e+'HHHHHHI',b,0); s.nz=nz
            if s.v==2: s.nz,=struct.unpack_from(e+'I',b,20)
            if m in(0x138F,0x2478): s.dl=30
        s.zs=s.bs<<s.lz; s.it=(2+s.ib+s.zb)*s.bs
    def rd(s,o,n): s.f.seek(s.off+o); return s.f.read(n)
    def ino(s,n):
        if s.v==1:
            d=s.rd(s.it+(n-1)*32,32); m,u,sz,t,g,l=struct.unpack_from(s.e+'HHIIBB',d); z=struct.unpack_from(s.e+'9H',d,14); return m,u,g,sz,t,list(z)+[0]
        d=s.rd(s.it+(n-1)*64,64); m,l,u,g,sz,a,t,c=struct.unpack_from(s.e+'HHHHIIII',d); return m,u,g,sz,t,list(struct.unpack_from(s.e+'10I',d,24))
    def zones(s,z,sz):
        n=(sz+s.zs-1)//s.zs; out=[]; w,c=(2,'H') if s.v==1 else (4,'I'); per=s.bs//w
        def ind(a,lv):
            if len(out)>=n: return
            if a==0: out.extend([0]*min(per**lv,n-len(out))); return
            for x in struct.unpack(s.e+str(per)+c,s.rd(a*s.zs,s.bs)):
                if len(out)>=n: return
                if lv==1: out.append(x)
                else: ind(x,lv-1)
        out+=z[:min(7,n)]
        for i,lv in((7,1),(8,2),(9,3)):
            if len(out)<n: ind(z[i],lv)
        return out[:n]
    def data(s,i):
        m,u,g,sz,t,z=i
        return b''.join(s.rd(a*s.zs,s.zs) if a else bytes(s.zs) for a in s.zones(z,sz))[:sz]
    def dir(s,n):
        d=s.data(s.ino(n)); w=s.dl+(4 if s.v==3 else 2); r=[]
        for o in range(0,len(d)-w+1,w):
            k,=struct.unpack_from(s.e+('I' if s.v==3 else 'H'),d,o)
            if k: r.append((d[o+w-s.dl:o+w].split(b'\0')[0].decode('latin1'),k))
        return r
    def find(s,p):
        n=1
        for c in [x for x in p.split('/') if x]:
            n=dict(s.dir(n)).get(c)
            if not n: raise SystemExit('not found: '+p)
        return n
    def zero(s):
        bm=s.rd((2+s.ib)*s.bs,s.zb*s.bs); z=bytes(s.zs); c=0
        # the maps are made of 16 bit words (V3: 32 bit) in the CPU's byte order
        w=4 if s.v==3 else 2
        for a in range(s.fz,s.nz):
            b=a-s.fz+1; k,=struct.unpack_from(s.e+('I' if w==4 else 'H'),bm,b//(8*w)*w)
            if not k>>(b%(8*w))&1: s.f.seek(s.off+a*s.zs); s.f.write(z); c+=1
        print(c,'free zones zeroed')
def parts(f,base=0,pre='',ext=0):
    f.seek(base*512); b=f.read(512)
    for i in range(4):
        a,t,l,n=struct.unpack_from('<B3xB3xII',b,446+16*i)
        if t and n:
            print(f'{pre}{i}: type {t:02x} start s{l} size {n} {"*" if a&0x80 else ""}')
            if t in(0x80,0x81) and not pre:
                f.seek(l*512+510)
                if f.read(2)==b'\x55\xaa': parts(f,l,f'  {i}.')
def main():
    a=sys.argv; img,_,o=a[1].partition('@'); off=int(o[1:])*512 if o.startswith('s') else int(o or 0)
    f=open(img,'r+b' if a[2]=='zero' else 'rb')
    if a[2]=='parts': return parts(f)
    fs=FS(f,off); c=a[2]
    if c=='ls':
        for n,k in sorted(fs.dir(fs.find(a[3] if len(a)>3 else '/'))):
            i=fs.ino(k); print(stat.filemode(i[0]),i[1],i[2],f'{i[5][0]>>8},{i[5][0]&255}' if (i[0]>>12) in(2,6) else i[3],n)
    elif c=='cat': sys.stdout.buffer.write(fs.data(fs.ino(fs.find(a[3]))))
    elif c=='get': open(a[4],'wb').write(fs.data(fs.ino(fs.find(a[3]))))
    elif c=='tree':
        def w(n,p):
            for x,k in sorted(fs.dir(n)):
                if x in('.','..'): continue
                i=fs.ino(k); print(stat.filemode(i[0]),i[3],p+x)
                if (i[0]>>12)==4: w(k,p+x+'/')
        w(1,'/')
    elif c=='df': print('V%d'%fs.v,'inodes',fs.ni,'zones',fs.nz,'zone size',fs.zs)
    elif c=='zero': fs.zero()
if __name__=="__main__": main()
