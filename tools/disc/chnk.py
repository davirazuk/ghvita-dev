import zlib,struct,sys
def unchnk(d):
    if d[:4]!=b'CHNK': return d
    out=bytearray(); p=0
    while p+24<=len(d) and d[p:p+4]==b'CHNK':
        hs,cs,nxt,us,uoff=struct.unpack('>IIIII',d[p+4:p+24])
        out+=zlib.decompressobj(-15).decompress(d[p+hs:p+hs+cs])
        if nxt==0: break
        p+=nxt
    return bytes(out)
if __name__=='__main__':
    o=unchnk(open(sys.argv[1],'rb').read()); open(sys.argv[2],'wb').write(o); print(len(o))
