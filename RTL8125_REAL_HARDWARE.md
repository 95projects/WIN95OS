# RTL8125 — Status und Annahmen

Betrifft: `kernel/rtl8125.c`, Quadrats eigenes ASRock-B850-Pro-A-Board
(bestätigt: RTL8125BG, Revision 05).

## Warum dieses Dokument existiert

Realtek veröffentlicht für die RTL8168/8169/8125-Familie **kein
öffentliches Datenblatt** (nur unter NDA). Dieser Treiber ist aus dem
quelloffenen Linux-Treiber (`r8169_main.c`, GPL) und allgemeinem
Wissen über die Deskriptor-Architektur dieser Chip-Familie abgeleitet
— nicht aus einer echten Spezifikation, und **noch nicht auf echter
Hardware getestet**. Genau wie bei den xHCI-Bugs (siehe
`XHCI_REAL_HARDWARE_BUG.md`) ist das der Ausgangspunkt für eine
spätere Real-Hardware-Debug-Sitzung, kein fertig verifizierter Stand.

## Was bewusst NICHT gemacht wurde

- **Kein Firmware-Upload.** Der Linux-Treiber lädt für die zu diesem
  Chip passende Revision ("RTL8125B" laut Erkennungstabelle) eine
  Datei `rtl_nic/rtl8125b-2.fw` hoch. Ob das für Grundbetrieb
  zwingend nötig ist oder nur zusätzliche Kompatibilität/Power-Saving
  bringt, ist unklar. Ein Firmware-Blob widerspricht ohnehin dem
  Projektprinzip "alles selbst gebaut" — falls sich beim Testen
  zeigt, dass ohne Firmware nichts geht, ist das ein echtes Problem,
  keine Kleinigkeit.
- **Keine Chip-Revisions-Erkennung.** Der Linux-Treiber liest ein
  Register aus und schaut in einer Tabelle nach, welche exakte
  RTL8125-Generation (A/B/BP/CP/D) vorliegt — jede mit eigenen
  Macken. Dieser Treiber tut das nicht, sondern versucht direkt die
  "generische", seit RTL8169 über die ganze Familie geteilte
  Basis-Bring-up-Sequenz.
- **Keine 8125-spezifischen erweiterten Register.** Es gibt für
  RTL8125 eigene Register für Interrupt-Maske/-Status und
  Transmit-Poll (`IntrMask_8125`, `IntrStatus_8125`, `TxPoll_8125`),
  die mit den Basis-Registeradressen sogar kollidieren (dieselbe
  Adresse bedeutet je nach Chip-Generation etwas anderes). Dieser
  Treiber nutzt ausschließlich die Basis-/Legacy-Adressen.
- **Kein OCP/EPHY/ERI/CSI-Tuning** (indirekte Register für PHY-/
  Analog-Feinabstimmung, ASPM, EEE) — vermutlich für zuverlässigen
  Dauerbetrieb relevant, aber nicht für grundsätzliches Senden/
  Empfangen von Rahmen.

## Die unsichersten Annahmen im Code

Absteigend nach Vertrauen:

1. **`CHIPCMD_RESET`/`CHIPCMD_RX_EN`/`CHIPCMD_TX_EN` (0x10/0x08/0x04
   auf Register 0x37).** Hohe Zuversicht — identische Werte wie beim
   eigenen `rtl8139.c`, seit RTL8139 über Jahrzehnte unverändert.
2. **`DESC_OWN` (Bit 31) und `DESC_RING_END` (Bit 30).** Mittelhohe
   Zuversicht — aus dem Linux-Treiber UND unabhängig aus der
   OSDev-Wiki-Beschreibung von RTL8169 bestätigt (beide Quellen
   stimmen überein).
3. **Basis-Registeroffsets** (`REG_TXCONFIG`, `REG_RXCONFIG`,
   `REG_CFG9346`, `REG_RX_DESC_LO/HI`, `REG_TX_DESC_LO/HI`,
   `REG_RXMAXSIZE`, `REG_CPLUSCMD`) — direkt aus dem Linux-Treiber
   übernommen, aber nur EINE Quelle, nicht gegengeprüft.
4. **Welche BAR die MMIO-Registerbank ist.** Unbekannt — der Treiber
   sucht deshalb robust alle sechs BARs ab, statt einen Index zu
   raten (anders als bei `e1000.c`, wo BAR0 aus allgemeinem Wissen
   sicher ist).
5. **`DESC_FIRST_FRAG`/`DESC_LAST_FRAG` (Bit 29/28) und die
   Bedeutung der unteren 16 Bit als Längenfeld für TX UND RX.**
   Niedrigste Zuversicht — aus dem Linux-Treiber übernommen, aber
   nicht unabhängig gegengeprüft.
6. **Ob die von der NIC gemeldete RX-Rahmenlänge die 4-Byte-CRC
   einschließt** (der Treiber zieht pauschal 4 ab, wie bei
   RTL8139) — reine Annahme aus Familienähnlichkeit, nicht bestätigt.

