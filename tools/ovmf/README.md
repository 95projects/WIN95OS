# Projekteigene OVMF-Firmware

Diese enthält bewusst NICHT die neueste OVMF-Version aus dem
System-Paketmanager, sondern eine ältere, breit erprobte Version
aus Ubuntu 24.04 "noble" (Paket `edk2` 2024.02-2ubuntu0.9).

**Warum:** Die OVMF-Version aus Ubuntu "resolute" (Entwicklungsversion,
Stand 2026) hat sich als defekt erwiesen — selbst die eingebaute
"EFI Internal Shell" ließ sich damit nicht starten, unabhängig vom
Disk-Image. Diese ältere Version funktioniert zuverlässig.

## Woher die Dateien kommen

```bash
cd /tmp
wget http://archive.ubuntu.com/ubuntu/pool/main/e/edk2/ovmf_2024.02-2ubuntu0.9_all.deb
dpkg -x ovmf_2024.02-2ubuntu0.9_all.deb extracted
cp extracted/usr/share/OVMF/OVMF_CODE_4M.fd tools/ovmf/
cp extracted/usr/share/OVMF/OVMF_VARS_4M.fd tools/ovmf/
```

Das Makefile findet diese Dateien automatisch (siehe OVMF_CODE/OVMF_VARS
am Anfang) und bevorzugt sie gegenüber jeder System-Installation.
