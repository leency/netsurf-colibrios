/* Host tests for the known-idiom script rewrites (nsk_jsfix.c).
 *
 * Two halves:
 *   1. the matcher, on the shapes the bundler emits and on near misses that
 *      must be left alone;
 *   2. the rewritten code itself -- jsfixtest writes jsfix-check.js, which
 *      build-jsfixtest.sh then runs under qjstest.exe, so the replacement is
 *      checked by the engine that will run it, not by eye.
 *
 * With a file argument (a real bundle) it reports how many rewrites apply and
 * expects the count given as the second argument.
 *
 * Built by build-jsfixtest.sh; nsk_jsfix.c is compiled in directly.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "javascript/quickjs/nsk_jsfix.h"

static int fails;
static unsigned last_n;		/* ookla-fill rewrites of the last fix() */
static unsigned last_hash_n;	/* emotion-hash rewrites of the last fix() */
static unsigned last_aes_n;	/* cryptography-aes rewrites of the last fix() */
static unsigned last_gz_n;	/* fflate-gunzip rewrites of the last fix() */
static unsigned last_rd_n;	/* gramjs-reader rewrites of the last fix() */

/* nsk_jsfix.c logs its JSFIX lines through this, one per pass. */
void nsk_log(const char *msg)
{
	unsigned v;

	fputs(msg, stdout);
	if (sscanf(msg, "JSFIX ookla-fill n=%u", &v) == 1) {
		last_n = v;
	} else if (sscanf(msg, "JSFIX emotion-hash n=%u", &v) == 1) {
		last_hash_n = v;
	} else if (sscanf(msg, "JSFIX cryptography-aes n=%u", &v) == 1) {
		last_aes_n = v;
	} else if (sscanf(msg, "JSFIX fflate-gunzip n=%u", &v) == 1) {
		last_gz_n = v;
	} else if (sscanf(msg, "JSFIX gramjs-reader n=%u", &v) == 1) {
		last_rd_n = v;
	}
}

static void check(bool ok, const char *what)
{
	printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) {
		fails++;
	}
}

static bool starts(const char *s, const char *prefix)
{
	return strncmp(s, prefix, strlen(prefix)) == 0;
}

static char *fix(const char *src)
{
	size_t n = 0;

	last_n = 0;
	last_hash_n = 0;
	return nsk_jsfix_source((const uint8_t *) src, strlen(src), &n, "t");
}

/* The bundle's two shapes, as complete functions so the JS half can call
 * them. v1 is Ookla's XHR payload builder verbatim (index-B9QvLR2Y.js:479),
 * v2 its WebSocket one with the "UPLOAD " prefix. */
static const char v1[] =
	"(function(ge){for(var xe=new ArrayBuffer(ge),Ee=new Uint8Array(xe),"
	"Se=0;Se<ge;Se++)Ee[Se]=Math.floor(100*Math.random()+20);return xe})";
static const char v2[] =
	"(function(Ee){var Se=new ArrayBuffer(Ee),Ae=new Uint8Array(Se);"
	"Ae[0]=85,Ae[1]=80,Ae[2]=76,Ae[3]=79,Ae[4]=65,Ae[5]=68,Ae[6]=32;"
	"for(var Re=7;Re<Ee;Re++)Ae[Re]=Math.floor(100*Math.random()+20);"
	"return Se})";
/* Pre-increment header and a numeric literal limit. */
static const char v3[] =
	"(function(){var a=new Uint8Array(70000);for(var i=0;i<70000;++i)"
	"a[i]=Math.floor(100*Math.random()+20);return a})";
/* A plain Array: must take the else arm and still fill element-wise. */
static const char v4[] =
	"(function(n){var a=new Array(n);for(var i=0;i<n;i++)"
	"a[i]=Math.floor(100*Math.random()+20);return a})";
/* Body closed by '}' rather than ';'. */
static const char v5[] =
	"(function(n){var a=new Uint8Array(n);if(n){for(var i=0;i<n;i++)"
	"a[i]=Math.floor(100*Math.random()+20)}return a})";

