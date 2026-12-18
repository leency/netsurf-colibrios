#!/usr/bin/env python3
"""Check the fflate-gunzip rewrite (nsk_jsfix.c) and nsk_zlib_inflate_into()
(nsk_zlib.c) that it calls.

Usage: python gunzipcheck.py <bundle.js>

Two halves, because the builtin lives in the browser's duktape layer and
cannot run under qjstest.exe:

1. C: inflatetest.exe is built against the ColibriOS SDK's zlib sources and
   fed gzip vectors made here by Python's own gzip module -- every level,
   stored blocks, an empty member, FNAME/FEXTRA headers, a corrupted and a
   truncated stream -- and must reproduce Python's output exactly, refuse a
   buffer one byte short, and refuse the broken ones.

2. JS: fflate is cut out of the bundle, rewritten with jsfixtest.exe, and
   qjstest.exe runs the original and the rewritten gunzipSync() side by
   side over the same vectors, with __nsInflateInto() stood in by fflate's
   own raw inflater under the builtin's contract (undefined unless the
   stream finishes inside the buffer). Results, lengths, backing buffer
   sizes and exception messages must all match, and the guard must actually
   have been taken.

Needs mingw32/ (fetch-mingw.sh), jsfixtest.exe and qjstest.exe.
"""
import gzip
import io
import os
import random
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ZLIB = 'C:/Kolibri/git/contrib/sdk/sources/zlib'
ZSRC = ['adler32', 'compress', 'crc32', 'deflate', 'inffast', 'inflate',
        'inftrees', 'trees', 'uncompr', 'zutil']
H = os.path.join(HERE, '..', 'netsurf-all-3.11', 'netsurf', 'content',
                 'handlers')
WORK = os.path.join(HERE, 'gunzipcheck.tmp')


def header_len(gz):
    flags = gz[3]
    n = 10
    if flags & 4:
        n += (gz[10] | gz[11] << 8) + 2
    for bit in (8, 16):
        if flags & bit:
            while gz[n] != 0:
                n += 1
            n += 1
    if flags & 2:
        n += 2
    return n


