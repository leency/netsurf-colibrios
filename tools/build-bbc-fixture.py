#!/usr/bin/env python3
"""
Build tests/bbcfix/ -- a self-contained copy of www.bbc.com's Next.js app.

Why this exists: bbc.com renders every photo as a grey rectangle because React
never hydrates, and eight rounds of probing the live site established only what
is NOT wrong (scripts run, the runtime installs, chunks register, currentScript
and getAttribute are right, async/await and timers work, no error is raised
anywhere). Debugging the last step needs the turbopack runtime to say what it
is doing, which means editing it -- which means a local copy.

It also removes the third-party payload. Ads, the consent manager and Piano
account for most of a 150-second load and one 60-second watchdog kill, and
none of them have anything to do with hydration.

The runtime is patched in three ways:

  1. Its asset base is hardcoded to the bbci.co.uk origin. Recomputed from
     document.currentScript so the fixture works from any directory, under
     file:// in the guest and http:// on the host alike.

  2. Chunks identify themselves with getAttribute("src") -- the literal
     attribute -- while the chunks being WAITED for are keyed through
     q(path) = base + path. Those agree on the live site only because its
     markup happens to use absolute URLs. With relative ones they would not,
     which would counterfeit the very hang we are chasing. Using .src (always
     resolved) keeps both sides absolute.

  3. registerChunk gets a running commentary: what registered, what it is
     waiting for, whether the wait completed, and each entry module it
     instantiates -- with throws reported rather than swallowed by the
     discarded promise D.forEach(F) leaves behind.

Usage:  python tools/build-bbc-fixture.py <dir-with-downloaded-chunks>
where the directory holds bbc.html plus a ch/ subdirectory of chunk files.
"""

import concurrent.futures
import os
import re
import shutil
import sys
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(os.path.dirname(HERE), 'tests', 'bbcfix')

# The deployed asset root of the captured build.
ASSET = ('https://static.files.bbci.co.uk/bbcdotcom/web/'
         '20260729-174851-148577b706-web-3.17.0-2/_next/')

# Hosts whose scripts are ads, analytics, consent or paywall. None of them
# take part in hydration and together they cost minutes per load.
THIRD_PARTY = (
    'cdn.tinypass.com', 'cdn.optimizely.com', 'static.bbci.co.uk',
    'gn-web-assets.api.bbc.com', 'emp.bbci.co.uk', 'cdn.cxense.com',
    'securepubads.g.doubleclick.net', 'cdn.privacy-mgmt.com',
    'www.googletagmanager.com', 'sb.scorecardresearch.com',
)

# Inline scripts that only bootstrap the above.
INLINE_IDS = ('inline-dotcom', 'inline-dotcom-config', 'inline-piano',
              'inline-googletag', 'inline-analytics')

LOGGER = (
    'var NSDBG=function(m){try{console.log("TP "+m)}catch(e){}};'
)

# --- the three runtime patches ------------------------------------------

BASE_FROM = 'let t="' + ASSET + '"'
BASE_TO = ('let t=(document.currentScript&&document.currentScript.src||'
           'location.href).replace(/static\\/chunks\\/[^\\/]*$/,"")')

SRC_FROM = 'if(e)return{src:e.getAttribute("src")};'
SRC_TO = 'if(e)return{src:e.src};'

# The two runtime chunks are minified independently, so the deferred-map
# helper and the chunk loader carry different one-letter names in each (z/x in
# one, X/T in the other). @Z@ and @X@ stand in for them: the same letter must
# recur throughout a match, which is what makes this a rename-proof template
# rather than a guess.
REG_FROM = (
    'e={async registerChunk(e,r){'
    'let n=function(e){if("string"==typeof e)return e;'
    'let r=decodeURIComponent(e.src.replace(/[?#].*$/,""));'
    'return r.startsWith(t)?r.slice(t.length):r}(e);'
    'if(@Z@("string"==typeof e?@Q@(e):e.src).resolve(),null!=r){'
    'for(let e of r.otherChunks)@Z@(@Q@("string"==typeof e?e:e.path));'
    'if(await Promise.all(r.otherChunks.map(e=>@X@(s.Runtime,n,e))),'
    'r.runtimeModuleIds.length>0)for(let e of r.runtimeModuleIds)'
    '!function(e,t){let r=I[t];if(r){if(r.error)throw r.error;return}'
    'W(t,s.Runtime,e)}(n,e)}}'
)

