# USB-Netzwerk (usb_net.c) - Stand 10.12.2026

Unterstuetzt: CDC-ECM (wie bisher), **RNDIS** (Android-Tethering, USB-LAN mit RNDIS), **CDC-NCM** (NTB16).
Noch nicht: herstellereigene Adapter (Realtek RTL8152/8153, ASIX AX88179) - folgen als eigene Stufe.

## Herkunft / Lizenz
- Eigene Umsetzung nach den oeffentlichen Beschreibungen (USB-IF CDC ECM/NCM, Microsoft RNDIS ueber USB). Kein Fremdcode, deshalb
  kein neuer Lizenztext unter C:\WIN95OS\Lizenzen noetig.
- Zur Fehlersuche (QEMU lehnt RNDIS-Abfragen ohne Puffer ab) wurde der Quelltext von QEMUs usb-net gelesen; nichts uebernommen.
  Die Loesung (48 Byte genullter Abfragepuffer) ist im RNDIS-Ablauf ueblich.

## Test
- QEMU `usb-net` (RNDIS und ECM-Konfiguration): DHCP-Adresse und Ping ueber den USB-Adapter, beide Wege.
  Mit `-machine q35,i8042=off` (ohne PS/2 startet USB sofort).
- **CDC-NCM ist nur nach Spezifikation geschrieben und NICHT getestet** (QEMU hat kein NCM-Geraet). Layout von NTH16/NDP16 und
  GET_NTB_PARAMETERS gegen die Spezifikation durchgesehen.
- Echte Adapter: ungetestet.
