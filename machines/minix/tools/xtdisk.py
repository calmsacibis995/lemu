# SPDX-License-Identifier: GPL-2.0-or-later
# usage: xtdisk.py OUT.img PART.img ...   a 306x4x17 XT disk with MINIX partitions; the first starts at sector 34
import sys,struct
SZ=306*4*17; d=bytearray(SZ*512); st=34
def chs(s): c,r=divmod(s,68); h,q=divmod(r,17); return bytes([h,(q+1)|((c>>2)&0xc0),c&255])
for slot,f in enumerate(sys.argv[2:]):
    fs=open(f,'rb').read(); n=len(fs)//512; assert st+n<=SZ,(f,st,n); d[st*512:st*512+len(fs)]=fs
    d[0x1be+16*slot:0x1ce+16*slot]=b'\0'+chs(st)+b'\x40'+chs(st+n-1)+struct.pack('<II',st,n); print(f,'start',st,'size',n); st+=n
d[510:512]=b'\x55\xaa'; open(sys.argv[1],'wb').write(d)
