"""Draws the figures of README.md into docs/images/ (python3 docs/readme_figures.py), with the formulas the port uses.
Same drawing code as the Final Fantasy II port's README."""
import os
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "images")
import math
os.makedirs(OUT, exist_ok=True)
BG,INK,MUT,GRID='#191919','#f2f2f0','#a8a7a2','#303030'
C1,C2,C3='#338ced','#00a888','#d28e05'
F='font-family="Inter,-apple-system,Segoe UI,Helvetica,Arial,sans-serif"'
class S:
    def __init__(s,w,h,title,sub,alt):
        s.w,s.h=w,h; s.o=[f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" role="img" aria-label="{alt}" {F}><title>{alt}</title><rect width="{w}" height="{h}" rx="12" fill="{BG}"/>']
        s.t(28,38,title,20,INK,w=600); s.t(28,62,sub,14,MUT)
    def t(s,x,y,t,z=14,c=MUT,a='start',w=400): s.o.append(f'<text x="{x:.1f}" y="{y:.1f}" font-size="{z}" fill="{c}" text-anchor="{a}" font-weight="{w}">{t}</text>')
    def l(s,x0,y0,x1,y1,c=GRID,w=1,d=''): s.o.append(f'<line x1="{x0:.1f}" y1="{y0:.1f}" x2="{x1:.1f}" y2="{y1:.1f}" stroke="{c}" stroke-width="{w}"'+(f' stroke-dasharray="{d}"' if d else '')+'/>')
    def p(s,pts,c,w=2.5,step=False):
        if step: q=[pts[0]]; [q.extend([(b[0],a[1]),b]) for a,b in zip(pts,pts[1:])]; pts=q
        s.o.append(f'<polyline points="{" ".join(f"{x:.1f},{y:.1f}" for x,y in pts)}" fill="none" stroke="{c}" stroke-width="{w}" stroke-linejoin="round" stroke-linecap="round"/>')
    def r(s,x,y,w,h,c,rx=0,o=1,st='',sw=1): s.o.append(f'<rect x="{x:.1f}" y="{y:.1f}" width="{w:.1f}" height="{h:.1f}" rx="{rx}" fill="{c}" fill-opacity="{o}"'+(f' stroke="{st}" stroke-width="{sw}"' if st else '')+'/>')
    def key(s,x,y,items):
        for c,t in items: s.l(x,y-5,x+22,y-5,c,3); s.t(x+30,y,t,14,INK); x+=46+len(t)*7.6
    def save(s,n): open(os.path.join(OUT,n),'w').write('\n'.join(s.o)+'\n</svg>\n')
def axes(s,x,y,w,h,xt,yt,xl,yl,xm,ym):
    for v,t in yt: Y=y+h-h*v/ym; s.l(x,Y,x+w,Y); s.t(x-10,Y+5,t,13,a='end')
    for v,t in xt: s.t(x+w*v/xm,y+h+22,t,13,a='middle')
    s.t(x+w/2,y+h+46,xl,13,a='middle'); s.t(x,y-12,yl,13)

# --- 1: four pictures instead of one held four times
s=S(920,372,'240 pictures out of 60: the map glides','Walking at 2 game pixels per frame, on a 240 Hz screen. One dot is one picture on the screen.','Chart: the game moves the map 2 pixels every fourth picture; the port moves it half a pixel in every picture')
x,y,w,h=78,122,800,180;N=24
axes(s,x,y,w,h,[(i,str(i)) for i in range(0,25,4)],[(v,str(v)) for v in(0,4,8,12)],'pictures on the screen (240 a second)','how far the map has moved, in game pixels',N,12.6)
X=lambda i:x+w*i/N; Y=lambda v:y+h-h*v/12.6
s.p([(X(i),Y(i//4*2)) for i in range(25)],C3,2.5,True); s.p([(X(i),Y(i/2)) for i in range(25)],C1,3)
for i in range(25): s.o.append('<circle cx="%.1f" cy="%.1f" r="4" fill="%s"/>'%(X(i),Y(i/2),C1))
s.key(28,92,[(C3,'the game'),(C1,'this port')]); s.save('240-pictures.svg')

# --- 2: steady camera + gentle start: port of steady_axis() in game/lunar_video.c, one direction, 60 Hz frames
GS_RAMP=9
def steady(moves,gentle=True):
    lag=0.;hist=[];zeros=still=99;ramp=0;out=[]
    for d in moves:
        e=lag+d; starting=d and not any(hist) and still>=8 and gentle
        still=0 if d else still+1; zeros=0 if d else zeros+1
        if zeros>=8: hist=[];ramp=0
        if d or hist: hist=(hist+[d])[-32:]
        if starting: ramp=1
        if any(hist):
            n=len(hist);wt=[min(i+1,n-i) for i in range(n)]
            sp=sum(a*b for a,b in zip(wt,hist))/sum(wt); v=sp+.05*(e-sp-5*sp)
            if ramp: v=min(v,sp*ramp/GS_RAMP); ramp=ramp+1 if ramp<GS_RAMP else 0
            v=max(0.,min(v,e))
            if zeros>=2: v=min(v,e*.5)
        else: v=e if abs(e)<.6 else e*.5
        l=e-v
        if l>12: v+=l-12;l=12.
        lag=l; out.append((v,l))
    return out
walk=[0]*12+[2]*22+[0]+[2]*18+[0]+[2]*27+[0]+[2]*14+[0]*24
st=steady(walk)
print('steady: biggest lag %.1f px, walking speed after the start %.2f..%.2f, sum %.2f of %d'%(max(o[1] for o in st),min(o[0] for o in st[30:96]),max(o[0] for o in st[30:96]),sum(o[0] for o in st),sum(walk)))
s=S(920,392,'Steady camera: no hiccups while you walk','A walk with three of the one-frame stops the game makes while it loads more map. Calculated with the port\u2019s formula.','Line chart: the game camera jumps to full speed, drops to zero for single frames and stops at once; the port speeds up gently, holds an even speed and eases out')
x,y,w,h=78,132,800,190;N=len(walk)-1
axes(s,x,y,w,h,[(i,'%.1f s'%(i/60)) for i in range(0,N,18)],[(v,str(v)) for v in(0,1,2)],'time','speed of the map, in game pixels per frame',N,2.25)
X=lambda i:x+w*i/N; Y=lambda v:y+h-h*v/2.25
s.p([(X(i),Y(v)) for i,v in enumerate(walk)],C3,2.2,True); s.p([(X(i),Y(o[0])) for i,o in enumerate(st)],C1,3.5)
s.key(28,96,[(C3,'the game'),(C1,'this port')]); s.save('steady-camera.svg')

# --- 3: still softening, port of still_step() in game/presentation.c, Medium = 40 %
def soft(speeds,strength=.40):
    now=strength;out=[]
    for v in speeds:
        t=strength*max(0.,1-v); now+=max(-1/16,min(1/16,t-now)); out.append(now*100)
    return out
sf=soft([o[0] for o in st])
print('softening: gone after %d frames, back after %d'%(next(i for i,v in enumerate(sf) if v<.5)-11,next(i for i,v in enumerate(sf) if i>97 and v>39.5)-95))
s=S(920,372,'Still softening: no snap when the picture stops','The same walk as above. Calculated with the port\u2019s own formulas.','Line chart: softening fades from 40 percent to zero when a walk starts and comes back to 40 percent after it stops')
x,y,w,h=78,122,800,180
axes(s,x,y,w,h,[(i,'%.1f s'%(i/60)) for i in range(0,N,18)],[(v,'%d %%'%v) for v in(0,20,40)],'time','how much the picture is softened',N,46)
Y=lambda v:y+h-h*v/46
s.r(X(12),y,X(96)-X(12),h,'#ffffff',0,.05); s.t((X(12)+X(96))/2,y+h/2-26,'walking',14,INK,'middle')
s.t(X(5.5),y+h-14,'still',14,INK,'middle'); s.t(X(110),y+h-14,'still',14,INK,'middle')
s.p([(X(i),Y(v)) for i,v in enumerate(sf)],C1,3); s.save('still-softening.svg')

# --- 4: widescreen: the map in memory (a sketch), 256 and 398 px, 224 lines, to scale
s=S(920,486,'Widescreen: the game already knows what is beyond the edge','One cell is one 16 \u00d7 16 map tile. A sketch, not a real map from the game.','Diagram: the whole map lies in the game memory; the original picture shows 256 pixels of it, the wide picture 398; people beside the original picture are drawn by the port')
cols,rows,T=32,18,18.5; ox,oy=460-cols*T/2,82
def kind(c,r):
    if (c-6)**2/16+(r-12.5)**2/7<1: return '#3a4fae'
    if (c-24)**2/14+(r-4)**2/8<1: return '#6b6a63'
    if r==9 and 2<c<30 or c==17 and 3<r<15: return '#8a7a52'
    return '#2f6b3a'
for c in range(cols):
    for r in range(rows): s.r(ox+c*T+.5,oy+r*T+.5,T-1,T-1,kind(c,r),1,.85 if (c+r)%2 else .7)
px=T/16; cx,cy=ox+cols*T/2,oy+rows*T/2
s.r(cx-199*px,cy-112*px,398*px,224*px,C1,0,.22,C1,3); s.r(cx-128*px,cy-112*px,256*px,224*px,BG,0,0,INK,2.5)
s.t(cx,cy-112*px+22,'the original picture: 256 pixels',14,INK,'middle',600)
for u,v,own in((-60,30,1),(44,-44,1),(92,52,1),(-166,-24,0),(166,30,0),(-226,62,2),(228,-70,2)):
    q,z=cx+u*px,cy+v*px; c=(C1,INK,MUT)[own]
    s.o.append('<circle cx="%.1f" cy="%.1f" r="4.6" fill="%s"/><path d="M%.1f %.1f q6.5 -12 13 0 v8 h-13 z" fill="%s"/>'%(q,z-10,c,q-6.5,z+4,c))
yy=oy+rows*T+32
s.r(28,yy-12,14,14,C1,3); s.t(50,yy,'71 more pixels on each side, from the map in memory',14,INK)
for q,c,t in((28,INK,'on the original screen'),(228,C1,'cut off by the original screen, visible now'),(562,MUT,'waiting farther out, not in view')):
    s.o.append('<circle cx="%d" cy="%.1f" r="5" fill="%s"/>'%(q+6,yy+21,c)); s.t(q+20,yy+26,t,14,INK)
s.save('widescreen-map.svg')

# --- 5: battles: 272 px background, mirrored at its own ends (battle_sides() in game/lunar_video.c)
s=S(920,372,'Battles: the background goes on as its own mirror image','To scale from left to right. The landscape is a sketch, the widths are the game\u2019s.','Diagram: the battle background is 272 pixels wide, 256 of them were on the screen; the wide picture uses the last 16 pixels too and continues with mirrored copies on both sides')
k=2.05; x0=460-128*k; ty,by=112,262
def hill(u): return 40+22*math.sin(u/27.)+11*math.sin(u/9.+1)
def near(u): return 88+9*math.sin(u/17.+2)
def src_(u): return -1-u if u<0 else 543-u if u>271 else u
a,b=-71,327
s.o.append('<clipPath id="c"><rect x="%.1f" y="%d" width="%.1f" height="%d"/></clipPath><g clip-path="url(#c)">'%(x0+a*k,ty,(b-a)*k,by-ty))
s.r(x0+a*k,ty,(b-a)*k,by-ty,'#24365e')
for f,c in((hill,'#3d5a80'),(near,'#2f6b3a')):
    s.o.append('<polygon points="%s %.1f,%d %.1f,%d" fill="%s"/>'%(' '.join('%.1f,%.1f'%(x0+u*k,ty+f(src_(u))) for u in range(a,b+1)),x0+b*k,by,x0+a*k,by,c))
def tree(u,g):
    X_=x0+u*k; s.r(X_-3,ty+g-4,6,16,'#6d4c2f'); s.o.append('<polygon points="%.1f,%.1f %.1f,%.1f %.1f,%.1f" fill="#1f5a2a"/>'%(X_-15,ty+g,X_+15,ty+g,X_,ty+g-44))
for u,g in((26,112),(58,100),(118,104),(196,110),(238,102),(262,116)):
    tree(u,g)
    if u<=71+15: tree(-1-u,g)
    if 543-u<=327+15: tree(543-u,g)
s.o.append('</g>')
for u in(0,272): s.l(x0+u*k,ty-10,x0+u*k,by+10,INK,2,'6 5')
s.r(x0+a*k,ty,71*k,by-ty,C1,0,.20); s.r(x0+272*k,ty,55*k,by-ty,C1,0,.20); s.r(x0+256*k,ty,16*k,by-ty,C2,0,.40)
s.r(x0,ty,256*k,by-ty,BG,0,0,INK,2.5); s.r(x0+a*k,ty,398*k,by-ty,BG,0,0,C1,3)
s.t(x0+128*k,by+26,'256 pixels: the original screen',14,INK,'middle',600)
s.t(x0-35.5*k,by+26,'71, mirrored',14,C1,'middle'); s.t(x0+299.5*k,by+26,'55, mirrored',14,C1,'middle')
s.r(28,326,14,14,C2,3,.8); s.t(50,338,'16 real pixels that were always in the game, but never on the screen',14,INK)
s.save('widescreen-battle.svg')

# --- 6: smooth scaling: width of each game pixel on a 1080-line screen (224 lines -> 1080 = 4.82)
s=S(920,366,'Smooth scaling: fine lines stop pulsing','A brick wall, moving one game pixel per row, on a 1920 \u00d7 1080 screen. One small bar is one pixel of the screen.','Diagram: with plain scaling a mortar line is 5 screen pixels wide, then 4, then 5 again; with smooth scaling its width stays nearly the same, with soft edges')
R=1080/224; z=7.2; n=48
line=lambda g:(g%8)==0
def plain(sh): return [1. if line(int((i+.5)/R)+sh) else 0. for i in range(n)]
def smooth(sh):                                   # drawn at 4x, then stretched with linear filtering, as on the graphics card
    o=[]
    for i in range(n):
        p=(i+.5)/R*4-.5; j=math.floor(p); f=p-j; g=lambda q:1. if line(math.floor(q/4)+sh) else 0.
        o.append((1-f)*g(j)+f*g(j+1))
    return o
mix=lambda v:'#%02x%02x%02x'%tuple(round(a+(b-a)*v) for a,b in zip((0x8c,0x45,0x35),(0xf0,0xe0,0xc8)))
for j,(nm,f) in enumerate((('plain scaling',plain),('smooth scaling',smooth))):
    ox=28+j*446; s.t(ox,102,nm,15,C3 if j==0 else C1,w=600)
    for r,sh in enumerate((0,1,2,3,4)):
        v=f(sh); oy=116+r*42
        for i in range(n): s.r(ox+i*z,oy,z-.8,26,mix(v[i]))
        full=[]; run=0; first=v[0]>0
        for q in v+[0.]:
            if q>0: run+=q
            elif run: full.append(run); run=0
        if first: full=full[1:]
        if v[-1]>0: full=full[:-1]
        s.t(ox+n*z+10,oy+19,('%d'%full[0] if j==0 else '%.1f'%full[0]) if full else '',14,INK)
    s.t(ox+n*z+4,102,'width',13)
s.t(28,346,'The bright line is the mortar between two bricks. Numbers: its width in pixels of the screen.',13)
s.save('smooth-scaling.svg')

# --- 7: disc loading, measured (notes.txt: cd1 and cd4)
s=S(920,300,'Fast disc loading: less waiting around battles','Measured while playing, with the original drive speed and with fast loading.','Bar chart: going into a battle 3.4 seconds before and 2.3 after; back to the map 6.2 before and 5.1 after; share of play time spent waiting 29 percent before and 19 after')
for j,(nm,a,b,u,sc) in enumerate((('Into a battle',3.4,2.3,' s',37),('Back to the map',6.2,5.1,' s',37),('Share of the time spent waiting',29,19,' %',8))):
    ox=28+j*300; s.t(ox,120,nm,15,INK,w=600)
    for r,(v,c) in enumerate(((a,C3),(b,C1))): s.r(ox,136+r*40,v*sc*(.8 if j==2 else 1),28,c,4); s.t(ox+v*sc*(.8 if j==2 else 1)+10,155+r*40,('%g'%v)+u,15,INK)
s.key(28,92,[(C3,'original speed'),(C1,'fast seek + read')])
s.t(28,256,'What is left of the way back is mostly the game\u2019s own: the results of the battle and its pauses.',13)
s.save('fast-disc.svg')
