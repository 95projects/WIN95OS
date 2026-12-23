# Anrufton (Bluetooth-Freisprechen), Stand Dez 2026

Weg des Tons: Modem (Quectel EG25-G) <-> Win95OS <-> Bluetooth Classic <-> Uhr oder Headset.
Win95OS ist dabei die Telefonseite (HFP "Audio Gateway"), das Geraet die Freisprechseite ("Hands-Free").

## Teile
- kernel/bt_rfcomm.c, kernel/bt_hfp.c, kernel/bt_sco.c: RFCOMM, Freisprechprofil, Sprachkanal (SCO/eSCO ueber USB)
- kernel/anrufton.c: Bruecke zum Modem (AT+QPCMV=1,0, Ton an der NMEA-Schnittstelle, 8 kHz, 16 Bit, Mono)
- Bedienung: Systemsteuerung > Bluetooth ("Fuer Anrufe benutzen") und Systemsteuerung > Uhr

## Quellen
- Quectel, "EC2x&EG9x Voice Over USB and UAC Application Note" (AT+QPCMV, Blockgroessen)
- Bluetooth SIG: HFP 1.7, RFCOMM, Core Specification (HCI-Befehle, USB-Transport Vol 4 Teil B)

## Geprueft (nur QEMU, mit nachgebauten Gegenstellen)
tools/bt_dongle/dongle.py + hfp_peer.py (Freisprechgeraet) und modem_redir.py (Modem mit vier Schnittstellen):
Koppeln, eingehender und ausgehender Anruf, Auflegen von beiden Seiten, drei Gespraeche nacheinander,
Ton in beide Richtungen mit Testsignalen nachgemessen.
Wiederverbinden nach Neustart mit gespeicherter Kopplung und Anruf danach (23.12.2026).

## Nicht geprueft
- echte Hardware: EG25-G, Bluetooth-Adapter, Uhr (BM83), Headsets
- Klangqualitaet, Echo, Lautstaerke; es gibt keine eigene Echounterdrueckung

## Grenzen
- Sprachkanal nur an xHCI (USB 3)
- nur CVSD (8 kHz), kein mSBC
- ein Freisprechgeraet gleichzeitig
- beim Klingeln wird kein Ton uebertragen; das Geraet klingelt selbst

## Aenderung an kernel/xhci.c (freigegeben am 23.12.2026)
Der einmalige Bulk-IN-Empfang (bulk_in_starten / bulk_in_ergebnis) hat jetzt je Endpunkt einen eigenen Zustand
(vorher je Geraet). Ohne das blockiert ein stummer Anschluss eines Modems alle anderen, und AT-Befehle und
Gespraechston koennen nicht gleichzeitig ankommen. Diesen Weg nutzen auch Bluetooth, USB-Netzwerk und
USB-Seriell. In QEMU mit Bluetooth, Modem und USB-Netzwerk geprueft, auf echter Hardware ungetestet.
EHCI und OHCI wurden nicht geaendert.
