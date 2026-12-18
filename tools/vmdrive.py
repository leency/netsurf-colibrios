#!/usr/bin/env python3
"""Minimal QEMU human-monitor client for driving a ColibriOS guest.

    vmdrive.py <port> status
    vmdrive.py <port> shot <out.png>
    vmdrive.py <port> key <sendkey-name> [<sendkey-name> ...]
    vmdrive.py <port> type <text>          # one sendkey per character
    vmdrive.py <port> run <command line>   # Run dialog: meta_l-r, clear, type, Enter
    vmdrive.py <port> raw <monitor command>
    vmdrive.py <port> quit

The monitor must have been started with
-monitor telnet:127.0.0.1:<port>,server,nowait.

Three things that cost time when this is rewritten from scratch:

  * screendump paths must use FORWARD slashes -- the monitor parses backslash
    escapes and answers "unsupported escape code: '\\U'" for a Windows path,
    writing nothing.
  * the socket timeout must stay small (0.03 s). recv() blocks for the whole
    timeout whenever the monitor has nothing to say, so a second's timeout
    turns 160 backspaces into three minutes.
  * screendump races the guest's repaint: dump, wait, and dump AGAIN before
    concluding anything about what a widget contains.

In Git Bash, export MSYS2_ARG_CONV_EXCL="*" for the calls that carry GUEST
paths (/hd0/1/...) -- but only those: it breaks the host paths (C:/...) in
the same command line.

To re-aim an already-running browser at another URL, do not launch a second
copy (three instances took a sweep from ~6 s/fixture to ~30 s): send f6, end,
~200 backspaces, then type the new URL.
"""
import re
import socket
import sys
import time

KEYMAP = {
    '/': 'slash', '.': 'dot', ':': 'shift-semicolon', ';': 'semicolon',
    ' ': 'spc', '-': 'minus', '_': 'shift-minus', '?': 'shift-slash',
    '=': 'equal', '+': 'shift-equal', '&': 'shift-7', ',': 'comma',
    '"': 'shift-apostrophe', "'": 'apostrophe', '\\': 'backslash',
    '!': 'shift-1', '@': 'shift-2', '#': 'shift-3', '$': 'shift-4',
    '%': 'shift-5', '^': 'shift-6', '*': 'shift-8', '(': 'shift-9',
    ')': 'shift-0', '<': 'shift-comma', '>': 'shift-dot', '[': 'bracket_left',
    ']': 'bracket_right', '{': 'shift-bracket_left', '}': 'shift-bracket_right',
    '~': 'shift-grave_accent', '`': 'grave_accent', '|': 'shift-backslash',
}


class Monitor:
    def __init__(self, port):
        self.s = socket.create_connection(('127.0.0.1', port), timeout=5)
        self.s.settimeout(0.03)
        time.sleep(0.3)
        self.drain()

    def drain(self):
        """Read whatever the monitor has to say; telnet echoes every keystroke
        with cursor-movement noise, so only lines that look like real replies
        (errors, info output) are kept."""
        out = b''
        while True:
            try:
                chunk = self.s.recv(65536)
                if not chunk:
                    break
                out += chunk
            except (socket.timeout, OSError):
                break
        text = out.decode('latin1', 'replace')
        text = re.sub(r'\x1b\[[0-9;]*[A-Za-z]', '', text)
        keep = []
        for line in text.replace('\r', '').split('\n'):
            line = line.strip()
            if not line or line.startswith('(qemu)') or line.startswith('QEMU '):
                continue
            # The echo of our own command arrives as one long smear of partial
            # re-echoes ("sscscrscre...screendump C:/..."); keep only real replies.
            if re.search(r'(?i)error|unsupported|could not|failed|unknown|invalid|VM status|paused|running', line):
                keep.append(line)
        return '\n'.join(keep)

    def cmd(self, line, delay=0.08):
        self.s.sendall((line + '\n').encode())
        time.sleep(delay)
        return self.drain()

    def key(self, name, delay=0.06):
        return self.cmd('sendkey ' + name, delay)

    def type_text(self, text):
        for ch in text:
            if ch in KEYMAP:
                k = KEYMAP[ch]
            elif ch.isupper():
                k = 'shift-' + ch.lower()
            else:
                k = ch
            self.key(k)

    def screendump(self, path):
        ppm = path.rsplit('.', 1)[0] + '.ppm'
        out = self.cmd('screendump ' + ppm.replace('\\', '/'), 0.6)
        try:
            from PIL import Image
            Image.open(ppm).save(path)
        except Exception as e:  # Pillow missing or dump failed
            out += '\n(png conversion failed: %s)' % e
        return out


def main():
    port = int(sys.argv[1])
    action = sys.argv[2]
    args = sys.argv[3:]
    m = Monitor(port)
    if action == 'status':
        print(m.cmd('info status', 0.2))
    elif action == 'shot':
        print(m.screendump(args[0]))
    elif action == 'key':
        for k in args:
            m.key(k, 0.12)
    elif action == 'type':
        m.type_text(' '.join(args))
    elif action == 'run':
        args = [a for a in args if a != '--no-enter']
        m.key('meta_l-r', 1.5)
        m.key('end', 0.1)
        for _ in range(120):
            m.key('backspace', 0.02)
        m.type_text(' '.join(args))
        time.sleep(0.3)
        if '--no-enter' not in sys.argv:
            m.key('ret', 0.2)
    elif action == 'raw':
        print(m.cmd(' '.join(args), 0.5))
    elif action == 'quit':
        m.cmd('quit', 0.2)
    else:
        print(__doc__)
        sys.exit(2)


if __name__ == '__main__':
    main()
