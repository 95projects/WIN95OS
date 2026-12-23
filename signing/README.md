# Signing and Secure Boot / Signieren und Secure Boot

Win95OS is signed automatically as soon as `sbsign` is installed
(`apt install sbsigntool`) and a key exists (see below). Otherwise `make` builds an
unsigned `BOOTX64.EFI` as before, without any error (see the Makefile, `SBSIGN`
detection). Without `sbsigntool`, nothing changes in the usual build.

Win95OS wird automatisch signiert, sobald `sbsign` installiert ist
(`apt install sbsigntool`) und ein Schlüssel vorhanden ist (siehe unten). Sonst baut
`make` wie bisher eine unsignierte `BOOTX64.EFI`, ganz ohne Fehler (siehe Makefile,
`SBSIGN`-Erkennung). Ohne `sbsigntool` ändert sich also nichts am gewohnten Bauen.

## One-time step on the target machine / Einmaliger Schritt auf der Zielmaschine

The own certificate (`win95os_signing.cer`, DER format) has to be added to the UEFI
firmware **once**. No program can do that automatically for you – that is intended
with Secure Boot (otherwise any malware could do the same).

Das eigene Zertifikat (`win95os_signing.cer`, DER-Format) muss **einmalig** in die
UEFI-Firmware eingetragen werden. Das kann kein Programm automatisch erledigen – das
ist bei Secure Boot so gewollt (sonst könnte es jede Schadsoftware genauso machen).

1. Copy `win95os_signing.cer` to a USB stick (FAT32).
2. Enter the UEFI setup (usually Del/F2 when switching on).
3. Go to the Secure Boot menu, there "Key Management" or similar.
4. Choose "Enroll Key"/"Add DB"/"load certificate from file" and select the `.cer`
   file on the stick.
5. Save, restart – Secure Boot then stays on permanently, Win95OS boots normally, no
   further interaction needed.

1. `win95os_signing.cer` auf einen USB-Stick kopieren (FAT32).
2. Ins UEFI-Setup wechseln (meist Entf/F2 beim Einschalten).
3. Zum Secure-Boot-Menü, dort „Key Management“ o. Ä.
4. „Enroll Key“/„Add DB“/„Zertifikat aus Datei einlesen“ wählen, die `.cer`-Datei vom
   Stick auswählen.
5. Speichern, neu starten – Secure Boot bleibt danach dauerhaft an, Win95OS bootet
   normal, keine weitere Interaktion nötig.

