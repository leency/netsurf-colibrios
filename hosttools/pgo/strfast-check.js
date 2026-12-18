/* Edge cases for the charCodeAt/charAt/str[i] fast paths in quickjs.c.
 * Run with qjstest.exe; prints PASS or the failing case. */
var fails = 0;
function eq(name, got, want) {
    var ok = (got !== got && want !== want) || got === want;
    if (!ok) { fails++; print("FAIL " + name + ": got " + String(got) + " want " + String(want)); }
}
var s = "héllo wörld";                    /* 8-bit string with Latin-1 */
var w = "abc中😀z";         /* 16-bit string with a surrogate pair */
var rope = ""; for (var i = 0; i < 100; i++) rope += "chunk" + i;   /* rope */
var so = new String("xyz");                /* wrapper object: full path */

eq("ascii", s.charCodeAt(0), 104);
eq("latin1", s.charCodeAt(1), 0xe9);
eq("last", s.charCodeAt(s.length - 1), 100);
eq("oob", s.charCodeAt(s.length), NaN);
eq("neg", s.charCodeAt(-1), NaN);
eq("noarg", s.charCodeAt(), 104);
eq("float idx", s.charCodeAt(1.7), 0xe9);
eq("str idx", s.charCodeAt("2"), 108);
eq("undef idx", s.charCodeAt(undefined), 104);
eq("null idx", s.charCodeAt(null), 104);
eq("wide", w.charCodeAt(3), 0x4e2d);
eq("hi surrogate", w.charCodeAt(4), 0xd83d);
eq("lo surrogate", w.charCodeAt(5), 0xde00);
eq("rope", rope.charCodeAt(7), "chunk1".charCodeAt(1));
eq("rope tail", rope.charCodeAt(rope.length - 1), 57);
eq("rope oob", rope.charCodeAt(rope.length), NaN);
eq("wrapper", so.charCodeAt(1), 121);
eq("call number", String.prototype.charCodeAt.call(57, 0), 53);
eq("call bool", String.prototype.charCodeAt.call(true, 1), 114);

eq("charAt", s.charAt(1), "é");
eq("charAt oob", s.charAt(99), "");
eq("charAt neg", s.charAt(-1), "");
eq("charAt noarg", s.charAt(), "h");
eq("charAt wide", w.charAt(3), "中");
eq("charAt surrogate", w.charAt(4), "\ud83d");
eq("charAt rope", rope.charAt(0), "c");
eq("charAt identity", "ab".charAt(1) === "b", true);

eq("idx", s[0], "h");
eq("idx latin1", s[1], "é");
eq("idx wide", w[3], "中");
eq("idx oob", s[s.length], undefined);
eq("idx neg", s[-1], undefined);
eq("idx str", s["1"], "é");
eq("idx float", s[1.5], undefined);
eq("idx rope", rope[6], "c");
eq("idx wrapper", so[2], "z");
eq("idx in", 1 in so, true);
eq("length", s.length, 11);

/* Patched prototype must still win over the fast path's function match. */
var saved = String.prototype.charCodeAt;
String.prototype.charCodeAt = function (i) { return -1; };
eq("patched proto", "abc".charCodeAt(0), -1);
String.prototype.charCodeAt = saved;
eq("restored", "abc".charCodeAt(0), 97);

/* A tight loop like styled-components'. */
function djb2(t) { var e = 5381; for (var r = t.length; r;) e = 33 * e ^ t.charCodeAt(--r); return e >>> 0; }
print("djb2 " + djb2("display:flex;") + " " + djb2("héllo wörld中"));

if (fails === 0) print("PASS"); else print(fails + " FAILED");
