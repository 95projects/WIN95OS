# Bildbetrachter (BILD.ELF) — Status

Formate: BMP (1/4/8/16/24/32 Bit, RLE), PNG (alle Farbtypen/Bittiefen, Adam7, Alpha), JPEG (Baseline + erweiterte sequentielle, Chroma-Upsampling bilinear), GIF (erstes Bild).
Nicht unterstuetzt (ehrlich): progressive JPEGs, CMYK-JPEG, animierte GIFs (nur Bild 1), Bilder > ca. 9 Megapixel (Fehlermeldung statt Absturz).
Decoder gegen PIL verifiziert und gefuzzt (nativ). Die GUI wurde nur in QEMU getestet, nicht auf echter Hardware.

Doppelklick: .BMP .PNG .JPG .JPEG .GIF sind in explorer_datei_oeffnen() registriert (+ Hinweistext "Bekannt:").
Start-Argument = Dateipfad; Blaettern im selben Ordner.

Tasten (jeweils auch als Knopf): Strg+O oeffnen, Strg+S als BMP speichern, Leertaste/Bild-ab/Rueck/Bild-auf blaettern, Pos1/Ende, Pfeile verschieben,
+/- Zoom, 0 einpassen, 1 = 100 %, R/L drehen, H/V spiegeln, I Info, S Diashow, Esc aus. Maus: ziehen, Doppelklick einpassen/100 %.

## Knoepfe
Alle Tastenfunktionen gibt es auch als Knoepfe (1 Zeile oben: Oeffnen, Speichern, |< < > >|, + - Einpassen 100%, Rechts Links Horiz. Vert., Info, Diashow). Info/Diashow rasten ein. Siehe UI_KONVENTION.md. Nur in QEMU getestet (Klicks per Testcode).

Nachtrag: `bilddec.h` hat zwei optionale Schalter fuer den Einsatz im Kernel (Browser): `BD_OHNE_FLOAT` (Festkomma-IDCT)
und `BD_TICK()` (Haken in langen Schleifen). Der Bildbetrachter definiert beides nicht und ist unveraendert.


## Nachtrag: Progressive JPEGs
Der Dekoder (`userlib/bilddec.h`) kann jetzt auch progressive JPEGs (SOF2). Gilt fuer alle Nutzer
(Bildbetrachter, Ebenen, Browser). Noch nicht unterstuetzt: arithmetische Kodierung, CMYK, WebP, SVG, AVIF.
