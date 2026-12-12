# Win95OS — Eigene Treiber bauen (Phase 8.6)

Kurzanleitung. Für die volle Einordnung (Sicherheitsmodell, Schalter,
Geräteklassen) siehe `PHASE8_6_PLAN.md` und `kernel/w95treiber.h`.

## Voraussetzung

Ein normaler Linux-Host mit `gcc`, `ld`, `readelf` (zum Nachsehen).
Diese Werkzeuge hier (`treiber_paketieren`, `treiber_test_lader`)
sind HOST-Programme — sie laufen auf der Build-Maschine, nicht im
Kernel selbst.

## 1. Werkzeuge einmalig bauen

```
gcc -O2 -Wall -Wextra -o treiber_paketieren treiber_paketieren.c
gcc -O0 -Wall -Wextra -o treiber_test_lader treiber_test_lader.c
```

## 2. Eigenen Treiber schreiben

Siehe `treiber_beispiel.c` (Klasse 1, Eingabegerät — eine "Kreismaus")
und `treiber_ramdisk.c` (Klasse 2, Blockgerät — eine kleine RAM-Disk)
als Vorlagen. Wichtigste Regeln:

**Klasse 1 (Eingabegerät):**
```c
int mein_init(const struct w95treiber_eingabe_funktionen* kernel,
             w95treiber_poll_fn* out_poll);
```

**Klasse 2 (Blockgerät):**
```c
int mein_init(const struct w95treiber_block_funktionen* kernel,
             struct w95treiber_block_geraet* out_geraet);
```
`out_geraet` bekommt `sektor_lesen`, `sektor_schreiben` und
`sektor_anzahl` (feste 512-Byte-Sektoren) — der Treiber meldet sich
darüber zurück, statt Funktionen über `out_poll` bereitzustellen wie
bei Klasse 1 (ein Blockgerät wird ja aufgerufen, ruft selbst nichts
zurück).

Für beide Klassen gilt:

- `#include "w95treiber.h"` (aus `kernel/`)
- Darf **keine** externen Symbole referenzieren außer dem, was über
  die Kernel-Funktionstabelle hereinkommt — kein `libc`, keine
  Kernel-Funktionen direkt.
- Eigene globale Variablen sind erlaubt — auch Funktionszeiger-Tabellen
  als statischer Initialisierer (siehe `treiber_beispiel.c`,
  `funktions_tabelle`) — die Relocation-Verarbeitung deckt das ab.

## 3. Kompilieren

```
gcc -fpic -shared -nostdlib -ffreestanding -fno-stack-protector \
    -mno-red-zone -Wall -Wextra -I../kernel \
    -o mein_treiber.so mein_treiber.c
```

## 4. Paketieren

```
./treiber_paketieren mein_treiber.so MEINTREI.W95D "Anzeigename" "1.0" <klasse> mein_init
```

`<klasse>`: `1` = Eingabegerät, `2` = Blockgerät.

Bricht mit einer klaren Fehlermeldung ab, falls der Treiber eine
nicht unterstützte Relocation-Art braucht (z. B. ein Aufruf einer
externen Funktion) — dann fehlt vermutlich ein `#include` oder es
wurde versehentlich eine System-Funktion statt der Kernel-Tabelle
benutzt.

## 5. Vor dem echten Einsatz testen

```
./treiber_test_lader MEINTREI.W95D
```

Simuliert **exakt** das, was `kernel/treiber_laden.c` beim Booten
macht (Kopf/CRC32 prüfen, Speicher besorgen, Relocation anwenden,
`init()`/`poll()` aufrufen) — nur außerhalb des Kernels, mit echten
Ausgaben statt echter Hardware. Bestanden hier heißt: die Datei ist
strukturell korrekt und die Grundmechanik funktioniert. Es heißt
NICHT, dass der Treiber sich im echten Kernel auch "richtig" verhält
— siehe Sicherheitsmodell in `PHASE8_6_PLAN.md`, Abschnitt 2.

## 6. Auf dem Zielsystem einsetzen

1. `MEINTREI.W95D` (oder wie auch immer benannt) nach `C:\TREIBER\`
   kopieren
2. Geräte-Manager öffnen → "Eigene Treiber beim nächsten Start
   laden" anhaken
3. Neu starten — gilt nur für **diesen einen** Start, danach steht
   der Schalter automatisch wieder auf "aus"
4. Ergebnis im Geräte-Manager nachsehen (läuft / kein Gerät /
   Fehler — wird nie stillschweigend übersprungen)

## Treiber in MiniC schreiben (ohne Compiler-Werkzeugkette)

Statt C kann ein Treiber auch in MiniC geschrieben werden: in `MINIC.ELF` mit **Strg+T** (Knopf "Treiber") als `.W95D` nach `C:\TREIBER`
speichern (Klasse 3). Details und Grenzen: `MINIC_STATUS.md`, Abschnitt "Kompilieren als Treiber". Beispiele: Strg+B ("Treiber: ...").
