# extract files from an Xbox 360 disc image (XDVDFS) whose path matches a prefix
import struct,sys,os
iso,prefix,outdir=sys.argv[1],sys.argv[2],sys.argv[3]
f=open(iso,'rb'); SECT=2048; base=None
for off in (0x0,0xFD90000,0x2080000,0x18300000):
    f.seek(off+32*SECT)
    if f.read(20)==b'MICROSOFT*XBOX*MEDIA': base=off; break
f.seek(base+32*SECT+20); rs,rz=struct.unpack('<II',f.read(8))
def walk(sec,size,pre):
    f.seek(base+sec*SECT); d=f.read(size); st=[0]; seen=set()
    while st:
        o=st.pop()*4
        if o in seen or o+14>len(d): continue
        seen.add(o); l,r,s,sz,at,nl=struct.unpack('<HHIIBB',d[o:o+14])
        if l==0xFFFF: continue
        n=d[o+14:o+14+nl].decode('latin1')
        if l: st.append(l)
        if r: st.append(r)
        p=pre+n
        if at&0x10:
            if sz: walk(s,sz,p+'/')
        elif p.lower().startswith(prefix.lower()):
            os.makedirs(os.path.join(outdir,os.path.dirname(p)),exist_ok=True)
            f2=open(os.path.join(outdir,p),'wb'); pos=f.tell(); f.seek(base+s*SECT); f2.write(f.read(sz)); f.seek(pos); f2.close()
walk(rs,rz,'')
