# Building Win95OS / Win95OS bauen

The build runs on Debian or Ubuntu – natively on Linux or on
Windows inside WSL. Other distributions need the equivalent packages.

Gebaut wird unter Debian oder Ubuntu – direkt unter Linux oder
unter Windows in WSL. Andere Distributionen brauchen die
entsprechenden Pakete.

## 1. Windows only: set up WSL / Nur Windows: WSL einrichten

Linux users skip this step. / Unter Linux entfällt dieser Schritt.

In PowerShell as administrator / In PowerShell als Administrator:

```
wsl --install -d Debian
```

Restart Windows afterwards. On first start, "Debian" asks for a
user name and password. If it does not start, virtualization
(VT-x or SVM) must be enabled in the BIOS/UEFI.

Danach Windows neu starten. Beim ersten Start fragt „Debian“ nach
Benutzername und Passwort. Startet es nicht, muss im BIOS/UEFI die
Virtualisierung (VT-x bzw. SVM) eingeschaltet sein.

All following commands run in the Debian window.
Alle folgenden Befehle laufen im Debian-Fenster.

## 2. Install build tools / Bauwerkzeuge installieren

```
sudo apt update
sudo apt install -y build-essential nasm mtools dosfstools fdisk sbsigntool xorriso python3 git zip
```

`gnu-efi` is not needed; the project ships its own fixed copy in
`tools/gnu-efi`. For `make run` in the emulator, also install
`qemu-system-x86` and `ovmf`.

`gnu-efi` ist nicht nötig, das Projekt bringt eine feste Kopie
unter `tools/gnu-efi` mit. Für `make run` im Emulator zusätzlich
`qemu-system-x86` und `ovmf` installieren.

## 3. Get the source / Quellcode holen

```
cd ~
git clone https://github.com/95projects/WIN95OS.git
cd WIN95OS
```

On Windows, build in the Debian home folder (`~`), not under
`/mnt/c` – it is much faster.

Unter Windows im Debian-Home (`~`) bauen, nicht unter `/mnt/c` –
das ist deutlich schneller.

## 4. Optional: own signing key / Optional: eigener Signaturschlüssel

Without a key, `make` builds without a certificate and its updates
count as "not signed". To sign your builds, create a key once:

Ohne Schlüssel baut `make` ohne Zertifikat, und die Updates gelten
als „nicht signiert“. Für signierte Builds einmalig einen
Schlüssel erzeugen:

```
sh signing/schluessel_erzeugen.sh
```

Every run creates a new, random key pair. Keep a copy of the
private key somewhere safe: an installed Win95OS only recognizes
updates signed with the key it was built with.

Jeder Aufruf erzeugt ein neues, zufälliges Schlüsselpaar. Eine
Kopie des privaten Schlüssels gehört an einen sicheren Ort: Ein
installiertes Win95OS erkennt nur Updates, die mit dem Schlüssel
signiert sind, mit dem es gebaut wurde.

## 5. Build / Bauen

```
make clean && make
```

The image is then at `build/win95os.img`.
Das Image liegt danach unter `build/win95os.img`.

The Linux runtime (`LINUX.000` … `LINUX.005`, 6 × 256 MB) is not
part of this repository. Without it, `make` builds the small image
(about 64 MB) without Linux support. To include it, download the
`LINUX.00*.xz` files from the latest release, unpack them and put
them into `linux/`, then run `make` again – the image then grows
to about 2 GB:

```
xz -d LINUX.00*.xz
mv LINUX.00? linux/
make
```

Die Linux-Laufzeit (`LINUX.000` … `LINUX.005`, 6 × 256 MB) ist nicht
Teil dieses Repositorys. Ohne sie baut `make` das kleine Image (etwa
64 MB) ohne Linux-Teil. Wer sie dabeihaben will, lädt die
`LINUX.00*.xz`-Dateien aus dem neuesten Release, entpackt sie (siehe
Befehle oben), legt sie nach `linux/` und ruft `make` erneut auf –
das Image wird dann etwa 2 GB groß.

On Windows, copy it to the desktop / Unter Windows auf den Desktop kopieren:

```
cp build/win95os.img /mnt/c/Users/<WINDOWS-USER>/Desktop/
```

## 6. Write to USB stick / Auf USB-Stick schreiben

Windows: Rufus or balenaEtcher.

Linux (`/dev/sdX` = the stick – check with `lsblk`; the wrong
device will be overwritten completely):

Linux (`/dev/sdX` = der Stick – mit `lsblk` prüfen; ein falsches
Gerät wird vollständig überschrieben):

```
sudo dd if=build/win95os.img of=/dev/sdX bs=4M status=progress conv=fsync
```

## 7. Update an existing installation / Bestehende Installation aktualisieren

`make update-zip` sorts the build into the layout of the Win95OS drive
and packs it as `build/win95os-update.zip` (kernel, boot files in
`EFI/BOOT/`, `Programme/`, `Pakete/`, and the Linux parts if they are
in `linux/`). The package is meant for copying by hand; the online
update function in the Control Panel uses a different format
(`tools/erstelle_update.py`, see `UPDATE_ERSTELLEN.md`).

`make update-zip` sortiert den Build in den Aufbau des
Win95OS-Laufwerks und packt ihn als `build/win95os-update.zip`
(Kernel, Bootdateien in `EFI/BOOT/`, `Programme/`, `Pakete/` und die
Linux-Teile, falls sie in `linux/` liegen). Das Paket ist zum
Kopieren von Hand gedacht; die Online-Update-Funktion in der
Systemsteuerung nutzt ein anderes Format (`tools/erstelle_update.py`,
siehe `UPDATE_ERSTELLEN.md`).

```
make update-zip
```

Unpack the ZIP and copy its contents onto the Win95OS drive (volume
label `W95`). Boot files are replaced too – if writing fails, the
system may not start afterwards.

ZIP entpacken und den Inhalt auf das Win95OS-Laufwerk (Bezeichnung
`W95`) kopieren. Dabei werden auch die Bootdateien ersetzt – misslingt
das Schreiben, startet das System danach eventuell nicht mehr.

Windows (PowerShell, in the unpacked folder / im entpackten Ordner;
`W:` = drive letter of the W95 drive / Laufwerksbuchstabe):

```
Copy-Item .\* W:\ -Recurse -Force
```

Linux (mount point may differ / Einhängepunkt kann abweichen):

```
cp -r ./* /media/$USER/W95/
```

There is no guarantee that an update installs or runs on every
system. A backup beforehand avoids data loss.

Es gibt keine Garantie, dass ein Update auf jedem System
installiert wird oder läuft. Eine Sicherung vorher verhindert
Datenverlust.
