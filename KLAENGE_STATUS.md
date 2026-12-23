# Standard-Systemklaenge — Stand 03.10.2026

## Dateien (C:\WIN95OS\KLAENGE\, vom Installer mitkopiert)
START.WAV (2,6 s, aufsteigendes Glocken-Arpeggio), ENDE.WAV (2,2 s, absteigend), FEHLER.WAV (0,55 s, tiefer "Bonk"),
WARNUNG.WAV (0,9 s, zwei helle Toene), PAPIER.WAV (0,85 s, Papier-Knuellen). 22050 Hz, Mono, 16 Bit.
Alle SELBST synthetisiert (`python3 tools/klaenge_erzeugen.py`, Ausgabe `klaenge/`) — NICHT die
urheberrechtlich geschuetzten Windows-95-Klaenge. Das Makefile kopiert `klaenge/*.WAV` ins Image.
Namen bewusst 8.3 (PAPIERKORB.WAV waere zu PAPIER~1 geworden).

## Zuordnung / Verhalten
- Standardzuordnung gilt nur, solange TOENE.DAT den Schluessel noch nicht kennt (Erststart). Ein im Applet
  bewusst geleerter Klang bleibt leer. Bestehende TOENE.DAT mit leeren Werten: im Toene-Applet neu zuordnen.
- Menue oeffnen: wie Windows 95 standardmaessig stumm, nicht angeschlossen.
- Anschluss: START (kernel.c, nach Boot, nicht blockierend), HERUNTERFAHREN (blockierend vor power_off),
  WARNUNG (warnung_pruefen, nicht blockierend), FEHLER (programm_hinweis_open = zentrale Hinweis-/Fehlerbox,
  nicht blockierend), PAPIERKORB (explorer.c, endgueltiges Loeschen im Papierkorb, nicht blockierend).
- `systemklang_abspielen_async()`: kurze Hintergrund-Task; laeuft schon ein Klang, wird der neue verworfen
  (nur EIN Audio-Stream).

## Begleitende Fixes in hda.c
- `hda_stille()` laesst den Ringpuffer erst auslaufen (max ~3 s), sonst wurden die letzten bis zu 0,7 s jedes
  Klangs abgeschnitten — kurze Klaenge waeren fast stumm geblieben.
- `codec_verb()` mit einfacher Sperre (Task-Wechsel in der Warteschleife konnte sonst CORB/RIRB vermischen,
  jetzt wahrscheinlicher durch Hintergrund-Klaenge neben hda_tick/Lautstaerke).

## Getestet (QEMU intel-hda, Aufnahme per -audiodev wav)
Startklang kommt beim Boot automatisch, Korrelation mit START.WAV = 1,0; nach dem Fix inkl. Ausklang (2,51 s).
Nicht getestet: echte Hardware, die uebrigen Ereignisse einzeln im Desktop.

## 2026-10-03 — Klangqualitaet
- Alle mitgelieferten Klaenge jetzt 44,1 kHz (vorher 22,05 kHz) + TPDF-Dither; echte HDA-Codecs (Realtek ALC897) melden 22,05 kHz nicht, der Treiber rechnet sonst hoch (hda.c, lineare Interpolation).
- Neu: klaenge/TONTEST.WAV (440-Hz-Sinus, 48 kHz) zum Pruefen der Hardware; Shell-Befehl `tontest` schreibt weiter C:\TONTEST.WAV (Header-Fehler uint16_t/uint32_t behoben).
- Herunterfahren: Abschiedsklang laeuft jetzt in der Hintergrund-Task (systemklang_abspielen_und_warten) mit hart begrenztem Warten (~7 s, PIT-Polling statt Tick-Zaehler) — der blockierende Weg haengte auf echter Hardware endlos (Klang lief, power_off() kam nie).
- Neustart spielt jetzt ebenfalls den Abschiedsklang (gleicher begrenzter Hintergrund-Weg).

## LAN: Intel I219 (neu)
- e1000.c erkennt jetzt I219-LM/-V (IDs 0x156F..0x15E3) mit eigenem Bring-up: MAC-Reset ohne PHY_RST, SWFLAG-Semaphor, MDIC-PHY-Suche, LANPHYPC-Toggle, Autoneg-Neustart, RXDCTL/TXDCTL Queue-Enable, TIPG/TARC0.
- Diagnose: Systemsteuerung > Netzwerk, ganz unten 4 Zeilen (ST=Status, PHY-ID/BMSR, FWSM/CTRL, RX/TX-Zähler). In QEMU nicht testbar (nur Regression des 82540EM-Pfads geprüft).

## Diagnose eingeklappt
- Töne- und Netzwerk-Dialog: Diagnosezeilen nur noch hinter "Details >>" (Fenster wird mit anderer Höhe neu angelegt). Normalansicht zeigt nur Fehler ("Letzter Klang: FEHLER ...") in Rot.

