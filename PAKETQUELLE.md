# Package source for 95get / Paketquelle für 95get

A package source is a folder with programs and a signed catalog. Win95OS reads it in
the Command Prompt (`95get`) or with a window in Control Panel → Software →
**Package source...**. The folder can be on a USB stick, on a web server or on GitHub.

Eine Paketquelle ist ein Ordner mit Programmen und einem signierten Katalog. Win95OS
liest ihn über die Eingabeaufforderung (`95get`) oder mit Fenster über Systemsteuerung →
Software → **Paketquelle...**. Der Ordner kann auf einem USB-Stick liegen, auf einem
Webserver oder bei GitHub.

## Layout / Aufbau

```
KATALOG.DAT          all programs: path, size, CRC32, date / alle Programme: Pfad, Größe, CRC32, Stand
                     (format like MANIFEST.DAT / Format wie MANIFEST.DAT, kernel/manifest.h)
KATALOG.SIG          SHA-256 of every file + signature / SHA-256 jeder Datei + Signatur
                     (format / Format: kernel/update_signatur.h)
INHALT.TXT           the same list to read (name, version, publisher, permissions, SHA-256);
                     not used by Win95OS / dieselbe Liste zum Lesen; Win95OS benutzt sie nicht
Pakete/<NAME>.PKG    installable packages / installierbare Pakete
Programme/<NAME>.ELF portable programs / portable Programme
```

## Building / Bauen

Put the packages (for example from the `programm-sdk`) and the portable `.ELF` files
into an input folder, then:

Die Pakete (zum Beispiel aus dem `programm-sdk`) und die portablen `.ELF` kommen in einen
Eingangsordner, dann:

```
python3 tools/erstelle_paketquelle.py --eingang meine-programme --ausgabe paketquelle
```

- Every file is checked first: package header, CRC32 and SHA-256 of the package, or
  whether it is an x86-64 ELF. If something is broken, the tool stops with a message.
- File names may only contain A–Z, 0–9, `_` and `-`, at most 39 characters. Each file
  may be at most 40 MB; 256 programs fit in total.
