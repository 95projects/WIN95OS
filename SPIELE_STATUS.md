# Spiele-Paket (Programm-Erweiterung, Welle 1)

Neu in C:\Programme (eigenstaendige ELF-Prozesse, userprog/):
- SNAKE.ELF      — Pfeile/WASD, P Pause, Enter/R neu, Rekord
- TETRIS.ELF     — alle 7 Steine, Schatten, Naechster-Stein, Stufen, Leertaste = fallen lassen
- 2048.ELF       — Pfeile/WASD, N neu, grosse Ziffern
- BREAKOUT.ELF   — Maus oder Pfeile, Klick/Leertaste startet, Leben, Stufen
- SCHACH.ELF     — Mensch (Weiss) gegen Computer (Schwarz), voller Regelsatz
Rekorde: C:\WIN95OS\<NAME>.HI (eine Zahl).

## Fundament (Kernel/w95lib), das dafuer noetig war
- Pfeiltasten kamen bei KEINEM Programm an (PS/2 und USB). Jetzt Steuercodes 0x1C-0x1F
  (KEY_HOCH/RUNTER/LINKS/RECHTS in w95lib.h), nur an Programmfenster, nicht an Kernel-Fenster.
- sys_sleep() hing: der Syscall schlief per hlt bei gesperrten Interrupts. Jetzt CPU abgeben.
- Zeichenbefehle werden in w95lib gesammelt und in EINEM Syscall (SYS_GFX_BATCH) gesendet.
  Vorher wartete jeder Einzelbefehl auf die Kernel-Sperre des Hauptkerns (Bildschirm-Neuaufbau)
  -> ein Frame mit 100 Befehlen dauerte Sekunden. Flush automatisch vor evt_poll/evt_wait/
  sys_sleep/sys_yield/win_destroy/sys_exit; gfx_flush() erzwingt es.
- gfx_draw_line kann jetzt Diagonalen (Bresenham) — Voraussetzung fuer das spaetere 3D-CAD.
- Zeichenbefehle werden an der Zeichenflaeche abgeschnitten.
- Programme sind ganzzahlig (kein Gleitkomma: -mno-sse, Kernel sichert keinen FPU-Zustand je Task).
  Das 3D-CAD wird deshalb in Festkomma gebaut.

## Ehrliche Grenzen
- Schach: Umwandlung immer zur Dame; kein 50-Zuege-/Wiederholungs-/Materialremis;
  Computer = Alpha-Beta mit Schlagzug-Nachsuche, Tiefe 2/3/4 (Stufe 1-3), keine Zeitsteuerung
  (Stufe 3 kann auf langsamer Hardware Sekunden brauchen). Zuggenerator per Perft gegen
  Referenzzahlen geprueft (Grundstellung bis Tiefe 4 = 197281, Kiwipete Tiefe 3 = 97862).
- USB-Tastaturen liefern hier keine Tastenwiederholung (Haltetaste = ein Ereignis).
- Mausklick-Bedienung (Schach, Breakout-Maus) in QEMU nicht automatisierbar -> dort nur
  Tastatur getestet; Schach-Zuggenerierung auf dem Host (Perft).

## Block Dash (BLOCKDASH.ELF) — Geometry-Dash-inspiriert
- Ein Wuerfel gleitet automatisch nach rechts; man springt ueber Stacheln und Luecken, landet auf Bloecken, nutzt Sprung-Pads ('p'), Schwerkraft-Portale ('G') und Geschwindigkeits-Portale ('N'). Beruehren eines Stachels oder der Blockseite = Absturz, Neustart.
- Steuerung: Leertaste / W / Enter / Pfeil hoch / Maustaste (halten) = Sprung (6 Schritte Eingabepuffer); Menue: Pfeil hoch/runter, Leertaste = Start; N = Neu, P = Pause, M/Esc = Menue, 1/2/3 = Level. Alles auch ueber die Leiste (leiste.h).
- 3 Level (Erste Schritte, Zickzack, Turbo-Tour), prozedural aus festen Seeds erzeugt (`userlib/dashkern.h`), Rekord in Prozent pro Level: `C:\WIN95OS\DASH1.HI` .. `DASH3.HI`.
- Uebungsmodus (U): Checkpoints automatisch alle 100 Schritte am Boden, C setzt, X entfernt; nach Absturz Neustart am letzten Checkpoint.
- Simulation 50 Hz, Rendering in Offscreen-Puffer (480x240) mit Software-Rotation; nur Ganzzahlen im Spielkern.
- `tools/dash_test.c`: PC-Test (Sprungmasse, Breitensuche ueber alle Eingabefolgen). `gcc -O2 -o dash_test tools/dash_test.c -Iuserlib && ./dash_test 6 p` — die ausgelieferten Level sind bei 120-ms-Entscheidungsraster zu schaffen.
- Ehrliche Grenzen: kein Ton; USB-Tastatur ohne Dauer-Wiederholung beim Halten (Maus-Halten funktioniert); Maus/Klick nicht in QEMU getestet, nur Tastatur; nur in QEMU getestet, nicht auf echter Hardware; Leiste belegt zwei Zeilen.

