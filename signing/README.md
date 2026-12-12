# Secure Boot — einmalige Einrichtung

Win95OS wird automatisch signiert, sobald `sbsign` installiert ist
(`apt install sbsigntool`) — ansonsten baut `make` wie bisher eine
unsignierte `BOOTX64.EFI`, ganz ohne Fehler (siehe Makefile,
`SBSIGN`-Erkennung). Ohne Installation von `sbsigntool` aendert sich
also nichts am gewohnten Bauen.

## Einmaliger Schritt auf der Zielmaschine

Das eigene Zertifikat (`win95os_signing.cer`, DER-Format) muss
**einmalig** in die UEFI-Firmware eingetragen werden — das kann kein
Programm automatisch fuer euch erledigen, das ist bei Secure Boot so
gewollt (sonst koennte es jede Schadsoftware genauso machen).

1. `win95os_signing.cer` auf einen USB-Stick kopieren (FAT32-formatiert)
2. Ins UEFI-Setup wechseln (meist Entf/F2 beim Einschalten)
3. Zum Secure-Boot-Menue, dort "Key Management" o. Ae.
4. "Enroll Key"/"Add DB"/"Zertifikat aus Datei einlesen" waehlen,
   die `.cer`-Datei vom Stick auswaehlen
5. Speichern, neu starten — Secure Boot bleibt danach dauerhaft AN,
   Win95OS bootet normal, keine weitere Interaktion noetig

Das genaue Menue heisst je nach Hersteller etwas anders (ASUS/MSI/
Gigabyte/ASRock unterscheiden sich in der Beschriftung), das
Prinzip ("eigene .cer-Datei zur db-Datenbank hinzufuegen") ist aber
bei allen UEFI-Implementierungen gleich.

## Wo die Schluessel liegen (seit Nov 2026)

Nicht mehr im Quellbaum, sondern in `~/.win95os-signatur/` (anderer Ort:
`make SIGNIER_ORDNER=/pfad`). So geht der private Schluessel bei einer
Weitergabe von Quelltext oder Image nicht mit. Fehlt er dort, baut `make`
unsigniert.

- `win95os_signing.key` — **privater Schluessel, geheim halten**
- `win95os_signing.crt` — Zertifikat (PEM), braucht sbsign
- `win95os_signing.cer` — Zertifikat (DER), fuer Schritt 4 oben

Neu erzeugen: `sh signing/schluessel_erzeugen.sh` (RSA 3072, SHA-256,
20 Jahre, codeSigning). Danach muss die neue `.cer` in die Firmware
eingetragen werden; mit dem neuen Schluessel signierte Dateien starten
auf Geraeten mit dem alten Zertifikat nicht mehr.

Der bisherige Schluessel wurde in der Sandbox-Umgebung erzeugt, in der
dieses Projekt entsteht, und lag in jedem ausgelieferten Quelltext-Archiv.
Wer ihn ersetzen will, erzeugt einen neuen (siehe oben).

Die Schluessel unter `tools/uefi_test/sb/` sind reine Wegwerf-Testschluessel
fuer den QEMU-Test der Signaturpruefung und duerfen nie in einer echten
Firmware eingetragen werden.

Gueltig 20 Jahre (grosszuegig bemessen, damit niemand zwischendurch
neu einrichten muss) — RSA 3072, SHA-256, mit der fuer Code-
Signierung ueblichen erweiterten Schluesselverwendung
(`codeSigning` + Microsofts eigene Kernel-Signierungs-OID, beide
werden von UEFI-Implementierungen ueblicherweise geprueft).

## Ehrlich gesagt

Dieses Zertifikat wurde in einer Sandkasten-Umgebung ohne echten
UEFI-Secure-Boot-Test erzeugt — `sbsign` selbst konnte hier nicht
installiert werden (kein Netzwerkzugriff fuer `apt`), deshalb ist
der eigentliche Signiervorgang bisher nur an der Kommandozeilen-
Syntax gegengeprueft (Trockenlauf), nicht an echter Hardware. Bitte
beim ersten echten Versuch (mit installiertem `sbsigntool`) genau
hinschauen, ob die Firmware das signierte Image tatsaechlich
akzeptiert.

## Signierte Updates (2026-11-14)
Derselbe Schluessel signiert auch Update-Pakete. `make` baut den oeffentlichen Teil (`win95os_signing.crt`) in den Kernel ein
(`tools/gen_update_schluessel.sh` -> `kernel/update_schluessel.inc`). `tools/erstelle_update.py` schreibt neben `UPDATE.DAT`
eine `UPDATE.SIG` (SHA-256 jeder Datei, signiert mit `win95os_signing.key`). Win95OS prueft sie im Update-Programm und mit
`update pruefen|einspielen <ordner|url>` in der Eingabeaufforderung. Ohne gueltige Signatur kommt vor dem Einspielen eine Warnung
(Warnstufe Kernel); stimmt eine Datei nicht mit ihrer signierten SHA-256, wird sie nicht eingespielt. Jede Datei wird zuerst als
`~UPDNEU.TMP` geladen und geprueft, erst dann ersetzt. Wer einen eigenen Schluessel benutzt, kann nur Systeme aktualisieren, deren
Kernel mit diesem Schluessel gebaut wurde.
Bricht ein Update mitten im Austausch ab (Strom weg), steht der Zielpfad noch in `C:\WIN95OS\UPDATE.LAUF`. Nach dem naechsten
Start fragt Win95OS einmal (`update_reste_tick`, Warnstufe Kernel): fehlt die Datei, holt es die alte Fassung aus `~UPDALT.TMP`
zurueck, und loescht die Reste. "Abbrechen" laesst die Dateien liegen und fragt nicht erneut.
