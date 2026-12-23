# Building your own drivers / Eigene Treiber bauen

Short guide. The public interface (ABI) is `kernel/w95treiber.h`; the loader in the
kernel is `kernel/treiber_laden.c`. The examples here are templates.

Kurzanleitung. Die öffentliche Schnittstelle (ABI) ist `kernel/w95treiber.h`, der
Lader im Kernel ist `kernel/treiber_laden.c`. Die Beispiele hier sind Vorlagen.

## Security model / Sicherheitsmodell

A driver runs in ring 0, with no memory protection between driver and kernel – like a
Linux kernel module. A driver that is structurally valid but faulty can still crash
the kernel. That is why Win95OS loads own drivers only when the user allows it for
exactly one start (Device Manager, see section 6); after that start the switch is off
again.

Ein Treiber läuft in Ring 0, ohne Speicherschutz zwischen Treiber und Kernel – wie ein
Linux-Kernelmodul. Ein strukturell gültiger, aber fehlerhafter Treiber kann den Kernel
trotzdem zum Absturz bringen. Deshalb lädt Win95OS eigene Treiber nur, wenn der Nutzer
es für genau einen Start erlaubt (Geräte-Manager, siehe Abschnitt 6); nach diesem Start
steht der Schalter wieder auf „aus“.

A driver calls the kernel only through the function table it is given at start. It
cannot link against arbitrary kernel symbols. There is a fixed list of device classes
instead of a free "do anything" table.

Ein Treiber ruft den Kernel nur über die Funktionstabelle, die er beim Start bekommt.
Gegen beliebige Kernel-Symbole kann er nicht binden. Statt einer freien „mach, was du
willst“-Tabelle gibt es eine feste Liste von Geräteklassen.

## Requirements / Voraussetzung

A normal Linux host with `gcc`, `ld` and `readelf` (to inspect files). The tools here
(`treiber_paketieren`, `treiber_test_lader`) are host programs – they run on the
build machine, not in the kernel.

Ein normaler Linux-Host mit `gcc`, `ld` und `readelf` (zum Nachsehen). Die Werkzeuge
hier (`treiber_paketieren`, `treiber_test_lader`) sind Host-Programme – sie laufen auf
der Build-Maschine, nicht im Kernel.

## 1. Build the tools once / Werkzeuge einmalig bauen

```
gcc -O2 -Wall -Wextra -o treiber_paketieren treiber_paketieren.c
gcc -O0 -Wall -Wextra -o treiber_test_lader treiber_test_lader.c
```

## 2. Write your own driver / Eigenen Treiber schreiben

Templates: `treiber_beispiel.c` (class 1, input device – a "circle mouse") and
`treiber_ramdisk.c` (class 2, block device – a small RAM disk).

Vorlagen: `treiber_beispiel.c` (Klasse 1, Eingabegerät – eine „Kreismaus“) und
`treiber_ramdisk.c` (Klasse 2, Blockgerät – eine kleine RAM-Disk).

**Class 1 (input device) / Klasse 1 (Eingabegerät):**

```c
int mein_init(const struct w95treiber_eingabe_funktionen* kernel,
             w95treiber_poll_fn* out_poll);
```

**Class 2 (block device) / Klasse 2 (Blockgerät):**

```c
int mein_init(const struct w95treiber_block_funktionen* kernel,
             struct w95treiber_block_geraet* out_geraet);
```

`out_geraet` receives `sektor_lesen`, `sektor_schreiben` and `sektor_anzahl` (fixed
512-byte sectors). The driver reports back through it instead of providing a poll
function as in class 1 – a block device is called, it does not call back on its own.

`out_geraet` bekommt `sektor_lesen`, `sektor_schreiben` und `sektor_anzahl` (feste
512-Byte-Sektoren). Der Treiber meldet sich darüber zurück, statt wie bei Klasse 1
eine Poll-Funktion bereitzustellen – ein Blockgerät wird aufgerufen, es ruft selbst
nichts zurück.

For both classes:

- `#include "w95treiber.h"` (from `kernel/`)
- **No** external symbols other than what comes in through the kernel function
  table – no libc, no kernel functions called directly.
- Own global variables are allowed – including tables of function pointers as static
  initializers (see `treiber_beispiel.c`, `funktions_tabelle`); the relocation
  handling covers that.

Für beide Klassen gilt:

