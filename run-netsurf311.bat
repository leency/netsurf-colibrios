@ECHO OFF
REM Boot ColibriOS in modern QEMU with the NetSurf 3.11 payload as the first IDE
REM disk (FAT16). Inside ColibriOS it appears as /hd0/1 -> launch "netsurf" from EOLITE.
REM   * -vga std (Bochs VBE). -vga cirrus crashes this QEMU.
REM   * res\ sits next to the exe; respaths is derived from argv[0] at runtime.
REM   * BOARD app shows debug_board output (die()/logging).
REM   * Display is VNC only (:5): connect a viewer to 127.0.0.1:5905.
REM   * Monitor on telnet 127.0.0.1:4444.
REM
REM Modes (first argument, any order of the rest is not supported):
REM   run-netsurf311.bat        real time, TCG
REM   run-netsurf311.bat prof   deterministic -icount timing (see below)
REM   run-netsurf311.bat pcap   plus a pcap of every guest packet in net.pcap
REM   run-netsurf311.bat whpx   hardware virtualisation (Hyper-V platform);
REM                             guest instructions are ~10x cheaper than TCG.
REM                             If ColibriOS does not boot under it, drop the arg.

set QEMU=C:\Program Files\qemu\qemu-system-i386w.exe
set IMG=C:\Users\Leency\Desktop\kolibri.img
set ISO=C:\Users\Leency\Desktop\kolibri.iso
set DATA=C:\ports\leency\netsurf-3.11X\netsurf311.img

REM Timing. DEFAULT IS REAL TIME -- "Done 18.4s" then means 18.4 seconds by
REM your watch. Run "run-netsurf311.bat prof" for deterministic timing instead.
REM
REM   prof = -icount: the guest clock advances by instructions executed, not by
REM   host wall time, so a busy host stops leaking into the numbers (a fixture
REM   that swung 29% between runs -- css select 546ms vs 706ms -- came back as
REM   3444.9 vs 3445.1ms under opposite host load). The cost is that guest time
REM   and real time no longer agree AT ALL: a load that really took 50s reported
REM   18.4s. So use prof only to compare two builds against each other, never to
REM   ask how long a page actually takes. Numbers there are instruction counts,
REM   ~6x the real ones at shift=3, with cache effects absent.
REM   NOT shift=auto: it retunes itself to the host, which is the very
REM   dependence icount is for removing.
set ACCEL=
set NET=-nic user,model=rtl8139
if /I "%~1"=="prof" set ACCEL=-icount shift=3,sleep=off
if /I "%~1"=="whpx" set ACCEL=-accel whpx,kernel-irqchip=off
if /I "%~1"=="pcap" set NET=-netdev user,id=n0 -device rtl8139,netdev=n0 -object filter-dump,id=f0,netdev=n0,file=C:\ports\leency\netsurf-3.11X\net.pcap

REM hpet=on explicitly: without a HPET the kernel's get_clock_ns (core/apic.inc)
REM falls back to timer_ticks*10000000, i.e. 10ms steps, and every profiler zone
REM shorter than a tick reads 0.0 ms -- seen 2026-08-05, "css select 0.0 ms" over
REM 1781 calls. The profiler now says so itself ("WARNING no HPET" in the dump).
"%QEMU%" -m 1024 %ACCEL% ^
  -drive file="%IMG%",format=raw,if=floppy ^
  -cdrom "%ISO%" -boot a ^
  -drive file="%DATA%",format=raw,if=ide,index=0 ^
  -rtc base=localtime -M pc,hpet=on -vga std %NET% ^
  -audiodev dsound,id=snd0 -device AC97,audiodev=snd0 ^
  -usb -device usb-tablet -vnc :5 ^
  -monitor telnet:127.0.0.1:4444,server,nowait

exit