REG_TO = (
    'e={async registerChunk(e,r){'
    'let n=function(e){if("string"==typeof e)return e;'
    'let r=decodeURIComponent(e.src.replace(/[?#].*$/,""));'
    'return r.startsWith(t)?r.slice(t.length):r}(e);'
    'let rk="string"==typeof e?@Q@(e):e.src;'
    'NSDBG("enter "+n+" params="+(null!=r)+(r?" other="+r.otherChunks.length+'
    '" ids="+r.runtimeModuleIds.join("/"):""));'
    'NSDBG("resolve-key "+rk);'
    'if(@Z@(rk).resolve(),null!=r){'
    'for(let e of r.otherChunks)@Z@(@Q@("string"==typeof e?e:e.path));'
    'if(r.otherChunks.length>0)NSDBG("wait-key[0] "+'
    '@Q@("string"==typeof r.otherChunks[0]?r.otherChunks[0]:r.otherChunks[0].path));'
    'NSDBG("awaiting "+n);'
    'try{await Promise.all(r.otherChunks.map(e=>@X@(s.Runtime,n,e)))}'
    'catch(err){NSDBG("deps THREW "+n+" "+err);throw err}'
    'NSDBG("deps-ready "+n);'
    'if(r.runtimeModuleIds.length>0)for(let e of r.runtimeModuleIds){'
    'NSDBG("instantiate "+e);'
    'try{(function(e,t){let r=I[t];if(r){if(r.error)throw r.error;return}'
    'W(t,s.Runtime,e)})(n,e)}'
    'catch(err){NSDBG("instantiate THREW "+e+" "+err);throw err}'
    'NSDBG("instantiated "+e)}'
    'NSDBG("complete "+n)}}'
)


def templated_sub(text, frm, to):
    """Replace FRM with TO, where @Z@/@X@ match a minified identifier.

    Each placeholder is captured on first use and back-referenced afterwards,
    so a template only matches when the same name is used consistently.
    """
    parts = re.split(r'@([ZXQ])@', frm)
    pattern, seen = re.escape(parts[0]), set()

    for i in range(1, len(parts), 2):
        name = parts[i]
        if name in seen:
            pattern += '(?P=g%s)' % name
        else:
            pattern += r'(?P<g%s>\w+)' % name
            seen.add(name)
        pattern += re.escape(parts[i + 1])

    m = re.search(pattern, text)
    if m is None:
        return text, False

    out = re.sub(r'@([ZXQ])@', lambda p: m.group('g' + p.group(1)), to)
    return text[:m.start()] + out + text[m.end():], True


# The page component decides between the whole site and an empty screen on one
# lookup:
#
#     h = usePagesContext()[type]   ...   return h ? <the page/> : null
#
# The port renders null there -- #__next ends up holding one empty text node --
# with no error anywhere, so either `type` is not what the registry is keyed by
# or the registry's computed keys did not come out as strings. Both are one
# log line away, and neither is visible from outside the module.
PAGE_FROM = 'let{type:a,subtype:o,page:r,analytics:d,metadata:c,userAgent:p,statusCode:u}=e,{os:g,browser:m}=p,h=(0,n.usePagesContext)()[a]'
# Both halves stay inside the same `let` chain -- the source continues with
# `,[y]=Object.values(r)`, so ending the declaration with a semicolon leaves a
# statement that starts with a comma. That mistake cost a round: the chunk
# failed to parse, never registered, and the runtime sat on `awaiting` exactly
# the way a genuine dependency stall looks.
PAGE_TO = ('let{type:a,subtype:o,page:r,analytics:d,metadata:c,userAgent:p,'
           'statusCode:u}=e,{os:g,browser:m}=p,__c=(0,n.usePagesContext)(),'
           'h=__c[a],__dbg=function(){try{var m="TP page type="+'
           'JSON.stringify(a)+" component="+(typeof h)+" registry="+'
           '(__c?Object.keys(__c).length:"null")+" keys="+'
           '(__c?Object.keys(__c).slice(0,6).join(","):"");'
           '(window.__tpPage=window.__tpPage||[]).push(m);console.log(m)}'
           'catch(_){}}()')


