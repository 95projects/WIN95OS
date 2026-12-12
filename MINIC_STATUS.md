# MiniC - Programmierumgebung (MINIC.ELF)

Kleine C-aehnliche Skriptsprache mit eigenem Editor. Programme laufen interpretiert (Bytecode-VM), es wird **kein ELF** erzeugt.
Dateien: `userprog/minic.c` (IDE), `userlib/minickern.h` (Compiler + VM), `userlib/minicbeispiele.h` (Beispiele, Hilfetext).
Endung `.MC` (Explorer oeffnet sie mit MINIC.ELF). Tests am PC: `tools/minic_test.c`, `tools/minic_bsp_test.c`, `tools/minic_tests/`.

## IDE
Editor mit Zeilennummern, Syntaxfarben, Auto-Einrueckung, Tab/Umschalt+Tab, Undo/Redo (Strg+Z/Y), Suchen (Strg+F), Zeile (Strg+G),
Kopieren/Ausschneiden/Einfuegen (interne Zwischenablage), Beispiele (Strg+B), Hilfe (Strg+H), Start Strg+R, Stopp Esc.
Fehler: roter Zeilenhintergrund, Meldung im Ausgabefeld. `input()` wird direkt im Ausgabefeld getippt. Grafik: eigenes Fenster (`window()`).

## Sprache
Typen int, float, string, var; 1-D-Felder; if/else/while/for/break/continue/return; Funktionen (Vorwaertsaufrufe ok);
Anweisungen auf oberster Ebene (wie Python-Skript). Eingebaute Funktionen: siehe Hilfe (Strg+H).

## Kompilieren (Strg+K / Knopf "Kompilieren")
Uebersetzt das Programm und speichert es als eigenstaendige `.ELF` (Vorschlag: `C:\Programme\NAME.ELF`); sie startet per Doppelklick.
Technik: `MCRUN.ELF` (`userprog/mcrun.c`, Laufzeit mit Ausgabefenster/Grafik/Eingabe) dient als Vorlage; die IDE kopiert sie und haengt den
Bytecode an (`mc_export`, Dateiende: `[Daten][u32 Laenge]["MCEXE001"]`). Beim Start findet die Datei sich selbst ueber den neuen
Systemaufruf `SYS_EIGENER_PFAD` (144, `eigener_pfad()`), liest den Bytecode und fuehrt ihn aus (`mc_import`).
Es ist **kein Maschinencode**: das Ergebnis enthaelt die MiniC-Laufzeit plus Programm (ca. 100 KB). `Start` laeuft unveraendert ohne Kompilieren.
Die Vorlage `\Programme\MCRUN.ELF` muss vorhanden sein; ohne Programmdaten gestartet zeigt sie nur einen Hinweis.
Gemeinsamer Laufzeitcode von IDE und MCRUN: `userlib/mcrt.h`. Host-Test des Export/Import: `MC_ROUNDTRIP=1 /tmp/mct datei.mc`.

## Kompilieren als installierbares Programm (Strg+P / Knopf "Paket", 0.17.0)
Wie Strg+K, aber das Ergebnis ist ein Programmpaket `.PKG` (Standard: `C:\Pakete\NAME.PKG`). Doppelklick im Explorer oeffnet den Installer; das Programm
liegt danach unter `C:\PROGRAMME(Ix64)\<Name>`, steht im Startmenue (Installierte Programme) und in Systemsteuerung > Software (Entfernen moeglich).
Angaben als Kommentarzeilen in den ersten 16 Zeilen: `// Name: ..`, `// Version: ..`, `// Hersteller: ..`, `// Beschreibung: ..`. Ohne Angaben: Name aus dem Dateinamen, Version 1.0, Hersteller MiniC.
Rechte `Keine` (MiniC-Programme haben keinen Datei-, Netzwerk-, Mikrofon- oder Kamerazugriff), kein Datenordner. Gleicher Name wie ein installiertes Paket = Ersetzen (Installer zeigt beide Versionen).
Code: `userlib/mcpaket.h` (`mc_paket_bauen`, Format Version 2, nicht gepackt, mit SHA-256 und Gegenprobe durch `pkg_lesen`), Test: `tools/mcpaket_test.c` ("alles ok").
Nicht getestet: der Knopf/Dialog in der echten Oberflaeche und das Installieren eines so erzeugten Pakets auf echter Hardware (QEMU-Start ok). Voraussetzung wie bei Strg+K: `\Programme\MCRUN.ELF` vorhanden.

