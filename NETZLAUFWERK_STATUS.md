# Netzlaufwerke (SMB-Client) und Dateifreigabe (Ordner-Server)

Zwei Richtungen: Win95OS bindet Freigaben von Windows, Samba und NAS als Laufwerk ein (SMB-Client), und Win95OS gibt selbst einen Ordner frei (fuer ein anderes Win95OS).
Dateien: `kernel/ntlm.c/.h` (MD4, MD5, SHA-256, HMAC, NTLMv2), `kernel/smb.c/.h` (SMB2-Client), `kernel/netzlw.c/.h` (Verbinden/Trennen, Adressen), `kernel/netzlw_ui.c` (Systemsteuerung > Netzlaufwerke), `kernel/netz_vfs.c` (leitet VFS-Aufrufe an SMB weiter), `kernel/dateifreigabe_ui.c` (Systemsteuerung > Dateifreigabe), `kernel/netzwerkordner.c` (Server), `kernel/tcp.c` (`tcp_eingehend_bereit`), `kernel/shell.c` (`netuse`), `tools/ntlm_test.c` (Rechnertest der Hashes), `kernel/sprache_tab.c` (Englisch).
Einstellungen: `C:\WIN95OS\SYSTEM\DATEIFREIGABE.CFG` (ORDNER, PORT, NURLESEN, AUTOSTART). Netzlaufwerke werden nicht gespeichert.

## Netzlaufwerk einbinden
- Fenster: Systemsteuerung > Netzlaufwerke: Laufwerk, Adresse `\\Server\Freigabe` (SMB) oder `IP[:Port]` (Win95OS), Benutzer, Kennwort. Ohne Benutzer: Gastzugang. Das Kennwort wird nirgends gespeichert.
- Shell: `netuse` (Liste), `netuse Z: \\10.0.0.5\daten kennwort /user:name` (ohne `/user:` als Gast), `netuse Z: 192.168.1.5[:8095]` (Win95OS), `netuse Z: /delete`.
- Das Laufwerk erscheint in Arbeitsplatz/Explorer, in der Shell und in ELF-Programmen wie jedes andere.
- Moeglich: Auflisten, Lesen, Schreiben, Anlegen, Loeschen, Umbenennen, Ordner anlegen.
- Auch mit `//server/share` schreibbar (Schraegstriche), falls der Rueckwaertsstrich nicht tippbar ist.

## SMB: Grenzen (ehrlich)
- Nur SMB 2.0.2 und 2.1 ueber TCP 445. Kein SMB 1, kein SMB 3 (keine Verschluesselung, keine AES-CMAC-Signatur). Verweigert ein Server 2.x, kommt eine klare Meldung.
- Nur NTLMv2 (in SPNEGO). Kein Kerberos, keine Domaenentickets. Windows braucht ein Konto MIT Kennwort; Microsoft-Konten gehen als lokaler Benutzername.
- Namen nur per DNS oder IP; keine NetBIOS-Namen.
- Signatur: eigene Anfragen werden nur signiert, wenn der Server sie verlangt; Signaturen der Antworten werden nicht geprueft.
- Der TCP-Stapel ist Stop-and-Wait mit 536-Byte-Stuecken: Dateien gehen, aber langsam.
- Hoechstens 4 SMB-Verbindungen gleichzeitig; eine Verbindung je Laufwerk. Dateigroessen und -positionen 32 Bit. Verzeichnisse bis 2048 Eintraege.
- Nur die Freigabe selbst, kein Unterordner als Wurzel. Kein automatisches Wiederverbinden nach dem Start.
- Ist eine Verbindung abgerissen, meldet der naechste Zugriff einen Fehler; das Laufwerk muss ggf. getrennt und neu verbunden werden.

