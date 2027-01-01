#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Make a MINIX V1 file system (14 character names) from other MINIX images and host files.
usage: mkmfs.py OUT[@sN] BLOCKS INODES SPEC...
  DEST=IMG[@sN][:PATH]           merge PATH of a MINIX image into the folder DEST
  DEST=file:HOSTFILE[,MODE[,UID,GID]]   put a host file there (octal mode)
  DEST=tree:HOSTDIR[,UID,GID]    merge a host folder
  DEST=dir[,MODE]                make a folder
  DEST=b|c:MAJOR,MINOR[,MODE]    make a device node
  -PATH                          remove a file
Owner, mode, time, device nodes and hard links stay. Later SPECs win.
MFS_BE=2 in the environment: big endian, maps of 16 bit words (68000).
MFS_BE=4: big endian, maps of 32 bit words (SPARC). Default: little endian.
"""
import sys,os,struct,time
NOW=int(time.time())
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
from mfs import FS
E='>' if os.environ.get('MFS_BE') else '<'
X={'':0,'4':3}.get(os.environ.get('MFS_BE',''),1)  # byte order inside a map word
class N:
    def __init__(s,mode,uid=0,gid=0,t=0,data=b'',rdev=0): s.mode,s.uid,s.gid,s.t,s.data,s.rdev,s.kids,s.ino=mode,uid,gid,t,data,rdev,{},0
    isdir=property(lambda s:s.mode>>12==4)
root=N(0o40755)
def walk(p,make=False):
    n=root
    for c in [x for x in p.split('/') if x]:
        if c not in n.kids:
            if not make: raise SystemExit('no '+p)
            n.kids[c]=N(0o40755,2,0,NOW)
        n=n.kids[c]
    return n
def merge(dst,fs,ino,seen):
    i=fs.ino(ino); dst.mode,dst.uid,dst.gid,dst.t=i[0],i[1],i[2],i[4]
    for name,k in fs.dir(ino):
        if name in('.','..'): continue
        if k in seen and not seen[k].isdir: dst.kids[name]=seen[k]; continue
        j=fs.ino(k); ty=j[0]>>12
        if ty==4:
            if name not in dst.kids or not dst.kids[name].isdir: dst.kids[name]=N(j[0])
            merge(dst.kids[name],fs,k,seen)
        else:
            x=N(j[0],j[1],j[2],j[4],fs.data(j) if ty==8 else b'',j[5][0] if ty in(2,6) else 0); dst.kids[name]=x; seen[k]=x
def main():
    out,blocks,inodes,*specs=sys.argv[1:]; blocks,inodes=int(blocks),int(inodes); out,_,o=out.partition('@s'); off=int(o or 0)*512
    for s in specs:
        if s[0]=='-': d,_,b=s[1:].strip('/').rpartition('/'); walk(d).kids.pop(b); continue
        dst,src=s.split('=',1)
        if src.startswith('dir'): walk(dst,True).mode=0o40000|int((src+',755').split(',')[1],8)
        elif src[:2] in('b:','c:'):
            a=src[2:].split(','); d,_,b=dst.strip('/').rpartition('/')
            walk(d,True).kids[b]=N((0o60000 if src[0]=='b' else 0o20000)|int(a[2] if len(a)>2 else '644',8),t=NOW,rdev=int(a[0])<<8|int(a[1]))
        elif src.startswith('tree:'):
            h,*m=src[5:].split(','); u,g=(int(m[0]),int(m[1])) if len(m)>1 else (2,2)
            for top,ds,fs_ in os.walk(h):
                rel=os.path.relpath(top,h); d=walk(dst+'/'+('' if rel=='.' else rel),True); d.uid,d.gid=u,g
                for b in fs_:
                    st=os.stat(top+'/'+b); d.kids[b]=N(0o100000|st.st_mode&0o755,u,g,int(st.st_mtime),open(top+'/'+b,'rb').read())
        elif src.startswith('file:'):
            f,*m=src[5:].split(','); d,_,b=dst.strip('/').rpartition('/'); st=os.stat(f)
            walk(d,True).kids[b]=N(0o100000|int(m[0] if m else '644',8),int(m[1]) if len(m)>1 else 0,int(m[2]) if len(m)>2 else 0,int(st.st_mtime),open(f,'rb').read())
        else:
            img,_,p=src.partition(':'); img,_,so=img.partition('@s'); fs=FS(open(img,'rb'),int(so or 0)*512); ino=fs.find(p or '/')
            if fs.ino(ino)[0]>>12==4: merge(walk(dst,True),fs,ino,{})
            else: j=fs.ino(ino); d,_,b=dst.strip('/').rpartition('/'); walk(d,True).kids[b]=N(j[0],j[1],j[2],j[4],fs.data(j))
    inodes=(inodes+31)//32*32; ib=(inodes+1+8191)//8192; zb=(blocks+8191)//8192; fz=2+ib+zb+inodes//32
    img=bytearray(blocks*1024); cur=[fz]; order=[]
    def num(n,par):
        if n.ino: n.links+=1; return
        order.append(n); n.ino=len(order); n.links=1; n.par=par
        if n.isdir:
            n.links=2+sum(k.isdir for k in n.kids.values())
            for k in n.kids.values():
                if k.isdir: num(k,n); 
            for k in n.kids.values():
                if not k.isdir: num(k,n)
    num(root,root)
    if len(order)>inodes: raise SystemExit(f'{len(order)} inodes needed')
    def z():
        cur[0]+=1
        if cur[0]>blocks: raise SystemExit('file system is full')
        return cur[0]-1
    def put(d):
        a=[]
        for k in range(0,len(d),1024): x=z(); b=d[k:k+1024]; img[x*1024:x*1024+len(b)]=b; a.append(x)
        return a
    for n in order:
        if n.isdir:
            e=[('.',n.ino),('..',n.par.ino)]+[(k,v.ino) for k,v in sorted(n.kids.items())]
            n.data=b''.join(struct.pack(E+'H14s',i,k.encode('latin1')) for k,i in e)
        a=put(n.data); zs=a[:7]+[0]*(7-len(a[:7])); r=a[7:]; ind=dbl=0
        if r: ind=put(struct.pack(f'{E}{len(r[:512])}H',*r[:512]))[0]; r=r[512:]
        if r: dbl=put(struct.pack(f'{E}{(len(r)+511)//512}H',*[put(struct.pack(f'{E}{len(r[k:k+512])}H',*r[k:k+512]))[0] for k in range(0,len(r),512)]))[0]
        if n.rdev: zs[0]=n.rdev
        p=(2+ib+zb)*1024+(n.ino-1)*32
        struct.pack_into(E+'HHIIBB9H',img,p,n.mode,n.uid,len(n.data),n.t,n.gid&255,min(n.links,127),*zs,ind,dbl)
    struct.pack_into(E+'HHHHHHIH',img,1024,inodes,blocks,ib,zb,fz,0,(7+512+512*512)*1024,0x137F)
    def bits(at,nblk,used,total):
        for b in range(nblk*8192):
            if b<used or b>=total: img[at+(b//8^X)]|=1<<(b&7)
    bits(2048,ib,len(order)+1,inodes+1); bits((2+ib)*1024,zb,cur[0]-fz+1,blocks-fz+1)
    f=open(out,'r+b' if os.path.exists(out) else 'wb'); f.seek(off); f.write(img); f.close()
    print(f'{out}: {len(order)}/{inodes} inodes, {cur[0]}/{blocks} blocks')
main()
