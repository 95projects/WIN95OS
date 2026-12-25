# Registrierung (Registry) und Registrierungs-Editor

Stand: gebaut und in QEMU getestet (siehe "Getestet / nicht getestet" unten).

## Was es ist
Eine Windows-aehnliche Registrierung mit zwei Wurzeln und der Programm `REGEDIT.ELF` (Ordner `\Programme`).

| Wurzel | Gilt fuer | Datei | Schreiben |
|---|---|---|---|
| `HKEY_LOCAL_MACHINE` (HKLM) | das ganze System | `C:\WIN95OS\SYSTEM\REGISTRY.DAT` | nur Administratoren (ohne Anmeldung: jeder) |
| `HKEY_CURRENT_USER` (HKCU) | das angemeldete Konto | `C:\BENUTZER\<Konto>\REGISTRY.DAT` (ohne Konto: `C:\WIN95OS\SYSTEM\REGGAST.DAT`) | jeder fuer die eigene |

Namen von Schluesseln und Werten unterscheiden nicht zwischen Gross- und Kleinschreibung. Typen: REG_SZ, REG_EXPAND_SZ, REG_BINARY, REG_DWORD, REG_MULTI_SZ, REG_QWORD (REG_NONE). Grenzen: 16384 Schluessel je Wurzel, 2048 Werte je Schluessel, 64 KB je Wert, 24 Ebenen, Namen bis 255 Zeichen.

## Gespiegelte Einstellungen
Unterhalb von `HKLM\SOFTWARE\Win95OS\Einstellungen` und `HKCU\Software\Win95OS\Einstellungen` erscheinen die vorhandenen Einstellungsdateien als Schluessel (blau im Editor). Jede Zeile `SCHLUESSEL=WERT` ist ein Wert (Zahl = REG_DWORD, sonst REG_SZ). Lesen und Schreiben gehen direkt auf die Datei. Die Programme lesen ihre Einstellungen meist beim Start oder beim Oeffnen: eine Aenderung wirkt dann erst beim naechsten Start des Programms (oder nach dem naechsten Neustart).

- System (HKLM): Bildschirmschoner, Drucker, Energie, Explorer, Freigabe, Netzwerk, Skalierung, Sprache, Tastatur, Toene, Update, USB.
- Konto (HKCU): Desktop, Eingabe, Farben, Schnellstart, Warnstufen.
- Bewusst NICHT gespiegelt: Dateien mit Zugangsdaten (WLAN, Bluetooth-Kopplungen, SYSTEM.DAT mit den Konten).
- In gespiegelten Schluesseln gibt es nur Zeichenfolgen und DWORDs (andere Typen: Fehler "Ungueltig"); Schluessel darin lassen sich nicht anlegen, loeschen oder umbenennen.

## Schutz
- `SOFTWARE`/`Software`, `Win95OS` und `Einstellungen` sind Systemschluessel: nicht loeschbar/umbenennbar; ein Zweig, der einen enthaelt, auch nicht.
- Die Wurzeln selbst tragen keine Werte.
- Programme aus `\Programme` mit Paket-Rechten (installierte Programme) duerfen nur unterhalb von `HKCU\Software\<Name>` arbeiten, nicht in `Win95OS`, nicht in HKLM.
- Beschaedigte Datei (Kopf/Pruefsumme falsch): wird als `REGISTRY.BAD` beiseite gelegt, danach beginnt eine leere Registrierung. Geschrieben wird erst in `REGISTRY.NEU`, die dann die alte ersetzt; faellt der Strom dazwischen aus, liest das Laden die `.NEU`-Datei.
- Wechselt das Konto, wird HKCU des alten Kontos verworfen und die des neuen geladen.

## Der Editor
Baum links, Werte rechts, Adressleiste oben. Knoepfe: Neuer Schluessel, Neuer Wert (Typwahl 1-6), Bearbeiten, Umbenennen, Loeschen, Export, Import, Suchen.
Tasten: Pfeile, Rechts/Links klappt auf/zu, Tab wechselt Baum/Liste, Enter bearbeitet bzw. klappt, Entf loescht, F2 umbenennen, F3 weitersuchen, Strg+F suchen, F5 neu lesen, Doppelklick.
Eingabe: DWORD/QWORD dezimal oder `0x..`, Binaer als Hex-Bytes (`0A FF 3C`), Mehrteilig mit `|` zwischen den Zeilen. Die Eingabefelder kennen nur "ans Ende schreiben und Rueckschritt" (kein Cursor in der Mitte).
Die Systemuebersetzung (English) wird fuer Namen und Werte ausgeschaltet; die Beschriftungen des Editors sind teils uebersetzt, teils (Neuer Schl., Dialogtexte) noch deutsch.

### .REG-Dateien
- Export: gewaehlter Zweig als `Windows Registry Editor Version 5.00` (ASCII, CRLF); `hex:`-Zeilen mit Fortsetzungszeichen.
- Import: dieselbe Form, `[Schluessel]`, `[-Schluessel]` (loeschen), `"Name"=-` (Wert loeschen), `@=` fuer den Standardwert. UTF-8 ist ok, UTF-16 (Windows-Standard beim Export) wird abgelehnt. Max. 1 MB. Alles in einem Stapel; die Datei wird erst am Ende geschrieben.
- REG_MULTI_SZ und REG_EXPAND_SZ stehen als hex(7)/hex(2) mit ASCII-Bytes, nicht UTF-16 - echte Windows-Dateien dieser Typen sind also nicht austauschbar.
- Doppelklick auf eine `.REG`-Datei im Explorer startet den Editor und fragt, ob sie uebernommen werden soll.

## Fuer Programmierer
Syscall `SYS_REG` (210) mit `struct reg_aufruf` (kernel/registry.h). In `userlib/w95lib.h`: `reg_key_erstellen`, `reg_key_loeschen`, `reg_key_umbenennen`, `reg_key_info`, `reg_key_enum`, `reg_wert_enum/lesen/setzen/loeschen/umbenennen`, `reg_stapel`, `reg_dword_lesen`, `reg_sz_lesen`. Pfade: `"HKLM\\SOFTWARE\\Firma\\Programm"` (auch `HKEY_LOCAL_MACHINE`, `HKCU`, `HKEY_CURRENT_USER`). Rueckgabe `REG_OK` oder `REG_E_*`.
Kernel-intern dieselben Funktionen aus `registry.h`.

## Ehrliche Grenzen
- Die Registrierung ist eine zusaetzliche Ablage: die bestehenden Programme lesen weiter ihre Dateien; nur die gespiegelten Einstellungen sind ueber den Editor zugleich die echten Einstellungen. Eigene Werte unter anderen Schluesseln beeinflussen das System nicht.
- Kein Zugriffs-Rechtesystem je Schluessel (wie ACLs), kein Beobachten von Aenderungen (RegNotify), keine Laden/Entladen fremder Hives, keine UTF-16-Dateien.
- Suche: Teilzeichenfolge ohne Gross/Klein, durchsucht Schluesselnamen, Wertnamen und Zeichenfolgen; bei sehr grossen Baeumen bricht sie nach ca. 60000 Schluesseln ab.
