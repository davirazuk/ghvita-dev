# dump a QB section (World Tour layout: items 0x0001TT00 name value next) with names from dbg.pak
import sys,struct
sys.path.insert(0,'tools')
from wt import *
NAMES={}
def load_names(path='dbg_names.txt'):
    for n in open(path).read().split('\n'):
        if n: NAMES.setdefault(qb(n),n)
        b=n.split('/')[-1]
        if b: NAMES.setdefault(qb(b),b)
def nm(k): return NAMES.get(k,'0x%08x'%k)
def f32(u): return struct.unpack('>f',struct.pack('>I',u))[0]
def val(D,t,v,depth,maxd):
    tt=(t>>8)&0xFF
    if tt==0x01: return str(struct.unpack('>i',struct.pack('>I',v))[0])
    if tt==0x02: return '%.3f'%f32(v)
    if tt==0x0D or tt==0x1A or tt==0x0B: return nm(v)
    if tt==0x05: return '(%.2f, %.2f)'%struct.unpack_from('>2f',D,v+4)
    if tt==0x06: return '(%.2f, %.2f, %.2f)'%struct.unpack_from('>3f',D,v+4)
    if tt==0x03 or tt==0x04:
        e=D.find(b'\0',v); return repr(D[v:e][:60].decode('latin1'))
    if tt==0x0A: return struct_(D,u32(D,v+4),depth+1,maxd)
    if tt==0x0C: return array(D,v,depth+1,maxd)
    return '<t%02x %08x>'%(tt,v)
def struct_(D,p,depth,maxd):
    if depth>maxd: return '{...}'
    out=[]; n=0
    while p and p+16<=len(D) and n<80:
        t,k,v,nx=struct.unpack_from('>IIII',D,p)
        out.append('%s%s = %s'%('  '*depth, nm(k) if k else '(flag)', val(D,t,v,depth,maxd)))
        p=nx; n+=1
    return '{\n'+'\n'.join(out)+'\n'+'  '*(depth-1)+'}'
def array(D,v,depth,maxd):
    t,cnt,first=struct.unpack_from('>III',D,v)
    tt=(t>>8)&0xFF
    if cnt==0: return '[]'
    offs=[first] if cnt==1 else list(struct.unpack_from('>%dI'%cnt,D,first))
    items=[]
    for o in offs[:60]:
        if tt==0x0A: items.append(struct_(D,u32(D,o+4),depth+1,maxd))
        elif tt==0x02: items.append('%.3f'%f32(o))
        elif tt==0x01: items.append(str(o))
        elif tt in (0x0D,0x1A): items.append(nm(o))
        elif tt==0x06: items.append('(%.2f, %.2f, %.2f)'%struct.unpack_from('>3f',D,o+4))
        elif tt==0x05: items.append('(%.2f, %.2f)'%struct.unpack_from('>2f',D,o+4))
        else: items.append('<a%02x>'%tt)
    return '[\n'+'\n'.join('  '*depth+x for x in items)+(' ...' if cnt>60 else '')+'\n'+'  '*(depth-1)+']'
def find_section(buf, name):
    k=qb(name); res=[]
    for e in pak_entries(buf):
        if e['type']!=qb('.qb'): continue
        D=e['data']
        for o in range(28,len(D)-20,4):
            t=u32(D,o)
            if (t&0xFFFF00FF)==0x00200000 and u32(D,o+4)==k:
                res.append((D,o))
    return res
