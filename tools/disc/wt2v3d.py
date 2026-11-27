# a World Tour zone pak -> the game's V3D1/V3T1 venue (every triangle, the disc's vertex lighting)
import sys,os,io,struct,math
import numpy as np
from PIL import Image
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
from wt import *
sys.path.insert(0,'/home/user/ghvita/tools')
pak,zone,out,maxtex=sys.argv[1],sys.argv[2],sys.argv[3],int(sys.argv[4])
from chnk import unchnk
d=unchnk(open(pak,'rb').read()); ents=pak_entries(d)
tex={}
for e in ents:
    if e['type']==qb('.tex'): tex.update(tex_dict(e['data']))
parts=[]; allp=[]
for e in ents:
    if e['type']!=qb('.scn'): continue
    mats,meshes=scene(e['data'])
    bykey={mt['key']:mt for mt in mats}
    for m in meshes:
        mat=bykey.get(m['material']) or (mats[m['material']] if m['material']<len(mats) else None)
        if m['skinned'] or not m['tris'] or mat is None: continue
        tk=next((k for k in mat['tex'] if k in tex),None)
        if tk is None: continue
        P=np.array([p if p else (0,0,0) for p in m['pos']],np.float32)
        UV=np.array([u if u else (0,0) for u in m['uv']],np.float32)
        L=np.array([ (c[1]+c[2]+c[3])/3 if c else 128 for c in m['col']],np.float32) if m['col'] and m['col'][0] else np.full(len(P),128,np.float32)
        parts.append((tk,P,UV,L,np.array(m['tris'],np.uint16))); allp.append(P)
# the game's stage space is World Tour's own (metres, y up, the crowd at +z): no transform; the band's marks are
# the zone's own start waypoints
wp=waypoints(d,zone)
if len(wp)<4: sys.exit('no band waypoints for '+zone)
marks=np.array([wp[m][0] for m in ROLES],np.float32)
R,scale,trans=np.eye(3),1.0,np.zeros(3)
recs=[];names={}
for tk,P,UV,L,T in parts:
    S=P@R.T*scale+trans
    wraps=bool((UV<-0.01).any() or (UV>1.01).any())
    rec=np.zeros(len(S),np.dtype([('p','<f4',3),('uv','<f4',2),('l','u1',4)]))
    rec['p']=S; rec['uv']=UV
    # the vertex colour is the zone's baked light (x2 range on the 360: 0x80 = full)
    rec['l'][:,0]=np.clip(L*2,0,255)
    name='%08x'%tk; names[name]=tk
    recs.append((name,rec,T.astype('<u2'),wraps))
os.makedirs(os.path.dirname(out) or '.',exist_ok=True)
with open(out+'.v3d','wb') as f:
    f.write(b'V3D1'+struct.pack('<i',len(recs))+np.asarray(marks,np.float32).tobytes()[:48].ljust(48,b'\0'))
    for name,rec,T,wraps in recs:
        f.write(name.encode().ljust(32,b'\0')+struct.pack('<iii',len(rec),len(T),int(wraps)))
        f.write(rec.tobytes()); f.write(T.tobytes())
blobs=[]
for name,tk in names.items():
    im=tex[tk]
    if max(im.size)>maxtex: im=im.resize((max(1,im.width*maxtex//max(im.size)),max(1,im.height*maxtex//max(im.size))),Image.LANCZOS)
    b=io.BytesIO(); im.save(b,'PNG',optimize=True); blobs.append((name,b.getvalue()))
with open(out+'.v3t','wb') as f:
    f.write(b'V3T1'+struct.pack('<i',len(blobs)))
    for n,b in blobs: f.write(n.encode().ljust(32,b'\0')+struct.pack('<I',len(b)))
    for n,b in blobs: f.write(b)
print('parts',len(recs),'tris',sum(len(r[2]) for r in recs),'textures',len(blobs),'v3t MB',os.path.getsize(out+'.v3t')/1e6)