## Dateifreigabe (Server)
- Fenster: Systemsteuerung > Dateifreigabe: Ordner (z.B. `C:\Freigabe`), Port (Vorgabe 8095), "Nur lesen" (vorgewaehlt), Selbststart, Ein-/Ausschalten, Zustand mit Adresse und Anfragezaehler. Ein fehlender Ordner wird angelegt.
- Die Wurzel ist der gewaehlte Ordner; `..` und andere Laufwerke werden mit 403 abgelehnt. Bei "Nur lesen" werden Schreib-, Loesch-, Umbenennen- und Ordner-Anfragen mit 403 abgelehnt.
- Eigenes Protokoll (HTTP-aehnlich, `/liste|lesen|schreiben|loeschen|umbenennen|mkdir/...`). Windows, Linux und macOS koennen diese Freigabe NICHT lesen; es ist keine SMB-Freigabe.
- KEIN Kennwort, KEINE Verschluesselung. Nur im vertrauten Netz.
- Es gibt nur EINEN TCP-Lauscher: Bildschirmfreigabe (VNC) und TLS-Testserver verdraengen sich mit der Dateifreigabe. Ist die Bildschirmfreigabe an, lehnt die Dateifreigabe das Einschalten ab.
- 64 KB je Anfrage; eine Verbindung nach der anderen.

## Getestet (QEMU, nicht auf echter Hardware)
- SMB gegen Samba 4 in der Entwicklungsumgebung: Anmeldung (Benutzer/Kennwort, falsches Kennwort, Gast), Signatur "mandatory", Auflisten, Lesen und Schreiben von 300 KB (Inhalt identisch), Ordner anlegen, Umbenennen, Loeschen, Fehlertexte, erneutes Verbinden.
- Fenster Netzlaufwerke: Verbinden mit `//10.0.2.2/test`, Laufwerk in Arbeitsplatz und Explorer sichtbar mit Dateien und Ordnern, Trennen.
- Dateifreigabe: Von aussen (curl) Liste, Lesen, 403 bei Nur-lesen und bei `..`, im Schreibmodus Schreiben/Lesen/Ordner/Umbenennen/Loeschen.
- Hashes (MD4/MD5/SHA-256/HMAC/NTLMv2) gegen Referenzwerte (`tools/ntlm_test.c`).

## Nicht getestet
- Echte Windows-Server und NAS-Geraete, SMB-2.1-only-Server, Domaenenkonten, Gast gegen Windows.
- Win95OS-zu-Win95OS gegen den neuen Ordner-Server mit Wurzel, Selbststart der Dateifreigabe, Zugriff ueber echte Hardware-Netzwerkkarten.

## Verschluesselte Win95OS-Freigabe (HTTPS, 2026-11-14)
- **Server** (`netzwerkordner.c`, Systemsteuerung > Dateifreigabe): Haekchen "Verschluesselt (HTTPS)" (Vorgabe an, `HTTPS=J` in DATEIFREIGABE.CFG). Laeuft mit der TLS-Identitaet dieser Installation (`C:\WIN95OS\SYSTEM\TLS`). "Details >>" zeigt den vollen SHA-256-Fingerabdruck. Die Freigabe laeuft jetzt als eigene Hintergrund-Task (gibt beim Warten aufs Netz die Kernel-Sperre ab).
- **Browser:** `https://IP:Port/` zeigt den freigegebenen Ordner als Seite (nur lesen), Dateien jeder Groesse werden in Stuecken gesendet (vorher 64-KB-Grenze bei `/lesen`). Inhaltstyp nach Endung. Namen werden in Links kodiert, der Server dekodiert `%XX`.
- **Client** (Netzlaufwerke, `netuse`): Adresse `https://IP[:Port]`. Beim ersten Mal wird der Fingerabdruck angezeigt; der Nutzer vergleicht ihn mit Details >> am anderen Rechner und bestaetigt. Bestaetigte Fingerabdruecke: `C:\WIN95OS\SYSTEM\TLS\BEKANNT.CFG`. Ist er spaeter ein anderer, warnt Win95OS; jede Anfrage mit abweichendem Fingerabdruck scheitert (`http.c` `http_pin_*`, `tls_verbinden_pin`). Shell: `netuse X: https://IP:Port` zeigt ihn, `netuse X: https://IP:Port <erste 16 Hexzeichen>` bestaetigt.
- **Grenzen:** kein Kennwort (wer die Adresse kennt, kann lesen; Schreiben nur ohne "Nur lesen"). Browser warnen beim ersten Aufruf, weil das Zertifikat selbst ausgestellt ist.
- **Getestet in QEMU:** curl auf die Freigabe (HTML-Seite, Name mit Leerzeichen, 3 MB in 1,6 s, Fingerabdruck = Anzeige), Netzlaufwerk gegen einen HTTPS-Testserver (Bestaetigen, `type`, `dir`), Zertifikatswechsel (Anfrage scheitert, Warnung beim Neuverbinden).
