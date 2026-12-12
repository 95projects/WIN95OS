
## Fix 03.10.: Schalter "USB trotz PS/2 erzwingen" greift jetzt
- Ursache: USBCFG.DAT wurde vor dem Mounten von C: gelesen (vfs_open scheiterte immer -> Schalter wirkungslos).
- kernel.c: USB-Block als usb_hochfahren() ausgelagert. Bei bestaetigter PS/2-Maus (und Start NICHT von USB-Stick) wird USB zurueckgestellt und nach dem Mounten von C: gestartet, falls der Schalter gesetzt ist; sonst "Uebersprungen". Ohne PS/2-Maus / bei USB-Stick-Start unveraendert frueh.
- Getestet in QEMU (PS/2-Maus bestaetigt): ohne Datei -> uebersprungen; mit USBCFG.DAT=01 00 00 00 -> xHCI startet spaet.