The exact menu is named differently depending on the manufacturer (ASUS, MSI,
Gigabyte and ASRock differ in their labels), but the principle ("add your own .cer file
to the db database") is the same in all UEFI implementations.

Das genaue Menü heißt je nach Hersteller etwas anders (ASUS, MSI, Gigabyte und ASRock
unterscheiden sich in der Beschriftung), das Prinzip („eigene .cer-Datei zur
db-Datenbank hinzufügen“) ist aber bei allen UEFI-Implementierungen gleich.

## Where the keys are (since Nov 2026) / Wo die Schlüssel liegen (seit Nov 2026)

No longer in the source tree, but in `~/.win95os-signatur/` (other location:
`make SIGNIER_ORDNER=/path`). That way the private key does not go along when source or
image are passed on. If it is missing there, `make` builds unsigned.

Nicht mehr im Quellbaum, sondern in `~/.win95os-signatur/` (anderer Ort:
`make SIGNIER_ORDNER=/pfad`). So geht der private Schlüssel bei einer Weitergabe von
Quelltext oder Image nicht mit. Fehlt er dort, baut `make` unsigniert.

- `win95os_signing.key` – **private key, keep it secret / privater Schlüssel, geheim halten**
- `win95os_signing.crt` – certificate (PEM), needed by sbsign / Zertifikat (PEM), braucht sbsign
- `win95os_signing.cer` – certificate (DER), for step 4 above / Zertifikat (DER), für Schritt 4 oben

Create anew / Neu erzeugen:

```
sh signing/schluessel_erzeugen.sh
```

RSA 3072, SHA-256, valid 20 years, with the extended key usage common for code signing
(`codeSigning` plus Microsoft's own kernel signing OID; UEFI implementations usually
check both). After creating a new key, the new `.cer` has to be enrolled in the
firmware; files signed with the new key no longer start on devices with the old
certificate.

RSA 3072, SHA-256, 20 Jahre gültig, mit der für Code-Signierung üblichen erweiterten
Schlüsselverwendung (`codeSigning` plus Microsofts eigene Kernel-Signierungs-OID;
UEFI-Implementierungen prüfen üblicherweise beide). Nach einem neuen Schlüssel muss die
neue `.cer` in die Firmware eingetragen werden; mit dem neuen Schlüssel signierte
Dateien starten auf Geräten mit dem alten Zertifikat nicht mehr.

Source archives from before Nov 2026 contained a key that was generated in the
development environment; it is not secret. Whoever used it creates a new one (see
above).

Quelltext-Archive von vor Nov 2026 enthielten einen Schlüssel, der in der
Entwicklungsumgebung erzeugt wurde; er ist nicht geheim. Wer ihn benutzt hat, erzeugt
einen neuen (siehe oben).

The keys under `tools/uefi_test/sb/` are throw-away test keys for the QEMU test of the
signature check and must never be enrolled in real firmware.

Die Schlüssel unter `tools/uefi_test/sb/` sind reine Wegwerf-Testschlüssel für den
QEMU-Test der Signaturprüfung und dürfen nie in einer echten Firmware eingetragen
werden.

## State / Stand

Signing and booting with Secure Boot switched on have been tested in QEMU (OVMF with
the own certificate enrolled), not yet on real firmware. On the first real attempt,
check closely whether the firmware accepts the signed image.

Signieren und Starten mit eingeschaltetem Secure Boot sind in QEMU getestet (OVMF mit
eingetragenem eigenem Zertifikat), auf echter Firmware noch nicht. Beim ersten echten
Versuch genau hinschauen, ob die Firmware das signierte Image annimmt.

## Signed updates (2026-11-14) / Signierte Updates (2026-11-14)

The same key also signs update packages. `make` builds the public part
(`win95os_signing.crt`) into the kernel (`tools/gen_update_schluessel.sh` →
`kernel/update_schluessel.inc`). `tools/erstelle_update.py` writes an `UPDATE.SIG` next
to `UPDATE.DAT` (SHA-256 of every file, signed with `win95os_signing.key`). Win95OS
checks it in the update program and with `update pruefen|einspielen <folder|url>` in
the Command Prompt. Without a valid signature, a warning comes before installing
(warning level kernel); if a file does not match its signed SHA-256, it is not
installed. Every file is first downloaded as `~UPDNEU.TMP` and checked, only then
replaced. Whoever uses an own key can only update systems whose kernel was built with
that key.

Derselbe Schlüssel signiert auch Update-Pakete. `make` baut den öffentlichen Teil
(`win95os_signing.crt`) in den Kernel ein (`tools/gen_update_schluessel.sh` →
`kernel/update_schluessel.inc`). `tools/erstelle_update.py` schreibt neben
`UPDATE.DAT` eine `UPDATE.SIG` (SHA-256 jeder Datei, signiert mit
`win95os_signing.key`). Win95OS prüft sie im Update-Programm und mit
`update pruefen|einspielen <ordner|url>` in der Eingabeaufforderung. Ohne gültige
Signatur kommt vor dem Einspielen eine Warnung (Warnstufe Kernel); stimmt eine Datei
nicht mit ihrer signierten SHA-256, wird sie nicht eingespielt. Jede Datei wird zuerst
als `~UPDNEU.TMP` geladen und geprüft, erst dann ersetzt. Wer einen eigenen Schlüssel
benutzt, kann nur Systeme aktualisieren, deren Kernel mit diesem Schlüssel gebaut
wurde.

If an update is interrupted in the middle of replacing files (power loss), the target
path is still in `C:\WIN95OS\UPDATE.LAUF`. After the next start, Win95OS asks once
(`update_reste_tick`, warning level kernel): if the file is missing, it restores the
old version from `~UPDALT.TMP` and deletes the leftovers. "Cancel" leaves the files
where they are and does not ask again.

Bricht ein Update mitten im Austausch ab (Strom weg), steht der Zielpfad noch in
`C:\WIN95OS\UPDATE.LAUF`. Nach dem nächsten Start fragt Win95OS einmal
(`update_reste_tick`, Warnstufe Kernel): Fehlt die Datei, holt es die alte Fassung aus
`~UPDALT.TMP` zurück und löscht die Reste. „Abbrechen“ lässt die Dateien liegen und
fragt nicht erneut.