# The slug the whole page hangs off comes from the address bar:
#
#     useCurrentSlug = () => s(useAppRouter().asPath)
#     s = path => { segs = path.split(...).filter(Boolean);
#                   return segs.length === 0 ? [BASE_SLUG] : segs }
#
# On the live site the address is "/", there are no segments, and the answer
# is "home" -- which is the key the page's data is filed under (SWR hashes it
# to @"home",). A fixture is served from a directory, so the segments are
# "bbcfix", "index.html" on the host and "hd0", "1", "TEST", ... in the guest;
# SWR misses, and the index page dies destructuring undefined. The address is
# the one thing a copy of a site cannot reproduce, so answer as the live site
# does. (Patching __NEXT_DATA__.query instead does nothing: the router never
# consults it for this, and it would make the fixture differ from the live
# site, where the query really is empty.)
SLUG_FROM = 'return 0===s.length?[a.BASE_SLUG]:s}'
SLUG_TO = 'return[a.BASE_SLUG]}'


def patch_page(text, name):
    """Report what the page component was handed, then behave as before."""
    hit = False

    if SLUG_FROM in text:
        text = text.replace(SLUG_FROM, SLUG_TO, 1)
        print('  %s: pinned the slug to home' % name)
        hit = True

    if PAGE_FROM in text:
        text = text.replace(PAGE_FROM, PAGE_TO, 1)
        hit = True

    return text, hit


def patch_runtime(text, name):
    """Apply the three edits, loudly refusing to guess."""
    out, applied = text, []

    for label, frm, to in (('base', BASE_FROM, BASE_TO),
                           ('src', SRC_FROM, SRC_TO),
                           ('registerChunk', REG_FROM, REG_TO)):
        out, ok = templated_sub(out, frm, to)
        if not ok:
            print('  !! %s: pattern %r not found -- NOT patched'
                  % (name, label))
            continue
        applied.append(label)

    if 'registerChunk' in applied:
        out = LOGGER + out

    print('  %s: patched %s' % (name, ', '.join(applied) or 'nothing'))
    return out


def strip_third_party(html):
    """Drop <script> elements that only exist to load ads and trackers."""
    dropped = [0]

    def kill(m):
        tag = m.group(0)
        if any(h in tag for h in THIRD_PARTY):
            dropped[0] += 1
            return ''
        if any(('id="%s"' % i) in tag for i in INLINE_IDS):
            dropped[0] += 1
            return ''
        return tag

    html = re.sub(r'<script\b[^>]*>.*?</script>', kill, html,
                  flags=re.DOTALL)
    print('  dropped %d third-party scripts' % dropped[0])
    return html


def fetch_closure(chunkdir):
    """Download every chunk the fixture can reach, not just the linked ones.

    The markup names only the chunks loaded up front. Everything else -- the
    route's own bundle and each lazily imported component -- is named in a
    string inside another chunk, and Next asks for those the moment hydration
    gets far enough to need them. The first build shipped only the linked set,
    so hydration ran, requested seven chunks that were not there, and stopped
    on a wall of 404s that the live site never hits.
    """
    seen = set(n for n in os.listdir(chunkdir) if n.endswith('.js'))
    pending = True

    while pending:
        wanted = set()
        for name in sorted(seen):
            text = open(os.path.join(chunkdir, name),
                        encoding='utf-8', errors='replace').read()
            for ref in re.findall(r'static/chunks/([\w~.\-]+\.js)', text):
                if ref not in seen:
                    wanted.add(ref)

        pending = wanted
        if not wanted:
            break

        def get(ref):
            url = ASSET + 'static/chunks/' + ref
            try:
                data = urllib.request.urlopen(url, timeout=40).read()
            except Exception as exc:
                return ref, None, str(exc)
            open(os.path.join(chunkdir, ref), 'wb').write(data)
            return ref, len(data), None

        with concurrent.futures.ThreadPoolExecutor(8) as ex:
            for ref, size, err in ex.map(get, sorted(wanted)):
                if err:
                    print('  !! %s: %s' % (ref, err))
                else:
                    print('  + %s (%d bytes)' % (ref, size))
                seen.add(ref)

    return len(seen)


