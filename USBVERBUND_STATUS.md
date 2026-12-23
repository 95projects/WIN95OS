# USB-Verbundgeraete und serielle Schicht (Dez 2026)

Stufe A der Uhr-Arbeiten. Ein Verbundgeraet (zum Beispiel ein Debugger mit Massenspeicher plus Seriell) wird jetzt je Schnittstelle
zugeordnet, nicht mehr nur nach der ersten.

## Was geaendert wurde
- `kernel/usb.c`: nach der normalen Auswertung wird die volle Konfiguration (bis 512 Byte) noch einmal gelesen.
  - CDC-ACM-Schnittstelle (Klasse 02/02 mit Datenschnittstelle 0A) hinter einer anderen ersten Schnittstelle (Massenspeicher, HID, Drucker): geht an `usb_seriell_verbund_pruefen()`.
  - Massenspeicher-Schnittstelle (08/06/50) hinter einer CDC-Schnittstelle: Endpunkte werden nachgetragen, `usb_msc` uebernimmt.
  - Es wird keine Konfiguration neu gesetzt (ein laufender Massenspeicher-Teil bliebe sonst nicht stabil).
- `kernel/usb_seriell.c/.h`: `usb_seriell_verbund_pruefen()`, `usb_seriell_baud_setzen()`, `usb_seriell_status()` (Bit0 steckt, Bit1 offen, Bit2 vom Modem belegt).
  Die vorhandenen Aufrufe (`oeffnen`, `schliessen`, `senden`, `lesen`, `dtr_rts`) und die Platzvergabe sind unveraendert, das Modem (modem.c) nutzt dieselbe Schicht.
- `kernel/seriell_teiler.h`: die Baudraten-Teiler (FTDI, CH340) als reine Rechnung. Test: `tools/seriell_teiler_test.c`.
- `kernel/xhci.c` (nach Freigabe): bisher kannte der Treiber je Geraet nur EIN Bulk-Paar (IN/OUT) und ignorierte die Endpunktadresse. Die spaeter
  eingerichteten Endpunkte ueberschrieben die fruehen. Jetzt bleibt das erste Paar je Richtung der Hauptweg (Massenspeicher, UAS, usb_net wie bisher),
  weitere Bulk-Endpunkte bekommen eine Zusatztabelle (4 Eintraege je Geraet, eigener Ring). Eine unbekannte Adresse faellt auf den Hauptweg zurueck.
  Der einmalige Bulk-IN-Empfang merkt sich seinen Ring. Das betrifft auch Modems mit mehreren seriellen Schnittstellen.

## Getestet (nur QEMU)
- `tools/usb_verbund/verbund.py`: virtuelles Verbundgeraet (usbredir) mit Massenspeicher und CDC-ACM, beide Reihenfolgen. Ergebnis: beide Teile werden belegt
  ("USB-Laufwerk erkannt", "USB-COM1: CDC-ACM"), die Massenspeicher-Befehle erreichen ihren Endpunkt, der AT-Abgleich des Modems den CDC-Endpunkt.
  Vorher gingen die Massenspeicher-Befehle an den CDC-Endpunkt.
- Regression: normaler USB-Stick (usb-storage) und einzelnes usb-serial (FTDI-Kennung) wie vorher.
- Host-Test Baudraten-Teiler: 0 Fehler.

## Nicht getestet / Grenzen
- Kein echtes Verbundgeraet. Die Reihenfolge der Schnittstellen eines iCELink ist hier nicht bekannt und wird nicht angenommen; der Test benutzt eigene Deskriptoren.
- Massenspeicher nur hinter einer CDC-Schnittstelle nachgetragen, nicht hinter HID oder Hersteller-Klasse.
- usb.c wertet die Konfiguration nur bis 256 Byte aus, das Verbund-Geruest liest bis 512.
- Je Geraet hoechstens 4 zusaetzliche Bulk-Endpunkte; ein einmaliger Bulk-IN-Empfang gleichzeitig.
- Keine serielle Hersteller-Schnittstelle (FF) hinter einer anderen ersten Schnittstelle.
