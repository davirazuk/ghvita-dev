# dump a World Tour song's <song>_performance script (or another section: argv[2] with %s for the song); needs names.txt (dbg.pak strings, "key name" a line) in the cwd. usage: perfdump.py byob,overkill [section]
import sys,struct,re; sys.path.insert(0,'/home/davirazuk/ghvita-dev/tools/disc')
import xiso_iter, chnk, qbdump
from wt import *
for l in open('names.txt'):
    k,n=l.split(); qbdump.NAMES[int(k,16)]=n
iso='/home/davirazuk/ghwt-disc/GHWT360.iso'
want=sys.argv[1].split(',')
for p,d in xiso_iter.iter_files(iso,'DATA/COMPRESSED/SONGS/'):
    sn=p.split('/')[-1].split('_')[0].lower()
    if sn not in want or not p.lower().endswith('_song.pak.xen'): continue
    u=chnk.unchnk(d) if d[:4]==b'CHNK' else d
    k=qb((sys.argv[2] if len(sys.argv)>2 else "%s_performance")%sn)
    for e in pak_entries(u):
        D=e['data']
        for s in range(28,len(D)-20,4):
            if (u32(D,s)&0xFFFF00FF)==0x00200000 and u32(D,s+4)==k:
                txt=qbdump.val(D,u32(D,s),u32(D,s+12),0,4)
                open('perf_%s.txt'%sn,'w').write(txt)
                ev=re.findall(r'Time = (\d+)\n\s*\S+ = (\S+)\n\s*Params = \{([^}]*)\}',txt)
                print(sn, 'events',len(ev))
                for t,f,pr in ev:
                    if 'drummer' in pr.lower() and 'PlaySimpleAnim' in f:
                        print('   %7.2f s'%(int(t)/1000), re.sub(r'\s+',' ',pr.strip()))
