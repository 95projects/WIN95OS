# Akku-Status

## Zweite Quelle: Akku ueber den RP2040 (Stufe 4, Dez 2026)

Fuer den Eigenbau mit **Waveshare UPS Module 3S** (INA219) kommt der Akkustand ueber den RP2040 des LattePanda IOTA. Firmware-Quelle:
`tools/rp2040_akku/` (offizielles Pico SDK, nicht im Repository; **ungebaut und ungetestet**, keine .uf2 in der Auslieferung).
Der RP2040 sendet per USB-CDC jede Sekunde `W95AKKU 1 <mV> <mA>` (Strom positiv = laedt).

Kernel (`kernel/akku.c`, `kernel/akku_rp.h`): `akku_tick()` sucht in der Hauptschleife (vor `modem_tick()`) eine USB-Seriell-Schnittstelle mit der
Hersteller-ID 2E8A, oeffnet sie mit DTR und wartet etwa 6 s auf eine gueltige Zeile; sonst wird der Platz wieder freigegeben. Bei Erfolg wird der
Platz belegt (Terminal und Modem-Suche lassen ihn in Ruhe) und der Treiber `akku-rp2040` eingetragen. Gilt **nur, wenn keine ACPI-Batterie da ist**.

- Der Ladezustand ist eine **Schaetzung aus der Spannung** (Ruhespannungskennlinie einer Li-Ion-Zelle, 3 Zellen). Unter Last sackt die Spannung
  ab, beim Laden steigt sie: der Wert ist keine Messung der Ladung. In Fenster und Tray steht "ca. ... % (Schaetzung)".
- Spannung, Strom und Quelle stehen nur hinter "Details >>" im Fenster Akkustand.
- Es gibt keine Restlaufzeit (die Kapazitaet der Zellen ist unbekannt).
- Win95OS schaltet nach dieser Schaetzung **nie selbst aus**: auch bei der Einstellung "Bei kritisch: herunterfahren" gibt es dann nur einen Hinweis.
- Win95OS steuert weder das Laden noch den Schutz der Zellen; es gibt keinen Tiefentladeschutz durch Win95OS. Der Eigenbau mit Li-Ion-Zellen
  geschieht auf eigene Gefahr.
- Das UPS Module 3S liefert etwa 9 bis 12,6 V, der IOTA nimmt 10 bis 15 V an: bei fast leerem Akku kann die Spannung unter die Eingangsgrenze fallen.
- **Nicht an echter Hardware geprueft**: Zeilenformat und Kennlinie sind am PC getestet (`tools/akku_rp_test.c`); Erkennung und Lesen laufen
  nur gegen eine Nachbildung in QEMU (im QEMU mit einer Testvariante, FTDI-Kennung 0403, und dem Simulator ausgefuehrt).
