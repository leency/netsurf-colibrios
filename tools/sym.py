import struct,bisect,sys
# Default to the build that deploy.sh archived beside the image: the tree's
# nskolibrios.elf is whatever was built LAST, and symbolizing a crash from an
# older build against it silently yields the wrong function -- the addresses
# resolve, they just do not mean anything. Pass a path as the first argument
# (ending in .elf) to override.
import os
_dflt = 'C:/ports/leency/netsurf-3.11X/netsurf311.elf'
if not os.path.exists(_dflt):
    _dflt = 'C:/ports/leency/netsurf-3.11X/netsurf-all-3.11/netsurf/nskolibrios.elf'
if len(sys.argv) > 1 and sys.argv[1].lower().endswith('.elf'):
    _dflt = sys.argv.pop(1)
sys.stderr.write('sym: %s\n' % _dflt)
d=open(_dflt,'rb').read()
e_lfanew=struct.unpack_from('<I',d,0x3c)[0]
coff=e_lfanew+4
mach,nsec,ts,psym,nsym,osz,ch=struct.unpack_from('<HHIIIHH',d,coff)
opt=coff+20
secs=[]
so=opt+osz
for i in range(nsec):
    o=so+i*40
    name=d[o:o+8].rstrip(b'\0').decode()
    vs,va,rs,pr=struct.unpack_from('<IIII',d,o+8)
    secs.append((name,va,vs,pr))
strt=psym+nsym*18
syms=[];i=0
while i<nsym:
    o=psym+i*18
    raw=d[o:o+8]
    if raw[:4]==b'\0\0\0\0':
        off=struct.unpack_from('<I',raw,4)[0]
        end=d.index(b'\0',strt+off)
        name=d[strt+off:end].decode('utf-8','replace')
    else:
        name=raw.rstrip(b'\0').decode('utf-8','replace')
    val,secn,typ,cls,naux=struct.unpack_from('<IhHBB',d,o+8)
    if 1<=secn<=nsec and cls in (2,3,6):
        # Skip the SECTION symbol (name == the section's own name). It sits at
        # the section base with the same address as the first static in it, and
        # once sorted it can win the nearest-symbol lookup for everything that
        # follows -- which is how an address inside nskg_field() came back as
        # `_nskg_release + 0x11`, a function 0x430 further on.
        if name != secs[secn-1][0]:
            syms.append((secs[secn-1][1]+val,name,secs[secn-1][0]))
    i+=1+naux
syms.sort()
addrs=[s[0] for s in syms]
# Which build this elf IS, in the same words the browser now prints at startup
# ("BUILD iend=... start=..." -- frontends/kolibrios/gui.c). If the log's line
# and this one disagree, the elf is from a different link and every symbol
# below is a confident lie; recover the flat binary from the crashed image
# instead (see the netsurf-symbolize-lost-elf note).
# Which build this elf IS, in the same words the browser prints at startup
# ("BUILD iend=... log=... main=..." -- frontends/kolibrios/gui.c). The size
# alone is not an identity: three consecutive links of this tree came out the
# same length with .text moved by 0x2a, so two addresses from different
# objects go with it. Disagreement means the elf is from a different link and
# every symbol below is a confident lie -- recover the flat binary from the
# crashed image instead (see the netsurf-symbolize-lost-elf note).
_ie = dict((s[1], s[0]) for s in syms)
sys.stderr.write("sym: iend=%08x log=%08x main=%08x  (must equal the log's BUILD line)\n"
                 % (_ie.get('___iend', 0), _ie.get('_nsk_log', 0),
                    _ie.get('_main', 0)))
for a in sys.argv[1:]:
    t=int(a,16)
    j=bisect.bisect_right(addrs,t)-1
    if j<0: print(a,'-> ?'); continue
    print("%08x -> %s + 0x%x   [%s]"%(t,syms[j][1],t-syms[j][0],syms[j][2]))
