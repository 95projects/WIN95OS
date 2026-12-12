# Anzeige-Tempo bei hohen Aufloesungen (2K/4K) (Nov 2026)

Ausgangslage: Bei 3840x2160 hat ein volles Bild 8,3 Mio. Pixel (33 MB). Jeder Klick, jedes Halten der Maustaste und jeder
Tastendruck loeste ein volles Neuzeichnen aus; das Praesentieren (Vergleich mit dem Schattenbild, Kopie in den Bildspeicher)
lief auf einem Kern; die serielle Ausgabe wartete auf den UART.

## 1. Write-Combining pruefen (`fb_wc.c`)
- Nach dem Abbilden wird nachgesehen, ob Anfang, Mitte und Ende des Bildspeichers wirklich als 4-KB-Seiten mit PAT-Bit (und ohne
  PCD/PWT) abgebildet sind. Wenn nicht: "Write-Combining NICHT wirksam (Seitenabbildung ohne PAT-Bit)".
- Ressourcenmonitor, neue Gruppe **Anzeige**: Speichertyp (Write-Combining ja/nein, MTRR der Firmware), gemessenes Schreibtempo in
  den Bildspeicher (MB/s), Dauer des letzten und laengsten vollen Bildes in ms, Zahl der beteiligten Kerne, Bildschirmgroesse.
  (Die Zeile im Geraete-Manager ist auf 48 Zeichen begrenzt und schnitt diese Angaben bisher ab.)
- Richtwerte: Write-Combining wirksam -> Schreiben mehrere GB/s; ohne -> wenige hundert MB/s oder weniger, ein volles 4K-Bild
  dauert dann Zehntelsekunden.

## 2. Praesentieren auf allen Kernen (`framebuffer.c`, `par.c`)
- `zeilen_praesentieren()` verteilt die Zeilen ab etwa 200000 Pixeln in Streifen zu 16 Zeilen auf alle Kerne (`par_fuer`, wie
  beim Browser-Zeichnen). Jede Zeile gehoert genau einem Streifen. Beim Hochskalieren (UI-Skalierung/Drehung) hat jeder Kern einen
  eigenen Zeilenpuffer (8 Stueck, angelegt beim Umschalten der Skalierung).
- Nur mit eingeschalteten Unterbrechungen und wenn die Helfer schon laufen (`par_bereit`; gestartet vor der Hauptschleife). Sonst
  wie bisher auf einem Kern. Notschalter: `fb_parallel_setzen(0)`.
- Ob es auf der echten Karte schneller wird, haengt davon ab, ob Speicher oder PCIe-Bus bremst -- die Angabe "volles Bild ... ms"
  im Ressourcenmonitor zeigt es.

## 3. Teil-Neuzeichnen bei Klick, Ziehen und Tastendruck (`wm.c`, `kernel.c`)
- Die pauschalen "alles neu"-Meldungen im Maus- und Tastaturweg melden waehrend des Ereignisses nur noch "generisch"
  (`wm_mark_dirty_ereignis`). Nach dem Ereignis (`wm_ereignis_ende`) wird verglichen, was sich geaendert hat:
  ein echtes `wm_mark_dirty()`, ein Fenster mehr/weniger, Startmenue/Menue/Kontextmenue/Bildschirmtastatur offen oder geaendert,
  modales Fenster, Desktop als Ziel -> wie bisher alles. Sonst nur: Zielfenster, Fenster mit geaenderter Lage/Groesse/Zustand/
  Stapelplatz (alte und neue Lage), alter und neuer Fokus, Taskleiste.
- Grenze: aendert ein Klick in Fenster A den Inhalt von Fenster B, ohne dass dafuer `wm_mark_dirty()` gerufen wird, erscheint das
  in B erst beim naechsten Neuzeichnen von B. Notschalter: `wm_ereignis_eingrenzen(0)`.
- QEMU geprueft: Fenster wiederherstellen, ziehen, Startmenue auf/zu, Markieren im Browser -- keine Reste.

