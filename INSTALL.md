# Installing Win95OS / Win95OS installieren

Each section is in English first, then in German. / Jeder Abschnitt
steht zuerst auf Englisch, dann auf Deutsch.

Win95OS is a hobby project and comes without any guarantee.
Installing can delete partitions. A backup of important files
beforehand avoids data loss.

Win95OS ist ein Hobbyprojekt und kommt ohne jede Garantie.
Die Installation kann Partitionen löschen. Eine Sicherung wichtiger
Dateien vorher verhindert Datenverlust.

---

## 1. Before you start / Vorbereitung

**Requirements / Voraussetzungen**

- x86-64 PC with UEFI (no legacy BIOS)
- USB stick (at least 4 GB)
- the image `win95os.img.xz` from the latest release

- x86-64-PC mit UEFI (kein altes BIOS)
- USB-Stick (mindestens 4 GB)
- das Image `win95os.img.xz` aus dem neuesten Release

**Write the USB stick / USB-Stick schreiben**

Windows: Rufus or balenaEtcher – select `win95os.img.xz` directly,
no need to unpack it. Linux:

Windows: Rufus oder balenaEtcher – `win95os.img.xz` direkt auswählen,
vorher nicht entpacken. Linux:

```
xz -dc win95os.img.xz | sudo dd of=/dev/sdX bs=4M status=progress conv=fsync
```

`/dev/sdX` is the USB stick – check with `lsblk`. The wrong device
will be overwritten completely.

`/dev/sdX` ist der USB-Stick – mit `lsblk` prüfen. Ein falsches Gerät
wird vollständig überschrieben.

**Secure Boot**

Release images are signed with the Win95OS certificate. There are
two ways:

- **Enroll the certificate:** download `win95os_signing.cer` from the
  release and add it once to the firmware's Secure Boot database
  ("db"), usually under "Secure Boot" → "Key Management". Secure Boot
  stays on. Note: this has so far only been tested in QEMU, not on
  real firmware.
- **Disable Secure Boot** in the firmware settings.

Without one of the two, the firmware refuses to start Win95OS.

Release-Images sind mit dem Win95OS-Zertifikat signiert. Es gibt zwei
Wege:

- **Zertifikat eintragen:** `win95os_signing.cer` aus dem Release
  herunterladen und einmalig in die Secure-Boot-Datenbank („db“) der
  Firmware eintragen, meist unter „Secure Boot“ → „Key Management“.
  Secure Boot bleibt an. Hinweis: Das ist bisher nur in QEMU
  getestet, nicht auf echter Firmware.
- **Secure Boot abschalten** in den Firmware-Einstellungen.

Ohne einen der beiden Wege verweigert die Firmware den Start.

**Boot from the stick / Vom Stick starten**

Plug in the stick, restart and open the firmware boot menu – the key
depends on the manufacturer, often F8, F11, F12 or Esc. Choose the
USB stick (the UEFI entry).

Stick einstecken, neu starten und das Bootmenü der Firmware öffnen –
die Taste hängt vom Hersteller ab, oft F8, F11, F12 oder Esc. Den
USB-Stick wählen (den UEFI-Eintrag).

---

## 2. Try without installing / Ausprobieren ohne Installation

Win95OS starts as a live system and shows three buttons: **Install**,
**Try the live system** and **Recovery**. The live system writes on its
own only to the USB stick (settings, accounts). Internal disks are not
mounted automatically; they are only touched when you do so yourself,
e.g. via Control Panel → Disks.

Win95OS startet als Live-System und zeigt drei Knöpfe: **Install**,
**Try the live system** und **Recovery**. Das Live-System schreibt von
sich aus nur auf den USB-Stick (Einstellungen, Konten). Interne Platten
werden nicht automatisch eingehängt; sie werden nur angefasst, wenn du
das selbst tust, etwa über Systemsteuerung → Festplatten.

---

## 3. The installer / Der Installer

The installer is a wizard with Back and Next buttons:
Welcome → Disk → Partitions (optional) → Type → Size → Method →
Summary → Installation → Done.

Der Installer ist ein Assistent mit Zurück- und Weiter-Knöpfen:
Willkommen → Datenträger → Partitionen (optional) → Art → Größe →
Methode → Zusammenfassung → Installation → Fertig.

1. **Disk / Datenträger** – The first disk that is not the USB stick is
   **preselected**. With several disks, check that it is the right one.
   The USB stick cannot be selected. Nothing is written yet.
   Die erste Platte, die nicht der USB-Stick ist, ist **vorgewählt**.
   Bei mehreren Platten prüfen, ob es die richtige ist. Der USB-Stick
   ist nicht wählbar. Bis hierhin wird nichts geschrieben.
