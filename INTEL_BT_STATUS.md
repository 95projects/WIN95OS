# Intel-Bluetooth - Stand

**Neu:** kernel/bt_intel.c, tools/gen_ibt_blob.sh, bt_hci.c (Sync-Befehle, Hersteller-Ereignisse, Start ohne Init), bt.h, Makefile.

## Was im Test lief (QEMU, virtueller Intel-Dongle mit Bumble)
| Fall | Ergebnis |
|---|---|
| alter Chip hw_variant 0x12, Datei eingebunden | geladen, gestartet, HCI-Init fertig |
| gleiche Datei nur auf C: | gefunden und geladen |
| TLV 0x19 (AX201-Art) | geladen, Bildtyp 3, HCI-Init fertig |
| TLV 0x1e mit Zwischenlader (-iml, dann fw_id) | zwei Runden, HCI-Init fertig |
| Firmware fehlt | Treiber/Bluetooth: "Intel-BT: Firmware fehlt: <Name>" |
| Chip meldet Fehler | Intel-Reset, Meldung, kein Absturz |
| Normale Adapter / MediaTek | unveraendert |

Gefundener Fehler: Befehlspuffer in bt_hci.c (3+252) war fuer Secure-Send-Befehle (3+253) zu klein; auf 3+255 korrigiert.

## NICHT geprueft (echte Hardware noetig)
- Alle echten Chips: Bootloader-Verhalten, Zeiten, Ereignisformate, Dateinamen ausser nach Linux-Quelltext.
- Hybrid-Datei (ab 0x20, LMS-Signatur) und ECDSA-Kopf sind nach Linux umgesetzt, aber nicht mit einem Dongle durchgespielt.
- Neuversuch nach Fehler setzt auf die USB-Neuaufzaehlung des Chips; im virtuellen Dongle nicht nachgebildet.
- Nicht umgesetzt: Treiberstaerke, Offload-Codecs, SAR/PPAG, Neuladen alter Betriebsfirmware.

## Firmware besorgen (nicht im Paket)
Aus linux-firmware, Ordner intel/: passende ibt-*.sfi (und .ddc) nach firmware/ kopieren und neu bauen, oder ins Hauptverzeichnis von C: legen. Der gesuchte Name steht bei Fehlen unter Systemsteuerung > Treiber > Bluetooth.
