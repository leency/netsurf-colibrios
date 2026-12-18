#!/usr/bin/env python3
"""Check the cryptography-aes rewrite (nsk_jsfix.c) and its builtins
(__nsAesIge / __nsAesCtr in quickjs.c) against the original JS.

Usage: python aescheck.py <bundle.js>

The bundle is a Telegram Web A worker (worker-*.js). The AES section --
the tables, the block cipher, the IGE class and the byte-wise CTR class --
is cut out of it by the library's own rare text, so a rebuilt bundle with
other minified names still works. The section is then rewritten with
jsfixtest.exe, and qjstest.exe runs both copies side by side over random
keys, IVs, counters and split points, comparing every output and every
piece of CTR state the class keeps, and times them.

Needs jsfixtest.exe and qjstest.exe (build-jsfixtest.sh, build-qjstest.sh).
"""
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def cut(src):
    tables = src.find('=new Uint8Array(256),')
    m = re.search(r'function ([\w$]+)\(\)\{for\(var e=new Uint8Array\(256\)', src)
    if m is None:
        sys.exit('no AES table builder in the bundle')
    start = src.rfind('var ', 0, m.start())
    ige = re.search(r'([\w$]+)=function\(\)\{function e\(e,t,n\)\{n===void 0&&\(n=16\),'
                    r'this\.key=([\w$]+)\(e\),this\.iv=', src)
    blk = re.search(r'([\w$]+)=function\(\)\{function e\(e\)\{var t=([\w$]+)\(e\);'
                    r'if\(t\.length!==4&&t\.length!==6&&t\.length!==8\)', src)
    ctr = re.search(r'([\w$]+)=class\{_counter;_carryBlock;_carryOffset;_aes;', src)
    if not (ige and blk and ctr):
        sys.exit('AES classes not found: ige=%s block=%s ctr=%s' %
                 (bool(ige), bool(blk), bool(ctr)))
    end = src.find('this._carryOffset=e}return a}};', ctr.start())
    if end < 0:
        sys.exit('end of the CTR class not found')
    end += len('this._carryOffset=e}return a}};')
    # The CTR class writes each keystream block through a helper declared
    # after it; function declarations hoist, so appending it is enough.
    words = re.search(r'function [\w$]+\(e,t\)\{let n=new DataView\(t\.buffer,'
                      r't\.byteOffset,t\.byteLength\);for\(let t=0;t<e\.length;'
                      r't\+\+\)n\.setUint32\(t\*4,e\[t\],!1\)\}', src)
    if words is None:
        sys.exit('the word-to-byte helper of the CTR class not found')
    return (src[start:end] + words.group(0), ige.group(1), blk.group(1),
            ctr.group(1))


