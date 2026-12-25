#!/usr/bin/env python3
# hwfx.py : draws assets/hwfx.png and hwfx_s.png (half the size: a hand-held's, a phone's, a browser's) and their .txt, what a note does on the highway (src/hitfx.inc). All of it worked out here, no
# picture of anybody's in it. usage: hwfx.py [OUT] (assets/)
# The fire: tongues that leap, torn by noise racing up through them. A burst (a note hit: it leaps in three pictures, stands, is eaten away from its tips down and goes out on the cup) and a steady one that
# goes round. (It came off the cup as it went: half of its time it was a flame with a point under it, floating over the neck)
import os, sys
import numpy as np
from PIL import Image
W,H=160,256; OUT=(sys.argv[1] if len(sys.argv)>1 else os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','assets'))+'/'
yy,xx=np.mgrid[0:H,0:W].astype(np.float64); X=(xx+0.5-W/2)/(W/2); Y=1-(yy+0.5)/H          # (across -1..1; up 0..1)
class Noise:            # value noise, going round in both ways every P cells
    def __init__(s,seed,P=32): s.P=P; s.g=np.random.default_rng(seed).random((P,P))
    def __call__(s,x,y):
        i=np.floor(x).astype(int); j=np.floor(y).astype(int); f=x-i; g=y-j; f=f*f*f*(f*(f*6-15)+10); g=g*g*g*(g*(g*6-15)+10); P=s.P
        a=s.g[j%P,i%P]; b=s.g[j%P,(i+1)%P]; c=s.g[(j+1)%P,i%P]; d=s.g[(j+1)%P,(i+1)%P]; return (a*(1-f)+b*f)*(1-g)+(c*(1-f)+d*f)*g
N=[Noise(k) for k in range(20,28)]
def fbm(k,x,y,o=4):
    v=0; a=0.5; 
    for i in range(o): v=v+a*(N[(k+i)%8](x*2**i+7.3*i,y*2**i+3.1*i)-0.5); a*=0.55
    return v
def ss(a,b,x): q=np.clip((x-a)/(b-a),0,1); return q*q*(3-2*q)
def picture(t,tall,off,hot,ph,tongues,gone=0):
    # t: seconds. tall: how high; off: how far it's come off the cup; hot: how bright; gone: how much of it is eaten away
    up=t*4.2                                                    # (how fast it races up, in its own height)
    wx=0.30*fbm(0,X*1.9+ph,Y*2.5-up*1.15,3)*(0.10+1.55*Y)+0.12*fbm(2,X*4.6+ph,Y*5.0-up*1.7,3)*(0.20+1.2*Y); wy=0.12*fbm(4,X*3.4-ph,Y*3.2-up*1.3,3)
    x=X+wx*1.9; y=(Y+wy*np.clip(Y*4,0,1)-off)/max(tall,1e-3)
    d=np.zeros_like(X)
    for (cx,w,h,p) in tongues:
        # (a drop: narrow where it comes out of the cup, widest a fifth of the way up, drawn out to a point)
        s=(0.09*np.sin(t*31+p*5)+0.06*np.sin(t*53+p*9))*np.clip(y,0,1); yh=np.clip(y/h,0,1.4); r=w*(0.55+0.45*ss(0,0.26,yh))*np.clip(1-yh,0,1)**0.85+1e-4; c=cx*ss(0.0,0.5,y)
        d=np.maximum(d,np.clip(1-np.abs(x-c-s)/r,0,1)**0.85*(yh<1))
    d*=ss(-0.04,0.05,y)
    if off>0: d*=ss(0,0.45,y+0.02)
    # torn: holes and edges eaten out of it, more the higher
    e=0.5+1.0*fbm(1,X*4.2+ph*2,Y*3.2-up*1.5,4); e2=0.5+1.0*fbm(5,X*9.0-ph,Y*5.8-up*2.0,3); yc=np.clip(y,0,1.2)
    body=np.clip(d*1.30-(0.20+0.66*yc+gone*(0.25+1.5*yc))*(0.60*e+0.40*e2),0,1)
    # how hot it is there: a small heart low down, streaks running up, cooler to the edges and the tips
    core=np.clip(d*1.9-0.62,0,1)**1.3*np.exp(-np.clip(yc-0.06,0,2)/0.26)
    T=ss(0.0,0.30,body)*(0.16+0.52*body+0.80*core)*(0.45+1.15*(0.55*e+0.45*e2))
    return np.clip(T,0,1.6)*hot
def film_burst(seed,n=16,secs=0.36):
    rng=np.random.default_rng(seed); tg=[(0.0,0.42,1.0,0.3)]+[(s*(0.12+0.08*rng.random()),0.29+0.07*rng.random(),0.52+0.26*rng.random(),rng.random()*6) for s in (-1,1)]+[((rng.random()-0.5)*0.22,0.24,0.86,rng.random()*6),((rng.random()-0.5)*0.30,0.24,0.40,rng.random()*6)]
    o=[]
    for i in range(n):
        q=(i+0.35)/n; t=q*secs; tall=(0.46+0.50*(1-np.exp(-q/0.09)))*(1-0.42*ss(0.34,1.0,q)); hot=1.10*(1-ss(0.50,1.02,q)**1.3)
        o.append(picture(t+seed*0.37,tall,0,hot,seed*1.7,tg,0.85*ss(0.30,0.98,q)))
    return np.array(o)
def film_steady(seed,n=16,secs=0.62):
    # (goes round: two of itself, a turn apart, one coming as the other goes)
    tg=[(0.0,0.40,0.86,0.4),(-0.15,0.28,0.50,2.0),(0.16,0.27,0.60,4.1),(0.05,0.22,0.76,1.1),(-0.06,0.24,0.68,5.3)]; o=[]
    for i in range(n):
        q=i/n; a=picture(q*secs+3,0.80,0,0.96,2.2,tg); b=picture(q*secs+3-secs,0.80,0,0.96,2.2,tg); w=ss(0,1,(q-0.55)/0.45); o.append(a*(1-w)+b*w)
    return np.array(o)
def colour(T):
    # deep orange, orange, yellow, white: by how hot; the edges thin out as fire's do
    t=np.clip(T,0,1.6); r=1.0*ss(0.02,0.62,t); g=0.80*ss(0.14,1.10,t)**1.3+0.06*ss(0.04,0.5,t); b=0.70*ss(0.72,1.45,t)**1.5; return np.clip(np.stack([r,g,b],-1),0,1)
def sheet_all(full):
    """RGBA, black where nothing is: it's all added to the picture. The fire first (two bursts and the steady one, 8 x 2 pictures each), then the rest down the right side"""
    from PIL import Image
    k=1 if full else 0.5; w,h=int(W*k),int(H*k); films=[film_burst(1),film_burst(6),film_steady(2)]; AW=2048 if full else 1024; AH=2048 if full else 1024; o=np.zeros((AH,AW,3)); at={}
    foot=ss(0.0,0.10,Y-0.10*X*X*4)*(0.55+0.45*ss(0.0,0.22,Y))          # (round where it stands, and thin there: no flat edge)
    for n,F in enumerate(films):
        for i,f in enumerate(F):
            c=colour(f*foot)
            if not full: c=c.reshape(h,2,w,2,3).mean((1,3))
            y0,x0=n*2*h+(i//8)*h,(i%8)*w; o[y0:y0+h,x0:x0+w]=c
        at[('fire_a','fire_b','fire_hold')[n]]=(0,n*2*h,8*w,2*h)
    x0=8*w+int(16*k); y0=int(8*k); S=int(512*k)
    def put(name,im,y): im=np.asarray(im); im=im[...,None]*np.ones(3) if im.ndim==2 else im; H_,W_=im.shape[:2]; o[y:y+H_,x0:x0+W_]=im; at[name]=(x0,y,W_,H_); return y+H_+int(16*k)
    yy2,xx2=np.mgrid[0:S,0:S]; u=(xx2+0.5)/S*2-1; v=(yy2+0.5)/S*2-1; r=np.hypot(u,v); a=np.arctan2(v,u)
    # a pool of light on the board: bright in the middle, long soft arms
    y1=put('pool',np.clip((np.exp(-(r/0.20)**2)*0.55+np.exp(-(r/0.42)**1.7)*0.62)*ss(1.0,0.55,r),0,1),y0)
    # a shock wave: one thin bright edge, what's behind it fading inwards
    y1=put('wave',np.clip(np.exp(-((r-0.86)/0.022)**2)+0.42*ss(0.35,0.86,r)**3*(r<0.86)+0.25*np.exp(-np.clip(r-0.86,0,1)/0.035)*(r>=0.86),0,1)*ss(1.0,0.965,r),y1)
    # a glint: four long thin rays and four short
    def ray(ang,ln,wd): c,s=np.cos(ang),np.sin(ang); p=np.abs(u*c+v*s); q=np.abs(-u*s+v*c); return np.exp(-(q/(wd*(1-np.clip(p/ln,0,0.97))))**2)*np.clip(1-p/ln,0,1)**1.6
    g=np.exp(-(r/0.05)**2)+0.55*np.exp(-(r/0.13)**1.4)
    for i in range(4): g=g+(0.95 if i%2==0 else 0.5)*ray(i*np.pi/4+0.10,0.96 if i%2==0 else 0.5,0.016 if i%2==0 else 0.013)
    y1=put('glint',np.clip(g,0,1)*ss(1,0.9,r),y1)
    sw,sh=int(64*k),int(256*k); ys,xs=np.mgrid[0:sh,0:sw]; us=(xs+0.5)/sw*2-1; vs=(ys+0.5)/sh          # a spark: its head at the top, its tail thinning
    put('streak',np.clip(np.exp(-(us/(0.10+0.30*np.exp(-((vs-0.10)/0.07)**2)+0.18*(1-vs)))**2)*(ss(0,0.06,vs)*(1-vs)**1.5+0.9*np.exp(-((vs-0.10)/0.055)**2-(us/0.34)**2))*ss(1,0.7,np.abs(us)),0,1),y1)
    x0=int(16*k); y1=3*2*h+int(8*k)
    # a beam of a held note: a current running along it (goes round top to bottom)
    bw,bh=int(128*k),int(480*k); yb,xb=np.mgrid[0:bh,0:bw]; ub=(xb+0.5)/bw*2-1; vb=(yb+0.5)/bh; n1=0
    for i,(fr,am) in enumerate(((1,0.20),(2,0.13),(4,0.08),(7,0.05))): n1=n1+am*np.sin(2*np.pi*(vb*fr+[0.1,0.43,0.72,0.27][i]))
    c1=np.exp(-((ub-n1*0.9)/0.10)**2); c2=np.exp(-((ub+n1*0.8+0.10*np.sin(2*np.pi*(vb*3+0.3)))/0.07)**2); put('current',np.clip(0.95*c1+0.7*c2+0.35*np.exp(-((ub-n1*0.3)/0.34)**2),0,1)*ss(1,0.72,np.abs(ub)),y1)
    return np.clip(o,0,1),at
if __name__=='__main__':
    for full in (True,False):
        o,at=sheet_all(full); im=(o*255+0.5).astype(np.uint8); a=im.max(-1); rgba=np.dstack([im,a]); n=OUT+('hwfx' if full else 'hwfx_s'); Image.fromarray(rgba).save(n+'.png',optimize=True); open(n+'.txt','w').write(''.join('%s %d %d %d %d\n'%(k,*v) for k,v in at.items())); print(n,o.shape,at)