## Kompilieren als Treiber (Strg+T / Knopf "Treiber")
Speichert das Programm als Treiberdatei `C:\TREIBER\NAME.W95D` (Klasse 3 in `kernel/w95treiber.h`, MiniC-Treiber). Es entsteht **kein Maschinencode**:
der Kernel fuehrt den MiniC-Bytecode mit einer eigenen **Ganzzahl-VM** aus (`kernel/mcdrv.c`; die Benutzer-VM rechnet mit `double`, Fliesskomma ist im Kernel aus).
Dieselben Dateien wie bei nativen Treibern: gleicher 80-Byte-Kopf (CRC32), gleicher Schalter ("Eigene Treiber beim naechsten Start laden", gilt fuer einen Start),
im Geraete-Manager als eigener Treiber sichtbar. Der Bytecode-Aufbau (`kernel/mcbytecode.h`) ist jetzt fuer Compiler und Kernel gemeinsam.

Aufbau eines Treibers (Pflicht `int init()`, 0 = Geraet gefunden; dazu **entweder** `void poll()` (Eingabegeraet) **oder** `int sektoren()`,
`int sektor_lesen(int lba, int p[])`, `int sektor_schreiben(int lba, int p[])` (Blockgeraet, 512-Byte-Sektoren, p[] = 512 Elemente je ein Byte; Rueckgabe 0 = ok)).
Erlaubt: Ganzzahlen, int-Felder, Funktionen, Kontrollstrukturen, `print/write` (Protokoll + Info-Zeile im Geraete-Manager), `abs min max len ticks`,
Bit-Funktionen `band bor bxor shl shr bnot` (auch in normalen Programmen), Treiber-Funktionen `inb inw inl outb outw outl`, `pci_lesen/pci_schreiben`,
`maus_senden(dx,dy,tasten)`, `taste_senden(zeichen)`, `warte_ms(ms)`. Nicht erlaubt (Pruefer meldet es beim Speichern mit Zeile): float, Texte ausser festen
Texten fuer print, Grafik, input/sleep/exit, Zufall.
Sicherheit/Grenzen: laeuft in Ring 0 ohne Speicherschutz, Port-Zugriff ist ungefiltert (wie bei nativen Treibern, nur ueber den Ein-Boot-Schalter geschuetzt).
Jeder Aufruf hat ein Befehls-Budget (Start/init 3 Mio., poll 20000, Sektor 300000); bei Ueberschreitung oder Fehler wird der Treiber angehalten und im Geraete-Manager
als Fehler gezeigt. Feldspeicher: 16384 Elemente (je 8 Byte) fuer alle Felder, 64 Felder; in `poll()`/`sektor_*()` angelegte Felder gelten nur bis zum Ende des Aufrufs.
Kein MMIO-Zugriff und kein Interrupt-Handler in MiniC-Treibern (nur Polling).
Tests: `gcc -O1 -Wall -Wno-unused-function -I userlib -I kernel -o /tmp/mcdt tools/mcdrv_test.c kernel/mcdrv.c -lm && /tmp/mcdt` ("MCDRV-TEST OK");
Werkzeug am PC: `tools/mc2w95d.c` (MiniC -> .W95D). In QEMU geladen und geprueft: Eingabetreiber (inb, maus_senden), RAM-Disk-Blockgeraet, Zeitlimit-Abbruch;
nicht getestet: echte Hardware, Lesen/Schreiben der RAM-Disk ueber das Dateisystem.

## Grenzen
- Kein Maschinencode (siehe Kompilieren), keine Dateizugriffe aus Programmen, keine Strukturen/Zeiger/mehrdimensionale Felder.
- `s[i]` nur lesbar. Programmgroesse max. 64 KB, Grafikflaeche max. 1000x700.
- Zwischenablage nur innerhalb von MiniC. Auf echter Hardware noch nicht getestet (QEMU ok).

## Fix: Einfrieren beim Kompilieren (echte Hardware)
Ursache: `file_write()` schrieb die ~110-KB-ELF in EINEM Syscall; der haelt die globale Kernel-Sperre, die GUI (Hauptschleife) stand waehrend des gesamten Schreibens/Lesens still (auf USB-Stick jeder Sektor einzeln = Sekunden). Programme liefen schon auf Zusatzkernen - das Problem war die Sperre, nicht der Kern.
Fix (`kernel/syscall.c`, SYS_READ/SYS_WRITE): Datei-Zugriffe in 16-KB-Stuecken, zwischen den Stuecken wird die Kernel-Sperre freigegeben (wie bei SYS_YIELD). Gilt fuer ALLE Programme. Test: 110 KB schreiben/zuruecklesen/vergleichen in QEMU ok. Grenze: ein einzelnes 16-KB-Stueck blockiert weiterhin (auf einem langsamen Stick noch spuerbar, aber kurz).