static void test_matcher(void)
{
	char *o;

	o = fix(v1);
	check(o != NULL && last_n == 1, "v1 matched once");
	if (o != NULL) {
		check(starts(o, "(function(ge){for(var xe=new ArrayBuffer(ge),"
				 "Ee=new Uint8Array(xe),Se=0;Se<ge;Se++)"
				 "{if(typeof Ee.set==\"function\"&&typeof "
				 "Ee.subarray==\"function\"){for(var __nskB="
				 "new Uint8Array(Math.min(65536,ge-Se)),"),
		      "v1 header kept, block starts with the guard");
		check(strstr(o, "Ee.set(__nskB.subarray(0,Math.min(__nskB."
				 "length,ge-__nskO)),__nskO);Se=ge-1}else "
				 "Ee[Se]=Math.floor(100*Math.random()+20)}"
				 ";return xe})") != NULL,
		      "v1 copy loop, loop variable, else arm, tail");
		free(o);
	}

	o = fix(v2);
	check(o != NULL && last_n == 1, "v2 matched once");
	if (o != NULL) {
		check(strstr(o, "Ae[6]=32;for(var Re=7;Re<Ee;Re++){if(typeof "
				 "Ae.set==") != NULL,
		      "v2 prefix stores and header kept");
		check(strstr(o, "Math.min(65536,Ee-Re)") != NULL &&
		      strstr(o, "for(var __nskO=Re;__nskO<Ee;") != NULL &&
		      strstr(o, "Re=Ee-1}else Ae[Re]=") != NULL,
		      "v2 names substituted");
		free(o);
	}

	o = fix(v3);
	check(o != NULL && last_n == 1, "v3 (++i, literal limit) matched");
	if (o != NULL) {
		check(strstr(o, "Math.min(65536,70000-i)") != NULL &&
		      strstr(o, "i=70000-1}else a[i]=") != NULL,
		      "v3 literal limit substituted");
		free(o);
	}

	o = fix(v4);
	check(o != NULL && last_n == 1, "v4 (plain Array) matched");
	free(o);

	o = fix(v5);
	check(o != NULL && last_n == 1, "v5 (body closed by brace) matched");
	if (o != NULL) {
		check(strstr(o, "a[i]=Math.floor(100*Math.random()+20)}}"
				 "return a})") != NULL,
		      "v5 closing brace kept");
		free(o);
	}

	/* Near misses: every one of these must come back untouched. */
	check(fix("for(var i=0;i<n;i++)a[j]=Math.floor(100*Math.random()+20);")
	      == NULL, "index mismatch left alone");
	check(fix("a[i]=Math.floor(100*Math.random()+20);") == NULL,
	      "no for header left alone");
	check(fix("for(var i=0;i<n.length;i++)a[i]=Math.floor(100*Math.random()"
		  "+20);") == NULL, "dotted limit left alone");
	check(fix("for(var i=0;i<n;i++)a[i]=Math.floor(100*Math.random()+20)+1;")
	      == NULL, "body that is not the whole statement left alone");
	check(fix("for(var i=0;i<n;i+=2)a[i]=Math.floor(100*Math.random()+20);")
	      == NULL, "stride other than one left alone");
	check(fix("for(var i=0;i<i;i++)a[i]=Math.floor(100*Math.random()+20);")
	      == NULL, "limit equal to the index left alone");
	check(fix("x=Math.floor(100*Math.random()+20);") == NULL,
	      "bare assignment left alone");
	check(fix("") == NULL, "empty source");

	/* Two idioms in one source, both rewritten, text between kept. */
	{
		char *both = malloc(strlen(v1) + strlen(v2) + 8);

		sprintf(both, "%s;%s", v1, v2);
		o = fix(both);
		check(o != NULL && last_n == 2, "two idioms in one source");
		if (o != NULL) {
			check(strstr(o, "return xe});(function(Ee)") != NULL,
			      "text between the two kept");
			free(o);
		}
		free(both);
	}
}

/* @emotion/hash's murmur2() as four minifiers leave it, each a complete
 * function expression so the JS half can call the original and the rewrite
 * side by side. h1 is terser's text verbatim from nike.com's
 * commons.clientBundle (module 7188; @emotion/core 10.3.1 UMD carries the
 * same shape with other names), h2 SWC's from mui.com's _app chunk, h3
 * esbuild 0.24 and h4 uglify-js 3.19 run over src/index.ts. */
