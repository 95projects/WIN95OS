# Benutzerkonten — Stand Oktober 2026

Schon vorhanden (nicht neu): Ersteinrichtung, Anmeldefenster ohne Sperre/Wartezeit, Abmelden im Beenden-Dialog,
Benutzer-Applet (Hinzufuegen, Kontoart, Kennwort setzen, Loeschen, "Anmeldung erforderlich"), Schutz des letzten
Administrators.

Neu:
- **Kennwort-Hash**: PBKDF2-HMAC-SHA256, 20000 Runden, 128-Bit-Salt (konten.c). SYSTEM.DAT: `KONTO_i_PW=2:<salt>:<salt2>:<hex>`
  (ein Schluessel, weil CONFIG_MAX_ZEILEN=96 knapp ist). Alte FNV-Eintraege (HASH/SALT) bleiben gueltig und werden
  beim ersten erfolgreichen Anmelden umgestellt. Weiterhin KEINE Wartezeit/Sperre (wie Windows 95/98).
  Grenze unveraendert: Wer die Platte hat, kann SYSTEM.DAT ersetzen.
- **Benutzer-Applet**: Konto umbenennen (inkl. Profilordner), Kennworthinweis (optional; eigener Hinweis ohne Rechteanfrage),
  Loeschen mit Haekchen "Profilordner mitloeschen" (Vorgabe: behalten).
- **Anmeldefenster**: zeigt den Hinweis nach einem falschen Kennwort.
- **Kontoarten mit Wirkung** (schutz.c): Benutzer und Gast brauchen fuer Systempfade (Stufe 2-4) zuerst die Rechteanfrage
  (Administrator-Kennwort); Gast zusaetzlich fuer alles ausserhalb von C:\BENUTZER\<Name>\. Gilt fuer Shell (del/ren/copy/rmdir/echo),
  Explorer (Loeschen, Einfuegen, Umbenennen), Speichern-Dialog und Update. Danach kommt ggf. die Warnstufen-Rueckfrage.
- `kontentest` prueft jetzt auch PBKDF2 (RFC 7914 / 6070), Umstellung alter Konten, Speichern/Laden von Version 2.

Nicht abgedeckt: Programme (ELF), die selbst Dateien schreiben, laufen ohne Kontenpruefung; die Systempruefung/Reparatur
und der Installer pruefen die Kontoart nicht.
- Letzter Administrator kann nicht mehr ohne Rueckfrage herabgestuft werden (gleicher Dialog wie beim Loeschen; Anmeldung wird abgeschaltet).