def main():
    src = sys.argv[1] if len(sys.argv) > 1 else '.'
    chunkdir = os.path.join(src, 'ch')

    if not os.path.isdir(chunkdir):
        sys.exit('no chunk directory at %s' % chunkdir)

    print('closure:')
    print('  %d chunks total' % fetch_closure(chunkdir))

    chunks = os.path.join(OUT, '_next', 'static', 'chunks')
    if os.path.isdir(OUT):
        shutil.rmtree(OUT)
    os.makedirs(chunks)

    print('chunks:')
    for name in sorted(os.listdir(chunkdir)):
        if not name.endswith('.js'):
            continue
        text = open(os.path.join(chunkdir, name),
                    encoding='utf-8', errors='replace').read()
        if name.startswith('turbopack-'):
            text = patch_runtime(text, name)
        else:
            text, hit = patch_page(text, name)
            if hit:
                print('  %s: patched the page component' % name)
        # Optimizely cannot fetch its datafile here (adblocked on the
        # guest, absent from the bundle), so its 30 s onReady timeout
        # REJECTS -- an unhandled rejection that kills the app the same
        # way the ads one does. Its own API allows resolving with
        # {success:false}; do that instead.
        opt = 'i.reject(Error(j("onReady timeout expired after %s ms",t)))'
        if opt in text:
            text = text.replace(
                opt, 'i.resolve({success:!1,'
                'reason:"onReady timeout (fixture stub)"})', 1)
            print('  %s: optimizely onReady timeout -> resolve' % name)
        open(os.path.join(chunks, name), 'w',
             encoding='utf-8').write(text)

    # The build-id directory: manifests live here and Next fetches them by
    # this exact path.
    buildid = None
    html = open(os.path.join(src, 'bbc.html'),
                encoding='utf-8', errors='replace').read()
    m = re.search(r'_next/static/([A-Za-z0-9_-]{16,})/_buildManifest\.js', html)
    if m:
        buildid = m.group(1)
        bdir = os.path.join(OUT, '_next', 'static', buildid)
        os.makedirs(bdir)
        for f in ('_buildManifest.js', '_ssgManifest.js',
                  '_clientMiddlewareManifest.js'):
            p = os.path.join(src, f)
            if os.path.exists(p):
                shutil.copy(p, bdir)
        print('build id: %s' % buildid)

    print('html:')
    html = strip_third_party(html)
    html = html.replace(ASSET, '_next/')
    # Stripping ads/consent removes globals the app assumes exist on the
    # live site, and their absence is FATAL with JS on: an AdSlot provider
    # awaits window.dotcom.ads.enabled() (dotcom-bootstrap.js, stripped) and
    # a Piano hook calls window.tp.push (tinypass.min.js, stripped). Either
    # unhandled rejection sends Next to its error page, whose chunk is not
    # in the bundle -- the app unmounts and the DOM goes blank. Stub both.
    html = html.replace('<head>', '<head><script>'
                        'window.tp=window.tp||[];'
                        'window.dotcom=window.dotcom||'
                        '{ads:{enabled:function(){return Promise.resolve(false)},'
                        'getAdTag:function(){return null}},'
                        'bootstrap:function(){return Promise.resolve()}};'
                        '</script>', 1)
    # assetPrefix in __NEXT_DATA__ would send the route loader back to bbci.
    html = re.sub(r'"assetPrefix":"https://static\.files\.bbci\.co\.uk'
                  r'/bbcdotcom/web/[^"]*"',
                  '"assetPrefix":""', html)

    open(os.path.join(OUT, 'index.html'), 'w', encoding='utf-8').write(html)

    total = sum(os.path.getsize(os.path.join(dp, f))
                for dp, _, fs in os.walk(OUT) for f in fs)
    print('wrote %s (%.1f MB)' % (OUT, total / 1048576.0))


if __name__ == '__main__':
    main()
