"""Keep a fixture sweep moving, and preserve the evidence of every death.

sweepsrv.py hands the guest browser one fixture at a time; nothing else
notices when the browser dies. This polls /_status, and when the done count
has not moved for a while it:

  1. screenshots, so there is a record of whether the browser is GONE (bare
     desktop) or merely wedged (a window that stopped painting);
  2. pulls the guest's logs/nsdbg.txt out of the image -- BEFORE relaunching,
     because the next run overwrites it, which is why three sweeps' worth of
     deaths left no log behind;
  3. resets the VM rather than launching a second NetSurf. Every relaunch
     without a reset leaves the old browser running, and a handful of them
     turn a 6 s/fixture sweep into a 30 s one and produce stalls of their
     own -- an accumulation that reads exactly like a crash.

A fixture that takes the browser down twice is stubbed out so one bad page
cannot hold the run.

    python sweepwatch.py <monitor-port> <status-url> <collect-dir> \
                         <tests-dir> <image> <out-dir> [list-file]

The monitor must have been started with
`-monitor telnet:127.0.0.1:<port>,server,nowait`.
"""
import os
import re
import socket
import subprocess
import sys
import time
import urllib.request

MON = int(sys.argv[1])
URL = sys.argv[2]
COLLECT = sys.argv[3]
TESTS = sys.argv[4]
IMAGE = sys.argv[5]
EVID = sys.argv[6]
LIST = sys.argv[7] if len(sys.argv) > 7 else None

HERE = os.path.dirname(os.path.abspath(__file__))
os.makedirs(EVID, exist_ok=True)

STALL = 150          # seconds of no progress before we call it a death
# Seconds to let ColibriOS come back up before typing into the Run dialog.
# 75 was enough on an idle host and not enough with several VMs running: the
# desktop was not up yet, the whole command went into nothing, and the browser
# never started -- which the next poll reads as another death, resets again,
# and misses again. Nineteen fixtures were stubbed out that way in one run
# without the browser ever being unhealthy. Hence the generous value AND the
# retry in relaunch() below; a wasted minute per death is cheaper than a run
# that grinds itself into SWEEP-SKIPPED stubs.
BOOT = 150
# The guest cannot use the host-side status URL as it stands: under QEMU
# user-mode networking 127.0.0.1 inside the guest is the GUEST, so a relaunch
# built straight from it lands on "Error occurred fetching page -- TCP connect
# timed out" and the sweep never rejoins the queue. Every death then costs two
# more deaths and a SWEEP-SKIPPED stub, and the run reads as a browser that
# dies on every fixture. 10.0.2.2 is the host as the guest sees it.
GUEST_CMD_URL = re.sub(r"//(127\.0\.0\.1|localhost)\b", "//10.0.2.2",
                       URL.replace("/_status", "/_run"))
CMD = "/hd0/1/netsurf --enable_javascript=1 " + GUEST_CMD_URL

MARKER = re.compile(
    r'<meta\s+name=["\']ns-sweep["\']\s+content=["\']([^"\']+)["\']', re.I)
SKIP = ("manual", "visual", "measure", "helper")

# The Run dialog needs these spelled as sendkey names.
KEYMAP = {
    '/': 'slash', '.': 'dot', ':': 'shift-semicolon', ';': 'semicolon',
    ' ': 'spc', '-': 'minus', '_': 'shift-minus', '?': 'shift-slash',
    '=': 'equal', '+': 'shift-equal', '&': 'shift-7', ',': 'comma',
    '"': 'shift-apostrophe', "'": 'apostrophe', '\\': 'backslash',
    '!': 'shift-1', '@': 'shift-2', '#': 'shift-3', '$': 'shift-4',
    '%': 'shift-5', '^': 'shift-6', '*': 'shift-8', '(': 'shift-9',
    ')': 'shift-0', '<': 'shift-comma', '>': 'shift-dot',
    '[': 'bracket_left', ']': 'bracket_right', '{': 'shift-bracket_left',
    '}': 'shift-bracket_right', '~': 'shift-grave_accent',
    '`': 'grave_accent', '|': 'shift-backslash',
}


