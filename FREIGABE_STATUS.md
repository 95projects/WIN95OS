# Bildschirmfreigabe (VNC-Server)

Gibt den Bildschirm von Win95OS fuer ein VNC-Programm im Netzwerk frei (Remote Desktop auf einem anderen Win95OS, TigerVNC, RealVNC, macOS-Bildschirmfreigabe ...).
Dateien: `kernel/vncserver.c/.h` (Protokoll, Task), `kernel/freigabe_ui.c` (Systemsteuerung > Bildschirmfreigabe, Selbststart, Tray), kleine Haken in `framebuffer.c` (`fb_zeichenpuffer`), `wm.c` (Tray-Symbol), `kernel.c` (`freigabe_ui_tick`), `programme.c` (Systemsteuerungs-Eintrag, Hilfe-Kapitel "Remote Desktop" und "Bildschirmfreigabe"), `sprache_tab.c` (Englisch).
Einstellungen: `C:\WIN95OS\SYSTEM\FREIGABE.CFG` (PORT, KENNWORT im Klartext, NURANSICHT, AUTOSTART).

## Was es kann
- RFB 3.3 / 3.7 / 3.8; ohne Kennwort oder mit VNC-Kennwort (DES, `userlib/vncdes.h`, Challenge aus `gk_zufall_aussen`); falsches Kennwort wird mit 1,5 s Wartezeit abgewiesen.
- Kodierungen: Raw und Hextile (einfarbige Kacheln, farbige Teilrechtecke, sonst Raw), DesktopSize (wenn sich die logische Aufloesung aendert). Pixelformate: 8/16/32 Bit True Colour in beliebiger Anordnung (SetPixelFormat); Farbtabellen-Modus nicht.
- Aenderungserkennung: Vergleich in 16x16-Kacheln gegen ein Schattenbild, nur geaenderte Streifen werden gesendet; Anfragebereich und inkrementelle/volle Anfragen werden beachtet; hoechstens etwa 33 Bilder/s.
- Eingabe: Zeigerposition (absolut), linke/mittlere/rechte Taste, Mausrad (Tasten 4/5), Tastatur (Latin-1, Euro, Sondertasten, F1-F12, Ziffernblock-Ziffern, Modifier), Strg+Alt+Entf oeffnet den Task-Manager. Strg+Alt zusammen mit einem Zeichen (AltGr-Nachbildung mancher Betrachter) wird als AltGr behandelt.
- Nur-Ansicht-Schalter, Selbststart (ca. 8 s nach dem Booten), Taskleisten-Symbol solange ein Betrachter verbunden ist (Klick oeffnet das Fenster), Knopf "Betrachter trennen".

## Grenzen (ehrlich)
- KEINE Verschluesselung; VNC-Kennwort nur 8 Zeichen (DES). Kennwort liegt im Klartext in der CFG-Datei. Nur im vertrauten Netz / durch SSH- oder VPN-Tunnel.
- Nur EIN Betrachter; weitere Verbindungen werden angenommen und sofort geschlossen/nicht bedient.
- Es gibt im System nur EINEN TCP-Lauscher: Netzwerkordner-Server, TLS-Testserver und Bildschirmfreigabe verdraengen sich gegenseitig (wer zuletzt `tcp_listen` ruft, gewinnt). Die Freigabe ruft es einmal beim Start auf.
- Der TCP-Stapel sendet Stop-and-Wait mit MSS 536: Das Bild baut sich ruhig auf, schnelle Bewegung (Video) ruckelt. Volles Bild im Test (1024x768, Desktop mit Fenstern): ca. 1,4 s ueber QEMU-Loopback.
- Keine Kodierungen ZRLE/Tight/CopyRect, keine Zwischenablage, kein Ton, keine Dateiuebertragung, kein Mauszeiger-Bild (der Betrachter zeigt seinen eigenen).
- Aenderung der Bildschirmgroesse: Betrachter ohne DesktopSize-Unterstuetzung werden getrennt.
- Das Schattenbild belegt Breite*Hoehe*4 Byte im Kernel-Heap (1080p: 8 MB); reicht der Speicher nicht, steht das im Zustand.
- Die Freigabe zeigt, was im Zeichenpuffer liegt: ein ausgeschalteter Bildschirm oder der Bildschirmschoner stoppen sie nicht.

## Getestet (QEMU, nicht auf echter Hardware)
Mit einem eigenen Python-RFB-Client (nicht Teil des Pakets) gegen ein laufendes Win95OS (e1000, Port-Weiterleitung):
- Anmeldung ohne Kennwort, mit Kennwort (RFB 3.8 und 3.7), falsches Kennwort (abgewiesen mit Grund), Bild vollstaendig und pixelgenau gleich dem echten Bildschirm (Screendump-Vergleich), 16-Bit-Format.
- Mausklick (Doppelklick oeffnet ein Fenster), Strg+Alt+Entf -> Task-Manager (dort ist die Task "vncserver" sichtbar), inkrementelle Aktualisierung, Nur-Ansicht (Eingaben wirkungslos), zweiter Betrachter wird nicht bedient, "Betrachter trennen", erneutes Verbinden, Selbststart nach Neustart.
Nicht getestet: Remote Desktop (REMOTE.PKG) gegen diesen Server, echte VNC-Programme (TigerVNC/RealVNC/macOS), Aufloesungswechsel waehrend einer Verbindung (DesktopSize-Pfad), hohe Aufloesungen, echte Netzwerkkarten/WLAN.