2. **Partitions (optional) / Partitionen (optional)** – "Next" goes on
   without any change. The window says so at the top: *"Changes are
   written to the disk immediately."* Deleting or creating a partition
   here is **written to the disk at once**; Back or Cancel do not undo
   it. Deleting asks first (*"Delete the selected partition? All data
   on it will be lost."* → "Yes, delete" / "Cancel"); creating only
   uses free space and does not format. A disk without GPT can get a
   new, empty GPT (asks first; old MBR partitions are then lost).
   „Weiter“ geht ohne jede Änderung. Das Fenster sagt es oben selbst:
   *„Änderungen werden sofort auf den Datenträger geschrieben.“*
   Löschen oder Anlegen einer Partition wird hier **sofort auf die
   Platte geschrieben**; Zurück oder Abbrechen machen es nicht
   rückgängig. Löschen fragt vorher nach (Frage, ob die gewählte
   Partition gelöscht werden soll und alle Daten darauf verloren
   gehen → „Ja, löschen“ / „Abbrechen“); Anlegen nutzt nur freien
   Platz und formatiert nicht. Eine Platte ohne GPT kann eine neue,
   leere GPT bekommen (fragt vorher; alte MBR-Partitionen sind danach
   verloren).
3. **Type / Art** – nothing is written yet:
   - **Whole disk:** new partition table, all old partitions are gone,
     the new partition(s) are formatted. After "Next" the installer
     asks once more and shows the disk's name and size (e.g.
     "ahci1 (3.0 GB)"). "Cancel" goes back to the choice; confirming
     only goes on to the next step – still nothing is written.
   - **Free space:** uses the largest free area, nothing is shrunk;
     existing partitions (e.g. Windows and its EFI partition) stay
     untouched.
   Hier wird noch nichts geschrieben:
   - **Ganze Platte:** neue Partitionstabelle, alle alten Partitionen
     sind weg, die neue(n) Partition(en) werden formatiert. Nach
     „Weiter“ fragt der Installer noch einmal nach: *„Wirklich die
     ganze Platte löschen?“*, mit Name und Größe der Platte (z. B.
     „ahci1 (3.0 GB)“). „Abbrechen“ führt zurück zur Auswahl; „Ja,
     löschen“ geht nur zum nächsten Schritt – geschrieben wird auch
     dann noch nichts.
   - **Freier Platz:** nutzt den größten freien Bereich, nichts wird
     verkleinert; vorhandene Partitionen (z. B. Windows und seine
     EFI-Partition) bleiben unverändert.
4. **Size / Größe** – for "free space": size in MB. The real minimum
   is not a fixed number: the installer adds up the files on the
   USB stick (including the Linux parts `LINUX.0xx`) plus a reserve.
   Without Linux parts that is about 150 MB, with the release image
   about 1750 MB (v0.3.0). The step shows the exact number; versions
   up to v0.2.1 still show "min. 64". If the size is too small, the
   installer says how much is needed and does not go on – nothing is
   written yet.
   Bei „freier Platz“: Größe in MB. Das echte Minimum ist keine feste
   Zahl: Der Installer zählt die Dateien auf dem USB-Stick zusammen
   (auch die Linux-Teile `LINUX.0xx`) und rechnet eine Reserve dazu.
   Ohne Linux-Teile sind das etwa 150 MB, mit dem Release-Image etwa
   1750 MB (v0.3.0). Der Schritt zeigt die genaue Zahl an; Versionen
   bis v0.2.1 zeigen noch „min. 64“. Ist die Größe zu klein, nennt der
   Installer den Bedarf und geht nicht weiter – geschrieben ist bis
   dahin noch nichts.
5. **Method / Methode** – one FAT32 partition for everything, or a small
   EFI partition `W95EFI` plus exFAT (no 4 GB file size limit).
   Eine FAT32-Partition für alles, oder eine kleine EFI-Partition
   `W95EFI` plus exFAT (ohne 4-GB-Dateigrenze).
6. **Summary / Zusammenfassung** – shows target disk and changes.
   **"Install now" starts writing, without a second question.**
   Zeigt Zielplatte und Änderungen. **„Jetzt installieren“ beginnt
   sofort zu schreiben, ohne weitere Rückfrage.**
