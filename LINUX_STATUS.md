# Linux-Laufzeit (Stufe 1)

Ziel: Linux-x86-64-Programme als installierbare Pakete (`.PKG`, `Laufzeit=Linux`) ausfuehren — als Uebersetzungsschicht wie Wine/Proton,
**nicht** als CPU-Emulation: der Programmcode laeuft nativ in Ring 3, nur die Systemaufrufe werden uebersetzt. Eigene `.ELF` bleiben unveraendert.

## Was funktioniert (in QEMU mit dem echten Kernel getestet, 05.11.2026)
* Statisch gelinkte ELF (ET_EXEC und static-PIE), glibc: Start (argc/argv/envp/auxv), `printf`, `malloc` (brk + mmap, mremap), Dateien
  (`fopen/read/write/lseek/stat/mkdir/rename/unlink/opendir`), `qsort`, Gleitkomma/`libm`, `clock_gettime`, `nanosleep`, `getrandom`,
  TLS ueber `arch_prctl(ARCH_SET_FS)`, stdin/stdout im Shell-Fenster (gekochter Modus mit Echo, Backspace, Strg+C = beenden, Strg+D = EOF).
* Selbsttest `paket/linuxtest/selbsttest.c`: 25 von 25 Pruefungen bestanden.
* Paket-Weg: Installationsfenster zeigt "Laufzeit: Linux", installiert nach `C:\PROGRAMME(Ix64)\<Name>\`, legt `C:\DATEN\<Name>\ROOT` an;
  "Start" / Programmliste / `run` starten das Programm ueber `elf_load_and_run()` -> `linux_starten()`.
* Lose Dateien: Shell-Befehl `linux <datei> [argumente]` (Wurzel `\LINUX`). `pkg <datei.pkg>` oeffnet das Installationsfenster.

## Aufbau
* `kernel/linux_abi.c` — Lader, Systemaufruf-Verteiler (~70 Aufrufe), Speicherverwaltung, Pfadabbildung, Terminal-Anbindung.
* `idt.c`: `syscall` ist nicht freigeschaltet (EFER.SCE aus) -> #UD aus Ring 3 -> `linux_syscall_emulieren()` (Opcode 0F 05 pruefen, rip += 2).
* `task.h/.c`: `linux_proz`, `fs_base` (FS-Basis-MSR wird beim Taskwechsel gesetzt); `elf.c`: `elf_task_starten()` ist jetzt der gemeinsame Teil
  (Task + Rechte), Register werden vor dem Sprung nach Ring 3 genullt (glibc liest rdx als atexit-Funktion).
* `userspace.c`: `userspace_protect_page()` (mprotect).
* Pfade: `/` = `C:\DATEN\<Name>\ROOT` (lose Programme: `\LINUX`), `/app` = Programmordner, `/host/...` = ganzes Laufwerk C: (Rechte gelten weiter,
  `elf_pfad_erlaubt`), `/dev/null|zero|urandom|tty`, `/proc/self/exe`.
* Rechte: Pakete laufen unter denselben Rechten wie andere installierte Programme (g_rechte).

## Stand Stufe 2 (Prozesse)
* Dynamisch gelinkte Programme: ld.so wird aus der Gast-Wurzel geladen (`/lib64`, `/lib/x86_64-linux-gnu`), getestet mit der Host-glibc.
* Threads (clone/futex WAIT+WAKE, pthreads: Mutex, Cond, Join), Pipes, socketpair, eventfd, dup, poll/select/epoll.
* fork/vfork/clone ohne CLONE_THREAD (Adressraum-Kopie), execve (inkl. `#!`-Skripte), wait4, kill, Prozesstabelle (pid, ppid, Zombie-Status).
* Tests: `tools/linuxtest/{th,pp,dl,fk}.c` (th: Threads, pp: Pipes/poll/epoll 20/20, fk: fork+pipe+wait+exec 3/3).

## Stand Stufe 3 (Sockets)
* AF_UNIX Stream (bind/listen/accept/connect, benannte Pfade und abstrakte Namen), AF_INET TCP ueber den eigenen Stapel (Verbinden nach aussen),
  Loopback (127.x, auch fuer lauschende Sockets) komplett im Kernel, UDP ueber den eigenen UDP-Stapel (max. 4 Sockets, 1472 Byte je Datagramm).
* sendto/recvfrom/sendmsg/recvmsg/sendmmsg/shutdown/getsockname/getpeername/getsockopt (SO_TYPE, SO_ERROR, Puffergroessen); setsockopt wird angenommen.
* DNS: Anfragen von glibc an Port 53 werden vom Kernel beantwortet (A-Eintraege ueber dns_aufloesen, `localhost` fest, AAAA leer) -> getaddrinfo geht ohne resolv.conf.
* Test `tools/linuxtest/sk.c`: UNIX + TCP-Loopback + getaddrinfo(localhost) 9/9. Der Weg nach aussen (example.com) war in der Testumgebung nicht pruefbar (kein Internet im Rechner der Entwicklung).

