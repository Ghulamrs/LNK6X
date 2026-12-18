import struct, sys
def sec(path,name):
    d=open(path,'rb').read(); shoff=struct.unpack_from('<I',d,0x20)[0]; shentsize,shnum,shstrndx=struct.unpack_from('<HHH',d,0x2e)
    hdr=[struct.unpack_from('<IIIIIIIIII',d,shoff+i*shentsize) for i in range(shnum)]; sto=hdr[shstrndx][4]
    for h in hdr:
        if d[sto+h[0]:d.index(b'\0',sto+h[0])].decode()==name: return d[h[4]:h[4]+h[5]]
def units(b):
    o=0; out=[]
    while o+4<=len(b):
        ul,ver,hl=struct.unpack_from('<IHI',b,o); p=o+10+5+12
        if ver>=4: p+=1
        dirs=[]
        while b[p]!=0: e=b.index(b'\0',p); dirs.append(b[p:e].decode()); p=e+1
        p+=1; files=[]
        while b[p]!=0:
            e=b.index(b'\0',p); files.append(b[p:e].decode()); p=e+1
            for k in range(3):
                while b[p]&0x80: p+=1
                p+=1
        prog=o+10+hl; addr=None
        if b[prog]==0 and b[prog+2]==2: addr=struct.unpack_from('<I',b,prog+3)[0]
        out.append((o,ul+4,files,hex(addr) if addr is not None else '-')); o+=ul+4
    return out
for p in sys.argv[1:]:
    b=sec(p,'.debug_line'); print(p,len(b))
    for u in units(b): print('  ',u)