## Kommandant (KOMMANDANT.ELF) — Echtzeitstrategie im Stil von Supreme Commander
- Ziel: den gegnerischen Kommandanten (ACU) ausschalten; faellt der eigene, ist das Spiel verloren. 96x96-Karte, punktsymmetrisch (faire Startpositionen), mit Fels, Seen und 26 Massepunkten; 3 Szenarien (leicht / normal / schwer, je eigene Karte). Bestzeit je Szenario: `C:\WIN95OS\KMD1.HI` .. `KMD3.HI` (Sekunden).
- Wirtschaft wie bei Supreme Commander: Masse (Extraktoren auf orangen Punkten, +2/s) und Energie (Kraftwerke, +25/s). Bauen und Produzieren verbraucht beides STETIG; fehlt eines, werden ALLE Bauenden gleichmaessig langsamer. Ingenieure und der Kommandant helfen einander und Fabriken (Rechtsklick auf Baustelle / Fabrik = Assistieren).
- Gebaeude: Massenextraktor, Kraftwerk, Landfabrik, Luftfabrik, Geschuetzturm, Experimentaltor. Einheiten: Ingenieur, Bot, Panzer, Artillerie (3,5 Kacheln Reichweite 14, Flaechenschaden), Kampfheli (Luft), Mech (Experimentell, 6500 Leben). Einheitenlimit 70 je Seite.
- Bedienung Maus: Linksklick waehlen (Doppelklick = alle sichtbaren gleichen), Rahmen ziehen, Rechtsklick Befehl (Bewegen / Angreifen / Assistieren / Sammelpunkt der Fabrik), Mausrad Zoom (3 Stufen), Bildlauf am Fensterrand, Minikarte (Klick = hinspringen, Rechtsklick = Befehl). Unten rechts Knoepfe fuer Bauen / Produzieren (Rechtsklick auf einen Produktions-Knopf nimmt einen Auftrag zurueck).
- Bedienung nur Tastatur (jede Taste auch als Knopf in der Leiste): Pfeile = Bild, Enter = Befehl / Bauen in der Bildmitte (Fadenkreuz), 1-6 = Bau-/Produktionsknoepfe, C = Kommandant, A = Armee, E = Ingenieur, F = Fabrik, U = naechste Einheit, S = Stopp, G = Angriffsbewegung, X = Abbruch, T = Tempo 1x/2x/3x, P = Pause, R = Randscroll an/aus, +/- = Zoom, N = Neu, M/Esc = Menue.
- Wegfindung: Flussfelder (Breitensuche vom Ziel), je Ziel einmal berechnet und von allen Einheiten geteilt; Rechenbudget 8 Felder je Schritt.
- KI (kern/KI in `userlib/rtskern.h`): baut Wirtschaft, Fabriken, Tuerme; produziert Einheiten; greift in Wellen an (wachsende Wellengroesse), verteidigt die Basis, jagt danach verbleibende Gebaeude. Schwierigkeit ueber Einkommen (55 / 80 / 115 %), Wellengroesse und Zeitpunkt der ersten Welle (8:00 / 6:00 / 4:30 Minuten).
- `tools/rts_test.c` (PC): Karte punktsymmetrisch und verbunden, alle Massepunkte erreichbar; KI gegen Referenz-KI; ein untaetiger Spieler verliert in allen Szenarien; Invarianten (Bodeneinheiten nie in Fels/Gebaeuden, Vorraete >= 0). `tools/kmd_uitest.c` + `tools/kmd_stub/` (PC): Bedienlogik der Oberflaeche (Klick, Rahmen, Rechtsklick, Bauplatz, Panel, Minikarte, Zoom, Siegerkennung) mit Attrappen der System-API.
- Ehrliche Grenzen: kein Ton; KEIN Nebel des Krieges (die KI sieht alles, du siehst die ganze Karte); keine Schilde, keine Marine, keine Technologiestufen/Forschung, kein Reclaim, keine Befehlswarteschlange (jeder Befehl ersetzt den vorigen), keine Spielstaende speichern; Mausbedienung konnte in QEMU NICHT mit echten Klicks getestet werden (QEMU liefert hier keine Tastendruecke der Maus ans System) — Klick-/Ziehlogik ist stattdessen am PC mit Attrappen geprueft, der Weg der Maus-Ereignisse selbst ist wie bei Minesweeper/Block Dash gebaut, aber auf echter Hardware noch ungeprueft; Tastaturbedienung und Spielablauf in QEMU geprueft; Einheiten sind klein gezeichnet; Karte und KI sind fest (feste Startwerte).

