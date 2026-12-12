# gnu-efi 3.0.15 (feste Kopie)

Kopie aus dem Ubuntu-24.04-Paket gnu-efi 3.0.15-1build1 (Kopfdateien, crt0,
Linkerskript, libefi.a, libgnuefi.a). Lizenz: siehe COPYRIGHT.

Warum: Neuere gnu-efi (3.0.18 / 4.x, z. B. Debian 13) haben ein anderes
Linkerskript und Startcode. Mit Debian 13 gebaute Images starteten auf echter
Hardware nur mit schwarzem Bildschirm. Mit dieser Kopie baut jedes System
dasselbe Boot-Programm. Das Makefile nimmt sie automatisch, wenn vorhanden.
Bauen mit der System-Version: make EFI_EIGEN=0
