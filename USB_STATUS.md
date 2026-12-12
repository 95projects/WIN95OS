
## Hot-Plug / Standby auf echter Hardware (2026-11-15)
Meldung: Hot-Plug geht nicht, nach dem Standby keine USB-Maus/-Tastatur. In QEMU (qemu-xhci, usb-kbd/usb-mouse per
device_add/device_del, S3 mit `-global ICH9-LPC.disable_s3=0` und `system_wakeup`) funktioniert beides: Einstecken,
Abziehen, erneutes Einstecken, und nach dem Aufwachen kommen Tastendruecke an. Also ein Unterschied der echten Hardware.
Neu, ohne Aenderung an xhci.c:
- `usbzustand` (Eingabeaufforderung): Hot-Plug an/aus, letzte Abfrage, Zaehler (eingesteckt/abgezogen/eingesteckt ohne
  eingerichtetes Geraet/Aufwachen), Geraeteliste belegt von 16, je Root-Port verbunden?/behandelt?/PORTSC roh und die
  Geraete daran (VID:PID, Klasse, bei HID: Endpunkt eingerichtet? und Zahl der abgeholten Eingaben).
- Dieselben Zeilen schreibt usb.c selbst nach `C:\WIN95OS\USB.log`: 3 s nach jedem Ein-/Ausstecken und 20 s nach dem
  Aufwachen (ein spaeterer Termin wird nicht vorgezogen) - wichtig, weil nach dem Standby die Tastatur nicht geht.