## Nächste Schritte bei einer Debug-Sitzung

1. Zuerst prüfen, ob überhaupt eine MAC-Adresse aus `REG_MAC0`
   gelesen wird, die nicht `00:00:00:00:00:00` ist — bestätigt, dass
   die richtige BAR gefunden und die Karte grundsätzlich ansprechbar
   ist, bevor irgendetwas mit Senden/Empfangen versucht wird.
2. Wenn `ping` nicht funktioniert: prüfen, ob TX-Deskriptoren
   überhaupt jemals ihr `DESC_OWN`-Bit zurücksetzen (Punkt 5 oben —
   falls die Bit-Bedeutung falsch ist, blockiert das den gesamten
   Sendepfad).
3. Falls RX nichts liefert: prüfen, ob `DESC_OWN` bei ankommenden
   Rahmen tatsächlich von der Hardware gelöscht wird.
4. Falls beides technisch "funktioniert", aber Pakete verstümmelt
   ankommen: Punkt 6 (CRC-Abzug) zuerst verdächtigen.
5. Falls gar nichts geht: Firmware-Upload ernsthaft in Betracht
   ziehen (Punkt "Was bewusst NICHT gemacht wurde") — dafür müsste
   erst geklärt werden, ob/wie ein Firmware-Blob mit dem
   Projektprinzip "alles selbst gebaut" vereinbar ist.

## Nachtrag (04.10.): auf echter Hardware bestaetigt

Auf dem ASRock B850 Pro-A funktioniert DHCP jetzt. Ursache des
vorherigen Totalausfalls: Sende-Doorbell lag auf dem alten Register
0x38 statt TxPoll_8125 (0x90). Weitere Anpassungen in `rtl8125.c`:
IntrMask_8125 (0x38) = 0, RxConfig mit RX_FETCH_DFLT_8125, Laengenfeld
14 Bit, PMCH-Bit 7 (kein PLL-Abschalten), Debug-Zeile "Link: OK/KEIN Link".
Punkt 5 (Bitbedeutung der Deskriptoren) und Punkt 1-3 haben sich damit
als brauchbar erwiesen. Ungetestet bleibt der Dauerbetrieb.

## Nachtrag (17.10.2026): Vergleich mit Linux r8169 (VER_63 = RTL8125B) und Absicherung gegen Haenger
Quelle des Vergleichs: `drivers/net/ethernet/realtek/r8169_main.c` (Linux master). Stand der Abweichungen, die NOCH offen sind (nicht umgesetzt):
- RX-Gate/FIFO-Drain vor dem Reset (`rtl_enable_rxdvgate`, `StopReq`) und `rtl_hw_init_8125` (MAC-OCP-Schreibzugriffe) beim Laden; `rtl_disable_rxdvgate` nach dem Start.
- `rtl_hw_start_8125b`: EPHY-Tabelle, `Config3 &= ~Rdy_to_L23`, UPS aus, rund 20 MAC-OCP-Schreibzugriffe, Interrupt-Coalescing-Register 0xa00-0xa80 = 0.
- `RxConfig` ohne `RX_PAUSE_SLOT_ON` (Bit 11), `Config1` wird komplett auf 0 geschrieben (Linux loescht nur Bit 0x10).
- PHY: keine PHY-Firmware/-Parameter, Link wird nur beim ersten Start gelesen (`verbunden` bleibt 1).
Jetzt umgesetzt:
1. **ASPM/Clock-PM aus + D0** per `pci_geraet_aufwecken()` (wie Linux `pci_disable_link_state(L1)`, Kommentar dort: "random device stop working problems"). Vorher rief KEIN Ethernet-Treiber das auf, es galt die BIOS-Einstellung. Netzwerk -> Details zeigt PCI-Kommando und Link-Control vor>nach (Bits 0/1 = ASPM).
2. **RX-Ring 32 -> 256 Deskriptoren** (Linux 256). Mit Polling (Seitenaufbau/JS pollt nicht) lief ein 32er-Ring in Sekundenbruchteilen ueber.
3. **TX-Stau**: frueher 500 ms Busy-Wait je Rahmen unter gehaltener Kernel-Sperre (Oberflaeche steht still). Jetzt 20 ms, Rahmen verworfen und gezaehlt, nach vier Staus in Folge Kartenneustart angefordert (ausserhalb der Empfangsschleife, hoechstens alle 30 s, gemeldet).
4. Kein Log je unplausiblem RX-Rahmen mehr (nur die ersten drei).
5. Neue Diagnosezeilen (Netzwerk -> Details): PCI/ASPM vor>nach, Link, RX gesamt/unplausibel/seit letztem, TX ok/fehl/Stau und Neustarts.
Nicht gebaut (nur `gcc -fsyntax-only`), nicht auf Hardware getestet.
