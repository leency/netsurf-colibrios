# css3test, local copy

Mirror of <https://css3test.com> (Lea Verou, MIT), trimmed to the tests that
can say something about this port.

## Running it

```sh
python tools/testsrv.py 12163
```

then open `http://<host>:12163/css3test/`. From ColibriOS the host is
`10.0.2.2`, so:

```
/hd0/1/netsurf --enable_javascript=1 http://10.0.2.2:12163/css3test/
```

Query parameters:

| param | effect |
| --- | --- |
| `?name=foo` | label the uploaded results (`tests/_results/foo.txt`) |
| `?collect=0` | do not upload |
| `?collect=http://10.0.2.2:12163` | upload to a host other than the page origin |
| `?filter=all` | include the CSS 2.2 specs the default view skips |

`collect.js` POSTs one line per test — `spec, group, feature, test, success,
prefix`, tab separated — to `/collect`, which `tools/testsrv.py` writes under
`tests/_results/`. That is the only way to see *which* of several thousand
tests failed; the page itself only shows a score.

## What was cut, and why

`tests.js` is generated. The original module index is `tests-full.js` (which
pulls in `tests/*.js`); regenerate with:

```sh
node tools/css3trim.mjs chrome-all
```

The exclusions:

1. **Every test the reference browser fails.** Chrome 148 scores 71% on the
   untrimmed suite. The missing 29% is CSS nobody has shipped — anchor
   positioning fallbacks, Houdini worklets, regions, exclusions — and keeping
   it only compresses the range we actually move through. The reference run is
   `chrome-all.txt` in this directory; drop a newer one in and re-run the
   script.
2. **border-radius**, in every longhand, shorthand and logical form. This port
   does not paint rounded corners.
3. **Out-of-scope specs**, listed with reasons in `css3trim.mjs`: animation
   and transition machinery, print/fragmentation, this quarter's Chrome
   exotica (anchor positioning, `calc-size()`, `corner-shape`), raster
   effects (masking, filters, CSS fill/stroke), scroll behaviour, and JS API
   surfaces (Typed OM, Houdini, Font Loading, containment, pointer events).
4. **The `interfaces` group** everywhere except `cssom-1`, `cssom-view-1` and
   `css-conditional-3` — window constructors are JS bindings, not CSS, but
   real pages do lean on `CSS.supports`/`matchMedia`/`styleSheets` for
   feature detection, so those stay.

That takes 6944 tests down to 3016 (2491 under the default filter, which
skips CSS 2.2), 734 features across 84 specs. Chrome scores 100% on what is
left, so any failure here is ours, on something worth having.
