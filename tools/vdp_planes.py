#!/usr/bin/env python3
"""vdp_planes.py: decode planes A/B (+ the window, which replaces plane A where it is) from a --dump folder (vram.bin, vdp-registers.bin, vsram.be16, cram9.be16).
Writes one PNG: plane A | plane B | who is on top (red = A, blue = B; light = high priority).
Usage: python3 tools/vdp_planes.py work/measure/<dump> out.png   (needs Pillow + numpy)
Made Dec 6 2026 for the Takkar flash: showed roofs/bricks/shadows on plane A, floor on plane B."""
import sys, struct, numpy as np
from PIL import Image
d=sys.argv[1]; out=sys.argv[2]
vram=np.frombuffer(open(d+'/vram.bin','rb').read(),np.uint8)
reg=open(d+'/vdp-registers.bin','rb').read()
import os
def u16s(base, n):   # Lunar --dump: <base>.be16 (big-endian); probe dumps: <base>-host-u16.bin (little-endian)
    if os.path.exists(d+'/'+base+'.be16'): return struct.unpack('>%dH'%n, open(d+'/'+base+'.be16','rb').read()[:2*n])
    if os.path.exists(d+'/'+base+'-host-u16.bin'): return struct.unpack('<%dH'%n, open(d+'/'+base+'-host-u16.bin','rb').read()[:2*n])
    return None
vs=u16s('vsram',40)
h40=(reg[12]&0x81)!=0; W=320 if h40 else 256; H=224
sz=reg[16]; pw={0:32,1:64,3:128}[sz&3]; ph={0:32,1:64,3:128}[(sz>>4)&3]
A=(reg[2]&0x38)<<10; B=(reg[4]&7)<<13; HS=(reg[13]&0x3f)<<10
print(d,'W',W,'reg11',hex(reg[11]),'reg12',hex(reg[12]),'plane',pw,ph,'win',reg[17],reg[18],'A',hex(A),'B',hex(B),'vs',vs[0],vs[1])
def rd(a): return int(vram[a&0xffff])<<8|int(vram[(a+1)&0xffff])
def plane(base,which):
    img=np.zeros((H,W),np.int32); pri=np.zeros((H,W),np.uint8)
    hmode=reg[11]&3; vmode=(reg[11]>>2)&1
    for y in range(H):
        if hmode==0: hs=rd(HS+which*2)
        elif hmode==2: hs=rd(HS+(y&~7)*4+which*2)
        else: hs=rd(HS+y*4+which*2)
        hs&=0x3ff
        for x in range(W):
            v=vs[which if not vmode else ((x>>4)*2+which)]&0x3ff
            px=(x-hs)%(pw*8); py=(y+v)%(ph*8)
            e=rd(base+((py>>3)*pw+(px>>3))*2)
            t=e&0x7ff; pal=(e>>13)&3; tx=px&7; ty=py&7
            if e&0x800: tx=7-tx
            if e&0x1000: ty=7-ty
            b=vram[(t*32+ty*4+(tx>>1))&0xffff]; c=(b&15) if tx&1 else b>>4
            img[y,x]=pal*16+c if c else -1; pri[y,x]=e>>15
    return img,pri
a,ap=plane(A,0); b,bp=plane(B,1)
# Window (Vay's side panel): replaces plane A inside its area, never scrolls (Dec 7).
WB=((reg[3]&0x3C) if h40 else (reg[3]&0x3E))<<10; wcells=64 if h40 else 32
whp=(reg[17]&0x1F)*16; wvp=(reg[18]&0x1F)*8
def in_win(x,y):
    hx = x>=whp if reg[17]&0x80 else x<whp
    vy = y>=wvp if reg[18]&0x80 else y<wvp
    return hx or vy
nwin=0
for y in range(H):
    for x in range(W):
        if in_win(x,y):
            nwin+=1
            e=rd(WB+((y>>3)*wcells+(x>>3))*2); t=e&0x7ff; pal=(e>>13)&3; tx=x&7; ty=y&7
            if e&0x800: tx=7-tx
            if e&0x1000: ty=7-ty
            bb=vram[(t*32+ty*4+(tx>>1))&0xffff]; c=(bb&15) if tx&1 else bb>>4
            a[y,x]=pal*16+c if c else -1; ap[y,x]=e>>15
if nwin: print('window: %d px (reg17 %02x reg18 %02x) shown in the plane A panel'%(nwin,reg[17],reg[18]))
cram=u16s('cram9',64) or u16s('cram',64)
def col(i):
    if cram is None: return ((i*37)%256,(i*91)%256,(i*53)%256)
    c=cram[i]; return (((c>>1)&7)*36,((c>>5)&7)*36,((c>>9)&7)*36)
ia=Image.new('RGB',(W,H)); ib=Image.new('RGB',(W,H)); src=Image.new('RGB',(W,H))
for y in range(H):
    for x in range(W):
        ia.putpixel((x,y),col(a[y,x]) if a[y,x]>=0 else (255,0,255))
        ib.putpixel((x,y),col(b[y,x]) if b[y,x]>=0 else (255,0,255))
        # who is on top (ignoring sprites): A wins if opaque and (pri A >= pri B)
        if a[y,x]>=0 and (ap[y,x]>=bp[y,x] or b[y,x]<0): src.putpixel((x,y),(255,80,80) if ap[y,x] else (200,0,0))
        elif b[y,x]>=0: src.putpixel((x,y),(80,80,255) if bp[y,x] else (0,0,200))
        else: src.putpixel((x,y),(0,0,0))
s=3
row=Image.new('RGB',(W*3*s,H*s))
for i,im in enumerate([ia,ib,src]): row.paste(im.resize((W*s,H*s),Image.NEAREST),(i*W*s,0))
row.save(out)
na=(a>=0).sum(); top=sum(1 for y in range(H) for x in range(W) if a[y,x]>=0 and (ap[y,x]>=bp[y,x] or b[y,x]<0))
print('A opaque %.0f%%  A on top %.0f%%'%(100*na/(W*H),100*top/(W*H)))
