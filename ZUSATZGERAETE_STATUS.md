# Zusatzgeraete (Punkt 8) - Stand

Nur ERKENNUNG, kein Treiber (ausser Stift):
- Fingerabdruckleser (USB: Goodix, Validity, Egis, Upek, AuthenTec, FPC, FocalTech): Anzeige in Systemsteuerung > Fingerabdruck und im Geraete-Manager. Anlernen/Anmelden per Finger NICHT moeglich (herstellerspezifische, verschluesselte Protokolle).
- Intel ISH (Sensor-Hub), Thunderbolt/USB4-Hostrouter, USB-C/UCSI (ACPI "USBC000"): nur Erkennung (Systemsteuerung > USB, Geraete-Manager). ISH-ID-Tabelle aus dem Gedaechtnis, evtl. unvollstaendig.
- Stift (HID Digitizer): eigener Parser/Treiber. Hover bewegt den Zeiger, Spitze = Linksklick, Stifttaste = Rechtsklick, Radierer/ausser Reichweite = loslassen. Nur per Host-Test des Parsers geprueft; kein Stift-Geraet in QEMU, nicht auf echter Hardware getestet.
Alles ungetestet auf echter Hardware. Erkennungstabellen aus oeffentlichen ID-Listen; Code eigene Implementierung.
