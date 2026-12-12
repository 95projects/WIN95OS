# Touchpad (Synaptics, PS/2) — Status: 🟡 UNGETESTET AUF ECHTER HARDWARE

**Teil von:** Phase 9.5, Abschnitt 3.1 (Laptop-Unterstützung)
**Dateien:** `touchpad.h`, `touchpad.c` (~180 Zeilen), plus kleine
Anpassungen in `mouse.c`/`mouse.h`/`kernel.c`

## Was umgesetzt ist

- Erkennung eines Synaptics-kompatiblen Touchpads über die
  Standard-"Identify"-Sequenz (0xE6 + 4×0xE8 + 0xE9)
- Umschalten in den erweiterten Absolut-Modus (echte Finger-X/Y-
  Position + Druck statt nur Bewegungs-Deltas)
- Umrechnung der Absolutposition in relative Deltas zwischen
  aufeinanderfolgenden Paketen — speist über das bereits vorhandene
  `mouse_inject()` in **dieselbe** Cursor-/Klick-Logik ein wie die
  normale PS/2-Maus und die serielle Maus. Keine neue UI, keine neue
  Cursor-Infrastruktur nötig.
- Tippen als Linksklick (kurze Berührung ohne nennenswerte Bewegung)
- Vertikales vereinfachtes "Scrollen" über eine Kantenzone rechts
  (klassischer Trick älterer Treiber, braucht keine echten
  Mehrfinger-Pakete) — siehe Einschränkung unten

## Quellen (mehrfach überkreuz bestätigt)

- Linux-Kernel `drivers/input/mouse/psmouse-base.c`
  (`psmouse_sliced_command` — die 0xE6+4×(0xE8+2-Bit)-Kodierung)
- Linux-Kernel `drivers/input/mouse/synaptics.c`/`.h`
  (Konstanten, `synaptics_mode_cmd`, `synaptics_parse_hw_state` — die
  Bit-Formeln für X/Y/Z/W/Buttons sind direkt daraus übernommen,
  in mehreren unabhängigen Kernel-Patches identisch wiedergefunden)
- Synaptics PS/2 TouchPad Interfacing Guide (PN 511-000275-01),
  öffentlich als PDF verfügbar — für die nominalen Koordinatengrenzen

## Die eine offene Unsicherheit

Ob der Statusabfrage-Befehl (0xE9) vor seinen 3 Antwortbytes noch
ein separates ACK-Byte sendet (Standard-PS/2-Konvention: jeder Befehl
wird zuerst per ACK bestätigt, danach kommen angeforderte Daten — so
hier umgesetzt) oder ob 0xE9 direkt mit den 3 Datenbytes antwortet,
ganz ohne vorheriges ACK.

**Auswirkung, falls die Annahme falsch ist:** Die Byte-Zählung
verschiebt sich um eins, die Erkennung (`byte[1] == 0x47`) schlägt
fehl. Das ist ein SICHERER Fehlschlag — das Gerät wird dann einfach
als gewöhnliche PS/2-Maus behandelt, der bisherige Normalzustand vor
dieser Änderung. Kein Risiko für die normale Mausfunktion.

## Bewusst nicht Teil dieser ersten Fassung

- **Echtes Zwei-Finger-Scrollen/Zoomen** — bräuchte echte
  Mehrfinger-Pakete (W-Feld-Auswertung), deutlich mehr Aufwand
- **Echtes Mausrad-Signal** — die Kantenzone bewegt aktuell den
  Cursor gar nicht (kein Sprung), erzeugt aber auch noch kein
  echtes Scroll-Ereignis, weil `mouse_inject()`/`mouse_state` kein
  Rad kennen. Für echtes Scrollen müsste `struct mouse_state` um
  ein Rad-Feld erweitert werden — eigener, in sich abgeschlossener
  nächster Schritt
- **Rotations-/Portrait-Erkennung** (`SYN_MODEL_ROT180`/`PORTRAIT`)
  — für die allermeisten Laptop-Touchpads ohnehin irrelevant

## Testen

Kein Weg, das in QEMU zu prüfen — QEMU emuliert keine Synaptics-
Erweiterung, nur eine gewöhnliche PS/2-Maus. Die Identify-Sequenz
läuft dort ins Leere (kein Byte 0x47 in Position 1), `touchpad_aktiv()`
bleibt 0, alles verhält sich exakt wie vorher. Muss auf echter
Laptop-Hardware getestet werden.

**Erwartete Anzeichen bei erfolgreicher Erkennung:**
- Geräte-Manager → Kategorie "Mäuse" zeigt einen eigenen
  "touchpad"-Eintrag zusätzlich zu "mouse"
- Fingerbewegung bewegt den Cursor (nicht nur bei aufgelegtem
  Finger UND Bewegung — ruhendes Auflegen ohne Bewegung sollte
  nichts tun)
- Kurzes Antippen (ohne zu wischen) löst einen Linksklick aus
- Bewegung im rechten Rand-Streifen bewegt den Cursor NICHT

**Falls die Erkennung nicht anschlägt:** Serielle/Bildschirm-Ausgabe
prüfen, ob `mouse_ps2_bestaetigt()` (normale PS/2-Maus-Bestätigung)
trotzdem korrekt funktioniert — falls ja, ist zumindest der Rückfall
auf normale Mausfunktion intakt, und die Synaptics-Erkennung selbst
kann gezielt mit Debug-Ausgaben in `touchpad_identifizieren()`
nachvollzogen werden (welche 3 Bytes kamen tatsächlich zurück).
