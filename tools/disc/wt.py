# Own reader for Guitar Hero World Tour (X360) paks and scenes (layouts learnt from data + format notes)
import struct,zlib
def qb(s): return zlib.crc32(s.lower().encode())^0xffffffff
def u32(d,o): return struct.unpack_from('>I',d,o)[0]
def pak_entries(d):
    o=0;out=[]
    while o+32<=len(d):
        t,off,sz,pakn,full,short,unk,fl=struct.unpack_from('>IIIIIIII',d,o)
        if t==qb('.last'): break
        out.append(dict(type=t,data=d[o+off:o+off+sz],full=full,short=short)); o+=32
    return out
def half(h): return struct.unpack('>e',struct.pack('>H',h))[0]
def decl(fl):
    els=[];off=0
    def add(kind,size,usage,idx):
        nonlocal off; els.append((off,kind,usage,idx)); off+=size
    for i in range(((fl>>12)&3)+1): add('f4' if fl&1 else 'f3',16 if fl&1 else 12,'pos',i)
    if fl&8: add('hend' if (fl&0x28)==0x28 else 'f3',4 if (fl&0x28)==0x28 else 12,'nrm',0)
    for i in range((fl>>10)&3): add('hend',4,'bin',i)
    for i in range((fl>>8)&3): add('hend',4,'tan',i)
    skinned=bool(fl&0x80)
    if not skinned:
        if fl&2: add('u4',4,'bw',0)
        if fl&4: add('u4',4,'bi',0)
    else:
        off=0; els=[]   # stream 1 only (stream 0 in the CPU skin block)
    if fl&0x10: add('col',4,'col',0)
    if fl&0x4000: add('u4',4,'bi2',0)
    t=fl>>16;i=0
    while t:
        c=t&3
        if c:
            if fl&0x40: add('h2' if c<3 else 'h4',4 if c<3 else 8,'uv',i)
            else: add({1:'f1',2:'f2',3:'f3'}[c],4*c,'uv',i)
        t>>=2;i+=1
    return els,off,skinned
def scene(d):
    nmat=struct.unpack_from('>H',d,0x22)[0]; p=0x30; mats=[]
    for _ in range(nmat):
        W=lambda o: u32(d,p+o)
        nT,oT=W(0x88),W(0x8C)
        mats.append(dict(key=W(0),shader=W(0x70),tex=[u32(d,p+oT+4*k) for k in range(nT)]))
        p+=W(0x94)
    s=0x20+u32(d,0x24); assert u32(d,s)==0xBABEFACE
    pad=u32(d,s+4); B=s+8+pad
    H=lambda o:u32(d,B+o)
    nm=H(0x4C); oM=H(0x80); rec=0x70 if nm and H(0x8C)-H(0x80)==0x70*nm else 0x90
    meshes=[]
    for k in range(nm):
        mo=B+oM+rec*k
        def M(o):
            if rec==0x70:
                if o==0x2C: o=0x58
                elif o>=0x78: o-=0x20
                elif o>=0x44: o-=0x18
            return u32(d,mo+o)
        fl=M(0x24); els,stride,skinned=decl(fl)
        ni,nv=M(0x5C)>>16,M(0x5C)&0xFFFF
        vo=B+M(0x10)+0x20; io=B+M(0x2C)+0x20
        idx=list(struct.unpack_from('>%dH'%ni,d,io))
        pos=[];uv=[];col=[]
        for vi in range(nv):
            b=vo+vi*stride; P=None;U=None;C=None
            for off,kind,usage,i in els:
                if usage=='pos' and i==0 and kind in('f3','f4'): P=struct.unpack_from('>3f',d,b+off)
                if usage=='uv' and i==0:
                    if kind=='h2' or kind=='h4': U=tuple(half(x) for x in struct.unpack_from('>2H',d,b+off))
                    elif kind=='f2' or kind=='f3': U=struct.unpack_from('>2f',d,b+off)
                if usage=='col' and i==0: C=d[b+off:b+off+4]
            pos.append(P); uv.append(U); col.append(C)
        prim=M(0x84)
        tris=[]
        if prim==0xD:
            for q in range(0,ni-3,4): a,b_,c,e=idx[q:q+4]; tris+=[(a,b_,c),(a,c,e)]
        else:
            for q in range(0,ni-2,3): tris.append(tuple(idx[q:q+3]))
        meshes.append(dict(material=M(0x4C),flags=fl,skinned=skinned,pos=pos,uv=uv,col=col,tris=tris))
    return mats,meshes