CHECK = r'''
function lcg(seed){return function(){seed=(seed*1103515245+12345)>>>0;return seed>>>8;};}
var rnd=lcg(20260913);
function bytes(n){var u=new Uint8Array(n);for(var i=0;i<n;i++)u[i]=rnd()&255;return u;}
function eq(a,b,what){if(a.length!==b.length)throw new Error(what+': length '+a.length+' vs '+b.length);
  for(var i=0;i<a.length;i++)if(a[i]!==b[i])throw new Error(what+': differs at '+i);}
if(typeof __nsAesIge!=='function'||typeof __nsAesCtr!=='function')throw new Error('builtins missing: rebuild qjstest.exe');
var ksz=[16,24,32],cases=0;
for(var r=0;r<300;r++){
  var key=bytes(ksz[r%3]),iv=bytes(32),n=16*(rnd()%40);
  var data=bytes(n);
  var e1=new O.IGE(key,iv).encrypt(data),e2=new F.IGE(key,iv).encrypt(data);eq(e1,e2,'ige enc u8 '+r);
  var d1=new O.IGE(key,iv).decrypt(e1),d2=new F.IGE(key,iv).decrypt(e1);eq(d1,d2,'ige dec u32 '+r);
  var d3=new F.IGE(key,iv).decrypt(data);eq(new O.IGE(key,iv).decrypt(data),d3,'ige dec u8 '+r);
  var w=new Uint32Array(n/4);for(var i=0;i<w.length;i++)w[i]=(rnd()<<8)^rnd();
  eq(new O.IGE(key,iv).encrypt(w),new F.IGE(key,iv).encrypt(w),'ige enc u32 '+r);
  var out1=new Uint32Array(n/4),out2=new Uint32Array(n/4);
  new O.IGE(key,iv).encrypt(data,out1);new F.IGE(key,iv).encrypt(data,out2);eq(out1,out2,'ige out arg '+r);
  cases++;
}
for(var r=0;r<300;r++){
  var key=bytes(32),ctr=bytes(16);if(r%7===0)for(var i=8;i<16;i++)ctr[i]=255;
  if(r%23===0)for(var i=0;i<16;i++)ctr[i]=255;
  var a=new O.CTR(key,ctr),b=new F.CTR(key,ctr);
  for(var s=0;s<12;s++){
    var len=(s%4===0)?(rnd()%70):(rnd()%3000);
    var chunk=bytes(len);
    eq(a.encrypt(chunk),b.update(chunk),'ctr chunk '+r+'/'+s);
    if(a._carryOffset!==b._carryOffset)throw new Error('carry offset '+r+'/'+s+': '+a._carryOffset+' vs '+b._carryOffset);
    if((a._carryBlock===void 0)!==(b._carryBlock===void 0))throw new Error('carry presence '+r+'/'+s);
    if(a._carryBlock)eq(a._carryBlock,b._carryBlock,'carry block '+r+'/'+s);
    eq(a._counter.counter,b._counter.counter,'counter '+r+'/'+s);
    cases++;
  }
}
var big=bytes(256000),key=bytes(32),iv=bytes(32),t0=Date.now();
for(var i=0;i<4;i++)new O.IGE(key,iv).encrypt(big);var ige_js=Date.now()-t0;t0=Date.now();
for(var i=0;i<4;i++)new F.IGE(key,iv).encrypt(big);var ige_nat=Date.now()-t0;
var ca=new O.CTR(key,iv.subarray(0,16)),cb=new F.CTR(key,iv.subarray(0,16));t0=Date.now();
for(var i=0;i<4;i++)ca.encrypt(big);var ctr_js=Date.now()-t0;t0=Date.now();
for(var i=0;i<4;i++)cb.encrypt(big);var ctr_nat=Date.now()-t0;
print('AESCHECK OK cases='+cases+' 1MB ige js_ms='+ige_js+' native_ms='+ige_nat+' ctr js_ms='+ctr_js+' native_ms='+ctr_nat);
'''


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    src = open(sys.argv[1], encoding='utf-8').read()
    lib, ige, blk, ctr = cut(src)
    tmp = os.path.join(HERE, 'aescheck-lib.js')
    fixed = os.path.join(HERE, 'aescheck-lib.fixed.js')
    open(tmp, 'w', encoding='utf-8').write(lib)
    r = subprocess.run([os.path.join(HERE, 'jsfixtest.exe'), tmp, '3', fixed],
                       capture_output=True, text=True)
    print(r.stdout.strip())
    if r.returncode != 0 or not os.path.exists(fixed):
        sys.exit('jsfixtest did not rewrite the three methods')
    fixed_lib = open(fixed, encoding='utf-8').read()
    exports = 'return{IGE:%s,BLK:%s,CTR:%s};' % (ige, blk, ctr)
    check = ('var O=(function(){' + lib + exports + '})();\n' +
             'var F=(function(){' + fixed_lib + exports + '})();\n' + CHECK)
    path = os.path.join(HERE, 'aescheck.js')
    open(path, 'w', encoding='utf-8').write(check)
    r = subprocess.run([os.path.join(HERE, 'qjstest.exe'), path],
                       capture_output=True, text=True)
    out = r.stdout + r.stderr
    print(out.strip())
    for f in (tmp, fixed, path):
        os.remove(f)
    if 'AESCHECK OK' not in out:
        sys.exit(1)


if __name__ == '__main__':
    main()