## Stand Stufe 4 (Signale)
* sigaction/sigprocmask/sigpending/sigsuspend/sigaltstack/rt_sigreturn mit echtem x86-64-Signalrahmen (ucontext, siginfo, FPU/SSE-Zustand), SA_RESTART/SA_NODEFER/SA_RESETHAND/SA_ONSTACK/SA_SIGINFO.
* kill/tgkill/tkill/raise, alarm/setitimer(ITIMER_REAL), SIGCHLD beim Ende eines Kindes, SIGPIPE bei EPIPE, Ctrl+C -> SIGINT (Handler) oder Beenden.
* Blockierende Aufrufe (read, poll, epoll, accept, wait4, futex, nanosleep ...) werden von Signalen unterbrochen (EINTR, bei SA_RESTART neu gestartet).
* Ausnahmen (Seitenfehler, #GP, #UD, #DE) gehen als SIGSEGV/SIGILL/SIGFPE an einen installierten Handler (siglongjmp-tauglich); ohne Handler wird beendet.
* Test `tools/linuxtest/sg.c` 13/13.

## Stand Stufe 5 (/proc, /sys, /etc, SCM_RIGHTS)
* Virtuelles `/proc` (self, <eigene pid>, thread-self: status, stat, statm, maps mit [heap]/[stack], cmdline, comm, limits, fd/, exe/cwd/root-Links; global: cpuinfo, meminfo,
  uptime, loadavg, stat, version, mounts, sys/kernel|vm|fs|net) und `/sys` (devices/system/cpu/online|possible|present, transparent_hugepage). Tabelle `vtab` in linux_abi.c.
* `/etc`-Ersatzdateien (passwd, group, hostname, hosts, resolv.conf, nsswitch.conf, machine-id, os-release, mtab) erscheinen nur, wenn die Datei im Gast-Wurzelordner fehlt.
* SCM_RIGHTS: Dateideskriptoren ueber UNIX-Sockets (sendmsg/recvmsg), sched_getaffinity.
* Tests: `tools/linuxtest/pr.c` 15/15, `sr.c` 3/3.

## Stand Stufe 6 (Speicher nur fuer Linux-Prozesse)
* Seiten werden erst beim ersten Zugriff angelegt (Bereichstabelle `la_vma`, bis 256 Bereiche je Prozess): anonymer Speicher, Heap (brk bis 16 GB), Stack (8 MB), Thread-Stacks,
  Datei-Abbilder (mmap von Dateien liest Seite fuer Seite beim Zugriff). Riesige Reservierungen (PROT_NONE, MAP_NORESERVE) kosten nichts; mprotect macht sie nutzbar.
* munmap/mremap/madvise(DONTNEED) arbeiten auf den Bereichen; fork kopiert nur bereits benutzte Seiten.
* Der Seitenfehler-Haken in idt.c greift nur fuer Linux-Tasks (Ring 3, Seite nicht vorhanden); alle anderen Programme und der Kern verhalten sich wie vorher.
* Test `tools/linuxtest/mm.c` 16/16.

## Grenzen (ehrlich)
* Kein Copy-on-Write (fork kopiert benutzte Seiten sofort), MAP_SHARED teilt nichts (auch nicht zwischen fork-Prozessen), Datei-Abbilder werden nicht zurueckgeschrieben,
  Seitenfehler bei Speichermangel beenden das Programm.
* /proc: nur der eigene Prozess, maps ist grob (Heap + Stack), Werte wie RSS/VmSize sind Naeherungen, MemTotal = frei + 256 MB (Naeherung).
* SCM_RIGHTS: Deskriptoren werden mit dem naechsten recvmsg ausgeliefert, nicht strikt an die Byteposition gebunden.
* Signale: Maske je Thread, anstehende Signale gelten je Prozess; kein SIGSTOP/SIGCONT (Auftragssteuerung fehlt), kein Echtzeit-Signal-Queueing, kein timer_create, alarm wird nur bei Systemaufrufen/Schlafen geprueft (nicht in reinen Rechenschleifen); keine UNIX-Datagramm-Sockets, kein SCM_RIGHTS (Dateideskriptoren verschicken), kein IPv6, kein AF_NETLINK;
  nach aussen lauschen (listen auf echter Karte) geht nicht, nur Loopback; TCP-Senden ist Stop-and-Wait (langsam); connect blockiert auch bei O_NONBLOCK; kein /proc ausser exe, keine Prozessgruppen/Sitzungen (Stubs).
* Speicher wird sofort belegt (kein Nachladen bei Seitenfehlern), fork kopiert den ganzen Adressraum (kein Copy-on-Write), mmap-Dateien werden kopiert.
* Ohne Image ist das Dateisystem FAT32 (keine Rechte, keine Symlinks, Gross-/Kleinschreibung egal); mit ext2-Image siehe Stufe 7.
* Terminal: ESC-Sequenzen werden verschluckt, kein Rohmodus -> ncurses geht noch nicht.
* ~~Keine Grafik~~ (ueberholt: Wayland, X11 ueber Xwayland, OpenGL/Vulkan in Software seit Stufe 14-17). Weiterhin **kein Ton** (kein ALSA/PulseAudio/PipeWire).
* Getestet nur in QEMU (q35, 2 Kerne).

## Fehlersuche
`linux_seriell_spiegeln = 2` (linux_abi.c) schreibt jeden Systemaufruf auf die serielle Schnittstelle; Abstuerze melden Register + Stack
(`[linux-absturz]`). Nicht umgesetzte Aufrufe stehen als `[linux] nicht umgesetzt: syscall N` im Serial-Log.

## Naechste Stufen
1. UNIX-Datagramme, mehr /proc (fremde Prozesse, task/), echte maps, TLS (bringen die Programme selbst mit; Kernel liefert Zufall/Zeit).
2. Shell + Coreutils als Gast-Wurzel (bash fuer steam.sh), Terminal mit Rohmodus/ESC.
3. Grafik: X11-/Wayland-aehnliches Protokoll, OpenGL/Vulkan, Audio.
4. Isolation/Namespaces (Steam-Laufzeit), dann Spiele. Danach Windows-Laufzeit (PE-Lader + Win32 nach Microsoft-Dokumentation).

## Stand Stufe 7 (Linux-Dateisystem ext2, nur fuer Linux-Programme)
* Liegt neben der Wurzel ein Image `<Wurzel>.000` (+ `.001`, ... je 256 MB), ist es fuer das Programm das Dateisystem `/`: Rechte, Symlinks, harte Links, Gross-/Kleinschreibung,
  Dateien > 4 GB, `statfs`, `utimensat`, `renameat2`, `openat`/`*at` mit Ordner-Deskriptor, `statx`, `fallocate`, `flock` (Stub), Datei-Sperren (Stubs). FAT32, der Datentraeger und alle anderen Programme bleiben unveraendert.
* `/proc`, `/sys`, `/dev/null|zero|urandom|random|tty|console` bleiben virtuell; `/host` (ganzes Laufwerk C:) und `/app` (Programmordner) bleiben FAT32; `/etc/*` faellt auf die eingebauten Ersatzdateien zurueck, wenn das Image sie nicht hat.
* `execve`, der dynamische Lader und alle Bibliotheken werden aus dem Image gelesen (`linux /bin/sh` startet ein Programm im Image). Ohne Image gilt alles wie bisher.
* Das Image entsteht mit Linux-Werkzeugen: `tools/rootfs/bauen.sh <Ordner> <Basis> [Groesse]` (mke2fs -d + split).
* Mehrere Prozesse/Threads teilen einen Mount; offene, geloeschte Dateien leben bis zum Schliessen weiter. Schreiben geht sofort durch (write-through), `e2fsck` meldet nach dem Test keine Fehler.
* Test `tools/linuxtest/ex.c` 151/151 (QEMU) plus dynamisches Programm aus dem Image.
* Grenzen: kein Journal (ext2), keine Geraete-/FIFO-Knoten (mknod), keine Benutzer-/Rechtepruefung (alle Zugriffe duerfen), Dateisystem-Zeit = RTC.

## Stand Stufe 8 (Shell + Befehle, Terminal-Rohmodus, Adressbereich)
* `tools/rootfs/busybox.sh LINUX 16M` baut ein Image mit BusyBox (ash-Shell + ca. 270 Befehle). `linux /bin/sh` startet die Shell im Befehlsfenster; getestet: ls, cat, cp, mv, mkdir, ln -s, find, tar, wc, seq, id, uname, Schleifen, Pipes (`tools/rootfs/test.sh`).
* Terminal: termios wird gespeichert (TCGETS/TCSETS*), Rohmodus (ohne ICANON) liefert jedes Zeichen sofort, ECHO/ISIG werden beachtet, TIOCGPGRP/FIONREAD u. a. Es gibt noch keine ESC-Folgen fuer Pfeiltasten.
* Adressbereich: Programme ohne PIE (feste Adresse ab 0x400000) liegen ueber der Identitaetsabbildung des Kernels. Aufgeteilte 2-MB-Bereiche behalten jetzt fuer den Kernel ihre Abbildung
  (Eintraege ohne User-Bit), und die gleichnamige physische Seite wird beansprucht (`pmm_seite_beanspruchen`); belegt der Kernel sie schon, startet das Programm nicht (Meldung `[linux] Adresse belegt`).
  PIE-Programme werden bei 0x555555554000 geladen, der Heap (brk) nicht-PIE-Programme liegt bei 2 TB -- keine Ueberlagerung. Auswirkung auf andere Programme: keine (die Kernabbildung bleibt erreichbar, Programmseiten werden wie vorher behandelt).
* Neu: prctl (angenommen), fsync/fdatasync/sync/fadvise (nichts zu tun), Datei-Sperren (Stubs).
* Bekannt: sendfile (40) fehlt (BusyBox faellt auf read/write zurueck), keine Pfeiltasten/Zeilenbearbeitung, kein Auftragssteuerung (Strg+Z).

## Stand Stufe 9 (bash, curl, Tastatur im Terminal)
- Abbild \LINUX.000 enthaelt jetzt zusaetzlich glibc-bash, curl, libz und CA-Zertifikate (ca. 28 MB; busybox bleibt enthalten, Lizenzen GPL/LGPL unter /usr/share/doc im Abbild).
- Pfeiltasten, Pos1/Ende, Einfg/Entf erreichen jetzt Linux-Terminalfenster (Ausnahme im Fenster-Manager) und werden im Rohmodus als xterm-Folgen (ESC[A ...) geliefert; Verlauf (Pfeil hoch) und Cursor-Bearbeitung der ash funktionieren.
- Abfrage ESC[6n (Cursorposition) wird beantwortet; '\b' bewegt nur den Cursor.
- Offen: externes DNS/HTTPS im Test nicht pruefbar (QEMU ohne Netz), sendfile, clone3, 32-Bit.

## Stand Stufe 10 (weitere Syscalls)
- sendfile, copy_file_range (Kopie ueber Kernel-Puffer, mit Offsets), clone3 -> ENOSYS (glibc nutzt clone), inotify_init(1)/add_watch/rm_watch (melden nie etwas). Test: tools/linuxtest/sf.c (5/5).
- Steam fuer Linux: Der Client ist laut Valve-Beta inzwischen 64-Bit, 32-Bit-Laufzeit bleibt fuer viele Spiele Pflicht -> 32-Bit-Modus nur fuer Linux-Aufgaben bleibt noetig, der Client selbst kann zuerst in 64 Bit laufen.

## Stand Stufe 11 (32-Bit-Linux-Programme, i386)
- Kompatibilitaetsmodus der CPU: GDT 7/8 = 32-Bit-Code/Daten (Selektor 0x3B/0x43), 9..11 = TLS (set_thread_area, pro Kern beim Taskwechsel nachgeladen, GS wird neu geladen). Nur Linux-Aufgaben (task.ist32); der Rest des Systems bleibt unveraendert.
- Einstieg ueber `int 0x80` (Vektor 0x80 erkennt CS 0x3B und geht in idt.c -> linux_syscall32): sys32() uebersetzt i386-Aufrufe auf die 64-Bit-Umsetzung inkl. Strukturen (stat64, timespec/timeval, iovec, rlimit, sigaction, _llseek, mmap2, futex-Zeitgrenze, execve-Zeigerlisten, set_thread_area).
- ELF32 (ET_EXEC und PIE) + 32-Bit-ld.so: Adressen: PIE 0x56555000, Interpreter/mmap ab 0x6FE00000 abwaerts, Stack 0x78000000. execve/fork zwischen 32 und 64 Bit.
- Speicher: Seiten unter dem Ende des RAMs (< 4 GB) liegen ueber der Identitaetsabbildung des Kerns; die gleichnamige physische Seite wird beansprucht. Fester Bereich 128-384 MB (nie vom Kern vergeben, nur ab 1 GB RAM) fuer ET_EXEC ab 0x08048000; ausserdem 4-12 MB fuer 64-Bit-ET_EXEC ab 0x400000. Weitere Adressen werden "wenn frei" beansprucht (Grenze: Programme mit sehr grossem Speicherbedarf).
- Tests: tools/linuxtest/t32.c (freistehend, 6/6), statisches und dynamisches glibc-32 (printf, malloc 5 MB, fopen aus ext2), 32-Bit-Programm aus 64-Bit-busybox-Shell.
- Offen fuer 32 Bit: Signale (32-Bit-Rahmen), clone/Threads (32-Bit-TLS), socketcall, statx/eigene Strukturen, vDSO, rseq, SSE-Zustand pro Thread.

## Stand Stufe 12 (32 Bit vollstaendiger)
- 32-Bit: clone/Threads (CLONE_SETTLS ueber user_desc, TLS pro Thread/fork), Signale (rt- und alter Rahmen, sigreturn 119/173, sigaltstack), socketcall + direkte Socket-Aufrufe (359-373, msghdr/iovec umgewandelt), select, epoll, eventfd, weitere Aufrufe. Test: tools/linuxtest/t32b.c (21/21), f32.c (fork).
- Fehler behoben: Prozesse teilten sich die Seitenverzeichnisse fuer 1-4 GB mit dem Kernel (userspace_create_address_space gibt jetzt PD 1..3 privat). Betraf nur Programme oberhalb 1 GB.
- Noch offen auf dem Weg zu Steam: Anzeige/Eingabe (X11/Wayland-Ersatz, /dev/fb0, evdev), echtes MAP_SHARED/memfd, timerfd/signalfd, GPU (Vulkan/OpenGL: nur Software moeglich), Netzwerk-Namensaufloesung ueber das echte Netz.

## Stand Stufe 13 (gemeinsamer Speicher, Grundlage fuer Wayland)
- memfd_create (64: 319, 32: 356), MAP_SHARED anonym und auf memfd, ftruncate/read/write/pread/pwrite/lseek/fstat auf memfd, Seiten mit PAGE_GEMEINSAM (Bit 10): werden beim Freigeben des Adressraums nicht freigegeben, beim fork geteilt.
- SCM_RIGHTS (Dateideskriptoren ueber Unix-Sockets) war vorhanden; fuer 32 Bit jetzt mit Umwandlung von msghdr/iovec/cmsghdr.
- Test: tools/linuxtest/shm.c (64 und 32 Bit je 14/14).
- Weg zu Wayland: (1) /dev/fb0 + evdev -> Win95OS-Fenster, (2) kleiner Compositor als Linux-Programm (libwayland-server, wl_shm, xdg-shell, wl_seat), (3) Xwayland fuer X11-Programme (Steam), (4) Software-Rendering (Mesa llvmpipe).

## Stand Stufe 14 (Anzeige, Eingabe, Wayland-Compositor)
- `/dev/fb0` (800x600, XRGB8888, 32 bit/Pixel): FBIOGET_VSCREENINFO/FSCREENINFO (64 und 32 Bit), mmap (MAP_SHARED, gemeinsamer Speicher), read/write. Beim ersten Oeffnen erscheint das Fenster "Linux-Anzeige"; der Bildspeicher wird jeden Bildaufbau des Fenstermanagers gezeichnet. Schliesst der Benutzer das Fenster, oeffnet das naechste open("/dev/fb0") es wieder.
- `/dev/input/event0` (evdev): Tasten (Linux-KEY_*, US-Belegung, Umschalt/Strg), Maustasten BTN_LEFT/RIGHT/MIDDLE, absolute Zeigerposition ABS_X/ABS_Y im Anzeigebereich (0..799/0..599), Mausrad REL_WHEEL. Ioctl: EVIOCGVERSION/ID/NAME/BIT/ABS/GRAB. poll/epoll/nonblock gehen. Es gibt nur Tastendruecke (kein Loslassen) vom Fenstermanager: jeder Druck wird als Druck+Loslassen geliefert.
- Umgebung der Linux-Programme: XDG_RUNTIME_DIR=/tmp, WAYLAND_DISPLAY=wayland-0.
- Compositor `wlkomp` (tools/wayland/kompositor.c, mit libwayland-server): wl_compositor, wl_subcompositor, wl_shm, xdg_wm_base (Toplevel inkl. Maximieren/Vollbild, Popups mit Positionierer), wl_seat (Zeiger + Tastatur mit xkb-Belegung aus /usr/share/win95os/us.xkb), wl_output, wl_data_device_manager (nur Geruest). Eigene Titelleiste mit Schliessen-Knopf, Ziehen, Stapelreihenfolge. Beenden mit Strg+Alt+Q. Start: `linux /usr/bin/wlkomp` (laeuft weiter), danach Programme in einem zweiten Fenster.
- Test: `linux /usr/bin/wlclient` (tools/wayland/wlclient.c: Fenster, Zeiger, Tasten) und tools/linuxtest/fb.c (fb0 + evdev). In QEMU geprueft: Verbindung, Registry, shm per SCM_RIGHTS, xdg-configure, Keymap, Fensterdarstellung, Klick/Taste, sauberes Aufraeumen beim Beenden.
- Offen: Tastaturbelegung nur US (Umlaute fehlen), kein dmabuf/EGL (nur wl_shm; Mesa llvmpipe muss ueber wl_shm liefern), Xwayland fuer X11, Cursorbild des Clients, Fenstergroessen veraendern, Zwischenablage, timerfd/signalfd, aufloesungsunabhaengige Anzeige.

## Stand Stufe 15 (X11 ueber Xwayland)
- Xwayland 23.2 (Ubuntu-Pakete, samt Bibliotheken, xkbcomp und xkb-Daten) im Root-Dateisystem; Umgebung der Linux-Programme enthaelt jetzt DISPLAY=:0.
- Start: Fenster 1: `linux /usr/bin/wlkomp`; Fenster 2: `linux /usr/bin/x11-start` (= Xwayland -ac :0, ca. 30-40 s im Emulator); Fenster 3: X11-Programme, z. B. `linux /usr/bin/xclock`. In QEMU geprueft: xclock zeichnet sich in einem Wayland-Fenster.
- Xwayland laeuft "rootful": ein Wayland-Fenster enthaelt den ganzen X-Bildschirm (500x375). Rootless (`-rootless`) braucht einen X-Fenstermanager im Kompositor (WL_SURFACE_ID/xwayland-shell) - offen. `-fullscreen` wird vom Kompositor noch nicht umgesetzt.
- `-ac` noetig: die Zugriffspruefung ueber SO_PEERCRED/uid schlaegt noch fehl ("Authorization required").
- Meldungen "Could not resolve keysym XF86..." beim Start sind Warnungen (xkb-Tabelle des Kompositors hat Tasten ueber 255).
- Offen fuer Steam: OpenGL/Vulkan per Software (Mesa llvmpipe/lavapipe), Steam-Client selbst, 32-Bit-Laufzeit, Netz/HTTPS, Fenstergroesse/Aufloesung, Tastaturbelegung de.

## Stand Stufe 16 (OpenGL in Software: Mesa llvmpipe)
- Mesa 25.2 (llvmpipe, JIT ueber LLVM 20) im Root-Dateisystem (jetzt ~300 MB, zwei Teile LINUX.000/LINUX.001). X11-Programme nutzen OpenGL ueber die Software-Schnittstelle von Xwayland (glamor/GBM ist aus).
- Test: `linux /bin/sh /usr/bin/xtest` (startet Xwayland und glxgears; wlkomp muss laufen): glxgears zeichnet die Zahnraeder, im Emulator (QEMU ohne KVM) etwa 3 Bilder/s; die Anfangszeit (Laden von LLVM, Shader-Uebersetzung) betraegt mehrere Minuten im Emulator.
- Fehler behoben: Limit der Speicherbereiche je Linux-Prozess (LA_VMAS) von 256 auf 1536 (Mesa laedt sehr viele Bibliotheken; vorher ENOMEM beim mmap). setpriority/sched_setscheduler/sched_setparam werden angenommen.
- Offen: Vulkan (lavapipe), Steam-Client, shmget (MIT-SHM) , 32-Bit-Mesa fuer 32-Bit-Spiele, Geschwindigkeit (nur Software), echte Hardware-Beschleunigung gibt es nicht.

## Stand Stufe 17 (Vulkan, 32-Bit-Mesa, System-V-Speicher)
- System-V-Speicher: shmget/shmat/shmctl/shmdt (Linux 29/30/31/67; Schluessel, IPC_PRIVATE, IPC_STAT, IPC_RMID, fork-Teilung) auf Basis der memfd-Objekte -> MIT-SHM der X-Programme. Test tools/linuxtest/sysv.c: 9/9. (32-Bit-ipc-Sammelaufruf noch nicht.)
- Vulkan: lavapipe (Mesa 25.2, Vulkan 1.4, Software, LLVM-JIT) im Root-Dateisystem inkl. Lader und ICD-Datei. In QEMU: `vulkaninfo --summary` zeigt "llvmpipe (LLVM 20.1.2, 128 bits)". vkcube: Fenster nicht bestaetigt (Emulator zu langsam fuer die Pruefung).
- 32-Bit-Mesa/Vulkan (i386-Bibliotheken unter /usr/lib/i386-linux-gnu, /usr/lib32 verweist darauf): 32-Bit-Programm legt vkCreateInstance an und findet das Geraet llvmpipe (tools/linuxtest/vk32.c, Aufruf /usr/bin/vkthree). 32-Bit-OpenGL ueber X11 nicht getestet.
- Bekannt: Beim Laden sehr grosser Dateien (LLVM, ~140 MB) belegt das Linux-Programm die Kernsperre lange; die Oberflaeche bleibt dann im Emulator minutenlang stehen (Haenger-Meldung). Auf schneller Hardware kuerzer; Abhilfe (Sperre beim Datei-Nachladen freigeben) offen.
- Root-Dateisystem jetzt ~730 MB in drei Teilen (LINUX.000-.002).

## Prüfung der Bedienelemente (Wayland-Kompositor), Stand Windows-Stufe 3d
Neu in `wlkomp`:
- Titelleiste: Maximieren/Wiederherstellen-Knopf (neben Schließen); Fenstergröße ziehen an der unteren rechten Ecke (xdg_toplevel.configure mit RESIZING) und per `xdg_toplevel.resize`.
- Popup-Menüs mit `grab` werden bei Klick außerhalb mit `popup_done` geschlossen (GTK/Qt-Menüs).
- Tastenwiederholung (`repeat_info` 25/s nach 400 ms; zuvor war sie abgeschaltet), waagerechtes Scrollen (REL_HWHEEL).
- Zwischenablage (wl_data_device_manager): Auswahl wird zwischen Programmen weitergereicht (Text über Pipe), beim Fensterwechsel an das fokussierte Programm gesendet. Ziehen und Ablegen (Drag-and-drop) fehlt weiter.
- Deutsche Tastaturbelegung `/usr/share/win95os/de.xkb` ist jetzt die Vorgabe (Umlaute, ß, AltGr); `wlkomp <Datei>` wählt eine andere (`us.xkb` bleibt im Abbild).
Weiterhin offen: Mauszeiger-Bild der Programme (Kompositor zeigt nur den Win95OS-Zeiger), Minimieren, Doppelklick auf Titelleiste, Textfeld-Protokoll (Eingabemethoden), Touch, dmabuf/EGL, Fenstergröße über alle vier Kanten, Tastenfreigabe-Ereignisse nur als schnelles Drücken+Loslassen aus evdev (Dauerdruck für Spiele daher ungenau).
Im Emulator geprüft: Start, Anzeigefenster, Verbindung eines Wayland-Programms, Tastaturbelegung (66504 Byte). Die neuen Knöpfe/Zwischenablage sind übersetzt, aber noch nicht interaktiv ausprobiert.

## Bedienelemente, zweite Runde
- Tastatur: Die Linux-Anzeige bekommt jetzt ROHE Tastencodes (Set-1-Scancode → Linux-KEY_*) mit Drücken, Wiederholen (Wert 2) und Loslassen, direkt aus dem Tastaturtreiber (PS/2 und USB). Zeichen→US-Taste entfällt; damit stimmen deutsche Belegung (`de.xkb`), Umlaute, AltGr, Totasten und Dauerdruck (Spiele). Loslassen wird auch gemeldet, wenn der Fokus inzwischen gewechselt hat. In QEMU geprüft: z/y/a → Codes 44/21/30.
- Mauszeiger: `cursor-shape-v1` (Formen werden auf Win95OS-Zeigerformen abgebildet) und `wl_pointer.set_cursor` mit eigenem Bild (der Kompositor zeichnet es, der Win95OS-Zeiger wird über der Anzeige ausgeblendet; ioctl 0x4EF0 auf /dev/fb0, intern CURSOR_UNSICHTBAR).
- Minimieren (Knopf in der Titelleiste, `xdg_toplevel.set_minimized`); minimierte Fenster liegen als Kästchen am unteren Rand, Klick holt sie zurück (ohne Beschriftung: der Kompositor hat keine Schrift).
- Ziehen und Ablegen (`start_drag`, enter/motion/drop/finish, Kopieren).
- `xdg-decoration`: Server-seitige Rahmen werden verlangt, GTK/Qt zeichnen keine eigenen.
- Eingabemethoden (text-input/input-method) werden bewusst nicht angeboten: die Programme verwenden dann ihre eigene Tastenbelegung samt Totasten/Compose. Für chinesisch/japanisch bräuchte es einen Eingabemethoden-Dienst.
- dmabuf/EGL: nicht vorhanden (keine DRM-Geräte). Mesa nutzt dann die Software-Übergabe über wl_shm (llvmpipe/lavapipe). Echte GPU-Beschleunigung bräuchte einen Grafiktreiber.
- Noch offen: relative-pointer/pointer-constraints (Maus gefangen in Spielen), Fenstergröße über alle Kanten, primary-selection (Mittelklick-Einfügen), Beschriftung der minimierten Fenster. Neu geprüft nur: Start, Tastencodes, Anzeige der drei Titelknöpfe; Zeigerbilder, Minimieren, Ziehen/Ablegen, Zwischenablage sind übersetzt, aber nicht interaktiv ausprobiert.

## Spiele-Eingabe (Kompositor)
- `relative-pointer` + `pointer-constraints` (lock/confine): Bei "lock" wird der Zeiger nach jeder Bewegung in die Mitte des Programmfensters zurückgesetzt (ioctl 0x4EF1 auf /dev/fb0 → mouse_position_inject), die Differenz geht als relative Bewegung ans Programm, der Zeiger ist unsichtbar. "confine" hält den Zeiger im Fenster. Grenze: nur absolute Zeigerpositionen als Quelle, daher bei sehr schnellen Bewegungen pro Takt begrenzt auf die Fensterhälfte; nicht mit einem Spiel geprüft.
- Fenstergröße an allen vier Kanten und Ecken (Zeigerform wechselt), auch per `xdg_toplevel.resize`. In QEMU geprüft: Zeigerform an der Ecke. Das Verkleinern/Vergrößern des Inhalts hängt am Programm (der Testclient ignoriert configure-Größen).
- `primary-selection`: Markieren + Mittelklick-Einfügen zwischen Programmen (wie die Zwischenablage, ungeprüft).

## Paket LINUX.PKG (C:\Pakete): Linux-Terminal und .deb-Installer
- `Pakete\LINUX.PKG` (Manifest `Laufzeit=Linux`, `Wurzel=Gemeinsam`): die Programme laufen in der gemeinsamen Linux-Wurzel `\LINUX` (Abbild `\LINUX.000` ...), nicht in einer eigenen `C:\DATEN\<Name>\ROOT`.
- "Linux-Terminal" (`lsh.elf`) startet `/bin/sh`. "Linux-Paket (.deb) installieren" (`debinst.elf`) ist die Zuordnung fuer `*.DEB` (Doppelklick im Explorer): ar + tar aus BusyBox entpacken `data.tar.gz/.xz/.bz2/.lzma` nach `/`, Dateiliste in `/var/lib/win95os/deb/<Paket>.list`, Name/Version/Depends werden angezeigt.
- Grenzen: `data.tar.zst` (Ubuntu ab 21.10) wird noch nicht entpackt (Meldung), keine Konfigurationsskripte (preinst/postinst), keine Abhaengigkeitsaufloesung, keine dpkg-Datenbank (Entfernen nur ueber die Dateiliste von Hand).
- In QEMU geprueft (xz-.deb mit Symlink: Installation, Datei danach per `linux /bin/cat` lesbar). Quelle der Starter: `paket/linuxwerk/linuxwerk.c`, vorgebaute Programme im Quellbaum, neu bauen mit `paket/werkzeuge_bauen.sh`.
- Start ohne offenes Befehlsfenster (Doppelklick auf eine .deb im Explorer): `linux_starten` oeffnet jetzt eines (`shell_open()`); vorher lief das Programm unsichtbar ("startet gar nicht").

## Steam-.deb-Test (steam-launcher 1.0.0.87, 2026-11-07)
- ar/xz/tar von Hand im Gast: funktioniert (busybox-tar braucht `xz -d` vorher).
- Fund 1: `/usr/bin/env` fehlte -> `#!/usr/bin/env bash` schlug mit "not found" fehl. Behoben in tools/rootfs/busybox.sh (wirkt erst nach Rootfs-Neubau).
- Fund 2: BusyBox-readlink kennt kein `-e` (bin_steam.sh laeuft trotzdem weiter).
- bin_steam.sh startet, entpackt bootstraplinux_ubuntu12_32.tar.xz nach ~/.local/share/Steam: Rootfs (~730 MB) ist voll -> "No space left on device". Steam braucht deutlich mehr Platz (HOME auf Host-FAT oder groesseres Rootfs noetig).
- Danach laedt Steam den Client aus dem Internet: im Sandbox-Test nicht pruefbar.

## Steam fuer Linux, Fortsetzung (12.11.2026)
Test: Linux-Abbild 1,5 GB (LINUX.000-005), steam-launcher-.deb entpackt, `steam` mit wlkomp + Xwayland gestartet.
- Behoben: minutenlanger Stillstand des ganzen Systems beim Entpacken des Steam-Startpakets. Ursache im FAT32-Treiber (darauf liegen die ext2-Teildateien): (1) es wurde nur EINE Dateiposition gemerkt, jeder Ruecksprung lief die Clusterkette vom Dateianfang ab (bis 65536 Schritte je 4-KB-Block, unter der Kernel-Sperre); jetzt Positionskarte fuer 8 Dateien mit Stuetzpunkten alle 32 Cluster (kernel/fat32.c, kk[]). (2) FSInfo wurde nach JEDEM Schreiben gelesen und neu geschrieben; jetzt nur, wenn Cluster belegt wurden oder der Freiwert vom zuletzt geschriebenen abweicht. Nachher: fsck.fat und e2fsck ohne Strukturfehler.
- Behoben: /dev/fd/N, /proc/self/fd/N, /dev/stdin|stdout|stderr (bash "<(...)", mapfile, Steams setup.sh). Sie liefen mit ext2-Wurzel ins Abbild (ext_umgehen) und waren in open/stat unbekannt; jetzt wie dup() auf Deskriptor N.
- Linux-Abbild ergaenzt (tools/rootfs/glibc_ergaenzen.sh): coreutils-readlink (bin_steam.sh braucht -e), ldd (ohne ldd meldet Steam "32-Bit-libc fehlt"), ldconfig + ld.so.conf + ld.so.cache, libdl/libpthread/librt/... (64 Bit), /etc/passwd + group mit "user" (UID 1000).
- Stand: bin_steam.sh richtet ~/.local/share/Steam ein, steam.sh entpackt die Steam-Laufzeit, die 32-Bit-Bibliothekspruefung besteht. Dann bricht steam-runtime-check-requirements mit Status 71 ab: "Steam now requires user namespaces to be enabled". Dafuer gibt es keinen Schalter.
- Naechster grosser Schritt: Namensraeume in der Linux-Schicht fuer bubblewrap/pressure-vessel (clone/unshare mit CLONE_NEWUSER|CLONE_NEWNS|CLONE_NEWPID, /proc/self/uid_map|gid_map|setgroups, Mount-Tabelle je Prozess mit Bind-Mounts, tmpfs, proc, pivot_root, umount2). Ohne das startet weder der Steam-Client-Container noch steamwebhelper.
- Weiter offen: mkfifo/mknod(S_IFIFO) (srt-logger, nur Protokoll), python3 (steamdeps, optional), zenity/xterm (Steams Meldungsfenster; ohne sie fragt es im Terminal "Press enter"), Download des Clients (in der Testumgebung ohne Internet nicht pruefbar). Der Win95OS-Befehl "linux" trennt Argumente nicht an Anfuehrungszeichen.

## Namensraeume fuer bubblewrap / pressure-vessel (12.11.2026)
- Mount-Namensraum je Prozessgruppe (struct la_ns in kernel/linux_abi.c): Tabelle Ansichtspfad -> globaler Pfad, laengstes Praefix gewinnt. Uebersetzt wird erst beim Zugriff (ext_ziel, host_pfad, /proc-Dateien, Interpreter); cwd und Dateipfade fuer dirfd bleiben in der Ansicht.
- Neu: mount (Bind, MS_MOVE, tmpfs als frischer Ordner /tmp/.w95ns-*, proc, sysfs/cgroup, devpts, mqueue; Remount und Weitergabe-Arten angenommen), umount2 (samt Untermounts), pivot_root (auch "." "."), unshare, clone mit CLONE_NEWNS (neue Tabelle) und den uebrigen CLONE_NEW* (angenommen), setns (EINVAL), capget (fuellt Daten), signalfd/signalfd4, waitid.
- /proc: uid_map, gid_map, setgroups beschreibbar; /proc/<pid> auch fuer andere Prozesse (Naeherung mit Daten des Aufrufers); /proc/self/ns/*; mountinfo und mounts aus der Tabelle; unprivileged_userns_clone = 1, max_user_namespaces, overflowuid/gid. /proc/self/fd/N liefert den Pfad in der Ansicht. openat/newfstatat relativ zu einem geoeffneten /proc-Ordner. /dev/full; /dev/fd als Ordner = /proc/self/fd.
- Behoben dabei: standardmaessig ignorierte Signale (SIGCHLD) wurden auch dann verworfen, wenn sie blockiert waren -> signalfd sah sie nie. readlink auf Geraete/FAT-Dateien lieferte ENOENT statt EINVAL.
- Diagnose: "echo 1 > /proc/sys/kernel/w95_spur" schreibt jeden Systemaufruf mit Pfad und Ergebnis auf die serielle Konsole (Standard aus).
- Linux-Abbild: libcap.so.2 (srt-bwrap), siehe tools/rootfs/glibc_ergaenzen.sh.
- Getestet (QEMU): srt-bwrap --bind / / true; srt-bwrap --ro-bind / / --tmpfs /tmp --proc /proc --dev /dev /bin/sh -c ...; steam-runtime-check-requirements rc=0. Im echten Steam-Ablauf: "Steam client's requirements are satisfied", der Steam-Client (ubuntu12_32/steam) startet.
- Vereinfachungen: absolute Symlinks in gebundenen Baeumen werden global aufgeloest; tmpfs-Ordner bleiben unter /tmp liegen; /dev/pts im Container leer; PID-Namensraum ohne eigene Nummern.
- Naechste Luecken (Steam-Client startet, laeuft dann in einer Neustart-Schleife): 32 Bit clock_gettime64 (403), faccessat2 (439), sigprocmask (126), ipc (117: Semaphore), mknodat (297) und 64 Bit mknodat (259) fuer benannte Pipes (Steam "m_NamedPipe"), statx (332) ausserhalb des ext2, rseq (386), Locale en_US.UTF-8.

## Linux-Luecken, Runde 1 (13.11.2026)
- FIFOs (mknod/mknodat, mkfifo) auf ext2 ueber `lx_knoten` + `fifo_tab`; Oeffnen haengt sich an die Pipe-Logik (fuer `~/.steam/steam.pipe`, im echten Steam-Lauf noch ungeprueft).
- 32-Bit: `*_time64`-Aufrufe (403/404/406/407/412/413/414/422), faccessat2 (439), mknodat (297), mknod (14), altes sigprocmask (126); 64-Bit: statx ausserhalb ext2, close_range (436), faccessat2.
- Spur: `/proc/sys/kernel/w95_spur` (1 = alle Aufrufe, 2 = nur Fehler), jetzt auch fuer 32-Bit-Programme (je Prozess).
- Offen fuer Steam: 32-Bit `ipc` (117) fuer System-V-Semaphoren (semget/semop/semctl), Locale-Warnung.

## System-V-Semaphoren, ipc(117) (15.11.2026)
- semget/semop/semtimedop/semctl (64 Bit: 64/65/220/66) in kernel/linux_abi.c: systemweite Tabelle (32 Saetze zu je bis
  64 Semaphoren), semop alles-oder-nichts, Warten mit Wecken bei jeder Aenderung, IPC_NOWAIT/Frist -> EAGAIN, Signale ->
  EINTR, IPC_RMID weckt Wartende (danach EINVAL), GETVAL/SETVAL/GETALL/SETALL/GETPID/IPC_STAT (32- und 64-Bit-Layout).
  SEM_UNDO wird angenommen, beim Prozessende aber nicht zurueckgerechnet.
- 32 Bit: Sammelaufruf ipc(117) (SEMOP/SEMGET/SEMCTL/SEMTIMEDOP, SHMAT/SHMDT/SHMGET/SHMCTL mit shmid64_ds-Umwandlung) und die
  Einzelaufrufe 393-398 (semget/semctl/shmget/shmctl/shmat/shmdt); clock_nanosleep (267, glibc-usleep).
- Test tools/linuxtest/sem.c (QEMU): sem64 19/19, sem32 21/21 (inkl. ausdruecklichem ipc(117)).
- Steam fuer Linux mit Netz in QEMU noch nicht erneut durchlaufen (Windows-Steam hatte in dieser Runde Vorrang).

## Steam und Python in der Linux-Schicht, mit Oberflaeche (QEMU, 17.11.2026)
Ablauf wie ein Nutzer: `C:\Pakete\LINUX.PKG` im Explorer doppelklicken und installieren, dann `steam_latest.deb` (steam-launcher
1.0.0.87) im Explorer doppelklicken (debinst entpackt 61 Eintraege), danach im Befehlsfenster wlkomp, x11-start und Steam.
- Behoben: `linux <pfad>` startete nur ELF-Dateien im Linux-Abbild. Skripte (#!), Verknuepfungen und Programme unter /host
  laufen jetzt ueber `/usr/bin/env` aus dem Abbild (dessen execve loest sie auf), z. B. `linux /usr/bin/steam`.
- Behoben: ioctl FIONBIO/FIOCLEX/FIONCLEX gab auf Sockets ENOTTY. Python (`socket.socket()`) und Steam ("CreateBoundSocket:
  failed to create socket ... (25)", danach "Steam needs to be online") brachen daran ab.
- Behoben: 32-Bit statfs/fstatfs/statfs64/fstatfs64 (99/100/268/269) fehlten ("statvfs64 failed ... errno 38", danach "Steam
  needs at least 250MB of free disk space"); 32-Bit fdatasync (148) und sync (36).
- Stand Steam: der Client prueft Platz und Netz, laedt das Manifest von client-update.steamstatic.com und laedt das
  Client-Update (505 MB). Bei 14 % (74 MB, nach etwa 3 Minuten) bricht er mit "corrupted double-linked list" ab (glibc
  erkennt einen zerstoerten Heap). Ursache noch offen; naechster Schritt: Lauf mit "echo 2 > /proc/sys/kernel/w95_spur".
- Das Steam-Fenster selbst erscheint dabei nicht: die Fortschrittsmeldungen kommen nur im Befehlsfenster.
- Python 3.12 (python-build-standalone, glibc, x86-64) ueber /host: math, json, re, zlib, hashlib, decimal, datetime, Dateien,
  listdir, sqlite3, threading, subprocess, Rechnen laufen (13 von 15). Socket und asyncio scheiterten am FIONBIO (behoben, noch
  nicht erneut gelaufen). Nach dem Test beendet sich der Prozess nicht von selbst (offen). tkinter unter Linux braucht X11 und
  Tk-Bibliotheken im Abbild (nicht getestet).
- Hinweis: HOME ist bei `linux` "/" (Steam legt sonst "//.local" an); fuer Steam `linux /usr/bin/env HOME=/root /usr/bin/steam`.

### Fortsetzung am selben Tag (zweite Runde)
- Behoben: Heap-Zerstoerung bei 14 % ("corrupted double-linked list"). Ursache: 32-Bit-mmap ohne festen Ort zaehlte nur eine
  Grenze herunter und konnte so in Bereiche fallen, die schon belegt waren (z. B. ueber brk-Heap oder einen PROT_NONE-
  Vorbehalt). Jetzt sucht `adr_suchen()` eine echte Luecke unter dem Lader (0x6FE00000), ausserhalb aller Bereiche und
  ausserhalb von Programm + brk + 64 MB Reserve. mmap/mprotect mit PROT_NONE tragen einen reservierten Bereich ein
  (Zugriff = Fehler, aber die Adressen gelten als belegt), mremap ohne Verschieben prueft den ganzen neuen Bereich,
  brk waechst nicht mehr ueber fremde Bereiche.
- Ergebnis: Steam laedt das Client-Update ohne Heap-Fehler weiter (68 %, 345 von 505 MB in einem Lauf; nach einem Neustart
  setzt Steam fort und laedt nur die fehlenden 159 MB). Abbrueche einzelner Pakete ("failed after 0 bytes") kamen in der
  Testumgebung vom Netzweg (Tunnel des Testrechners geschlossen, "server_draining"), nicht von Win95OS; nach mehreren
  Abbruechen gibt Steam mit "needs to be online" auf.
- Behoben: HOME ist jetzt `/home/win95` (Ordner wird angelegt), dazu LOGNAME=win95.
- Behoben: `/tmp` im Linux-Abbild wird beim ersten Einhaengen nach jedem Start geleert (wie tmpfs unter Linux). Vorher
  blieb `/tmp/.X0-lock` nach einem Neustart liegen; weil die Prozessnummern nach dem Start wieder gleich vergeben werden,
  hielt Xwayland den Server fuer laufend ("Server is already active for display 0") und x11-start brach ab.
- Python 3.12: jetzt 15 von 15 (socket mit Server-Thread und asyncio laufen) und der Prozess endet von selbst. Das
  "Nicht-Beenden" war die Folge des Socket-Fehlers: der Server-Thread wartete fuer immer in accept(), und Python wartet
  beim Ende auf alle Nicht-Daemon-Threads (unter echtem Linux genauso).
- Behoben: futex WAIT_BITSET mit absoluter Frist ohne FUTEX_CLOCK_REALTIME (Bedingungsvariablen mit CLOCK_MONOTONIC) und
  clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME) rechneten die Frist gegen die Weltzeit: das Warten endete sofort mit
  ETIMEDOUT. Steam meldete dadurch "Probably deadlock or failure waiting for thread to initialize" / "Thread creation
  failed", Download-Threads fehlten, der Lauf blieb haengen und stuerzte im Aufraeumpfad ab (free auf 0x2F000000).
  Test `cv.c` (32 und 64 Bit): 5 von 5.
- Neu: 32-Bit-utimensat (320) mit 32-Bit-timespec.
- Neu: das Linux-Abbild waechst. Steam brach beim Entpacken mit "Failed to unzip ... steamclient.so" und ENOSPC ab: das
  ext2-Abbild hatte feste 1,5 GB (LINUX.000-005), Paketdateien (505 MB) und entpackter Client passten nicht hinein.
  `lx_wachsen()` (kernel/linux_ext.c) haengt jetzt Blockgruppen zu je 128 MB an (Bitmaps, Inode-Tabelle, in den
  sparse_super-Gruppen Superblock- und GDT-Kopie), sobald weniger als 512 MB frei sind (bei statfs hoechstens 2 Gruppen je
  Aufruf, bei vollem Abbild beim Belegen eines Blocks oder Inodes). Neue Teildateien LINUX.006 ... entstehen dabei. Grenzen:
  bis 16 GB (ein GDT-Block), auf dem Windows-Laufwerk bleiben mindestens 256 MB frei. Geprueft mit e2fsck: die neuen Gruppen
  sind fehlerfrei. Das Anhaengen schreibt die Gruppe einmal ganz (FAT kennt keine Dateien mit Luecken); waehrenddessen steht
  das System kurz (auf echter Hardware etwa eine Sekunde je Gruppe, in QEMU ohne KVM deutlich laenger).
- `/proc/mounts` zeigt jetzt die echten Einhaengepunkte (vorher nur "rootfs"); `df /` geht damit.
- Hinweis zum Update: Beim Kopieren neuer LINUX.000-005 alte Teildateien LINUX.006 ... vorher loeschen (sie gehoeren zum
  alten Abbild; schaedlich sind sie nicht, belegen aber Platz).
- Fehlersuche: der Absturzbericht (`[linux-absturz]`) nennt jetzt auch die Datei und den Dateiversatz an rip
  ("rip in ... Dateiversatz ... <Pfad>"), damit sich die Funktion mit objdump finden laesst.
- Neu: 32-Bit link (9), symlink (83), linkat, symlinkat, renameat, renameat2, fchmodat, fchownat, lchown32, fchown32.
  Steam brach beim Entpacken von bins_codecs mit "Failed to create symlink ... errno=38" ab. Test `ln.c` (32 Bit): 6 von 6.
- Neu: futex WAKE_OP (vorher ohne Wirkung: es wurde niemand geweckt), LOCK_PI/TRYLOCK_PI/UNLOCK_PI (Mutexe mit
  PTHREAD_PRIO_INHERIT, ohne echte Prioritaetsvererbung). 32 Bit: bei CMP_REQUEUE ist das 4. Argument eine Zahl, kein
  Zeitzeiger (gab vorher EFAULT). Unbekannte futex-Operationen erscheinen als "[linux] futex-Op fehlt" auf der seriellen
  Konsole. Test `pi.c` (32 und 64 Bit): 2 von 2.
- Fehlersuche bei Haengern: `echo 3 > /proc/sys/kernel/w95_spur` listet auf der seriellen Konsole jeden Linux-Thread, der
  gerade in einem Systemaufruf steckt (Task, pid, Nummer, erstes Argument), und die Futex-Warteschlange.
- Offen (Stand Testlauf): Beim Entpacken des Steam-Client-Updates blieb ein Lauf nach etwa 18 Paketen stehen; vier Threads
  des Bootstrappers warteten in futex. Ob das an den oben behobenen futex-Luecken lag, zeigt der naechste Lauf.

## Linux-Dateisystem im Live-Image (26.11.2026)
- Behoben: `make` legte LINUX.000 ... nie ins Image (fest 64 MB), die Teile gab es nur im Update-Paket. Jetzt liegen sie im
  Quellbaum unter `linux/`, das Makefile kopiert sie nach `C:\` und vergroessert die EFI-Partition entsprechend (+64 MB
  Platz zum Wachsen). Ohne `linux/` entsteht weiter das 64-MB-Image. Die ESP wird direkt im Image angelegt (mtools @@1M),
  kein zweites esp.img mehr.
- Behoben: Der Installer kopierte nur LINUX.000-.009; das Abbild waechst zur Laufzeit (LINUX.006 ...). Jetzt alle Teile bis
  zur ersten Luecke, dazu `C:\LINUX`, wenn vorhanden.
- In QEMU geprueft: Live-Medium -> Installer "EFI + exFAT" auf NVMe, alle Teile bitgleich auf dem Ziel, `linux /bin/uname`,
  `find` ueber /usr/lib und md5sum von libLLVM.so.20.1 (160 MB) laufen von der installierten Platte, Pruefsumme stimmt.
- (erledigt 26.11.) Anfuehrungszeichen in der Eingabeaufforderung, siehe unten.
- 26.11.2026: Testreste aus dem Abbild entfernt (`/t3.sh`, `/h32`, `/h32d`); betroffen LINUX.000 und LINUX.001, e2fsck sauber.
  Lizenzen der enthaltenen Ubuntu-Pakete: `lizenzen/LINUX/` -> `C:\WIN95OS\Lizenzen\LINUX\` (siehe HERKUNFT.md).
- Behoben: Die Eingabeaufforderung (und Doppelklick auf Dateien fuer Linux-Pakete) reicht Anfuehrungszeichen jetzt weiter:
  linux_starten zerlegt die Argumente wie eine Shell ("..." und '...' halten zusammen, \ maskiert).

## Stand 05.12.2026: Electron/VS Code (Linux) und Steam – Emulationsschicht

Getestet im QEMU-Testaufbau mit VS Code 1.149 (.deb entpackt) und steam-launcher. **VS Code zeigt noch kein Fenster.** Steam (Linux) wurde in dieser Runde nicht erneut getestet.

Neu im Kern (`linux_abi.c`, `userspace.c`):
- Systemaufrufe: getresuid/getresgid, sched_get*/priority, statfs/fstatfs, memfd_create/eventfd2 (EINVAL bei ungueltigen Flags), F_ADD_SEALS/F_GET_SEALS, genaues F_GETFL.
- `/proc/self/task`, inotify-Eintraege, `/proc/self/exe` bei execve, Netlink-Route-Emulation (uv_interface_addresses), mkdir/symlink-Fehlerpfade.
- Grenzen: 2048 Dateideskriptoren, 96 Threads je Prozess.
- Speicher: fork teilt Nur-Lese-Seiten (Referenzzaehler), exec gibt den Adressraum frisch geforkter Prozesse vor dem Laden frei, ELF-Seitencache.

Ergebnis: Electron startet (GTK, Wayland/X11-Verbindung, Shared-Storage, Fenstererzeugung). Mehrprozess-Modus: Renderer startet und beendet sich sofort mit „clean-exit"; vorher davon die Meldung „Corruption detected in shared-memory segment" (persistent_memory_allocator) – Verdacht: memfd-Speicher wird zwischen Eltern- und Kindprozess nach exec nicht gemeinsam/zeroed gesehen. `--single-process` scheitert in Chromium selbst (cppgc::InitializeProcess-CHECK), ist also kein Weg.

Offen: gemeinsamer memfd-Speicher ueber fork+exec pruefen; echtes COW-fork; PMM nutzt nur ca. 2,7 GB; Windows-Schicht (Steam.exe, VS Code fuer Windows) nicht begonnen.

### Nachtrag 05.12.2026: getrlimit/EFAULT
- Chromium (PartitionAlloc) prueft mit `getrlimit`/`prlimit64` auf eine Nur-Lese-/PROT_NONE-Seite, ob `EFAULT` kommt; sonst bricht der Prozess mit int3 ab. `getrlimit`/`prlimit64` melden jetzt EFAULT fuer nicht beschreibbare Zeiger (`ok_ptr_w`). Der int3-Absturz der Kindprozesse ist damit weg.
- Gemeinsamer Speicher (memfd + fork + exec, Nachbildung in einem Testprogramm) funktioniert; der Fehler „Corruption detected in shared-memory segment" liegt also nicht am memfd-Grundmechanismus. Renderer beendet sich weiterhin mit „clean-exit"; Ursache offen.
- Diagnose: `echo p148 > /proc/sys/kernel/w95_spur` schreibt jeden Systemaufruf nur fuer Prozesse ab pid 148 (Kindprozesse) auf die serielle Konsole.
- Befund VS Code (Mehrprozess): Renderer-IPC (sendmsg/recvmsg) laeuft anfangs, der Renderer wird nach der V8-Initialisierung vom Browser-Ende der Verbindung getrennt (recvmsg=0) und beendet sich mit Code 0. Im QEMU ohne KVM (reine Software-Emulation) dauert der Renderer-Start ca. 35 s; vermutet wird ein Zeitlimit des Browsers. Auf echter Hardware nicht geprueft.

### Nachtrag 05.12.2026 (spaet)
- Neuer Ablaufschalter: `echo pNNN > /proc/sys/kernel/w95_spur` protokolliert alle Systemaufrufe von Prozessen mit pid >= NNN.
- Linux-Schicht: VS-Code-Renderer endet nach ca. 35 s (Verdacht: Zeitueberschreitung durch die langsame Emulation); Steam (Linux) noch ungetestet.

## Stand 08.12.2026: VS Code (Linux) – gemeinsamer Speicher, Zygote, Anmeldedaten
Testaufbau: `wlkomp` im Hintergrund, danach `/usr/share/code/code --no-sandbox --ozone-platform=wayland --disable-gpu ...`.
- Behoben: `mmap(MAP_SHARED, PROT_WRITE)` auf eine Datei im ext-Abbild (Chromium legt Speicherbereiche als Dateien `/tmp/.org.chromium.Chromium.*` an, oeffnet und loescht sie) gab jedem Prozess eine eigene Kopie; die Kindprozesse sahen leeren Speicher ("Corruption detected in shared-memory segment", GPU-Prozess Code 9). Jetzt gemeinsamer Seitencache (kernel/linux_abi.c: `fc_seite`, `VMA_DATEIGEM`); Zurueckschreiben bei munmap/msync; Seiten werden beim Freigeben des Inodes verworfen (Inode-Nummern werden wiederverwendet).
- Neu: `SO_PASSCRED` und `SCM_CREDENTIALS` (Absender-pid beim Empfangen mit recvmsg). Der Zygote ermittelt die echte pid des Renderers ueber den Browser; ohne das erschlug er jedes neue Kind ("Zygote could not fork ... child_pid -1").
- Ergebnis: GPU-Prozess und Netzwerkdienst laufen, Renderer wird gestartet, Electron zeigt ein lesbares Fenster (Chromium-Dialog "The window terminated unexpectedly ... clean-exit").
- Offen: Renderer beendet sich nach etwa 3 s mit "clean-exit" (ohne GPU, ohne Netz-Handshake: "SSL error code 1"); ein Kindprozess bricht per int3 ab (Chromium-CHECK, Text "slotsize" auf dem Stapel, Mapping mit gemeinsamer Datei); Syscall 98 (getrusage) und 330/444/425/303 fehlen; "Failed to adjust OOM score" (Datei /proc/<pid>/oom_score_adj).
- Diagnose: `echo qNNN > /proc/sys/kernel/w95_spur` protokolliert mmap/memfd/ftruncate/pread/pwrite ab pid NNN (mit Speicherobjekt und Dateityp), `rNNN` alle Aufrufe ohne das uebliche Rauschen.

### Nachtrag 08.12.2026 (Abend)
- Behoben: Die Tabelle der geoeffneten Inodes (`offen[]` in kernel/linux_ext.c) fasste nur 64 verschiedene Dateien; war sie voll, wurde eine geloeschte, aber noch geoeffnete Datei (Chromium legt Speicherbereiche so an) beim `unlink` sofort freigegeben, ihre Blocks und Inode-Nummer wurden wiederverwendet. Jetzt 4096 Eintraege (`LX_OFFEN`), bei voller Tabelle Meldung `[linux-ext] Tabelle der offenen Inodes voll` auf der seriellen Konsole.
- Neu: Systemaufruf 98 (getrusage, Nullwerte).
- Ergebnis im Testaufbau: Der Renderer beendet sich nicht mehr nach 3 s mit "clean-exit"; VS Code zeigt aber auch nach 25 Minuten (QEMU ohne KVM) noch kein Fenster. Offen: "Corruption detected in shared-memory segment" in jedem Kindprozess (GPU, Netzwerk, Renderer), "Invalid message ... ChildHistogramFetcher" (Mojo), Renderer ohne Fortschritt.
- Diagnose: `echo q100 > /proc/sys/kernel/w95_spur` zeigt jetzt fuer jedes beschreibbar geteilte mmap Dateityp, Inode, Seite 0 und die ersten Bytes; `[fc]`-Zeilen zeigen Anlegen/Verwerfen der gemeinsamen Dateiseiten.

## Nachtrag 08.12. (Nachrichtengrenzen)
- Socketpaare und UNIX-Sockets vom Typ SOCK_SEQPACKET/DGRAM haben jetzt Nachrichtengrenzen (4 Byte Laenge je Nachricht im Pipe-Puffer; sendmsg/writev fassen alle iov zu einer Nachricht zusammen; recvmsg liefert genau eine Nachricht). Vorher Bytestrom -> Mojo konnte Nachrichten verschmelzen.
- VS Code (Linux): Fenster weiter leer nach 17 min; keine neue Ursache. getpriority ergaenzt.

- 10.12.2026: wlkomp zeigt Fenster, die groesser als der Bildschirm sind (VS Code waehlt 1200x800), beim ersten Zeigen maximiert; der Client zeichnet dann in passender Groesse.
- 10.12.2026: Linux-Schicht: Futex-Tabelle 64 -> 512 Plaetze (Chromium hat 70+ wartende Threads; bei vollen Plaetzen blieb VS Code stehen), Seitencache fuer gemeinsame Dateiabbildungen 8 -> 128 MB und mit write()/ftruncate() abgeglichen, fcntl(F_GETFL) meldet fuer /proc-Dateien O_RDONLY (Chromium prueft das).

## Steam (Linux) in QEMU, 11.12.2026 - was gefunden und behoben wurde
Testaufbau: QEMU ohne KVM (reine Software-Emulation), Netz ueber rtl8139, `wlkomp` + Xwayland + `steam`. Alles **nur in QEMU** geprueft, nicht auf echter Hardware.
- Behoben: **`file` fehlte im Linux-Abbild.** `steam-runtime/setup.sh` ruft in `pin_newer_runtime_libs` `file -L` auf; ohne den Befehl brach das Skript (set -e) bei 22 % ohne Fehlermeldung ab, die Laufzeit blieb unvollstaendig. Neu: `tools/rootfs/file.c` (eigener Code, meldet nur "ELF 32/64-bit"), von `glibc_ergaenzen.sh` gebaut und in `/usr/bin/file` des Abbilds (linux/LINUX.00x) abgelegt.
- Behoben: **Kernel lag im festen 32-Bit-Adressraum.** 32-Bit-Programme laufen auf Adressen, deren gleichnamige physische Seite beansprucht werden muss (la_map). Die Firmware legt den Kernel weit oben unter 4 GB ab; mit 44 MB Kernel (ab 0x76600000) lag der feste Stapel (bis 0x78000000) im Kernel: jedes 32-Bit-Programm brach mit "[linux] Adresse belegt" ab (127), Steam meldete daraufhin "32-bit libc.so.6 fehlt". Jetzt waehlt `l32_oben()` den Stapel/Lader-Block unterhalb des Kernels, an einer Stelle, an der der Platz noch frei ist (`pmm_bereich_frei`).
- Behoben: **mmap/brk im 32-Bit-Raum konnten Seiten waehlen, die der Kernel inzwischen selbst benutzte** (Absturz beim Entpacken, "Adresse belegt: 0x43F88000", "0x4DE01000"). `adr_suchen` prueft jetzt (`la_bereich_schlecht`, `pmm_seite_nutzbar`), und neue Bereiche werden beim Anlegen sofort beansprucht (`la_vorab` in `vma_add`) statt erst beim ersten Zugriff. Schlaegt das fehl, bekommt das Programm ENOMEM.
- Neu: 32-Bit `pselect6` (308) und `ppoll` (309) (der Entpack-Thread von Steam wartete darauf; fehlend gaben sie ENOSYS).
- Ergebnis in QEMU: Das Steam-Fenster ("Updating Steam ...", Fortschrittsbalken) erscheint im Win95OS-Fenster, das Client-Update (505 MB) wird komplett geladen. Das Entpacken ("Extracting package...") laeuft ohne Absturz, ist in der Emulation aber extrem langsam (die Oberflaeche reagiert dabei nur sporadisch, weil der Kern lange gesperrt ist).
- **Nicht geprueft:** Ob das Entpacken fertig wird, der Steam-Anmeldebildschirm erscheint, Anmeldung, Spiele. Noch offen: `clone3` (435) fehlt (glibc faellt auf clone zurueck), python3 und zenity im Abbild.
- Alter Hinweis bleibt: Beim Kopieren neuer LINUX.000-005 alte Teildateien LINUX.006 ... vorher loeschen.

## Ton fuer Linux-Programme (ALSA), 19.12.2026
- `kernel/linux_snd.c`: /dev/snd/controlC0 und /dev/snd/pcmC0D0p (nur Wiedergabe, Karte "Win95OS") als Geraete der Linux-Schicht; ioctl-Nachbildung (hw_params mit Verfeinerung, sw_params, STATUS, SYNC_PTR, WRITEI_FRAMES, PREPARE/START/DROP/DRAIN/PAUSE), Ausgabe ueber den Audio-Mischer des Kernels (`audio_open`/`audio_write`). Nur 64-Bit-Programme (32-Bit bekommt ENOENT).
- `libasound.so.2` (alsa-lib 1.2.11, LGPL-2.1) und `/usr/share/alsa` liegen im Linux-Abbild (`tools/rootfs/ton_ergaenzen.sh`); "default" ist `plug:hw:0`, Format- und Ratenumrechnung uebernimmt libasound.
- In QEMU (Intel HDA, WAV-Mitschnitt) geprueft: S16 stereo 44,1 kHz, Float mono 48 kHz, U8 mono 22,05 kHz - Tonhoehen 440/659/330 Hz richtig, Dauer stimmt, drain liefert 0.
- **Nicht vorhanden:** Aufnahme/Mikrofon, mmap-Zugriff, Mixer-Elemente (Lautstaerke ueber das System), PulseAudio/PipeWire-Server (Programme fallen meist auf ALSA zurueck), 32-Bit-Programme, Mehrkanal (wird auf Stereo gemischt). Nicht auf echter Hardware geprueft.

## 19.12.2026: OpenGL erneut geprueft
`glxgears` (llvmpipe ueber Xwayland/wlkomp) laeuft nach den Ton-Aenderungen weiter und zeichnet die Zahnraeder im Linux-Fenster (QEMU). Das Windows-Gegenstueck (Mesa softpipe als `opengl32.dll`) steht in OPENGL_STATUS.md.

**.NET 8 (19.12.2026):** `dotnet` liegt im Abbild (Ubuntu-Pakete, siehe DOTNET_STATUS.md). Neu: `membarrier`, `mlock`-Familie, echter Code-Selektor im Signal-Kontext, `si_code` fuer SIGFPE/SIGILL/SIGBUS. Aufruf mit `DOTNET_EnableWriteXorExecute=0`.