# ---- textures (.tex dictionaries): base level only
FMT={0x12:('DXT1',4,8),0x13:('DXT3',4,16),0x14:('DXT5',4,16),0x31:('DXN',4,16),0x06:('8888',1,4),0x04:('565',1,2),0x03:('1555',1,2),0x02:('8',1,1),0x0A:('88',1,2)}
def tiled_off(x,y,pitch,lb):
    macro=((x>>5)+(y>>5)*(pitch>>5))<<(lb+7)
    micro=((x&7)+((y&6)<<2))<<lb
    off=macro+((micro&~15)<<1)+(micro&15)+((y&8)<<(3+lb))+((y&1)<<4)
    return ((off&~511)<<3)+((off&448)<<2)+(off&63)+((y&16)<<7)+(((((y&8)>>2)+(x>>3))&3)<<6)
def tex_dict(d):
    from PIL import Image
    magic,ver,hs,count,table,objects=struct.unpack_from('>IBBHII',d,0)
    assert magic==0xFACECAA7
    out={}
    for i in range(count):
        pos=table+i*0x28
        key=u32(d,pos+4)
        im=decode_image(d,pos,0)
        if im is not None: out[key]=im
    return out

def img_file(d):
    """a lone .img: its header at 0, its pixels from 0x1000"""
    return decode_image(d,0,0x1000)