## Ameisenreich (AMEISEN.ELF) — von "Empires of the Undergrowth" inspiriert
- Echtzeit-Ameisenkolonie: Dein blaues Nest (mit Koenigin) gegen das rote Nest einer KI. Wer sein Nest verliert, hat verloren.
- Arbeiterinnen sammeln selbststaendig Nahrung (Kruemel, Fruechte) und tragen sie zum Nest. Nahrung bezahlt Nachwuchs:
  Arbeiterin 10, Soldatin 25, Major 70 (Brutschlange 4). Bevoelkerungsgrenze 12, jede Kammer (bis 4, wird teurer, dauert 20 s) +8.
- Wildtiere (Kaefer, Spinnen) gehoeren niemandem und greifen beide Seiten an; erlegte Tiere hinterlassen viel Nahrung.
  Tiere und Nahrungsquellen wachsen langsam nach.
- Gegner-KI: Arbeiterinnen, Soldaten, Majore, Kammern, Verteidigung am Nest, Angriffswellen (werden groesser).
- 3 Szenarien (Wiese, Gartenbeet, Hinterhof); Karten zufaellig, aber immer erreichbar. Punkte-Rekord je Szenario: `C:\WIN95OS\AME1.HI` .. `AME3.HI`.
- Bedienung: Maus (Links waehlen/Rahmen/Doppelklick = alle gleichen, Rechts = Befehl: Boden = hin, Feind = angreifen, Nahrung = sammeln)
  ODER nur Tastatur (Pfeile = Cursor, Leertaste = waehlen, Enter = Befehl). A/S/G bruten, K Kammer, E/W/Q waehlen, F Angriffsmarsch,
  H zum Nest, V sammeln, C Cursor ans Nest, P Pause, T Tempo, N neu, M Menue, I Hilfe. Jede Taste auch als Knopf (leiste.h).
- Aufbau: `userlib/ameisenkern.h` (ganzzahliger Kern, Flussfeld-Wegfindung) + `userprog/ameisen.c` (Oberflaeche, Offscreen-Puffer 552x300).
- `tools/ameisen_test.c`: PC-Test (KI gegen KI, 3 Szenarien x 6 Karten, Invarianten, Determinismus): `gcc -O2 -I userlib tools/ameisen_test.c -o ameisen_test && ./ameisen_test`.
- Ehrliche Grenzen: kein Nebel des Krieges, keine Tunnel-/Untergrund-Ebene, keine Pheromonspuren, kein Ton. Spielbalance nur KI gegen KI
  geprueft, nicht mit einem Menschen. Mausbedienung (Rahmen, Rechtsklick) in QEMU nicht automatisierbar -> nur Tastatur und Darstellung getestet.
  Nur in QEMU, nicht auf echter Hardware. Leiste belegt drei Zeilen.

## Fahrzeug (FAHRZEUG.ELF) — von "BeamNG.drive" inspiriert (3D)
- Weichkoerper-Fahrphysik in 3D: Das Fahrzeug ist ein Gitter aus 24 Massepunkten und rund 100 Balken (5 Querschnitte zu je 4 Ecken, jede Zelle
  rundum ausgesteift, 4 Raeder). Ueberschreitet die Dehnung eines Balkens die Fliessgrenze, aendert sich seine Ruhelaenge BLEIBEND (Beule);
  weit darueber bricht er. Stark gestauchte Balken werden hart (Knautschzone). Schaden in % = mittlere bleibende Verformung (+ Bruchzuschlag).
- Reifen: Feder-Daempfer, Haftreibung nach Laengs- und Quer-Schlupf (Reibungsellipse), Antrieb Hinterrad oder Allrad, Lenkung der
  Vorderraeder (Lenkwinkel nimmt mit der Geschwindigkeit ab), Bremse, Handbremse (Heck rutscht).