## Kopfhoerer-Erkennung (Vorbereitung Intel/ALC892)
- hda.c: Headphone-Pins (Vorgabegeraet 2, Presence-faehig) werden beim Codec-Start gesammelt; hda_tick() (jetzt 1x/s) wechselt bei gestecktem Kopfhoerer dorthin und schaltet den Standard-Ausgang stumm, beim Ziehen zurueck. DAC-Wechsel setzt Stream-Kanal + Format neu.
- QEMU-Regression (hda-duplex, kein Headphone-Pin): Ton wie vorher. Echte Buchsenerkennung nur auf Hardware pruefbar.

## 2026-10-30 — Rauschen (Zischen) bei der Wiedergabe
- Messung der mitgelieferten Dateien (44,1 kHz, 16 Bit, Mono): Anteil ueber 8 kHz bei START/ENDE/FEHLER/WARNUNG um -76 bis -82 dB (nur PAPIER.WAV enthaelt Papierrauschen absichtlich), Ausklaenge leise (START: RMS 15 von 32768). An den Dateien liegt das Zischen nach diesen Zahlen nicht.
- Vermutete Ursache im Abspielweg (hda.c, pfad_anwenden): bei Mixer-/Selector-Bausteinen wurde nur der Eingang 0 gesetzt; die uebrigen Eingaenge (Mikrofon, Line-In, CD) blieben auf der Werkseinstellung und speisten ihr Rauschen in den Ausgang. Jetzt bleibt nur der Eingang offen, aus dem der Wiedergabepfad kommt (Index in der Verbindungsliste), alle anderen werden stummgeschaltet (ohne Stummschalt-Faehigkeit: Verstaerkung auf die kleinste Stufe).
- Getestet: QEMU (intel-hda + hda-duplex): Startklang kommt unveraendert an (Spitze 19661 wie START.WAV). Dieser Codec hat keinen Mixer, der neue Weg wird dort nicht durchlaufen. NICHT getestet auf echter Hardware (ALC897); ob das Zischen damit weg ist, ist offen.

