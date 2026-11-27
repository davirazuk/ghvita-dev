# list an Xbox 360 disc image (XDVDFS): path, size
import struct,sys
f=open(sys.argv[1],'rb')
SECT=2048
base=None
for off in (0x0, 0xFD90000, 0x2080000, 0x18300000):
    f.seek(off+32*SECT); h=f.read(20)
    if h==b'MICROSOFT*XBOX*MEDIA': base=off; break
assert base is not None,'no XDVDFS header'
f.seek(base+32*SECT+20); root_sec,root_size=struct.unpack('<II',f.read(8))
out=[]
def walk(sec,size,prefix):
    f.seek(base+sec*SECT); d=f.read(size)
    stack=[0]
    seen=set()
    while stack:
        o=stack.pop()*4
        if o in seen or o+14>len(d): continue
        seen.add(o)
        l,r,s,sz,attr,nl=struct.unpack('<HHIIBB',d[o:o+14])
        if l==0xFFFF: continue
        name=d[o+14:o+14+nl].decode('latin1')
        if l: stack.append(l)
        if r: stack.append(r)
        if attr&0x10:
            if sz: walk(s,sz,prefix+name+'/')
        else:
            out.append((prefix+name,sz,s))
walk(root_sec,root_size,'')
for p,sz,s in sorted(out): print(sz,p)