static const char h1[] =
	"(function(e){for(var r,t=0,i=0,o=e.length;o>=4;++i,o-=4)"
	"r=1540483477*(65535&(r=255&e.charCodeAt(i)|(255&e.charCodeAt(++i))<<8|"
	"(255&e.charCodeAt(++i))<<16|(255&e.charCodeAt(++i))<<24))"
	"+(59797*(r>>>16)<<16),t=1540483477*(65535&(r^=r>>>24))"
	"+(59797*(r>>>16)<<16)^1540483477*(65535&t)+(59797*(t>>>16)<<16);"
	"switch(o){case 3:t^=(255&e.charCodeAt(i+2))<<16;"
	"case 2:t^=(255&e.charCodeAt(i+1))<<8;"
	"case 1:t=1540483477*(65535&(t^=255&e.charCodeAt(i)))"
	"+(59797*(t>>>16)<<16)}"
	"return(((t=1540483477*(65535&(t^=t>>>13))+(59797*(t>>>16)<<16))"
	"^t>>>15)>>>0).toString(36)})";
static const char h2[] =
	"(function(e){for(var t,r=0,o=0,a=e.length;a>=4;++o,a-=4)"
	"t=(65535&(t=255&e.charCodeAt(o)|(255&e.charCodeAt(++o))<<8|"
	"(255&e.charCodeAt(++o))<<16|(255&e.charCodeAt(++o))<<24))*0x5bd1e995"
	"+((t>>>16)*59797<<16),t^=t>>>24,r=(65535&t)*0x5bd1e995"
	"+((t>>>16)*59797<<16)^(65535&r)*0x5bd1e995+((r>>>16)*59797<<16);"
	"switch(a){case 3:r^=(255&e.charCodeAt(o+2))<<16;"
	"case 2:r^=(255&e.charCodeAt(o+1))<<8;"
	"case 1:r^=255&e.charCodeAt(o),r=(65535&r)*0x5bd1e995"
	"+((r>>>16)*59797<<16)}"
	"return r^=r>>>13,(((r=(65535&r)*0x5bd1e995+((r>>>16)*59797<<16))"
	"^r>>>15)>>>0).toString(36)})";
static const char h3[] =
	"(function(e){for(var f=0,x,d=0,a=e.length;a>=4;++d,a-=4)"
	"x=e.charCodeAt(d)&255|(e.charCodeAt(++d)&255)<<8|"
	"(e.charCodeAt(++d)&255)<<16|(e.charCodeAt(++d)&255)<<24,"
	"x=(x&65535)*1540483477+((x>>>16)*59797<<16),x^=x>>>24,"
	"f=(x&65535)*1540483477+((x>>>16)*59797<<16)"
	"^(f&65535)*1540483477+((f>>>16)*59797<<16);"
	"switch(a){case 3:f^=(e.charCodeAt(d+2)&255)<<16;"
	"case 2:f^=(e.charCodeAt(d+1)&255)<<8;"
	"case 1:f^=e.charCodeAt(d)&255,f=(f&65535)*1540483477"
	"+((f>>>16)*59797<<16)}"
	"return f^=f>>>13,f=(f&65535)*1540483477+((f>>>16)*59797<<16),"
	"((f^f>>>15)>>>0).toString(36)})";
static const char h4[] =
	"(function(r){for(var e,t=0,c=0,o=r.length;4<=o;++c,o-=4)"
	"e=1540483477*(65535&(e=255&r.charCodeAt(c)|(255&r.charCodeAt(++c))<<8|"
	"(255&r.charCodeAt(++c))<<16|(255&r.charCodeAt(++c))<<24))"
	"+(59797*(e>>>16)<<16),t=1540483477*(65535&(e^=e>>>24))"
	"+(59797*(e>>>16)<<16)^1540483477*(65535&t)+(59797*(t>>>16)<<16);"
	"switch(o){case 3:t^=(255&r.charCodeAt(c+2))<<16;"
	"case 2:t^=(255&r.charCodeAt(c+1))<<8;"
	"case 1:t=1540483477*(65535&(t^=255&r.charCodeAt(c)))"
	"+(59797*(t>>>16)<<16)}"
	"return(((t=1540483477*(65535&(t^=t>>>13))+(59797*(t>>>16)<<16))"
	"^t>>>15)>>>0).toString(36)})";

static const char *const hshapes[] = { h1, h2, h3, h4 };
static const char *const hnames[] = { "terser", "SWC", "esbuild",
				      "uglify-js" };
