import socket, sys, time

def cmd(s, line, delay=0.12):
    s.sendall((line + '\n').encode())
    time.sleep(delay)
    try:
        s.recv(65536)
    except Exception:
        pass

def main():
    url = sys.argv[1] if len(sys.argv) > 1 else 'http://board.kolibrios.org/'
    shot = sys.argv[2] if len(sys.argv) > 2 else '/hd0/1/shot.png'
    s = socket.create_connection(('127.0.0.1', 4445), timeout=10)
    s.settimeout(0.5)
    time.sleep(1)
    try:
        s.recv(65536)
    except Exception:
        pass
    cmd(s, 'sendkey meta_l-r'); time.sleep(2)
    cmd(s, 'sendkey end')
    for _ in range(160):
        cmd(s, 'sendkey backspace', 0.03)
    line = '/hd0/1/netsurf S %s %s' % (shot, url)
    keymap = {'/': 'slash', '.': 'dot', ':': 'shift-semicolon',
              ' ': 'spc', '-': 'minus', '_': 'shift-minus', '?': 'shift-slash',
              '=': 'equal', '&': 'shift-7'}
    for ch in line:
        if ch in keymap:
            k = keymap[ch]
        elif ch.isupper():
            k = 'shift-' + ch.lower()
        else:
            k = ch
        cmd(s, 'sendkey ' + k, 0.06)
    cmd(s, 'sendkey ret')
    print('typed:', line)

main()