## 4. Serielle Ausgabe ohne Warten (`serial.c`)
- COM1 schreibt in einen Ringpuffer (64 KB); an den UART geht nur, was sein Sendepuffer gerade aufnimmt (16-Byte-FIFO), bei jeder
  Ausgabe und einmal je Durchlauf der Hauptschleife (`serial_nachschieben`). Kein Warten mehr, auch nicht in Schueben.
- Voller Puffer: Zeichen werden verworfen und gezaehlt (`serial_verworfen`); das Startprotokoll bekommt trotzdem alles.
- Vor dem Zeitgeber (frueher Start) wird wie bisher gewartet. Haelt das System nach einer Ausnahme an, wird der Rest noch
  ausgegeben (`serial_leeren_warten`, hoechstens ~1 s).
- Mengengrenze von 300 auf 2000 Zeichen je Sekunde angehoben (wartet ja nicht mehr).

Nicht auf echter Hardware gemessen; in QEMU gebaut und bedient (QEMU-Bildspeicher ist normaler Speicher, Tempo nicht uebertragbar).

## Fensterinhalte merken (Fenster-Zwischenpuffer, 2026-11-14)
- Jedes Kernel-Fenster behaelt das Bild seines Innenbereichs (`wm.c`, `fp_innen`). Verschieben, Ueberdecken, Menues und Startmenue kopieren nur noch, statt das Programm neu zeichnen zu lassen. Rahmen und Titelleiste werden weiter gezeichnet.
- Ungueltig durch `wm_mark_dirty()` (alle), `wm_mark_dirty_fenster()`, `wm_mark_dirty_rect()` (nur der Teil im Rechteck), zugestellte Ereignisse (ausser reiner Mausbewegung), Groessenaenderung. Interne Zusammensetz-Meldungen im WM (`zus_voll`, `zus_rect`) lassen die Puffer gueltig.
- Gezeichnet wird mit `fb_ziel_bereich()` (`framebuffer.c`): Koordinaten bleiben Bildschirmkoordinaten, eine harte Grenze schuetzt den Speicher. Anmeldungen der Widgets (Knoepfe, Zeigerformen, Listen, Textfelder) werden mitgefuehrt (`wg_reg_schnappschuss`, `wg_fenster_versetzen`).
- Speicher: hoechstens ein Viertel des Kernel-Heaps, aelteste Puffer weichen zuerst. Programmfenster haben schon einen eigenen Puffer (`syscall_gui.c`). Liegt der Innenbereich teilweise ausserhalb des Bildschirms, wird wie bisher direkt gezeichnet.
- Schalter: Systemsteuerung > Anzeige > "Fensterinhalte merken" (FARBEN.DAT `FENSTER_PUFFER`). Zaehler im Ressourcenmonitor, Gruppe Anzeige.
- Grenze: Ein Programm, das seinen Inhalt ohne jede Meldung aendert, zeigt das erst bei der naechsten Meldung.

## Rechenleistung: mehr Kernel-Code mit -O2, mehr Kerne (2026-11-14)
- **-O2** jetzt auch fuer Fenster/Zeichnen, DOM, Dateisystem, Netzwerk-Stack (TCP/IP, Freigabe), Anmelde-/WLAN-Krypto (SHA-256, SAE),
  Videodekoder (H.264, VP9, AAC, MP4, WebM), Explorer, Paint, Programme (`KERN_FAST2_SRC` im Makefile). Treiber mit Hardwarezugriff
  bleiben -O0. Geprueft: keine Warteschleifen ohne Funktionsaufruf auf nicht-volatile Variablen in diesen Dateien. `make FAST=0` schaltet
  alles -O2 ab, `make KERN_FAST2_SRC=` nur die neue Liste.
- **Gemessen** (QEMU ohne Beschleunigung, `cpubench`): CRC32 22 -> 155 MB/s, IP-Pruefsumme 176 -> 768 MB/s, SHA-256 3 -> 76 MB/s.
  Desktop zeichnen unveraendert 140 Bilder/s (die Zeichenfunktionen nutzen schon `rep stos`), Datei lesen in QEMU von der Platte begrenzt.