- **Signature:** with the signing key (default `~/.win95os-signatur/win95os_signing.key`,
  otherwise `--schluessel`), `KATALOG.SIG` is created. Win95OS checks it against the
  certificate built in when the system was built. It is the same key as for updates.
  Without a key there is no `KATALOG.SIG`; Win95OS then only loads after explicit
  consent (`95get install NAME unsigniert` or the tick box "Also load without a valid
  signature").
- **Date:** building into the same output folder several times works. Unchanged files
  keep their date, changed and new ones get the modification time of the input file.
  Win95OS shows this as a date and uses it to detect "newer version", so an old file is
  not offered as newer. Copy with `cp -p`; a plain `cp` sets the time to now. Whatever is no longer in the input folder
  is removed from the source.

- Jede Datei wird vorher geprüft: Paketkopf, CRC32 und SHA-256 des Pakets bzw. ob es eine
  x86-64-ELF ist. Ist etwas kaputt, bricht das Werkzeug mit einer Meldung ab.
- Dateinamen dürfen nur A–Z, 0–9, `_` und `-` enthalten, höchstens 39 Zeichen. Jede Datei
  darf höchstens 40 MB groß sein, insgesamt passen 256 Programme hinein.
- **Signatur:** Mit dem Signierschlüssel (Standard `~/.win95os-signatur/win95os_signing.key`,
  anders mit `--schluessel`) entsteht `KATALOG.SIG`. Win95OS prüft sie gegen das Zertifikat,
  das beim Bauen des Systems eingebaut wurde. Es ist derselbe Schlüssel wie für Updates.
  Ohne Schlüssel gibt es keine `KATALOG.SIG`. Win95OS lädt dann nur, wenn man ausdrücklich
  zustimmt (`95get install NAME unsigniert` bzw. das Häkchen „Auch ohne gültige Signatur
  laden“).
- **Stand:** Mehrmals in denselben Ausgangsordner bauen geht. Unveränderte Dateien behalten
  ihren Stand, geänderte und neue bekommen die Änderungszeit der Datei im Eingang. Win95OS zeigt
  das als Datum und erkennt daran „neuere Fassung“; eine alte Datei wird so nicht als neuer
  angeboten. Zum Kopieren `cp -p` nehmen, ein einfaches `cp` setzt die Zeit auf jetzt. Was nicht mehr im Eingang liegt, wird aus der Quelle
  entfernt.

## Publishing / Veröffentlichen

The output folder is delivered unchanged. Any server for static files works, via
`http://` or `https://`.

Der Ausgangsordner wird unverändert ausgeliefert. Jeder Server für statische Dateien geht,
über `http://` oder `https://`.

**GitHub:** a repository of its own (the default source is `github.com/95Projects/WIN95OS-Pakete`), with the contents
of the output folder directly in the root. The address for Win95OS is then:

**GitHub:** Ein eigenes Repository (zum Beispiel `WIN95OS-Pakete`), der Inhalt des
Ausgangsordners liegt direkt im Wurzelverzeichnis. Die Adresse für Win95OS ist dann:

```
https://raw.githubusercontent.com/<account>/<repository>/main
```

or with GitHub Pages `https://<account>.github.io/<repository>`. The address may be at
most 95 characters long. GitHub does not accept single files over 100 MB; that is no
problem here, because the limit per file is 40 MB anyway.

oder mit GitHub Pages `https://<konto>.github.io/<repository>`. Die Adresse darf höchstens
95 Zeichen lang sein. Einzelne Dateien über 100 MB nimmt GitHub nicht an. Das ist hier kein
Problem, weil die Grenze pro Datei ohnehin bei 40 MB liegt.

A GitHub release does not fit: release files have no subfolders, but the source needs
`Pakete/` and `Programme/`.

Ein GitHub-Release passt nicht: Release-Dateien liegen ohne Unterordner, die Quelle braucht
aber `Pakete/` und `Programme/`.

## Setting it in Win95OS / In Win95OS einstellen

- With a window: Control Panel → Software → **Package source...** → enter an address or
  folder → **Apply**. An empty field switches back to the update source.
- In the Command Prompt: `95get quelle https://…`, back with `95get quelle update`.

- Mit Fenster: Systemsteuerung → Software → **Paketquelle...** → Adresse oder Ordner
  eintragen → **Übernehmen**. Ein leeres Feld stellt wieder die Update-Quelle ein.
- In der Eingabeaufforderung: `95get quelle https://…`, zurück mit `95get quelle update`.

The window then lists all programs with date, size and state (`-`, installed, present,
newer version). **Install** downloads the file and checks size, CRC32 and (if signed)
SHA-256. For packages, the existing installer then opens with permissions, "for whom"
and version comparison; the user decides there. Portable programs go to
`C:\Programme`. **Remove** opens the "Remove program" window for packages (keep or
delete the data).

Danach zeigt das Fenster alle Programme mit Stand, Größe und Zustand (`-`, installiert,
vorhanden, neuere Fassung). **Installieren** lädt die Datei und prüft Größe, CRC32 und
(wenn signiert) SHA-256. Bei Paketen öffnet sich danach der vorhandene Installer mit Rechten,
„für wen“ und Versionsvergleich, dort entscheidet der Nutzer. Portable Programme kommen nach
`C:\Programme`. **Entfernen** öffnet bei Paketen das Fenster „Programm entfernen“ (Daten
behalten oder löschen).

## Several sources, one key per source / Mehrere Quellen, je Quelle ein eigener Schlüssel

Since December 2026 95get knows a **list of sources**, and each source has its own key.
Nobody needs the Win95OS author to publish programs: whoever runs a source signs it with
their own key, and users add that source with that key.

Seit Dezember 2026 kennt 95get eine **Liste von Quellen**, und jede Quelle hat ihren
eigenen Schlüssel. Niemand braucht den Win95OS-Autor, um Programme zu veröffentlichen:
Wer eine Quelle betreibt, signiert sie mit dem eigenen Schlüssel, und Nutzer tragen die
Quelle mit diesem Schlüssel ein.

| Source / Quelle | Address / Adresse | Checked against / geprüft gegen |
|---|---|---|
| `95projects` (default / Standard) | `https://raw.githubusercontent.com/95Projects/WIN95OS-Pakete/main` (built in / fest eingebaut) | the certificate built into the system (the update key) / das im System eingebaute Zertifikat (Update-Schlüssel) |
| `eigene` / `update` | the old own setting (`95get quelle <adresse>`) or the update source / die bisherige eigene Einstellung bzw. die Update-Quelle | the built-in certificate / das eingebaute Zertifikat |
| your own entries / selbst eingetragene | any address or folder / beliebige Adresse oder Ordner | **the public key you gave when adding it** / **der öffentliche Schlüssel, den du beim Hinzufügen angegeben hast** |

**Add a source / Quelle hinzufügen:** command line `95get quelle hinzufuegen <name> <adresse|ordner> <schluessel.pem>`
or window (Control Panel → Software → Package source… → **Neu…**). The key file is the publisher's
**public** key in PEM form (`-----BEGIN PUBLIC KEY-----`, RSA, or a certificate). Win95OS shows its
fingerprint so that you can compare it with the one the publisher names. A source counts as confirmed
only if its `KATALOG.SIG` matches **its own** key, never the key of another source.

Befehlszeile `95get quelle hinzufuegen <name> <adresse|ordner> <schluessel.pem>` oder Fenster
(Systemsteuerung → Software → Paketquelle… → **Neu…**). Die Schlüsseldatei ist der **öffentliche**
Schlüssel des Herausgebers im PEM-Format (`-----BEGIN PUBLIC KEY-----`, RSA, oder ein Zertifikat).
Win95OS zeigt den Fingerabdruck, damit du ihn mit dem vergleichen kannst, den der Herausgeber nennt.
Eine Quelle gilt nur als bestätigt, wenn ihre `KATALOG.SIG` zu **ihrem eigenen** Schlüssel passt,
nie zum Schlüssel einer anderen Quelle.

**Publisher: make the key / Herausgeber: Schlüssel erzeugen**

```
openssl genrsa -out meine-quelle.key 2048
openssl rsa -in meine-quelle.key -pubout -out meine-quelle.pem      # this one goes to the users / die geben die Nutzer an
python3 tools/erstelle_paketquelle.py --eingang programme --ausgabe quelle --schluessel meine-quelle.key
```

Keep the `.key` file private. / Die `.key`-Datei bleibt geheim.

**Commands / Befehle**

```
95get quelle                          all sources with state and key fingerprint / alle Quellen mit Zustand und Fingerabdruck
95get quelle hinzufuegen NAME ADRESSE SCHLUESSEL.PEM
95get quelle entfernen NAME           only own entries / nur selbst eingetragene
95get quelle aus NAME | an NAME       switch off / on (also the default source) / aus- bzw. einschalten (auch die Standardquelle)
95get suche [QUELLE:][text]           searches all switched-on sources / durchsucht alle eingeschalteten Quellen
95get install QUELLE:name             when the name exists in several sources / wenn der Name in mehreren Quellen vorkommt
95get fenster                          opens the window / öffnet das Fenster
```

Storage / Ablage: `C:\WIN95OS\SYSTEM\QUELLEN.CFG` (lines `quelle|NAME|ADRESSE` and `aus|NAME`),
public keys in `C:\WIN95OS\SYSTEM\QUELLEN\NAME.PEM`. Names: 1–16 characters A–Z, 0–9, `_`, `-`; up to 10 sources.

## Limits / Grenzen

- **Same file name in two sources:** the system manifest remembers a file by its path
  (`Programme\NAME.ELF`), not by source. Installing the same name from a second source replaces the
  file; state and "newer version" then refer to whichever file is installed. Use different names.
  / **Gleicher Dateiname in zwei Quellen:** das System-Manifest merkt sich Dateien nach Pfad, nicht nach
  Quelle. Dasselbe von einer zweiten Quelle zu installieren ersetzt die Datei; Zustand und „neuere Fassung“
  beziehen sich dann auf die installierte Datei. Verschiedene Namen verwenden.
- A key proves who published a source, not that its programs are harmless. / Ein Schlüssel zeigt, wer
  eine Quelle herausgibt, nicht dass ihre Programme harmlos sind.
- The fingerprint of a source key is the first 8 bytes of the SHA-256 of its public key (DER); the one
  of the built-in certificate is that of the certificate. They are comparable only among themselves.
  / Der Fingerabdruck eines Quellen-Schlüssels sind die ersten 8 Byte der SHA-256 seines öffentlichen
  Schlüssels (DER); beim eingebauten Zertifikat die des Zertifikats. Vergleichbar nur untereinander.
- Only RSA keys (PKCS#1 v1.5, SHA-256) are accepted. / Nur RSA-Schlüssel (PKCS#1 v1.5, SHA-256).

- Win95OS shows the name, description and permissions of a package only in the
  installer, i.e. after downloading. Before that only file name, date and size are
  shown. `INHALT.TXT` is meant for reading in a browser.
- Downloading from the network holds the user interface for as long as it takes.
- The signature confirms the origin of the source (whoever has the key), not that a
  program is harmless. What a package may do is governed by the permissions (see
  `PAKETE_STATUS.md`).

- Name, Beschreibung und Rechte eines Pakets zeigt Win95OS erst im Installer, also nach dem
  Laden. Vorher stehen nur Dateiname, Stand und Größe da. `INHALT.TXT` ist zum Lesen im Browser
  gedacht.
- Laden aus dem Netz hält die Oberfläche an, solange es dauert.
- Die Signatur bestätigt die Herkunft der Quelle (wer den Schlüssel hat), nicht, dass ein
  Programm harmlos ist. Was ein Paket darf, regeln die Rechte (siehe `PAKETE_STATUS.md`).
