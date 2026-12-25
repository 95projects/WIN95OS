# Mehrere Bildschirme – Stand

Win95OS kann mehrere Bildschirme als **einen erweiterten Desktop** nutzen. Es gibt bewusst **keinen GPU-Treiber**:
jeder Bildschirm ist ein eigener UEFI-Framebuffer (GOP), den der Bootloader beim Start findet.

## Was funktioniert
- Bootloader (`boot/bootx64.c`) findet alle GOP-Framebuffer (Duplikate, reine Blt-Handles und andere Pixelformate werden übersprungen) und
  stellt pro Bildschirm eine Auflösung ein (bevorzugt 1024x768, sonst nach der gleichen Bewertung wie beim Hauptbildschirm).
- `kernel/monitore.c`: Verzeichnis der Bildschirme. Bildschirm 1 ist der Hauptbildschirm bei (0,0), weitere liegen rechts daneben.
- `kernel/framebuffer.c`: ein großer Zeichenpuffer für den ganzen Desktop; `fb_present()` kopiert pro Bildschirm nur geänderte Bereiche.
- Maus läuft über alle Bildschirme; Fenster lassen sich über die Grenze ziehen; Menüs bleiben auf dem Bildschirm, auf dem sie geöffnet wurden.
- **Taskleiste auf jedem Bildschirm** (`wm.c`): zeigt die Fenster, deren Titelleistenmitte auf diesem Bildschirm liegt. Start-Menü, Schnellstart und Tray (Uhr, Netzwerk …) nur auf dem Hauptbildschirm.
- Maximieren füllt den Bildschirm, auf dem das Fenster liegt.
- Systemsteuerung → **Bildschirme** (Übersicht) und CMD-Befehl `bildschirme`.
- Mit nur einem Bildschirm ist alles wie vorher.

## Grenzen (ehrlich)
- Die Firmware muss **getrennte GOP-Handles** liefern. Ein zweiter Ausgang derselben Grafikkarte erscheint meist **nicht** als eigenes Handle –
  dann sieht Win95OS nur einen Bildschirm.
- Kein Hotplug und keine Auflösungsänderung nach dem Start (dafür wäre ein GPU-Treiber nötig).
- Skalierung (UI-Zoom) und Drehung sind mit mehreren Bildschirmen aus.
- Alle Bildschirme müssen dasselbe Pixelformat haben wie der Hauptbildschirm, sonst wird der Bildschirm ignoriert.
- **Hauptbildschirm wählen:** Systemsteuerung → Bildschirme (Bildschirm in der Karte anklicken, „Zum Hauptbildschirm machen“) oder `bildschirme haupt <Nummer>`.
  Gespeichert in `C:\WIN95OS\SYSTEM\MONITORE.CFG` (`HAUPT=<Nummer in der Reihenfolge der Firmware>`), wirkt **nach dem Neustart**. Der gewählte Bildschirm liegt dann bei (0,0)
  und hat Start-Menü, Schnellstart und Uhr; die anderen folgen rechts daneben. Bis zum Anwenden (früher Start) erscheinen die ersten Startmeldungen auf dem Bildschirm, den die Firmware zuerst nennt.
- Anordnung: nur nebeneinander von links nach rechts (Reihenfolge = Hauptbildschirm zuerst); freies Ziehen (oben/unten versetzt) gibt es **noch nicht**.
- Desktop-Symbole, Bildschirmschoner (Sternenfeld/Logos laufen über alle Bildschirme), Bildschirmfoto (ganzer Desktop) und Bildschirmfreigabe (ganzer Desktop) arbeiten mit allen Bildschirmen. Noch nicht: absolute Zeigegeräte (Tablet/Touch) bedienen nur den Hauptbildschirm; der Hinweistext des Bildschirmfotos steht mittig über dem ganzen Desktop (liegt auf der Grenze).
  absolute Zeigegeräte (Tablet/Touch) bedienen nur den Hauptbildschirm.
- **Nur in QEMU getestet** (`-vga std -device bochs-display`), nicht auf echter Hardware.