static const char *const hparams[] = { "e", "e", "e", "r" };

/* \a src with the first occurrence of \a from replaced by \a to; malloced. */
static char *patched(const char *src, const char *from, const char *to)
{
	const char *at = strstr(src, from);
	size_t pre;
	char *out;

	if (at == NULL) {
		return NULL;
	}
	pre = (size_t) (at - src);
	out = malloc(strlen(src) + strlen(to) + 1);
	memcpy(out, src, pre);
	strcpy(out + pre, to);
	strcat(out, at + strlen(from));
	return out;
}

static void test_hash_matcher(void)
{
	char *o, *want, *bad;
	size_t i;

	for (i = 0; i < 4; i++) {
		char what[96];
		const char *brace = strchr(hshapes[i], '{');
		size_t pre = (size_t) (brace + 1 - hshapes[i]);

		/* The expected text: the original with the guard spliced in
		 * right after the body's opening brace, nothing else moved. */
		want = malloc(strlen(hshapes[i]) + 160);
		memcpy(want, hshapes[i], pre);
		sprintf(want + pre,
			"if(typeof __nsMurmur2==\"function\"&&typeof %s=="
			"\"string\")return __nsMurmur2(%s);%s",
			hparams[i], hparams[i], hshapes[i] + pre);

		o = fix(hshapes[i]);
		snprintf(what, sizeof what, "%s shape matched once, ookla 0",
			 hnames[i]);
		check(o != NULL && last_hash_n == 1 && last_n == 0, what);
		snprintf(what, sizeof what,
			 "%s shape: guard after the brace, body untouched",
			 hnames[i]);
		check(o != NULL && strcmp(o, want) == 0, what);
		free(o);
		free(want);
	}

	/* Near misses: every one of these must come back untouched. */
	bad = patched(h1, "1540483477*(65535&(t^=t>>>13))",
		      "1540483478*(65535&(t^=t>>>13))");
	check(bad != NULL && fix(bad) == NULL, "one constant off left alone");
	free(bad);
	bad = patched(h1, "case 1:t=", "case 1:i=");
	check(bad != NULL && fix(bad) == NULL, "wrong local in the tail");
	free(bad);
	bad = patched(h1, "for(var r,t=0,i=0,", "for(var r,r=0,i=0,");
	check(bad != NULL && fix(bad) == NULL, "two locals with one name");
	free(bad);
	bad = patched(h1, "e.length", "x.length");
	check(bad != NULL && fix(bad) == NULL, "length of another variable");
	free(bad);
	check(fix("(function(x){return (x>>>0).toString(36)})") == NULL,
	      "anchor without the body");
	check(fix("{for(var a,b=0,c=0,d=e.length;d>=4;++c,d-=4)a=1;"
		  "return((a>>>0).toString(36)}") == NULL,
	      "opening and anchor around a different body");

	/* The real anchor twice: only the shape is rewritten, and the text
	 * before, between and after is kept. */
	{
		const char *tail = ";(function(x){return (x>>>0).toString(36)})";
		char *both = malloc(strlen(h1) + strlen(tail) + 8);

		sprintf(both, "var q=%s%s", h1, tail);
		o = fix(both);
		check(o != NULL && last_hash_n == 1, "shape beside a bare anchor");
		if (o != NULL) {
			check(starts(o, "var q=(function(e){if(typeof __nsMurmur2")
			      && strstr(o, tail) != NULL &&
			      strstr(o, ".toString(36)});(function(x)") != NULL,
			      "text around the shape kept");
			free(o);
		}
		free(both);
	}

	/* Both idioms in one source: the passes chain. */
	{
		char *both = malloc(strlen(v1) + strlen(h2) + 8);

		sprintf(both, "%s;%s", v1, h2);
		o = fix(both);
		check(o != NULL && last_n == 1 && last_hash_n == 1,
		      "ookla-fill and emotion-hash in one source");
		if (o != NULL) {
			check(strstr(o, "__nskB.subarray") != NULL &&
			      strstr(o, "return __nsMurmur2(e);for(var t,r=0")
			      != NULL,
			      "both rewrites present");
			free(o);
		}
		free(both);
	}
}

/* The engine-side half: the rewritten functions must produce the same
 * buffers the originals do -- size, prefix, byte range -- and quickly. */
