# Remote Desktop (VNC-Client) — installierbares Paket

Programm `userprog/remote.c` (REMOTE.ELF) in Paket `REMOTE.PKG` (`paket/remote.inf`). Es liegt NUR als Paket vor (Makefile nimmt `remote.c` aus `USER_SRC` heraus, kein portables .ELF in \Programme). Installation: Doppelklick auf `C:\Pakete\REMOTE.PKG` -> Installer. Rechte: Netzwerk, Dateien. Datenordner `C:\DATEN\Remote Desktop` (zuletzt benutzte Adresse in VERBINDUNG.TXT, nie das Kennwort). Dateiendung `.VNC` (eine Zeile mit Adresse[:Port]) oeffnet das Programm.

## Was es kann
- RFB 3.3 / 3.7 / 3.8; Anmeldung ohne Kennwort oder mit VNC-Kennwort (DES-Antwort, `userlib/vncdes.h`, gegen eine Referenzimplementierung geprueft).
- Kodierungen: Raw, CopyRect, Hextile, DesktopSize (Aenderung der Fernbildschirm-Groesse). Pixelformat 32 Bit, so dass Bilddaten direkt als 0x00RRGGBB ins Fenster gehen.
- Anzeige: "Anpassen" (verkleinert auf das Fenster, Seitenverhaeltnis bleibt) oder 1:1 mit Verschieben (Knoepfe < > ^ v). Nur geaenderte Bereiche werden neu gezeichnet.
- Eingabe: linke/rechte Maustaste, Mausrad, Tastatur (Latin-1, Pfeile, Pos1/Ende, Bild hoch/runter, Entf, F1-F12), Strg+Taste, Knoepfe Strg+Alt+Entf, Win, Alt+Tab.
- Bedienleiste mit Knoepfen fuer alles (leiste.h); im Anmeldebild Eingabetaste/Strg+O/Strg+S wie ueblich.

## Grenzen (ehrlich)
- KEINE Verschluesselung: VNC laeuft im Klartext, das Kennwort wird nur per DES beantwortet (schwach, nur 8 Zeichen zaehlen). Nur im Heimnetz oder durch einen SSH-/VPN-Tunnel benutzen. Das steht auch im Anmeldebild.
- Kein RDP (Windows-Fernwartung braucht dort einen VNC-Server wie TightVNC/UltraVNC/RealVNC; macOS "Bildschirmfreigabe" und Linux x11vnc/TigerVNC gehen), keine Zwischenablage, kein Ton, keine Dateiuebertragung.
- Keine Kodierungen ZRLE/Tight: der Server liefert dann Hextile, bei sehr grossen Bildschirmen mehr Daten.
- Fernbild bis 16 Mio. Pixel (64 MB); Groessenaenderung zu etwas Groesserem wird abgelehnt (Speicher laesst sich nicht freigeben).
- Eingabeereignisse des Systems kennen nur Tastendruck (kein Loslassen): Tasten werden als Druck+Loslassen gesendet; Ziehen geht nur mit der linken Taste; keine mittlere Maustaste, Rechtsklick nur als Klick.
- Systemtasten, die das System selbst abfaengt (z. B. Alt+Tab des Fenstermanagers), kommen evtl. nicht an: dafuer die Knoepfe.
- Windows-Sperrbildschirm/UAC: haengt vom Server ab (TightVNC als Dienst kann sie anzeigen).

## Getestet (QEMU, nicht auf echter Hardware)
- Gegen QEMU-VNC-Server (Win95OS-Desktop, Hextile): Anzeige, Anpassen.
- Gegen eigenen Python-RFB-Server (`/tmp/.../vncsrv.py`, nicht im Paket): VNC-Kennwort-Anmeldung, Raw, CopyRect, alle Hextile-Teilarten, Maus (Koordinaten stimmen) und Tastatur (Keysyms), Trennen und erneutes Verbinden.
- Als installiertes Paket (mit durchgesetzten Rechten) installiert und verbunden.
- Nicht getestet: echte Windows-/Linux-VNC-Server, Fernbildschirm-Groessenaenderung, 1:1-Verschieben per Knopf, .VNC-Doppelklick, grosse Aufloesungen/Geschwindigkeit.

## Gegenstueck
Der eigene Server dazu ist die Bildschirmfreigabe (Systemsteuerung > Bildschirmfreigabe, `FREIGABE_STATUS.md`). Remote Desktop gegen diesen Server wurde noch nicht getestet (nur ein Python-RFB-Client).