def decode_image(d,pos,rel):
    from PIL import Image
    if True:
        key=u32(d,pos+4); w0,h0=struct.unpack_from('>HH',d,pos+8)
        mipoff,hdr,dsize,baseoff=struct.unpack_from('>IIII',d,pos+0x18)
        baseoff+=rel
        words=struct.unpack_from('>13I',d,hdr); f=words[7:]
        tiled=f[0]>>31; pitch=((f[0]>>22)&0x1FF)*32; fmt=f[1]&0x3F; endian=(f[1]>>6)&3
        w=(f[2]&0x1FFF)+1; h=((f[2]>>13)&0x1FFF)+1; dim=(f[5]>>9)&3
        if fmt not in FMT or dim!=1: return None
        name,bw,bpb=FMT[fmt]; wb=(w+bw-1)//bw; hb=(h+bw-1)//bw; lb=bpb.bit_length()-1
        if bpb==1: lb=0
        pb=((wb+31)//32)*32 if tiled else pitch//bw
        lin=bytearray(wb*hb*bpb)
        for y in range(hb):
            for x in range(wb):
                so=baseoff+(tiled_off(x,y,pb,lb) if tiled else (y*pb+x)*bpb)
                lin[(y*wb+x)*bpb:(y*wb+x+1)*bpb]=d[so:so+bpb]
        if endian==1:   # 8in16
            lin[0::2],lin[1::2]=lin[1::2],lin[0::2]
        elif endian==2: # 8in32
            a=bytearray(lin); lin[0::4],lin[1::4],lin[2::4],lin[3::4]=a[3::4],a[2::4],a[1::4],a[0::4]
        try:
            if name in('DXT1','DXT3','DXT5'):
                im=Image.frombytes('RGBA',(wb*4,hb*4),bytes(lin),'bcn',{'DXT1':1,'DXT3':2,'DXT5':3}[name]).crop((0,0,w,h))
            elif name=='8888': im=Image.frombytes('RGBA',(w,h),bytes(lin),'raw','ARGB')
            elif name=='8': im=Image.frombytes('L',(w,h),bytes(lin)).convert('RGBA')
            elif name in ('1555','565'):
                import numpy as np
                v=np.frombuffer(bytes(lin),dtype='<u2' if endian==1 else '>u2').reshape(hb,wb)[:h,:w].astype(np.uint32)
                if name=='1555':
                    r=(v>>10)&31; g=(v>>5)&31; b=v&31; a=np.where(v>>15,255,0)
                    rgb=[(x*255+15)//31 for x in (r,g,b)]
                else:
                    r=(v>>11)&31; g=(v>>5)&63; b=v&31; a=np.full(v.shape,255)
                    rgb=[(r*255+15)//31,(g*255+31)//63,(b*255+15)//31]
                im=Image.fromarray(np.dstack(rgb+[a]).astype('uint8'),'RGBA')
            else: return None
        except Exception as e:
            return None
        return im

# ---- band start waypoints in a zone's node QB (.nqb): {name = <zone>_TRG_Waypoint_<member>_Start, pos, angles}
ROLES=['drummer','vocalist','guitarist','bassist']
def waypoints(d, zone):
    out={}
    NAME,POS,ANG=qb('name'),qb('pos'),qb('angles')
    for e in pak_entries(d):
        if e['type'] not in (qb('.nqb'),qb('.qb')): continue
        D=e['data']
        for m in ROLES:
            k=struct.pack('>I',qb('z_%s_TRG_Waypoint_%s_Start'%(zone,m)))
            o=D.find(k)
            while o>=8 and m not in out:
                it=o-8
                if u32(D,it+4)==NAME and o%4==0:
                    p=u32(D,it+12); pos=ang=None; n=0
                    while p and p+16<=len(D) and n<64:
                        nk=u32(D,p+4); val=u32(D,p+8)
                        if nk==POS and val+16<=len(D): pos=struct.unpack_from('>3f',D,val+4)
                        if nk==ANG and val+16<=len(D): ang=struct.unpack_from('>3f',D,val+4)
                        p=u32(D,p+12); n+=1
                    if pos: out[m]=(pos,ang or (0,0,0))
                o=D.find(k,o+4)
    return out

# ---- camera shots in a zone's QBs: {name, ..., params {LockTo = <member>, Pos, Quat, FOV, ...}}
MEMBERS=['drummer','vocalist','guitarist','bassist']
def cameras(d):
    K={qb(n):n for n in ['name','params','LockTo','Pos','Quat','FOV','lookatbone','screenoffset']}
    mem={qb(m):m for m in MEMBERS}
    out=[]
    for e in pak_entries(d):
        if e['type']!=qb('.qb'): continue
        D=e['data']; n=len(D)
        def chain(p,lim=48):
            items={}
            k=0
            while p and p+16<=n and k<lim:
                t,nk,val,nx=struct.unpack_from('>IIII',D,p)
                items.setdefault(nk,(t,val,p))
                p=nx;k+=1
            return items
        for p in range(0,n-16,4):
            t,nk,val,nx=struct.unpack_from('>IIII',D,p)
            if nk!=qb('params') or ((t>>8)&0xFF)!=0x0a or val+8>n: continue
            inner=chain(u32(D,val+4))
            lk=inner.get(qb('LockTo')); pos=inner.get(qb('Pos')); qt=inner.get(qb('Quat')); fv=inner.get(qb('FOV'))
            if not (lk and pos and qt and fv) or lk[1] not in mem: continue
            # the shot's own name: an item before, whose chain reaches this one
            name=None
            for b in range(p-4,max(0,p-160),-4):
                if u32(D,b+4)==qb('name') and p in [x[2] for x in chain(b,12).values()]:
                    name=u32(D,b+8); break
            P=struct.unpack_from('>3f',D,pos[1]+4); Q=struct.unpack_from('>3f',D,qt[1]+4)
            fov=struct.unpack('>f',struct.pack('>I',fv[1]))[0]
            out.append(dict(name=name,member=mem[lk[1]],pos=P,quat=Q,fov=fov))
    return out
