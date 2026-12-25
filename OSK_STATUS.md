# Bildschirmtastatur (kernel/osk.c)

Overlay des Fenstermanagers im Stil einer 90er-Tastatur aus `wg_knopf`-Tasten. Kein Fenster: sie nimmt nie den Eingabefokus, Tasten gehen an das Fenster, das vorher den Fokus hatte. Sie liegt ueber den Fenstern und wirkt auch bei Anmeldung/Ersteinrichtung (Modal-Sperre). Tasten laufen ueber `keyboard_taste(code, down, 1)`: Layout (alle 19), Tot-Tasten, Feststelltaste, Strg-Kombinationen wie bei PS/2/USB. Beschriftung folgt dem gewaehlten Layout und den gehaltenen Umschalt-/AltGr-Tasten.

## Wann sichtbar
- "Komplett deaktivieren" (Systemsteuerung > Tastatur, gespeichert in `C:\WIN95OS\SYSTEM\TASTATUR.CFG` als `BILDSCHIRMTASTATUR=AUS`): nie, kein Taskleistensymbol.
- Von Hand eingeblendet (Knopf in der Systemsteuerung, Taskleistensymbol): sichtbar.
- Von Hand ausgeblendet (X, Symbol, Knopf): verborgen, bis eine Tastatur ein-/ausgesteckt wird.
- Sonst automatisch: sichtbar genau dann, wenn `keyboard_physisch_da() == 0`.

## Tastatur erkannt (keyboard_physisch_da)
- PS/2: Echo-Probe (0xEE) beim Start nach `keyboard_init_sanft()`; zusaetzlich beweist jeder PS/2-Tastendruck die Tastatur.
- USB: HID-Geraet mit Interface-Protokoll 1 (Boot-Tastatur), live (Ein-/Ausstecken).
- Bluetooth: verbundenes HID-Geraet, dessen Deskriptor Tastatur-Usages enthaelt (Boot-Protokoll-Geraete ohne Deskriptor zaehlen nicht).
- Nicht erkannt: I2C-/SPI-HID-Tastaturen (z.B. manche Tablet-Docks), Tastaturen hinter exotischen Controllern. Dann erscheint die Bildschirmtastatur trotz Tastatur und laesst sich ausblenden.

## Bedienung / Grenzen
- Umschalt/Strg/Alt/AltGr rasten ein und werden nach der naechsten Taste geloest (Feststelltaste laesst sie stehen). Kein Dauergedrueckthalten, keine Wiederholung gehaltener Tasten (Touch liefert Tippen erst beim Loslassen).
- Titelleiste ziehen verschiebt sie; Standardplatz unten mittig ueber der Taskleiste.
- Tasten sind 36 px gross, keine Skalierung (Nutzerwunsch).
- Getestet in QEMU (q35 ohne i8042 + xHCI-Maus: automatisch sichtbar, Eingabe in die Eingabeaufforderung, Shift-Umbeschriftung, Taskleistensymbol, Deaktivieren + Neustart; mit PS/2-Tastatur: nicht sichtbar). Echte Hardware, echter Touchscreen: nicht getestet. Englische Uebersetzung der neuen Texte fehlt (Tabelle ist generiert).

## Nachtrag: Tastenwiederholung
Gehaltene Zeichen-, Pfeil- und Sondertasten (nicht Umschalter, nicht Caps) wiederholen sich nach 0,5 s alle 80 ms. Maus: linke Taste gehalten; Touchscreen: Finger liegt auf (der Touch-Klick kommt sonst erst beim Loslassen und wird dann, wenn schon wiederholt wurde, als Doppel verschluckt). In QEMU mit der Maus getestet (Taste halten -> Zeichenfolge); der Touch-Weg ist nur ueber den gemeinsamen Code und den Host-Test des Parsers abgedeckt.

## Nachtrag: Platzierung (automatisch)
- **Fenster weicht aus:** Liegt das Fenster mit dem Fokus teilweise unter der Tastatur (typisch: OK/Abbrechen unten), wird es nach oben geschoben, soweit der Bildschirm reicht (Titelleiste bleibt sichtbar), und beim Ausblenden der Tastatur oder beim Fokuswechsel an die alte Stelle zurueckgesetzt. Maximierte und minimierte Fenster bleiben unberuehrt. Bewegt der Nutzer das Fenster selbst, laesst das System es in Ruhe.
- **Selbst verschobene Tastatur = Nutzer hat das letzte Wort:** Wird die Tastatur an der Titelleiste gezogen, greift die Automatik nicht mehr ein (kein Fensterverschieben). Beim naechsten Einblenden steht sie wieder unten in der Mitte.
- **Menues liegen ueber der Tastatur:** Startmenue, Fenster- und Kontextmenues bekommen ihre Klicks auch dort, wo sie die Tastatur ueberdecken (vorher haetten Klicks dort Tasten getippt).
- **Grenze:** Ist ein Fenster hoeher als der Platz ueber der Tastatur (z.B. das 540 px hohe Tastatur-Fenster bei 768 px Bildschirmhoehe), bleibt sein unterer Rand verdeckt: nach oben darf es nicht aus dem Bildschirm, die Titelleiste muss erreichbar bleiben. Dann hilft nur die Tastatur zu verschieben oder auszublenden. Eine Platzierung oben statt unten wuerde die verdeckte Flaeche nicht verkleinern (gleicher freier Platz) und die Titelleiste verdecken, deshalb gibt es sie nicht.
- QEMU: Ressourcenmonitor (600 px) rutscht von y=30 auf y=0 und zurueck beim Aus-/Einblenden.
