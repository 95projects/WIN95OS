# Creating an update package / Update-Paket erstellen

An update package contains only the files that changed between two states. It is
created on the build PC (WSL/Linux, python3).

Ein Update-Paket enthält nur die Dateien, die sich zwischen zwei Ständen geändert
haben. Es entsteht auf dem Bau-PC (WSL/Linux, python3).

## Folder convention / Ordner-Vereinbarung

```
~/win95os        <- current state (freshly built, with build/) / aktueller Stand (frisch gebaut, build/ darin)
~/win95os-alt    <- the state that is already installed (with its build/) / der Stand, der schon installiert ist (mit seinem build/)
```

After a release, rename the finished folder `win95os` to `win95os-alt` (delete the old
`win95os-alt` first), unpack the next tarball as `win95os` again and build.

Nach einem Release benennst du den fertigen Ordner `win95os` in `win95os-alt` um (den
alten `win95os-alt` vorher löschen), entpackst den nächsten Tarball wieder als
`win95os` und baust.

## Once: signing key / Einmalig: Signierschlüssel

```
sh signing/schluessel_erzeugen.sh
```

Creates `~/.win95os-signatur/` (`win95os_signing.key` is secret, the `.crt` goes into
the kernel at build time, the `.cer` only for Secure Boot). Back up the folder, never
pass it on. Then rebuild once and install the first signed update by hand – from then
on the kernel checks online updates against your key. Without a key no `UPDATE.SIG` is
created; Win95OS then says before installing that the update is not signed.

Legt `~/.win95os-signatur/` an (`win95os_signing.key` geheim, `.crt` kommt beim Bauen
in den Kernel, `.cer` nur für Secure Boot). Ordner sichern, nie weitergeben. Danach
einmal neu bauen und das erste signierte Update von Hand einspielen – ab dann prüft der
Kernel Online-Updates gegen deinen Schlüssel. Ohne Schlüssel entsteht keine
`UPDATE.SIG`; Win95OS sagt dann vor dem Einspielen, dass das Update nicht signiert ist.

## Building the package / Paket bauen

```
cd ~/win95os
make clean && make
python3 tools/erstelle_update.py
```

Without arguments the tool takes `./build` as new and `../win95os-alt/build` as old
(the name of the sibling folder is `<project name>-alt`). Otherwise: `--alt <folder>`
and `--neu <folder>` (project or build/ folder), `--linux <folder with LINUX.000 …>`,
`--ausgabe <folder>` (default `update/`). If old and new are the same folder, it stops.

Ohne Angaben nimmt das Werkzeug `./build` als neu und `../win95os-alt/build` als alt
(der Name des Geschwisterordners ist `<Projektname>-alt`). Anders: `--alt <Ordner>` und
`--neu <Ordner>` (Projekt- oder build/-Ordner), `--linux <Ordner mit LINUX.000 …>`,
`--ausgabe <Ordner>` (Standard `update/`). Sind alt und neu derselbe Ordner, bricht es
ab.

Result in `update/`: `UPDATE.DAT`, `UPDATE.SIG`, the changed files (large ones as
`.TEIL0000` …).

Ergebnis in `update/`: `UPDATE.DAT`, `UPDATE.SIG`, die geänderten Dateien (große als
`.TEIL0000` …).

## Delivering / Ausliefern

- For testing: `cd update && python3 -m http.server 8000`
- Raspberry Pi: copy the folder to `/var/www/html/update/` (nginx); address in Win95OS:
  Control Panel → Updates → "Network (HTTP/HTTPS server)" → **Change address...**, e.g.
  `http://192.168.1.20/update`.
- Then: **Open update program** → View → Check for updates → tick → View → Apply
  ticked.

- Testweise: `cd update && python3 -m http.server 8000`
- Raspberry Pi: Ordner nach `/var/www/html/update/` kopieren (nginx); Adresse in
  Win95OS: Systemsteuerung → Updates → „Netzwerk (HTTP/HTTPS-Server)“ → **Adresse
  ändern...**, z. B. `http://192.168.1.20/update`.
- Dann: **Update-Programm öffnen** → Ansicht → Nach Updates suchen → Haken setzen →
  Ansicht → Angehakte einspielen.

More about the server / Mehr zum Server: [UPDATE_SERVER.md](UPDATE_SERVER.md).

## Manual update folder (for copying) / Manueller Update-Ordner (zum Kopieren)

For copying by hand onto the target drive (not for the update function in the Control
Panel):

Für das Kopieren von Hand auf das Ziellaufwerk (nicht für die Update-Funktion in der
Systemsteuerung):

```
make update-ordner      # creates / legt an: build/update/
make update-zip         # packs it into / packt daraus: build/win95os-update.zip (needs / braucht zip)
```

Layout (root = target drive, e.g. `W:\`): `KERNEL.BIN`, `KERNEL.SUM`,
`EFI\WIN95OS\BOOTX64.EFI/.SUM`, `EFI\WIN95OS\BOOTMGR.EFI/.SUM` (installed system;
`EFI\BOOT\` is only the fallback there and stays untouched, because Windows puts its
own there. For a live medium: `make update-zip UPDATE_LIVE=1` puts them into
`EFI\BOOT\`), `Programme\*.ELF`, `Pakete\*.PKG` and, if `linux/LINUX.0xx` exists,
`LINUX.0xx` (256 MB each). The `.SUM` files are included because nothing rewrites them
after copying. Copy e.g. with `Copy-Item .\* W:\ -Recurse -Force`. Without the Linux
parts the archive is small; with them it is over 1 GB.

Aufbau (Wurzel = Ziellaufwerk, z. B. `W:\`): `KERNEL.BIN`, `KERNEL.SUM`,
`EFI\WIN95OS\BOOTX64.EFI/.SUM`, `EFI\WIN95OS\BOOTMGR.EFI/.SUM` (installiertes System;
`EFI\BOOT\` ist dort nur der Rückfall und bleibt unberührt, weil Windows dort seinen
eigenen ablegt. Für ein Live-Medium: `make update-zip UPDATE_LIVE=1` legt sie nach
`EFI\BOOT\`), `Programme\*.ELF`, `Pakete\*.PKG` und, falls `linux/LINUX.0xx` vorhanden
ist, `LINUX.0xx` (je 256 MB). Die `.SUM`-Dateien sind dabei, weil nichts sie nach dem
Kopieren neu schreibt. Kopieren z. B. mit `Copy-Item .\* W:\ -Recurse -Force`. Ohne
Linux-Teile ist das Archiv klein; mit ihnen über 1 GB.