- `#include "w95treiber.h"` (aus `kernel/`)
- **Keine** externen Symbole außer dem, was über die Kernel-Funktionstabelle
  hereinkommt – keine libc, keine Kernel-Funktionen direkt.
- Eigene globale Variablen sind erlaubt – auch Funktionszeiger-Tabellen als statischer
  Initialisierer (siehe `treiber_beispiel.c`, `funktions_tabelle`); die
  Relocation-Verarbeitung deckt das ab.

## 3. Compile / Kompilieren

```
gcc -fpic -shared -nostdlib -ffreestanding -fno-stack-protector \
    -mno-red-zone -Wall -Wextra -I../kernel \
    -o mein_treiber.so mein_treiber.c
```

## 4. Package / Paketieren

```
./treiber_paketieren mein_treiber.so MEINTREI.W95D "Display name" "1.0" <klasse> mein_init
```

`<klasse>`: `1` = input device / Eingabegerät, `2` = block device / Blockgerät.

The tool stops with a clear error message if the driver needs an unsupported kind of
relocation (e.g. a call to an external function). Then an `#include` is probably
missing, or a system function was used by mistake instead of the kernel table.

Das Werkzeug bricht mit einer klaren Fehlermeldung ab, falls der Treiber eine nicht
unterstützte Relocation-Art braucht (z. B. ein Aufruf einer externen Funktion). Dann
fehlt vermutlich ein `#include`, oder es wurde versehentlich eine System-Funktion statt
der Kernel-Tabelle benutzt.

## 5. Test before real use / Vor dem echten Einsatz testen

```
./treiber_test_lader MEINTREI.W95D
```

This simulates exactly what `kernel/treiber_laden.c` does at boot (check header and
CRC32, get memory, apply relocations, call `init()`/`poll()`) – only outside the
kernel, with real output instead of real hardware. Passing here means the file is
structurally correct and the basic mechanics work. It does **not** mean that the
driver behaves correctly in the real kernel (see the security model above).

Simuliert genau das, was `kernel/treiber_laden.c` beim Booten macht (Kopf/CRC32
prüfen, Speicher besorgen, Relocation anwenden, `init()`/`poll()` aufrufen) – nur
außerhalb des Kernels, mit echten Ausgaben statt echter Hardware. Bestanden heißt hier:
Die Datei ist strukturell korrekt und die Grundmechanik funktioniert. Es heißt
**nicht**, dass sich der Treiber im echten Kernel auch richtig verhält (siehe
Sicherheitsmodell oben).

## 6. Use on the target system / Auf dem Zielsystem einsetzen

1. Copy `MEINTREI.W95D` (or whatever it is called) to `C:\TREIBER\`.
2. Open Device Manager → section "Own drivers (C:\TREIBER)" → tick "Load at next
   start".
3. Restart. This applies only to **this one** start; afterwards the switch is off
   again automatically.
4. Check the result in Device Manager (running / no device / error – never skipped
   silently).

1. `MEINTREI.W95D` (oder wie auch immer benannt) nach `C:\TREIBER\` kopieren.
2. Geräte-Manager öffnen → Abschnitt „Eigene Treiber (C:\TREIBER)“ → „Beim nächsten
   Start laden“ anhaken.
3. Neu starten. Das gilt nur für **diesen einen** Start, danach steht der Schalter
   automatisch wieder auf „aus“.
4. Ergebnis im Geräte-Manager nachsehen (läuft / kein Gerät / Fehler – wird nie
   stillschweigend übersprungen).

## Drivers in MiniC (no compiler toolchain) / Treiber in MiniC (ohne Compiler-Werkzeugkette)

Instead of C, a driver can also be written in MiniC: in `MINIC.ELF`, **Ctrl+T**
("Driver" button) saves it as `.W95D` to `C:\TREIBER` (class 3). Details and limits:
`MINIC_STATUS.md`, section "Kompilieren als Treiber". Examples: Ctrl+B ("Treiber: …").

Statt in C kann ein Treiber auch in MiniC geschrieben werden: In `MINIC.ELF` mit
**Strg+T** (Knopf „Treiber“) als `.W95D` nach `C:\TREIBER` speichern (Klasse 3).
Details und Grenzen: `MINIC_STATUS.md`, Abschnitt „Kompilieren als Treiber“.
Beispiele: Strg+B („Treiber: …“).
