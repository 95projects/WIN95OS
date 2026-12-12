# Mausrad + Bildlauf im Explorer

Neu: Mausrad im ganzen System (siehe UI_KONVENTION.md, Abschnitt "Mausrad") und Explorer-Bildlauf.

* kernel/mouse.c: IntelliMouse-Erkennung (nur bei ACK der Maus, nie bei Touchpad), 4-Byte-Pakete, `mouse_wheel_inject()/take()`.
* kernel/usb_hid.c: Rad aus dem 4. Byte, Vorzeichen umgekehrt (HID: positiv = nach oben).
* kernel/touchpad.c: Kantenscroll rechts erzeugt jetzt echte Rad-Rasten (400 Einheiten Fingerweg je Raste).
* kernel/wm.c: `wm_handle_wheel()` — Liste unter dem Zeiger scrollt selbst, sonst `WM_EVENT_SCROLL` an das Fenster darunter.
* kernel/explorer.c: Bildlaufleiste (Pfeile, Spur = Seite, Schieber ziehbar), Rad; Ordner bis 512 Eintraege (vorher still bei 64 abgeschnitten).
* Getestet in QEMU (Explorer, Tabellenkalkulation, Dateisuche-Liste). Nicht getestet: echte Hardware, USB-Maus, Touchpad.
* Nicht gescrollt wird dort, wo es heute keinen Bildlauf gibt: Notepad/WordPad (Text nur anhaengbar).