def vectors():
    rnd = random.Random(20260913)
    text = b''.join(b'{"_":"langPackString","key":"Key%d","value":"Value %d"},'
                    % (i, rnd.randrange(10 ** 6)) for i in range(24000))
    datas = {
        'empty': b'',
        'one': b'a',
        'rand100': bytes(rnd.randrange(256) for _ in range(100)),
        'rand70k': bytes(rnd.randrange(256) for _ in range(70000)),
        'text300k': text[:300000],
        'text1m': text + text[:200000],
    }
    out = []
    for name, data in datas.items():
        for level in (0, 1, 6, 9):
            out.append(('%s-l%d' % (name, level),
                        gzip.compress(data, compresslevel=level, mtime=0),
                        data, True))
    buf = io.BytesIO()
    with gzip.GzipFile(filename='langpack.json', mode='wb', fileobj=buf,
                       mtime=0) as g:
        g.write(datas['text300k'])
    out.append(('fname', buf.getvalue(), datas['text300k'], True))
    gz = bytearray(gzip.compress(datas['rand70k'], mtime=0))
    gz[3] |= 4
    extra = b'\x05\x00hello'
    gz[10:10] = extra
    out.append(('fextra', bytes(gz), datas['rand70k'], True))
    bad = bytearray(gzip.compress(datas['text300k'], mtime=0))
    for i in range(200, 260):
        bad[i] ^= 0x5a
    out.append(('corrupt', bytes(bad), datas['text300k'], False))
    good = gzip.compress(datas['text300k'], mtime=0)
    out.append(('truncated', good[:len(good) // 2] + good[-8:],
                datas['text300k'], False))
    return out


def run_c(vecs):
    cc = os.path.join(HERE, 'mingw32', 'bin', 'gcc.exe')
    exe = os.path.join(HERE, 'inflatetest.exe')
    src = [os.path.join(HERE, 'inflatetest.c'),
           os.path.join(H, 'javascript', 'duktape', 'nsk_zlib.c')]
    src += ['%s/%s.c' % (ZLIB, s) for s in ZSRC]
    r = subprocess.run([cc, '-O2', '-DNSK_ZLIB_PURE_ONLY', '-I' + ZLIB,
                        '-I' + H, '-o', exe] + src,
                       capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit('inflatetest build failed:\n' + r.stderr)
    lines = []
    for name, gz, data, ok in vecs:
        raw = gz[header_len(gz):-8]
        rp = os.path.join(WORK, name + '.raw')
        ep = os.path.join(WORK, name + '.exp')
        open(rp, 'wb').write(raw)
        open(ep, 'wb').write(data)
        lines.append('%s %s %d' % (rp.replace('\\', '/'),
                                   ep.replace('\\', '/'), 1 if ok else 0))
    lp = os.path.join(WORK, 'list.txt')
    open(lp, 'w').write('\n'.join(lines) + '\n')
    r = subprocess.run([exe, lp], capture_output=True, text=True)
    print(r.stdout.strip())
    return 'INFLATETEST OK' in r.stdout


def cut(src):
    k = src.find('fn=Uint8Array,pn=Uint16Array')
    if k < 0:
        sys.exit('fflate not found')
    start = src.rfind('var ', 0, k)
    m = re.search(r'function ([\w$]+)\(e,t\)\{var n=[\w$]+\(e\);'
                  r'return n\+8>e\.length&&[\w$]+\(6,`invalid gzip data`\),'
                  r'([\w$]+)\(e\.subarray\(n,-8\),\{i:2\}', src)
    if m is None:
        sys.exit('gunzipSync not found')
    end = src.find('t&&t.dictionary)}', m.start()) + len('t&&t.dictionary)}')
    return src[start:end], m.group(1), m.group(2)


CHECK = r'''
function hex(s){var u=new Uint8Array(s.length/2);for(var i=0;i<u.length;i++)u[i]=parseInt(s.substr(i*2,2),16);return u;}
var taken=0;
globalThis.__nsInflateInto=function(raw,out){
  if(raw.length===0)return;
  var big=new Uint8Array(out.length+1),r;
  try{r=O.INF(raw,{i:2},big);}catch(e){return;}
  if(r.length>out.length)return;
  out.set(r);taken++;return r.length;
};
function run(f,v,o){try{var r=f(v,o);return{ok:1,r:r};}catch(e){return{ok:0,m:String(e&&e.message)};}}
var n=0;
for(var i=0;i<V.length;i++){
  var v=hex(V[i][1]),opts=[void 0,{out:new Uint8Array(V[i][2]+1)}];
  for(var j=0;j<2;j++){
    var a=run(O.GUNZIP,v,opts[j]&&{out:new Uint8Array(opts[j].out.length)}),b=run(F.GUNZIP,v,opts[j]&&{out:new Uint8Array(opts[j].out.length)});
    if(a.ok!==b.ok)throw new Error(V[i][0]+'/'+j+': one threw: '+(a.m||b.m));
    if(!a.ok){if(a.m!==b.m)throw new Error(V[i][0]+'/'+j+': messages '+a.m+' | '+b.m);n++;continue;}
    if(a.r.length!==b.r.length)throw new Error(V[i][0]+'/'+j+': length '+a.r.length+' vs '+b.r.length);
    if(a.r.buffer.byteLength!==b.r.buffer.byteLength)throw new Error(V[i][0]+'/'+j+': buffer '+a.r.buffer.byteLength+' vs '+b.r.buffer.byteLength);
    for(var k=0;k<a.r.length;k++)if(a.r[k]!==b.r[k])throw new Error(V[i][0]+'/'+j+': byte '+k);
    n++;
  }
}
if(taken===0)throw new Error('the guard was never taken');
var bigv=hex(V[BIG][1]),t0=Date.now();O.GUNZIP(bigv);var js=Date.now()-t0;
print('GUNZIPCHECK OK cases='+n+' native_taken='+taken+' largest js_ms='+js);
'''


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    os.makedirs(WORK, exist_ok=True)
    vecs = vectors()
    c_ok = run_c(vecs)

    src = open(sys.argv[1], encoding='utf-8').read()
    lib, gunzip, inflate = cut(src)
    lp = os.path.join(WORK, 'fflate.js')
    fp = os.path.join(WORK, 'fflate.fixed.js')
    open(lp, 'w', encoding='utf-8').write(lib)
    r = subprocess.run([os.path.join(HERE, 'jsfixtest.exe'), lp, '1', fp],
                       capture_output=True, text=True)
    print(r.stdout.strip())
    if r.returncode != 0 or not os.path.exists(fp):
        sys.exit('jsfixtest did not rewrite gunzipSync')
    exports = 'return{GUNZIP:%s,INF:%s};' % (gunzip, inflate)
    big = max(range(len(vecs)), key=lambda i: len(vecs[i][2]) if vecs[i][3] else -1)
    table = 'var V=[' + ','.join('["%s","%s",%d]' % (n, g.hex(), len(d))
                                 for n, g, d, _ in vecs) + '];var BIG=%d;\n' % big
    check = ('var O=(function(){' + lib + exports + '})();\n' +
             'var F=(function(){' + open(fp, encoding='utf-8').read() +
             exports + '})();\n' + table + CHECK)
    cp = os.path.join(WORK, 'check.js')
    open(cp, 'w', encoding='utf-8').write(check)
    r = subprocess.run([os.path.join(HERE, 'qjstest.exe'), cp],
                       capture_output=True, text=True)
    out = (r.stdout + r.stderr).strip()
    print(out)
    js_ok = 'GUNZIPCHECK OK' in out
    if js_ok and c_ok:
        for f in os.listdir(WORK):
            os.remove(os.path.join(WORK, f))
        os.rmdir(WORK)
    sys.exit(0 if (js_ok and c_ok) else 1)


if __name__ == '__main__':
    main()
