# Update-Paket erstellen (Kurzfassung)

Ein Update-Paket enthaelt nur die Dateien, die sich zwischen zwei Staenden geaendert haben. Es entsteht auf dem Bau-PC (WSL/Linux, python3).

## Ordner-Vereinbarung
    ~/win95os        <- aktueller Stand (frisch gebaut, build/ darin)
    ~/win95os-alt    <- der Stand, der schon installiert ist (mit seinem build/)

Nach einem Release benennst du den fertigen Ordner `win95os` in `win95os-alt` um (den alten `win95os-alt` vorher loeschen), entpackst den naechsten Tarball wieder als `win95os` und baust.

## Einmalig: Signierschluessel
    sh signing/schluessel_erzeugen.sh
Legt `~/.win95os-signatur/` an (`win95os_signing.key` geheim, `.crt` kommt beim Bauen in den Kernel, `.cer` nur fuer Secure Boot). Ordner sichern, nie weitergeben. Danach einmal neu bauen und das erste signierte Update von Hand einspielen - ab dann prueft der Kernel Online-Updates gegen deinen Schluessel. Ohne Schluessel entsteht keine `UPDATE.SIG`; Win95OS sagt dann vor dem Einspielen, dass das Update nicht signiert ist.

## Paket bauen
    cd ~/win95os
    make clean && make
    python3 tools/erstelle_update.py

Ohne Angaben nimmt das Werkzeug `./build` als neu und `../win95os-alt/build` als alt (der Name des Geschwisterordners ist `<Projektname>-alt`). Anders: `--alt <Ordner>` und `--neu <Ordner>` (Projekt- oder build/-Ordner), `--linux <Ordner mit LINUX.000 ...>`, `--ausgabe <Ordner>` (Standard `update/`). Sind alt und neu derselbe Ordner, bricht es ab.

Ergebnis in `update/`: `UPDATE.DAT`, `UPDATE.SIG`, die geaenderten Dateien (grosse als `.TEIL0000` ...).

## Ausliefern
- Testweise: `cd update && python3 -m http.server 8000`
- Raspberry Pi: Ordner nach `/var/www/html/update/` kopieren (nginx), Adresse in Win95OS: Systemsteuerung > Updates > Netzwerk (HTTP-Server), z. B. `http://192.168.1.20/update`.
- Dann: Update-Programm oeffnen > Ansicht > Nach Updates suchen > Haken setzen > Angehakte einspielen.

Mehr zum Server: `UPDATE_SERVER.md`.
