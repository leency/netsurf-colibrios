# Driving tests/ through the guest browser

The guest has no scripting channel back to the host, so the host drives. Three
pieces, all in this directory:

| | |
|---|---|
| `sweepsrv.py`    | serves `tests/`, hands out one fixture at a time on `/_run`, takes the verdict on `/collect`, reports on `/_status` |
| `sweepwatch.py`  | notices when the browser dies, keeps the evidence, resets the VM and re-enters the queue |
| `sweepreport.py` | turns what was collected into one verdict per fixture |

## Running one

Serve the fixtures (any free port; the guest reaches the host at 10.0.2.2):

```sh
python tools/sweepsrv.py 12181 tests /tmp/collect 6000
```

Point the guest browser at the queue — the address bar or the Run dialog:

```
/hd0/1/netsurf --enable_javascript=1 http://10.0.2.2:12181/_run
```

Leave the watcher running beside it, so a death does not end the sweep:

```sh
python tools/sweepwatch.py 4470 http://127.0.0.1:12181/_status \
    /tmp/collect tests path/to/ns.img /tmp/evidence
```

and read the result:

```sh
python tools/sweepreport.py /tmp/collect tests
```

A full pass over the self-checking fixtures takes about 20 minutes at a 6 s
settle.

## Fixture markers

A fixture that cannot be graded by an unattended sweep says so itself, in its
`<head>`:

```html
<meta name="ns-sweep" content="manual">     <!-- needs a human, or a server -->
<meta name="ns-sweep" content="visual">     <!-- graded by looking at it -->
<meta name="ns-sweep" content="measure">    <!-- reports numbers, no verdict -->
<meta name="ns-sweep" content="slow:35000"> <!-- verdict lands after N ms -->
<meta name="ns-sweep" content="helper">     <!-- not a test: a frame half, an index -->
```

`manual`, `visual`, `measure` and `helper` are left out of the queue; `slow:N`
gets its own settle. Without this, eight such fixtures came back as "no verdict" on
every run, which reads exactly like a fixture that broke.

## Things that cost time before

- **One browser instance.** Every relaunch without a reset leaves the old
  NetSurf running; a handful of them turn a 6 s/fixture sweep into a 30 s one
  and produce stalls of their own, which look just like crashes. The watcher
  always resets rather than relaunching alongside.
- **Grab the log before relaunching.** Each run rewrites `logs/nsdbg.txt`, so
  a death investigated after the next launch has no log left.
- **Inject nothing into `<head>`.** `jscheck.html` asserts that the first
  `<script>` in the document has BODY for a parent.
- **Append at the end of file**, not before the last `</body>`:
  `ifrreflow.html` carries a `d.write("</body>")` inside a script.
- **A short settle fabricates diffs.** `newprops.html` builds its table from
  script and reports different geometry at 1500 ms and at 6000 ms.
- **From a shell, export `MSYS2_ARG_CONV_EXCL='*'`** before passing a guest
  path like `/hd0/1/netsurf`: MSYS rewrites an argument starting with `/`
  into a Windows path before python sees it, and the command reaches the Run
  dialog as `C:\Program Files\Git\hd0\1\netsurf ... http;\10.0.2.2;12181\_run`.
