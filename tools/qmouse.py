"""Drive the ColibriOS guest by keyboard AND mouse over the QEMU monitor.

The guest ignores usb-tablet absolute events, but a plain PS/2 mouse works,
so position is reached by pinning the cursor in the top-left corner with a
burst of large negative deltas and then stepping out to the target.
"""
import socket
import sys
import time

MON = ('127.0.0.1', 4445)

KEYMAP = {'/': 'slash', '.': 'dot', ':': 'shift-semicolon', ' ': 'spc',
          '-': 'minus', '_': 'shift-minus', '?': 'shift-slash',
          '=': 'equal', '&': 'shift-7'}


class Mon:
    def __init__(self):
        self.s = socket.create_connection(MON, timeout=10)
        self.s.settimeout(0.5)
        time.sleep(0.6)
        self._drain()

    def _drain(self):
        try:
            self.s.recv(65536)
        except Exception:
            pass

    def cmd(self, line, delay=0.08):
        self.s.sendall((line + '\n').encode())
        time.sleep(delay)
        self._drain()

    def keys(self, text):
        for ch in text:
            if ch in KEYMAP:
                k = KEYMAP[ch]
            elif ch.isupper():
                k = 'shift-' + ch.lower()
            else:
                k = ch
            self.cmd('sendkey ' + k, 0.05)

    def run_dialog(self, cmdline):
        """Open the ColibriOS Run dialog and launch cmdline."""
        self.cmd('sendkey meta_l-r', 2.0)
        self.cmd('sendkey end')
        for _ in range(160):
            self.cmd('sendkey backspace', 0.02)
        self.keys(cmdline)
        self.cmd('sendkey ret', 0.5)

    def home(self):
        """Pin the pointer at the top-left corner."""
        for _ in range(30):
            self.cmd('mouse_move -120 -120', 0.02)

    def moveto(self, x, y, step=60):
        """Absolute move: corner-pin, then step out to (x, y)."""
        self.home()
        dx, dy = x, y
        while dx > 0 or dy > 0:
            mx = min(step, dx)
            my = min(step, dy)
            self.cmd('mouse_move %d %d' % (mx, my), 0.02)
            dx -= mx
            dy -= my

    def click(self, x=None, y=None):
        if x is not None:
            self.moveto(x, y)
        self.cmd('mouse_button 1', 0.15)
        self.cmd('mouse_button 0', 0.35)

    def shot(self, path, delay=1.2):
        self.cmd('screendump ' + path, delay)


if __name__ == '__main__':
    m = Mon()
    op = sys.argv[1]
    if op == 'run':
        m.run_dialog(sys.argv[2])
    elif op == 'click':
        m.click(int(sys.argv[2]), int(sys.argv[3]))
    elif op == 'move':
        m.moveto(int(sys.argv[2]), int(sys.argv[3]))
    elif op == 'shot':
        m.shot(sys.argv[2])
    print('ok', op)