class Monitor:
    """The QEMU human monitor, over telnet, with no readline games."""

    def __init__(self, port):
        self.s = socket.create_connection(("127.0.0.1", port), timeout=5)
        self.s.settimeout(0.05)
        time.sleep(0.3)
        self.drain()

    def drain(self):
        out = b""
        try:
            while True:
                b = self.s.recv(4096)
                if not b:
                    break
                out += b
        except Exception:
            pass
        return out.decode("utf-8", "replace")

    def cmd(self, line, wait=0.2):
        self.s.sendall((line + "\n").encode())
        time.sleep(wait)
        return self.drain()

    def key(self, name, delay=0.06):
        return self.cmd("sendkey " + name, delay)

    def shot(self, path):
        # The monitor parses backslash escapes, so forward slashes only.
        return self.cmd("screendump " + path.replace("\\", "/"), 1.5)

    def run(self, command):
        """Open the Run dialog, clear it, and type a command line.

        One key per 60 ms is enough for ColibriOS; the mangled command lines
        this used to produce came from MSYS2 rewriting an argument that
        starts with '/' into a Windows path before python ever saw it, not
        from the guest. Callers from a shell need MSYS2_ARG_CONV_EXCL='*'.
        """
        self.key("meta_l-r", 1.5)
        self.key("end", 0.2)
        for _ in range(160):
            self.key("backspace", 0.02)
        time.sleep(0.3)
        for ch in command:
            if ch in KEYMAP:
                k = KEYMAP[ch]
            elif ch.isupper():
                k = "shift-" + ch.lower()
            else:
                k = ch
            self.key(k, 0.12)
        time.sleep(0.5)
        self.key("ret", 0.3)


def left():
    with urllib.request.urlopen(URL, timeout=5) as r:
        return int(r.read().decode().split("left=")[1].split()[0])


def queued():
    """The same queue the server built: fixtures whose own ns-sweep marker
    says they cannot be graded unattended are not in it, and a watcher that
    forgets that names the wrong page as the one that died."""
    if LIST:
        names = [l.strip() for l in open(LIST) if l.strip()]
    else:
        names = sorted(f for f in os.listdir(TESTS) if f.endswith(".html"))

    out = []
    for n in names:
        try:
            with open(os.path.join(TESTS, n), "rb") as f:
                head = f.read(4096).decode("utf-8", "replace")
        except OSError:
            head = ""
        m = MARKER.search(head)
        if m and m.group(1).strip().lower() in SKIP:
            continue
        out.append(n)
    return out


def next_fixture():
    done = set(f[:-4] for f in os.listdir(COLLECT) if f.endswith(".txt"))
    todo = [f for f in queued() if f[:-5] not in done]
    return todo[0] if todo else None


def grab_log(dest):
    """logs/nsdbg.txt out of the RUNNING image: QEMU holds it open for
    writing, but a shared read still works.

    fat16_read.py rather than fat16_grab.py, because the log is under LOGS/
    and grab only searches the root -- the cost is that read slurps the whole
    container, so this wants the memory for one image-sized buffer."""
    try:
        subprocess.run([sys.executable,
                        os.path.join(HERE, "fat16_read.py"),
                        IMAGE, "cat", "LOGS/NSDBG.TXT", dest],
                       capture_output=True, timeout=300)
        return os.path.exists(dest)
    except Exception:
        return False


def main():
    mon = Monitor(MON)
    last, mark = left(), time.time()
    deaths, seen = [], []

    while True:
        time.sleep(20)
        try:
            cur = left()
        except Exception as e:
            print("status unreachable:", e, flush=True)
            continue
        if cur == 0:
            print("sweep finished. deaths:", deaths, flush=True)
            return 0
        if cur != last:
            last, mark = cur, time.time()
            continue
        if time.time() - mark < STALL:
            continue

        stuck = next_fixture() or "unknown.html"
        tag = "%s-%d" % (stuck[:-5], len(deaths))
        mon.shot(os.path.join(EVID, tag + ".png"))
        got = grab_log(os.path.join(EVID, tag + ".log"))
        deaths.append(stuck)
        print("DEATH %d loading %s (%d left) -> %s.png%s"
              % (len(deaths), stuck, cur, tag,
                 ", log saved" if got else ", NO log"), flush=True)

        if stuck in seen:
            with open(os.path.join(COLLECT, stuck[:-5] + ".txt"), "w") as f:
                f.write("TITLE: \nSWEEP-SKIPPED took the browser down twice\n")
            print("  skipping", stuck, flush=True)
        else:
            seen.append(stuck)

        mon.cmd("system_reset", 0.5)
        time.sleep(BOOT)
        mon.run(CMD)

        # Typing into a desktop that is not ready loses the command silently
        # -- the Run dialog is left empty and nothing launches. Give it a
        # while to show up in the queue and type it once more if it did not.
        base = left()
        for _ in range(6):
            time.sleep(15)
            if left() != base:
                break
        else:
            print("  relaunch produced nothing, retyping", flush=True)
            mon.run(CMD)

        last, mark = left(), time.time()


if __name__ == "__main__":
    sys.exit(main())
