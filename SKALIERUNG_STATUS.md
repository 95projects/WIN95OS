# UI-Skalierung (Systemsteuerung > Anzeige)

Stufen 100, 125, 150, 175, 200, 250, 300, 400 %. 100 % ist Standard und exakt der bisherige Weg (gleicher Code in framebuffer.c, keine Umrechnung).

## Prinzip
Gezeichnet wird in einer **logischen** Aufloesung = physisch / Skalierung (aufgerundet). `fb_get_width()/fb_get_height()` liefern die logische Groesse; Fenster, Programme, Mauszeiger, Bildschirmtastatur und absolute Eingabegeraete (Touchscreen) arbeiten unveraendert darin. Beim Anzeigen (`fb_present*`, framebuffer.c) wird jedes logische Pixel auf mehrere physische vergroessert (Nachbarwert, keine Glaettung). Das Schattenbild zum Zeilenvergleich liegt physisch, es wird weiterhin nur Geaendertes ins VRAM geschrieben.
- Mausbewegungen (relativ, physische Punkte) werden durch die Skalierung geteilt (Rest wird mitgefuehrt): gleicher Mausweg = gleiche sichtbare Strecke.
- Nach dem Umstellen: Mauszeiger proportional umgerechnet, Fenster in den sichtbaren Bereich geschoben (maximierte passen sich an, Programmfenster mit festem Puffer werden nur verschoben), Desktop-Symbole hineingeschoben, Konsole neu gerastert (`skalierung.c`).

## Grenzen
- Logische Aufloesung bleibt mindestens 640x480 -> hoechste Stufe haengt vom Bildschirm ab (`fb_skalierung_max()`, hoechstens 400 %): 1024x768 bis 160 %, 1920x1080 bis 225 %, 4K bis 400 %. Die Anzeige nennt die hoechste Stufe.
- Kleiner als 100 % gibt es nicht (waere Verkleinern mit Glaettung).
- Nicht ganzzahlige Stufen (125, 150, 175, 250) zeigen Pixel ungleich breit (Nachbarwert-Vergroesserung); 200, 300, 400 sind gleichmaessig.
- Fenster, die beim Hochschalten verkleinert werden mussten, wachsen beim Zurueckschalten nicht wieder von selbst.
- Wirkt sofort (Vorschau); OK speichert nach `C:\SYSTEM\SKALIERUNG.CFG` (`PROZENT=150`), Abbrechen/Schliessen stellt die vorherige Stufe wieder her. Beim Start wird die gespeicherte Stufe geladen (auf das Maximum des aktuellen Bildschirms gekuerzt, falls er kleiner ist).
- Getestet in QEMU: 1024x768 (125, 150, Neustart mit gespeicherter Stufe) und 1920x1080 (150, 175, 200, "Hoechste Stufe erreicht", Abbrechen). 300/400 % und echte Hardware (Zeitbedarf des Hochskalierens im VRAM-Pfad, S3) nicht getestet.

## Drehung (nur von Hand)
Systemsteuerung > Anzeige > Drehung: 0 / 90 / 180 / 270 Grad im Uhrzeigersinn. Es gibt bewusst keine automatische Drehung (kein Lagesensor): das System dreht nie von selbst. Wirkt sofort (Vorschau), OK speichert (`DREHUNG=90` in SKALIERUNG.CFG), Abbrechen stellt die alte Ausrichtung wieder her.
- Gezeichnet wird weiter aufrecht in der logischen Aufloesung; erst beim Anzeigen wird gedreht (`fb_present*`, Nachschlagetabellen je Bildschirmspalte/-zeile). Bei 90/270 Grad sind logische Breite und Hoehe vertauscht; die hoechste Skalierung wird fuer die neue Ausrichtung berechnet und die aktuelle bei Bedarf gekuerzt (1024x768 hochkant: 120 % statt 160 %).
- Maus: der Zeiger folgt dem gedrehten Bild (Maus nach rechts = Zeiger nach rechts auf dem Schirm).
- Touchscreen: Beruehrungen werden mit der Drehung umgerechnet (`fb_beruehrung_abbilden()`), also bleibt der Finger unter dem Zeiger. Touchpads (relative Bewegung) sind unabhaengig vom Panel.
- Getestet: QEMU 90 und 270 Grad (Darstellung, Bildschirmtastatur, Neustart mit gespeicherter Drehung). Host-Test der Touch-Abbildung: tools/hid_touch_test. 180 Grad und die Teil-Praesentierung (Fenster ziehen) in gedrehten Ausrichtungen nur ueber den gemeinsamen Code abgedeckt, nicht einzeln angesehen. Hochskalieren plus Drehen kostet pro Bild mehr Rechenzeit (Spalten statt Zeilen lesen); auf echter Hardware nicht gemessen.

## Touch: Zwei-Finger-Scrollen (nur Touchscreen)
Ein Finger bleibt wie bei der Maus (Tippen = Klick, Wischen = Ziehen, Halten = Rechtsklick). Zwei Finger auf- oder abwaerts bewegen das Mausrad (eine Raste je 24 logische Pixel Fingerweg, Inhalt folgt den Fingern); der Zeiger springt zwischen die Finger, das Fenster darunter scrollt. Nach dem Scrollen gibt es kein Tippen/Ziehen, bis alle Finger oben sind. Voraussetzung: der Bericht-Deskriptor des Geraets hat mindestens zwei "Finger"-Sammlungen im selben Bericht. Geraete, die jeden Finger in einem eigenen Bericht schicken (Hybrid-Modus mit einem Kontakt je Bericht), bleiben bei einem Finger. Auf echter Hardware nicht getestet; geprueft per Host-Test (tools/hid_touch_test) mit einem synthetischen Zwei-Finger-Deskriptor.
