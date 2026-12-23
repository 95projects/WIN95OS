# USB-Ethernet-Status (Dez 2026)

Vorhanden seit frueher: CDC-ECM, CDC-NCM, RNDIS (`kernel/usb_net.c`). QEMU testet ECM und RNDIS mit `usb-net`.

## Neu: ASIX AX88772 / AX88772A / AX88772B (herstellereigenes Protokoll)
- Erkennung ueber VID/PID-Tabelle (`kernel/usb_ax.h`), Bulk-Endpunkte aus der ersten Konfiguration.
- Eigene Umsetzung nach den oeffentlich dokumentierten Befehlsnummern: Zuruecksetzen je Chip, MAC aus Knotenkennung oder EEPROM, PHY-Aushandlung, Rahmenkopf (Laenge + Gegenstueck), Medium nach Verbindungsart (Pruefung alle 2 s im Poll).
- **Ungetestet auf echter Hardware.** QEMU kann keinen ASIX-Chip nachbilden. Geprueft sind nur die reinen Funktionen (`tools/usb_ax_test.c`) und dass ECM weiter laeuft.
- Nicht umgesetzt: die PHY-Register-Korrekturen der AX88772A, AX88172, AX88178/AX88179 (Gigabit), Multicast-Filter (alle Multicasts werden angenommen), Energiesparen des Chips.
- Die Chip-Kennung (AX88772 / A / B) kommt aus dem Statusbyte (Bits 6:4); falls ein Adapter dort etwas anderes meldet, wird er wie A/B behandelt.

## Realtek RTL8152 / RTL8153
- **RTL8153** wird ueber seine CDC-ECM-Konfiguration angesprochen, wenn der Adapter sie anbietet (der Treiber sucht in allen Konfigurationen). Das ist der haeufige Fall.
- **RTL8152 im herstellereigenen Modus** (seit 23.12.2026, `kernel/usb_rtl8152.c`): wird nur benutzt, wenn der Adapter keine CDC-ECM-Konfiguration hat. Registerwerte und Startfolge nach dem FreeBSD-Treiber `ure` (BSD-2-Clause, `lizenzen/RTL8152-BSD-2-CLAUSE.TXT`). Erkannt: 0BDA:8152 und 0BDA:8050 mit Chipversion 4C00/4C10; umbenannte Adapter mit anderer Kennung nicht. Geprueft nur in QEMU gegen einen Nachbau (`tools/usb_test/rtl8152_redir.py`), **auf echter Hardware ungetestet**.
- **RTL8153 nur im herstellereigenen Modus: nicht umgesetzt.**