## 2026-10-30 — Mischer (Stufe 1-3): feste 48 kHz, mehrere Klaenge, digitale Lautstaerke
Statt "ein Stream, Treiber rechnet um" gibt es jetzt eine Mischerschicht in `audio.c` (Rechenkern `audio_mix.c`, Tabellen `audio_tab.h` aus `tools/audio_tabellen.py`):
1. **Feste Ausgaberate 48 kHz Stereo 16 Bit** (ersatzweise 44,1 kHz, falls die Hardware 48 kHz ablehnt). Jeder Stream bringt seine Rate mit (4-96 kHz) und wird sauber umgerechnet: gefenstertes Sinc (Kaiser), 56 Stuetzstellen bei Hochrechnen (Durchlass flach +-0,001 dB bis 0,45 fs, Sperrdaempfung ~85 dB), 112 bei Herunterrechnen (bis 2x Ausgaberate), 256 Phasen mit linearer Zwischenrechnung, gleiche Rate wird bitgenau kopiert. Die Treiber (HDA/AC'97/USB/BT) bekommen nur noch volle 4096-Byte-Bloecke; das lineare Hochrechnen in hda.c ist damit ungenutzt.
2. **Mehrere Streams gleichzeitig** (bis 8): je Stream ein Ring (8192 Frames), eine Mischer-Aufgabe ("audiomix", Kern 0) addiert blockweise (1024 Frames), bei mehr als einer Quelle weicher Begrenzer (Knie bei 26000, nie ueber Vollaussteuerung). Nur eine Quelle: unveraendert. Beim Start wird erst geschrieben, wenn Daten da sind (kein Stille-Vorlauf); danach laeuft die Ausgabe durchgehend (Luecken = Stille statt Wiederholung alter Puffer). Systemklaenge: bis zu 4 gleichzeitig (vorher "laeuft schon einer" -> verworfen). `audio_close()` wartet, bis der Rest abgespielt ist (max 5 s).
3. **Digitale Lautstaerke**: 0,6 dB je Prozent unter 100 % (0 % = stumm), ueber den Block weich verlaufend (kein Knacken beim Drehen), mit TPDF-Dither (bei 100 % bitgenau, ohne Dither). Der Verstaerker im Chip bleibt fest auf 100 % (`AMX_HW_LAUT` in audio.c), die Regelung kommt aus dem Mischer.
- Getestet: Rechnertest des Kerns (`tools/audio_mix_test.c`): 44,1->48 kHz 1 kHz: Stoerprodukte -91 dB, 15 kHz -96 dB, 8->48 kHz -87 dB, 22,05->48 kHz -98 dB, 96->48 kHz -95 dB, gleiche Rate -95 dB (16-Bit-Quantisierungsgrenze); bei 40 %/10 % Lautstaerke keine Verzerrungsprodukte, nur gleichmaessiges Dither-Rauschen. QEMU intel-hda: Startklang richtig (Frequenzen 784/988 Hz), drei Klaenge gleichzeitig (Start+Fehler+Warnung) laufen alle durch, Spitze 5500, kein Uebersteuern. QEMU AC'97: Startklang kommt an.
- NICHT getestet: echte Hardware (ALC897), USB-Audio und Bluetooth-A2DP, Video-Wiedergabe mit dem Mischer, Medienwiedergabe-Stop (wartet bis ~0,2 s auf den Ringrest). Falls es auf echter Hardware leiser/rauschiger als vorher ist: `AMX_HW_LAUT` auf 75 stellen (alter Zustand des Chip-Verstaerkers) und neu bauen.
- 2026-10-30 Eilfix (Einfrieren beim Laden von Webseiten, auch Uhr): NICHT der Mischer und nicht der Rauschfix. Ursache waren veraltete Objektdateien in meinen inkrementellen Update-Builds (kein Header-Tracking im Makefile): Kernel aus sauberem Neubau (E) lief auf echter Hardware, die inkrementellen Staende (Mischer ein/aus) hingen. Regel: Update-Archive nur aus einem Build ohne alte .o (make clean / frischer Baum). Zusaetzlich beendet sich die Mischer-Aufgabe jetzt im Leerlauf (audio_open startet sie bei Bedarf neu).


## Tonkanaele fuer Programme (Dez 2026)
`kernel/tonkanal.c`: Jedes Programm (Adressraum, alle Threads zusammen) bekommt bis zu 4 eigene Kanaele, zusammen hoechstens 12;
der Mischer hat dafuer jetzt 16 statt 8 Plaetze. Ein Kanal gehoert dem Programm: andere Programme koennen ihn weder beschreiben
noch schliessen. Beim Programmende (normal, Absturz, Task-Manager) gibt `tonkanal_prozess_ende()` alles frei - aus task.c, sobald
die letzte Task des Adressraums weg ist; blockiert nie (Stroeme werden sofort abgebrochen, Datei-/Klang-Kanaele bekommen ein
Abbruch-Flag fuer ihre Aufgabe).
- Strom (`ton_kanal_oeffnen/schreiben/frei`): wie bisher PCM vom Programm. `ton_kanal_frei` erlaubt Schreiben ohne Warten.
- Datei (`ton_datei_abspielen`): Aufgabe "tonladen" liest und dekodiert (WAV 8/16/24 Bit eigener Leser, sonst audiodec: MP3, FLAC,
  OGG/Opus, M4A/AAC), Aufgabe "tonspiel" fuettert den Mischer nur so weit, wie der Ring Platz hat. Bis 24 Mio. Werte (gut 4 min
  Stereo 48 kHz), laengeres wird abgeschnitten. Installierte Programme ohne Recht "Dateien": nur eigene Ordner (`elf_pfad_erlaubt`).
- Klang (`ton_puffer_abspielen`): fertiger PCM-Puffer, wird kopiert, im Hintergrund gespielt, bis 16 MB.
- Je Kanal: Lautstaerke (`audio_stream_lautstaerke`, wirkt beim Schreiben in den Ring), Pause, Schleife, "laeuft?", Fehlertext.
- Die alten `ton_aus_*`-Aufrufe benutzen einen Standardkanal des Programms (Verhalten gleich: zweites Oeffnen = -2, Latenzformel
  unveraendert). Neu dabei: sie klingen jetzt gleichzeitig mit anderen Programmen statt "belegt".
- Fix nebenbei: `task_create_kernel()` uebernimmt das cr3 des Aufrufers. Aus einem Syscall gestartet, liefen "audiomix" (und die neuen
  Aufgaben) im Adressraum des Programms, das zufaellig den ersten Ton oeffnete - dessen Adressraum wurde nie freigegeben, und das
  Programm galt nie als beendet. Neu: `task_create_kernel_systemraum()` (Kernel-cr3) fuer diese Dienst-Aufgaben.

Getestet (QEMU, HDA, Mitschnitt per FFT): Klang 440 Hz, drei Klaenge gleichzeitig (262/330/392 Hz), WAV 8 Bit, MP3-Schleife, eigener
Strom; Programmende ohne Aufraeumen (Endlosschleife + Strom enden mit dem Programm); Beenden ueber den Task-Manager; alte ton_aus-
Aufrufe gleichzeitig mit dem Strom eines anderen Programms. Nicht getestet: echte Hardware, AC'97, USB-Audio, Bluetooth-Audio.

## Spielklaenge (Dez 2026)
`userlib/spielton.h`: zehn selbst erzeugte Klaenge (Klick, Ablegen, Punkt, Reihe, Fehler, Gewonnen, Verloren, Explosion, Prall, Mischen),
22050 Hz Mono, beim ersten Gebrauch berechnet - keine fremden Dateien. Alle 14 Spiele (2048, Ameisen, Blockdash, Breakout, Fahrzeug,
FreeCell, Herz, Kommandant, Minesweeper, Schach, Snake, Solitaire, Sudoku, Tetris) spielen sie bei ihren Ereignissen. Ein Schalter fuer
alle Spiele: Knopf "Ton (F9)" in jedem Spiel (eingedrueckt = an) und Taste F9, gespeichert unter HKCU\Software\Win95OS\Spiele, Wert Ton.
