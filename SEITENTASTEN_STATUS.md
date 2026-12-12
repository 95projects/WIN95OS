# Maus-Seitentasten (Taste 4 = Zurueck, Taste 5 = Vor)

* `mouse.h`: `MOUSE_BACK` (Bit 3), `MOUSE_FORWARD` (Bit 4); `mouse_state_aktualisieren()` laesst jetzt 5 Tasten durch.
* PS/2 (`mouse.c`): nach der Rad-Erkennung (200,100,80) zweite Folge 200,200,80 -> Geraete-ID 4 (IntelliMouse Explorer); 4. Byte: Bit 4/5 = Tasten 4/5, untere 4 Bit = Rad. Vorher wuerden Seitentasten das Rad verfaelscht haben.
* USB (`usb_hid.c`): Bit 3/4 des ersten Berichtbytes. Bluetooth (`bt_hid.c`): Bit 3/4 im Boot-Bericht, Button-Usage 4/5 aus dem Berichtsbeschreiber.
* `kernel.c`: nur die Flanke "gerade gedrueckt" erzeugt `wm_handle_seitentaste()`; `wm_handle_mouse()` sieht weiter nur Tasten 1-3.
* `wm.c`: `WM_EVENT_SEITE` (param1 -1 Zurueck / +1 Vor) an das Fenster unter dem Zeiger, sonst das fokussierte; bei modalem Fenster nur dieses.
* Browser: Zurueck/Vor im Verlauf. Explorer: Taste 4 = eine Ebene hoeher (kein Verlauf vorhanden), Taste 5 ohne Wirkung.
* ELF-Programme: neues `EVT_SEITE` (10) in `w95lib.h`; vorhandene Programme ignorieren es, bisher nutzt es keines.

Nicht geprueft: echte Maus (USB/Bluetooth/PS/2). USB-Maeuse mit eigenem Berichtformat (Spielmaeuse mit Berichts-ID) liefern im Boot-Modus
die Seitentasten evtl. nicht in Bit 3/4 - dann tut sich nichts. xhci.c wurde nicht veraendert.
