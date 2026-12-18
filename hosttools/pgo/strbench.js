/* Char-loop microbench: the shapes the 2026-09-10 sweep spent its seconds in.
 * djb2 = styled-components' hash, murmur2 = Emotion's, hyphenate = the
 * camelCase->kebab walk, charAt = the same walk via charAt. Reports ms. */
var css = "";
for (var i = 0; i < 64; i++)
    css += "display:flex;flex-direction:column;align-items:center;padding:" + i + "px 16px;margin:0 auto;color:#333;background:linear-gradient(90deg,#fff,#eee);";
var camel = "";
for (var j = 0; j < 400; j++) camel += (j & 1) ? "WebkitLineClampValue" : "backgroundColorX";
/* Flat strings: ropes would be linearised on first access anyway. */
css = css.slice(0); camel = camel.slice(0);

function djb2(t) { var e = 5381; for (var r = t.length; r;) e = 33 * e ^ t.charCodeAt(--r); return e >>> 0; }
function murmur2(e) {
    var t, r = 0, n = 0, i = e.length;
    for (; i >= 4; ++n, i -= 4) {
        t = 255 & e.charCodeAt(n) | (255 & e.charCodeAt(++n)) << 8 | (255 & e.charCodeAt(++n)) << 16 | (255 & e.charCodeAt(++n)) << 24;
        t = (65535 & t) * 1540483477 + ((t >>> 16) * 59797 << 16);
        t ^= t >>> 24;
        r = (65535 & t) * 1540483477 + ((t >>> 16) * 59797 << 16) ^ (65535 & r) * 1540483477 + ((r >>> 16) * 59797 << 16);
    }
    return r >>> 0;
}
function hyphenate(e) {
    for (var t = "", r = 0; r < e.length; r++) {
        var n = e[r];
        n >= "A" && n <= "Z" ? t += "-" + n.toLowerCase() : t += n;
    }
    return t;
}
function hyphenateCharAt(e) {
    for (var t = "", r = 0; r < e.length; r++) {
        var n = e.charAt(r);
        n >= "A" && n <= "Z" ? t += "-" + n.toLowerCase() : t += n;
    }
    return t;
}
function time(name, f, n) {
    var t0 = Date.now(), x = 0;
    for (var k = 0; k < n; k++) x ^= f();
    print(name + " " + (Date.now() - t0) + " ms");
    return x;
}
var acc = 0;
acc ^= time("djb2     ", function () { return djb2(css); }, 300);
acc ^= time("murmur2  ", function () { return murmur2(css); }, 300);
acc ^= time("hyphenate", function () { return hyphenate(camel).length; }, 60);
acc ^= time("charAt   ", function () { return hyphenateCharAt(camel).length; }, 60);
print("check " + acc + " len=" + css.length + "/" + camel.length);