static void write_js_check(const char *path)
{
	FILE *f = fopen(path, "wb");
	char *f1 = fix(v1), *f2 = fix(v2), *f3 = fix(v3), *f4 = fix(v4),
	     *f5 = fix(v5);

	if (f == NULL || f1 == NULL || f2 == NULL || f3 == NULL ||
	    f4 == NULL || f5 == NULL) {
		check(false, "writing jsfix-check.js");
		return;
	}
	fprintf(f, "\"use strict\";\n");
	fprintf(f, "var de1=%s;\nvar de2=%s;\nvar de3=%s;\nvar de4=%s;\n"
		   "var de5=%s;\n", f1, f2, f3, f4, f5);
	fputs(
	"function rng(u,from){for(var i=from;i<u.length;i++){var v=u[i];"
	"if(v<20||v>119)throw new Error('byte '+i+' = '+v+' out of range');}}\n"
	"function distinct(u,from){var seen={},n=0;for(var i=from;i<u.length&&"
	"i<from+4096;i++){if(!seen[u[i]]){seen[u[i]]=1;n++;}}return n;}\n"
	"var sizes=[1,7,8,100,65535,65536,65537,131072,200001,1000003];\n"
	"for(var k=0;k<sizes.length;k++){var n=sizes[k];\n"
	"  var b=de1(n);if(!(b instanceof ArrayBuffer)||b.byteLength!==n)"
	"throw new Error('de1 size '+n);\n"
	"  var u=new Uint8Array(b);rng(u,0);"
	"if(n>=4096&&distinct(u,0)<40)throw new Error('de1 not random at '+n);\n"
	"  var b2=de2(n);if(b2.byteLength!==n)throw new Error('de2 size '+n);\n"
	"  var u2=new Uint8Array(b2);"
	"var pre='UPLOAD ';for(var j=0;j<Math.min(7,n);j++)"
	"if(u2[j]!==pre.charCodeAt(j))throw new Error('de2 prefix at '+j);\n"
	"  if(n>7)rng(u2,7);\n"
	"  var a4=de4(Math.min(n,1000));if(a4.length!==Math.min(n,1000))"
	"throw new Error('de4 len');rng(a4,0);\n"
	"  var a5=de5(n);if(a5.length!==n)throw new Error('de5 len');rng(a5,0);\n"
	"}\n"
	"var a3=de3();if(a3.length!==70000)throw new Error('de3 len');rng(a3,0);\n"
	"var t0=Date.now();var big=de1(25000000);var ms=Date.now()-t0;\n"
	"if(big.byteLength!==25000000)throw new Error('big size');\n"
	"rng(new Uint8Array(big,24990000,10000),0);\n"
	"var fill_ms=ms;\n", f);

	/* emotion-hash: the builtin must agree with each minifier's original
	 * on every code unit, and each rewrite with its original -- including
	 * the non-string argument that must take the original path. */
	{
		char *r1 = fix(h1), *r2 = fix(h2), *r3 = fix(h3), *r4 = fix(h4);

		if (r1 == NULL || r2 == NULL || r3 == NULL || r4 == NULL) {
			check(false, "rewriting the hash shapes for the check");
		}
		fprintf(f, "var ho1=%s,ho2=%s,ho3=%s,ho4=%s;\n", h1, h2, h3, h4);
		fprintf(f, "var hr1=%s,hr2=%s,hr3=%s,hr4=%s;\n",
			r1 ? r1 : "null", r2 ? r2 : "null", r3 ? r3 : "null",
			r4 ? r4 : "null");
		free(r1);
		free(r2);
		free(r3);
		free(r4);
	}
	fputs(
	"if(typeof __nsMurmur2!=='function')throw new Error('__nsMurmur2 "
	"missing: rebuild qjstest.exe (build-qjstest.sh)');\n"
	"var hos=[ho1,ho2,ho3,ho4],hrs=[hr1,hr2,hr3,hr4];\n"
	"function lcg(seed){return function(){seed=(seed*1103515245+12345)>>>0;"
	"return seed>>>8;};}\n"
	"var rnd=lcg(20260908);\n"
	"var cases=['','a','ab','abc','abcd','abcde','abcdef','abcdefg',"
	"'abcdefgh','abcdefghi','label:foo;','css-1h51ygu','\\u00e9','\\u0100',"
	"'\\uffff','\\ud83d\\ude00','x\\u0000y','\\u0080\\u00ff\\u0101'];\n"
	"var hi,hj,hs,hL;\n"
	"for(hi=0;hi<3000;hi++){hL=rnd()%40;hs='';for(hj=0;hj<hL;hj++){"
	"var hr=rnd();hs+=String.fromCharCode((hr&1)?((hr>>>1)&0xffff):"
	"((hr>>>1)&0xff));}cases.push(hs);}\n"
	"var hbig='';for(hi=0;hi<20000;hi++)hbig+=String.fromCharCode(32+"
	"(rnd()%90));cases.push(hbig);\n"
	"for(hi=0;hi<cases.length;hi++){hs=cases[hi];var ref=ho1(hs),"
	"nat=__nsMurmur2(hs);if(ref!==nat)throw new Error('builtin differs at "
	"case '+hi+': js '+ref+' native '+nat);\n"
	"  for(hj=0;hj<4;hj++){if(hos[hj](hs)!==ref)throw new Error('shape '"
	"+hj+' original differs at case '+hi);if(hrs[hj](hs)!==ref)throw new "
	"Error('shape '+hj+' rewrite differs at case '+hi);}}\n"
	"for(hj=0;hj<4;hj++)if(hrs[hj](12345)!==hos[hj](12345))throw new "
	"Error('non-string argument must take the original path');\n"
	"if(__nsMurmur2('')!=='0')throw new Error('empty string hashes to 0');\n"
	"var ht0=Date.now();for(hi=0;hi<300;hi++)ho1(hbig);var hjs=Date.now()"
	"-ht0;ht0=Date.now();for(hi=0;hi<300;hi++)hr1(hbig);var hnat=Date.now()"
	"-ht0;\n"
	"print('JSFIX-CHECK OK 25MB fill ms='+fill_ms+' hash cases='+cases.length"
	"+' 300x20KB js_ms='+hjs+' native_ms='+hnat);\n", f);
	fclose(f);
	free(f1);
	free(f2);
	free(f3);
	free(f4);
	free(f5);
	printf("wrote %s\n", path);
}