7. **Installation** – cannot be cancelled ("Please wait – do not switch
   off"). The window shows the file being copied and the progress in
   percent. If fewer files or bytes were copied than counted, the
   installer reports an error instead of success. If something fails,
   the partition may already be changed and formatted; a new attempt
   overwrites the copied files.
   Lässt sich nicht abbrechen („Bitte warten – nicht ausschalten“).
   Das Fenster zeigt die gerade kopierte Datei und den Fortschritt in
   Prozent. Wurden weniger Dateien oder Bytes kopiert als gezählt,
   meldet der Installer einen Fehler statt Erfolg.
   Schlägt etwas fehl, kann die Partition schon geändert und formatiert
   sein; ein neuer Versuch überschreibt die kopierten Dateien.

Note: formatting does not securely erase old data – it is only no longer
reachable.
Hinweis: Formatieren löscht alte Daten nicht sicher – sie sind nur
nicht mehr erreichbar.

---

## 4. Win95OS as the only system / Win95OS als einziges System

Choose the disk and **"whole disk"**. Everything on that disk is
deleted. Check the size and partitions in step 1 twice, so the
right disk is chosen.

Platte wählen und **„ganze Platte“**. Alles auf dieser Platte wird
gelöscht. Größe und Partitionen in Schritt 1 lieber zweimal prüfen,
damit es die richtige Platte ist.

---

## 5. Dual boot with Windows / Dual Boot mit Windows

Win95OS does **not** shrink existing partitions. Free space is
created in Windows first.

Win95OS verkleinert **keine** vorhandenen Partitionen. Der freie
Platz wird vorher unter Windows geschaffen.

**In Windows / Unter Windows**

1. **BitLocker:** if the Windows drive is encrypted, suspend BitLocker
   or have the recovery key ready. Changes to the boot setup can make
   Windows ask for it.
2. **Fast Startup off:** Control Panel → Power Options → "Choose what
   the power buttons do" → uncheck "Turn on fast startup". Otherwise
   Windows leaves its drives in a half-closed state.
3. **Make space:** Disk Management (`diskmgmt.msc`) → right-click the
   Windows partition → "Shrink Volume". The space appears as
   "Unallocated". With the release image Win95OS needs about
   1.8 GB (see step 4 of the installer); the Linux part can
   grow later.

1. **BitLocker:** Ist das Windows-Laufwerk verschlüsselt, BitLocker
   anhalten oder den Wiederherstellungsschlüssel bereithalten.
   Änderungen am Bootvorgang können dazu führen, dass Windows danach
   fragt.
2. **Schnellstart aus:** Systemsteuerung → Energieoptionen →
   „Auswählen, was beim Drücken von Netzschaltern geschehen soll“ →
   „Schnellstart aktivieren“ abwählen. Sonst hinterlässt Windows seine
   Laufwerke halb geschlossen.
3. **Platz schaffen:** Datenträgerverwaltung (`diskmgmt.msc`) →
   Rechtsklick auf die Windows-Partition → „Volume verkleinern“. Der
   Platz erscheint als „Nicht zugeordnet“. Mit dem Release-Image
   braucht Win95OS etwa 1,8 GB (siehe Schritt 4 im Installer);
   der Linux-Teil kann später wachsen.

**In the installer / Im Installer**

1. Choose the disk with the unallocated space.
2. Choose **"free space"** – existing partitions stay untouched.
3. Set the size and the partitioning method.
4. In the summary, make sure that **no Windows partition** is listed
   as deleted or changed. Then "Install now".

1. Die Platte mit dem freien Platz wählen.
2. **„Freier Platz“** wählen – vorhandene Partitionen bleiben
   unverändert.
3. Größe und Partitionierungsmethode festlegen.
4. In der Zusammenfassung prüfen, dass **keine Windows-Partition** als
   gelöscht oder geändert aufgeführt ist. Dann „Jetzt installieren“.

If there is no free space, the installer says so and points to the
Windows Disk Management or GParted. After making space, restart the
installer.

Ist kein freier Platz da, sagt der Installer das und verweist auf die
Windows-Datenträgerverwaltung oder GParted. Danach den Installer neu
starten.

**Starting Windows / Windows starten**

The Win95OS boot manager searches all drives for known boot loaders,
including the Windows Boot Manager, and offers them in its menu. This
has so far only been tested with a simulated boot loader, not with a
real Windows. If Windows does not appear, it can always be started
through the firmware boot menu (F8/F11/F12/Esc) or by changing the
boot order in the firmware settings.

Der Win95OS-Bootmanager sucht auf allen Laufwerken nach bekannten
Bootladern, auch nach dem Windows Boot Manager, und bietet sie in
seinem Menü an. Das ist bisher nur mit einem simulierten Bootlader
getestet, nicht mit einem echten Windows. Erscheint Windows nicht,
lässt es sich immer über das Bootmenü der Firmware (F8/F11/F12/Esc)
oder über die Bootreihenfolge in den Firmware-Einstellungen starten.

---

## 6. Try in QEMU / In QEMU ausprobieren

No risk for your PC. Unpack the image first (`xz -d win95os.img.xz`,
on Windows e.g. with 7-Zip).

Ganz ohne Risiko für den PC. Das Image vorher entpacken
(`xz -d win95os.img.xz`, unter Windows z. B. mit 7-Zip).

**Linux** (Debian/Ubuntu: `sudo apt install qemu-system-x86 ovmf`).
The OVMF file names differ between distributions – check with
`ls /usr/share/OVMF/` and adjust the paths.

**Linux** (Debian/Ubuntu: `sudo apt install qemu-system-x86 ovmf`).
Die Namen der OVMF-Dateien unterscheiden sich je nach Distribution –
mit `ls /usr/share/OVMF/` nachsehen und die Pfade anpassen.

```
cp /usr/share/OVMF/OVMF_VARS_4M.fd ./OVMF_VARS.fd
qemu-system-x86_64 \
  -drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd \
  -drive if=pflash,format=raw,file=OVMF_VARS.fd \
  -drive format=raw,file=win95os.img \
  -m 2048M -vga std -machine q35,i8042=on \
  -netdev user,id=net0 -device rtl8139,netdev=net0
```

**Windows** (QEMU from qemu.org, PowerShell). The UEFI firmware comes
with QEMU in its `share` folder:

**Windows** (QEMU von qemu.org, PowerShell). Die UEFI-Firmware liegt
bei QEMU im Ordner `share`:

```
& "C:\Program Files\qemu\qemu-system-x86_64.exe" `
  -drive if=pflash,format=raw,readonly=on,file="C:\Program Files\qemu\share\edk2-x86_64-code.fd" `
  -drive format=raw,file=win95os.img `
  -m 2048M -vga std -machine q35,i8042=on `
  -netdev user,id=net0 -device rtl8139,netdev=net0
```

---

## 7. Updating / Aktualisieren

Download `win95os-update.zip` from the release and unpack it. `W:`
below is the drive Win95OS is installed on – on your PC it may have a
different letter. Boot files are replaced too – if writing fails, the
system may not start afterwards. A backup beforehand avoids data loss.

`win95os-update.zip` aus dem Release herunterladen und entpacken. `W:`
steht unten für das Laufwerk, auf dem Win95OS installiert ist – bei dir
kann es einen anderen Buchstaben haben. Dabei werden auch die
Bootdateien ersetzt – misslingt das Schreiben, startet das System
danach eventuell nicht mehr. Eine Sicherung vorher verhindert
Datenverlust.

The package puts the boot files into `EFI\WIN95OS\` – that is where an
installed Win95OS starts from. The update program keeps the Win95OS
loader in `EFI\BOOT\` up to date by itself. If the boot manager is still
there (before v0.3.3), the search offers the exchange as a separate line;
after that, Win95OS is first in the boot order of the firmware. Boot
programs of other systems are not touched.

Das Paket legt die Bootdateien nach `EFI\WIN95OS\` – von dort startet
ein installiertes Win95OS. Den Win95OS-Loader in `EFI\BOOT\` hält das
Update-Programm selbst aktuell. Liegt dort noch der Bootmanager (vor
v0.3.3), bietet die Suche den Tausch als eigene Zeile an; danach steht
Win95OS in der Boot-Reihenfolge der Firmware an erster Stelle.
Startprogramme anderer Systeme bleiben unverändert.

A Win95OS that runs from a USB stick (live system) is updated by
writing the new image onto the stick.
Ein Win95OS, das vom USB-Stick läuft (Live-System), wird aktualisiert,
indem man das neue Image auf den Stick schreibt.

**One FAT32 partition / Eine FAT32-Partition**

Copy everything (PowerShell, in the unpacked folder):
Alles kopieren (PowerShell, im entpackten Ordner):

```
Copy-Item .\* W:\ -Recurse -Force
```

**EFI partition + exFAT / EFI-Partition + exFAT**

The boot files go to the Win95OS EFI partition, which has no drive
letter in Windows. Give it one first (PowerShell or Command Prompt
**as administrator**):

Die Bootdateien gehören auf die Win95OS-EFI-Partition, die unter
Windows keinen Laufwerksbuchstaben hat. Vorher einen vergeben
(PowerShell oder Eingabeaufforderung **als Administrator**):

1. `diskpart`, then / dann `list volume`
2. Find the small FAT32 volume of Win95OS – there may be two (one from
   Windows, one from Win95OS). Since v0.2 it is labelled `W95EFI`;
   older installations have no label.
   Das kleine FAT32-Volume von Win95OS suchen – es kann zwei geben
   (eins von Windows, eins von Win95OS). Seit v0.2 heißt es `W95EFI`;
   ältere Installationen haben keine Bezeichnung.
3. `select volume <number>`, `assign letter=S`, `exit`. Check / prüfen:
   `dir S:\EFI\WIN95OS` must list / muss zeigen: **BOOTMGR.EFI**. If not,
   it is the wrong volume – remove the letter (step 5) and try the
   other one. / Wenn nicht, ist es das falsche Volume – Buchstaben
   entfernen (Schritt 5) und das andere probieren.
   If Windows was installed after Win95OS, `EFI\Microsoft` is there
   too – leave it untouched. / Wurde Windows nach Win95OS installiert,
   liegt dort auch `EFI\Microsoft` – nicht anfassen.
4. Copy / Kopieren:
   ```
   Copy-Item .\EFI\* S:\EFI\ -Recurse -Force
   Copy-Item .\* W:\ -Recurse -Force -Exclude EFI
   ```
5. Remove the letter / Buchstaben entfernen:
   `diskpart` → `select volume <number>` → `remove letter=S` → `exit`

Selecting the wrong volume in diskpart can affect other systems
(e.g. Windows) – check size and contents first.
Ein falsch gewähltes Volume in diskpart kann andere Systeme
(z. B. Windows) betreffen – vorher Größe und Inhalt prüfen.

**Online update / Online-Update**

Since v0.3.1: Control Panel → Updates → **Open update program** → View →
Check for updates → tick → View → Apply ticked. The default source is
[WIN95OS-Updates](https://github.com/95projects/WIN95OS-Updates) on
GitHub; another address or a local folder can be set in the same place.
Win95OS searches only when you start it. A new Linux image is not
offered there, only in the release – the update program says so.
Older versions do not know this source and need `win95os-update.zip`
once (see above).

Seit v0.3.1: Systemsteuerung → Updates → **Update-Programm öffnen** →
Ansicht → Nach Updates suchen → Haken setzen → Ansicht → Angehakte
einspielen. Standardquelle ist
[WIN95OS-Updates](https://github.com/95projects/WIN95OS-Updates) auf
GitHub; eine andere Adresse oder ein lokaler Ordner lässt sich an
derselben Stelle einstellen. Win95OS sucht nur, wenn du es anstößt. Ein
neues Linux-Abbild gibt es dort nicht, nur im Release – das
Update-Programm sagt das dann. Ältere Versionen kennen diese Quelle
nicht und brauchen einmal `win95os-update.zip` (siehe oben).

---

## 8. Recovery / Wiederherstellung

The third button at startup, **Recovery**, checks an existing
installation. Checks only read; every change asks first and says what
will happen. Accounts, passwords and personal files are never changed
by the recovery.

Der dritte Knopf beim Start, **Recovery**, prüft eine vorhandene
Installation. Prüfungen lesen nur; jede Änderung fragt vorher nach
und sagt, was passiert. Konten, Passwörter und eigene Dateien ändert
die Wiederherstellung nie.

**Backup of this system:** Control Panel → Recovery creates a backup of
kernel and bootloader and can restore it. The boot manager (entry
**Recovery**) does the same if the system no longer starts. With
"EFI + exFAT" the bootloader is written to the EFI partition. Up to two
backups are kept in `C:\WIN95OS\SICHERUNG\`, each shown with date and
version; "Check backup" compares them with their checksums. When
updating to v0.3.2 or newer by hand, replace the boot manager and the bootloader
on the EFI partition too: older ones do not see the new backup folders.

**Sicherung dieses Systems:** Systemsteuerung → Wiederherstellung legt
eine Sicherung von Kernel und Bootloader an und spielt sie zurück. Der
Boot-Manager (Eintrag **Wiederherstellung**) kann das auch, wenn das
System nicht mehr startet. Bei „EFI + exFAT“ kommt der Bootloader auf die
EFI-Partition. Bis zu zwei Stände liegen in `C:\WIN95OS\SICHERUNG\`,
jeder mit Datum und Version; „Sicherung prüfen“ vergleicht sie mit ihren
Prüfsummen. Wer von Hand auf v0.3.2 oder neuer aktualisiert, ersetzt auch
Boot-Manager und Bootloader auf der EFI-Partition: ältere sehen die neuen
Sicherungsordner nicht.