- **Mehr Kerne:** Bilder skalieren im Browser (`render.c` `bild_blit`) und YUV->RGB im Videoplayer (`videoplayer.c`) laufen zeilenweise
  ueber `par_fuer` auf allen Kernen (vorher ein Kern; bei 1080p 2 Mio. Pixel je Bild).
- **Bereits vorhanden** (nicht neu): SSE2 beim Zeichnen im Browser (`pixsimd.h`), AES-NI/PCLMUL fuer TLS, `rep movsb` fuer memcpy/memset,
  parallele Bildausgabe. AVX2 kam am 2026-11-15 dazu (XSAVE beim Taskwechsel, siehe unten).
- **Messbefehl:** `cpubench` in der Eingabeaufforderung (CRC32, IP-Pruefsumme, SHA-256, Datei lesen, Desktop zeichnen).

## Hardware-Bericht (2026-11-14)
`C:\WIN95OS\Hardware.log` (`hardwarebericht.c`), einmal je Start ~20 s nach dem Start und mit `hardwarebericht` in der
Eingabeaufforderung: Prozessor, Speicher, ACPI, Bildschirm, alle Eintraege des Geraete-Managers mit Status, alle PCI-Geraete,
xHCI-Controller einzeln (PCI-Ort, Ports, Geraete beim Start, MSI-X, BIOS-Uebergabe, USBSTS), USB-Geraete, Laufwerke, Netzwerkkarten
(mit Zaehlern) und eine Zusammenfassung "Fehler" / "Kein Treiber". Nur Hardware-Angaben (MAC-Adressen stehen drin). Startet Win95OS
von einem in den Speicher geladenen Live-Stick, liegt C: im Speicher: der Bericht ist dann nach dem Ausschalten weg.

## Prozessor und Laufwerke schneller (2026-11-15)
- **Restlicher Kernel auf -O2** (`KERN_FAST3_SRC`, 141 Dateien ohne direkten Hardwarezugriff) mit `KERN_O2_SICHER`
  (`-fno-strict-aliasing -fno-delete-null-pointer-checks -fno-strict-overflow`): der Code verlaesst sich teils auf Zeiger-Umdeutungen.
- **AVX2 ueber XSAVE:** `fpu_kern_init` schaltet CR4.OSXSAVE und XCR0 = x87|SSE|AVX ein, wenn CPUID es anbietet und der Bereich in
  1024 Byte passt (`TASK_FPU_BYTES`). Taskwechsel und Linux-Signalrahmen sichern mit `xsave`/`xrstor`; nach dem Ruhezustand wird
  XCR0 neu gesetzt (s3.c). AVX2-Wege: Mischen/Ueberblenden im Browser (`px_*_avx2`), YUV->RGB im Videoplayer; bitgleich mit dem
  SSE-Weg (60000 Zufallsfaelle). Hardware.log zeigt, ob XSAVE/AVX2 genutzt werden.
- **Prozessortakt:** siehe HARDWARE_NOV2026.md (CPPC/HWP, Energieoptionen).
- **Laufwerke: zusammenhaengende Cluster am Stueck lesen** (`fat32_read_file`): liegen mehrere ganze Cluster hintereinander, ein
  Lesebefehl bis 256 KB ueber einen zusammenhaengenden DMA-Puffer statt ein Befehl je Cluster. Gilt fuer alle Laufwerksarten.
  Dazu liest der NVMe-Treiber jetzt MDTS (Identify Controller) und teilt groessere Befehle selbst. Kopierpuffer in
  `copy` und im Explorer 16 KB -> 256 KB. Schreiben geht weiter clusterweise (dort wird waehrend des Schreibens belegt).
- **FAT32-Fehler behoben:** ein langer Name, der sich nicht als 8.3 schreiben laesst, traf ueber den gekuerzten Kurznamen eine
  andere Datei (`notepad.elf` -> `NOTEPAD.ELF.BAT` wurde als Stapeldatei gestartet). `kurzname_moeglich()` verhindert das;
  Anlegen erkennt jetzt auch vorhandene lange Namen (Rueckfrage "ueberschreiben" kommt wieder).