int main(int argc, char **argv)
{
	if (argc >= 2) {
		/* A real bundle: count the rewrites. */
		FILE *f = fopen(argv[1], "rb");
		char *buf;
		long n;
		size_t outlen = 0;
		char *o;
		unsigned want = (argc >= 3) ? (unsigned) atoi(argv[2]) : 0;

		if (f == NULL) {
			fprintf(stderr, "cannot open %s\n", argv[1]);
			return 1;
		}
		fseek(f, 0, SEEK_END);
		n = ftell(f);
		fseek(f, 0, SEEK_SET);
		buf = malloc((size_t) n);
		if (buf == NULL || fread(buf, 1, (size_t) n, f) != (size_t) n) {
			fprintf(stderr, "cannot read %s\n", argv[1]);
			return 1;
		}
		fclose(f);
		last_n = 0;
		last_hash_n = 0;
		last_aes_n = 0;
		last_gz_n = 0;
		last_rd_n = 0;
		o = nsk_jsfix_source((const uint8_t *) buf, (size_t) n, &outlen,
				     argv[1]);
		printf("%s: %u rewrite(s) (ookla-fill %u, emotion-hash %u, aes %u, gunzip %u, reader %u), "
		       "%ld -> %u bytes\n", argv[1], last_n + last_hash_n + last_aes_n + last_gz_n + last_rd_n,
		       last_n, last_hash_n, last_aes_n, last_gz_n, last_rd_n, n, (unsigned) outlen);
		if (argc >= 3) {
			check(last_n + last_hash_n + last_aes_n + last_gz_n + last_rd_n == want,
			      "expected rewrite count");
		}
		if (argc >= 4 && o != NULL) {
			FILE *w = fopen(argv[3], "wb");

			if (w != NULL) {
				fwrite(o, 1, outlen, w);
				fclose(w);
				printf("wrote %s\n", argv[3]);
			}
		}
		free(o);
		free(buf);
		return fails ? 1 : 0;
	}

	test_matcher();
	test_hash_matcher();
	write_js_check("jsfix-check.js");
	printf("%s: %d failure(s)\n", fails ? "FAIL" : "PASS", fails);
	return fails ? 1 : 0;
}