- 3 Fahrzeuge: Kleinwagen (850 kg, Hinterrad), Pickup (1700 kg, Allrad), Rennwagen (720 kg, schnell, empfindlich).
- 4 Strecken: Huegelland (weite Huegel), Crashtest (Betonwand, Pfosten, Bloecke), Schanzen-Park (Rampen ueber tiefe Graeben, Umfahren moeglich),
  Bergstrasse (kurvig bergauf, Klippe am Ende). Gelaende ist eine Funktion h(x,z); Quader (Mauer, Pfosten, Bloecke) stossen hart.
- Rekorde (nur mit Zeitlimit 90 s, Crashtest 45 s): Weite in m bzw. beim Crashtest der Schaden in %: `C:\WIN95OS\F3H.HI`, `F3C.HI`, `F3S.HI`, `F3B.HI`.
  Ohne Zeitlimit ist es freie Fahrt (kein Rekord). "Weiterfahren" nach Ende = freie Fahrt.
- Bedienung (jede Taste auch als Knopf, leiste.h): Hoch/Runter (W/S) = Gas +/- (eingerastet, weil das System keine Tasten-Loslass-Ereignisse
  kennt), Links/Rechts (A/D) = Lenken (zentriert sich selbst), Leertaste = Bremse (1 s), B = Handbremse, X = Leerlauf, C = Kamera
  (Verfolger / Nah / Hoch / Fahrer), Q/E = Kamera drehen, G = Balkenansicht, R = Reparatur an dieser Stelle, N = Neustart, M = Menue,
  P = Pause, T = Zeitlupe, I = Hilfe, O = Maus lenken (Maus links/rechts = Lenkung, linke Taste = Vollgas, rechte Taste = Bremse).
- Aufbau: `userlib/fz3kern.h` (Physik, ohne Systemaufrufe), `userlib/fz3bild.h` (Software-3D: Dreiecks-Rasterizer mit Tiefenpuffer, Nebel,
  Flachschattierung, Schatten, Teilchen), `userprog/fahrzeug.c` (Menue, Steuerung, Anzeige; Zwischenpuffer 560x320, -O2 per eigener Makefile-Regel).
- PC-Tests: `tools/fz3_test.c` (Ruhe, Beschleunigen, Bremsen, Lenken, Crash bei 8/15/25 m/s je Fahrzeug, alle Strecken, NaN-Wache),
  `tools/fz3_bild.c` (schreibt Bilder), `tools/fz3_prog_test.c` (laesst fahrzeug.c mit Ersatz-Systemaufrufen laufen und schreibt Bildschirmbilder
  von Menue, Fahrt, Balkenansicht, Crashtest): `gcc -O2 -w -I userlib -I kernel -o /tmp/fzp tools/fz3_prog_test.c kernel/font.c -lm`.
- Ehrliche Grenzen: ein Spiel, kein Crash-Simulator. Kein Selbst-Stoss der Karosserie (zerknitterte Teile koennen sich durchdringen),
  Reifen sind Punktkontakte, einfache Reibung, keine Federung (steckt im Reifen), Fahrzeuge sehen kantig aus (Flachschattierung, keine Texturen),
  kein Ton, Gelaende ohne Baeume. Lenken und Gas wirken "eingerastet"/stossweise (Tastatur) — die Mausbedienung ist praeziser.
  Physik und Darstellung am PC geprueft; die Bedienung im laufenden System (Tastatur-/Mausereignisse, Tempo auf echter Hardware) NICHT.

### Fahrzeug: Mods (0.16.0)
- Eigene Fahrzeuge als *.FZG im Ordner MOD (siehe PAKETE_STATUS.md, paket/mod/LIESMICH.TXT). Fahrzeugliste im Menue ist jetzt eine scrollbare Liste (bis 24). Rekorde zaehlen je Strecke, nicht je Fahrzeug.
- Erlaubte Bereiche sind an der Physik getestet (Extremecken laufen ohne NaN, Ruhe ohne Schaden); extreme Mischungen koennen sich seltsam fahren.

### Fahrzeug: Oberflaeche (0.12.1)
Menue, Hilfe, Ende-Fenster und Statusleiste nutzen jetzt die Standard-Widgets (wg_liste, wg_punkt, wg_haekchen, wg_gruppe, wg_text, wg_knopf). Die 3D-Ansicht und HUD-Balken bleiben eigene Zeichnung. Am PC mit Ersatz-Widgets geprueft (tools/fz3_prog_test.c); in der echten Oberflaeche ungetestet.
