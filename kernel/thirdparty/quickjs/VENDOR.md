# QuickJS (quickjs-ng) — JavaScript-Engine des Browsers

- Herkunft: https://github.com/quickjs-ng/quickjs, Commit `9b061718955874e648d8c2bf2910a717aac8fa63`
- Lizenz: MIT (siehe `LICENSE` in diesem Verzeichnis)
- Mitgenommen (unveraendert): `quickjs.c/.h`, `quickjs-atom.h`, `quickjs-opcode.h`, `quickjs-c-atomics.h`, `dtoa.c/.h`, `libregexp.c/.h`,
  `libregexp-opcode.h`, `libunicode.c/.h`, `libunicode-table.h`, `cutils.h`, `list.h`, `builtin-*.h`.
  Nicht mitgenommen: `quickjs-libc.c` (Dateien/Prozesse/Threads), `qjs.c`, `qjsc.c`, Tests, Beispiele.
- Uebersetzung: Der Kernel wird sonst ohne SSE gebaut; diese Dateien (und `kernel/qjs_glue.c`, `qjs_dom.c`, `qjs_test.c`) mit SSE2
  (`QJS_CFLAGS` im Makefile; `task.c` sichert die SSE-Register bei jedem Taskwechsel per fxsave).
- Die Engine sieht nur eine winzige "libc": `kernel/qjs_libc/` (Kopfzeilen) und `kernel/qjs_glue.c` (malloc auf kmalloc mit Blockliste,
  snprintf, libm ueber `kernel/jsnum.c` (x87, 53-Bit-Genauigkeit), time/gettimeofday aus der RTC (UTC), abort() mit Ruecksprung).
- Aufruf immer ueber `qg_aufruf()` auf einem eigenen 4-MB-Stack.
- Aenderungen am Fremdcode: keine. Aktualisieren = Dateien aus einem neuen quickjs-ng-Stand ersetzen und neu bauen.
