# xHCI auf echter Hardware — Status: 🟢 AMD funktioniert (24.09.), Intel-Gegentest offen

**Letzter Stand:** Nachtrag nach Rekonstruktion aus früheren Sitzungen (dieser
Nachtrag selbst stammt aus einer Sitzung, die inhaltlich mit Netzwerk/SMP
beschäftigt war — die Datei war seit dem 06.09. nicht mehr aktualisiert worden,
obwohl in der Zwischenzeit drei weitere Fix-Kandidaten dazukamen und ein
echter Fortschritt auf Intel beobachtet wurde). Diese Fassung bringt die Doku
auf den tatsächlichen Code- und Erkenntnisstand.

**Nachtrag 24.09. (siehe letzter Abschnitt „PORTSC-Fund“):** ein neuer, konkreter
Fehler im Port-Reset-Pfad gefunden und behoben (`PP=0` beim Quittieren von
PRC, `PED` beim Read-Modify-Write mitgeschrieben) — starker Bug-B-Kandidat,
plus die MFINDEX-Messung für Bug A als möglicher Messartefakt entlarvt.
**Noch nicht auf echter Hardware getestet.**

**Kernbefund (unverändert):** Was zunächst wie ein einziger Bug aussah, sind
nachweislich **zwei unabhängige Bugs**:

- **Bug A** — nur auf dem AMD-Board: `MFINDEX` bleibt bei `0x0` eingefroren.
- **Bug B** — auf AMD *und* Intel identisch: Address Device schlägt mit
  `USB Transaction Error` (Code 4) fehl.

## Neuester bekannter Stand (Sitzung 06.09.)

Mit den beiden neuesten Fixes (Reset Endpoint Command, Reset Device Command)
getestet:

- **AMD:** `MFINDEX` weiterhin eingefroren (`0 -> 0`) — Bug A weiterhin ungelöst,
  auch der FLR-Versuch hat nichts geändert. Die drei Ports zeigten dabei
  **unterschiedliche** Fehlercodes statt wie vorher überall denselben:
  - Port 7: Code 4 (USB Transaction Error, wie gehabt)
  - Port 10: Code **-1** (kompletter Timeout, gar keine Antwort auf Address Device)
  - Port 11: Code **-102** (noch früher gescheitert — schon Enable-Slot bekam
    keinen Slot)

  Das deutet eher auf einen grundsätzlich instabilen/nicht richtig laufenden
  Controller hin ("die Ausführungsmaschine läuft nicht richtig"), nicht auf
  ein einzelnes falsch gesetztes Detail — passt zum weiterhin eingefrorenen
  MFINDEX: Wenn der Frame-Timer nicht läuft, kann vermutlich **keine** echte
  Bus-Transaktion sauber ablaufen, egal wie korrekt der Rest ist.

- **Intel:** **Echter Fortschritt** — "USB-Geräte leuchten" (Originalzitat aus
  der Sitzung). Der Reset-Endpoint-Fix scheint Bug B dort tatsächlich (zumindest
  teilweise) behoben zu haben — plausibel, weil Intel nie ein Bug-A-Problem
  hatte, das etwas hätte blockieren können. **Nicht bestätigt: ob es bis zur
  vollständigen Enumeration kommt** (Deskriptor lesen, Adresse endgültig
  vergeben, Konfiguration setzen) — das wäre der nächste Testschritt auf
  diesem Board.

**Schlussfolgerung dieser Sitzung:** Bug A und Bug B sind bestätigt komplett
unabhängig voneinander (nicht nur vermutet). Der Reset-Endpoint-Fix kann auf
AMD nichts bewirken, weil Bug A (eingefrorenes MFINDEX) vermutlich JEDE echte
Bus-Transaktion von vornherein verhindert — das eine Problem blockiert die
Beobachtung des anderen.

## Sackgassen dieser Sitzung (geprüft, verworfen)

- **ACPI `_PS0`/`_ON` tatsächlich ausführen** (statt nur statisch zu lesen):
  würde einen echten AML-Bytecode-Interpreter brauchen, den es nicht gibt —
  eigenes, großes Projekt für sich, bewusst zurückgestellt, nicht Teil dieser
  Bug-Jagd.
- **`XHCI_AMD_PLL_FIX`** (Linux-Kernel-Quirk für AMD-xHCI-Controller,
  direkt im aktuellen `xhci-pci.c` nachgeschaut, nicht nur Sekundärquellen):
  existiert wirklich, greift aber laut `usb_amd_find_chipset_info()` nur bei
  **älteren** AMD-Southbridges (SB600/700/800-Ära, ~2008–2012) — für das
  brandneue 800er-AM5-Board (PROM21) würde diese Erkennung gar nicht
  zuschlagen. Zusätzlich laut Kommentar nur relevant für "A-Link Power
  Management" WÄHREND laufender isochroner Transfers (Ruckler-Vermeidung) —
  ein Laufzeit-Verhalten, kein Bring-up-Problem. MFINDEX steht aber schon VOR
  jedem Transfer still, passt zeitlich nicht. `XHCI_TRUST_TX_LENGTH` (gilt
  pauschal für alle AMD-Controller) betrifft nur Completion-Code-Interpretation
  bei kurzen Paketen, ebenfalls nicht die Bring-up-Phase.
  **Fazit:** Linux braucht für genau diesen Chip KEINEN speziellen
  Bring-up-Quirk — der normale, quirk-freie Pfad reicht dort. Die Lücke liegt
  also wahrscheinlich NICHT in einem versteckten AMD-Kniff, sondern irgendwo
  in unserer EIGENEN Reihenfolge, wo wir minimal von der Spezifikation
  abweichen.
- **ACPI Power Resource (`_PR0`/`_ON`, AML-Methode `M000`) als Ursache:**
  Struktur gefunden und bestätigt (der Controller hat tatsächlich eine
  dedizierte Power Resource, die wir nie aufrufen) — aber OHNE einen
  AML-Interpreter konnte nie geklärt werden, ob `M000` einen echten
  Hardware-Schalter betätigt (GPIO/SMBus) oder nur eine harmlose
  Debug-Trace-Funktion ist. Offen geblieben, nicht abschließend widerlegt,
  aber auch nicht weiterverfolgt (siehe AML-Interpreter-Punkt oben).

## Symptom (unverändert)
- QEMU (`make test-usb`): **funktioniert einwandfrei** (Maus + Tastatur, volle Enumeration)
- Echte Hardware: **Address Device schlägt immer mit `USB Transaction Error` (Code 4) fehl**
  (Bug B) bzw. auf AMD zusätzlich MFINDEX komplett eingefroren (Bug A).

## Getestete Hardware
1. **ASRock B850 Pro-A**, AMD Ryzen 7 9700X, AMD xHCI (Vendor=0x1022, Device=0x43FC,
   800er-Chipsatz-Serie, PROM21) — **Bug A + Bug B**
2. **2018er PC**, Intel Core i7-8700, Intel xHCI (Vendor=0x8086, Device=0xA2AF,
   200er/Z370-Chipsatz) — **nur Bug B**, dort seit dem 06.09. mit sichtbarem
   Fortschritt (s.o.)

→ Bug B ist herstellerübergreifend, Bug A bisher ausschließlich auf dem
AMD-Board beobachtet.

## Bestätigt funktionierend auf derselben Hardware
- Linux (vollständig getestet auf dem AMD-Board)
- Windows (vollständig getestet auf dem AMD-Board)

→ Kein Hardwaredefekt. Reiner Treiber-/Initialisierungsfehler unsererseits, oder eine
bisher unbekannte, undokumentierte Eigenheit, die reale Betriebssysteme anders/zusätzlich
behandeln.

## Aktueller Code-Stand: sechs unabhängig schaltbare Fix-Kandidaten
Alle stehen aktuell auf 1 (aktiv), einzeln auf 0 schaltbar für isolierte
Testläufe (siehe Kopfkommentar in `xhci.c`):

| Schalter | Zweck | Für welchen Bug |
|---|---|---|
| `XHCI_FIX_BIOS_SMI` | USBLEGCTLSTS-Clear beim BIOS-Handoff | Bug-A-Kandidat |
| `XHCI_FIX_EP0_RING_RESET` | Software-Ringzeiger nach Address Device zurücksetzen | Bug-B-Kandidat — **auf Intel wirksam beobachtet** |
| `XHCI_FIX_ERST_ORDER` | ERSTBA nach statt vor ERDP schreiben | unbestätigt, evtl. beide |
| `XHCI_FIX_FLR` | PCIe Function-Level-Reset (härter als Power-Zyklus) | unbestätigt |
| `XHCI_FIX_EP_RESET_CMD` | Reset Endpoint Command nach fehlgeschlagener BSR-Sondierung (Spec 4.6.8/4.8.3) | am stärksten hergeleitet, betrifft beide Systeme |
| `XHCI_FIX_RESET_DEVICE_CMD` | Reset Device Command (Slot-Ebene), direkt aus echtem Linux-dmesg auf genau dieser Hardware abgeschaut | — |

## Bereits gefundene und gefixte echte Bugs (bleiben alle im Code!)
Diese haben das Problem nicht gelöst, sind aber alle für sich genommen echte,
spezifikations- oder Linux-Kernel-bestätigte Korrekturen und bleiben aus Prinzip drin:

1. Endpoint-Context Speed-Feld fehlte
2. Endpoint-Context CErr-Feld fehlte (kein Retry-Mechanismus)
3. Scratchpad-Puffer fehlten komplett (Controller verlangt sie laut HCSPARAMS2)
4. BIOS-Handoff nutzte CPU-taktabhängige Zählschleife statt echter Zeit
5. BIOS-Handoff falsches Bit geprüft/gesetzt (Bit 0/24 vertauscht mit korrektem
   Bit 16/24, per Community-Quellen wie iPXE/Linux/Rust-xhci verifiziert)
6. Zweiphasiger BSR-Adressierungsansatz implementiert (BSR=1 Sondierung, dann BSR=0)
7. Endpoint-Context DWORD4: "Average TRB Length" war ins falsche 16-Bit-Feld
   verschoben (traf stattdessen "Max ESIT Payload") — betraf EP0 und Interrupt-EP
8. Disable-Slot-Recovery bei Completion-Code 4 (xHCI-Spez. 4.6.5)
9. USB-2.0 Debounce-Zeit (100ms) vor dem allerersten Port-Reset fehlte komplett
   (Spezifikation 7.1.7.3, TATTDB)
10. Port-Power-Wiederherstellung: `PP`-Bit (PORTSC Bit 9) wird vor jedem Reset-Versuch
    geprüft und bei Bedarf gesetzt; ein echter Aus-Ein-Zyklus wird ebenfalls versucht
11. AMD-bestätigter Short-Packet-Quirk (`XHCI_TRUST_TX_LENGTH`-Äquivalent) in der
    Control-Transfer-Sondierung nachgerüstet (fehlte dort, war beim Interrupt-Endpunkt
    schon gefixt)
12. Äußere Retry-Schleife: bis zu 3 komplett frische Reset-Zyklen bei wiederholtem
    Completion-Code 4 (wie Linux' USB-Core es bei `hub_port_init()` macht)
13. `CMD_PM_INDEX`/`EU3S` (USBCMD Bit 11) wird jetzt explizit gelöscht — verhindert,
    dass die Hardware den Mikroframe-Zähler bei "Port erscheint deaktiviert"
    selbstständig anhalten darf
14. `IMAN.IE` und `USBCMD.INTE` werden jetzt VOR dem Setzen von RS (Run/Stop) aktiviert,
    wie von xHCI-Spezifikation 4.2 verlangt (dokumentierter ASM2142-Bug bei Missachtung).
    Physische PCI-Interrupt-Leitung sicherheitshalber zusätzlich maskiert (Bit 10,
    "Interrupt Disable"), da wir keinen echten IRQ-Handler dafür haben (wir pollen)
15. HCRESET/CNR-Warteschleifen von Instruktionszahl- auf echte Zeit umgestellt
    (bis zu 1 Sekunde) — betraf gleich drei Stellen im Controller-Start
16. Huge-Page-bewusstes Cache-Splitting (`vmm.c`, `get_or_create_table()`) +
    starkes statt schwaches UC (PCD+PWT statt nur PCD) für den MMIO-Bereich,
    unabhängig davon ob die BAR unter oder über 4 GB liegt — siehe "ausgeschlossene
    Ursachen" unten, gründlich getestet, aber am Ende OHNE Effekt auf Bug A
17. Reset Endpoint Command (Spec 4.6.8/4.8.3) nach fehlgeschlagener BSR-Sondierung
18. Reset Device Command (Slot-Ebene) zwischen BSR-Sondierung und echter Adressvergabe

## Bug A — MFINDEX eingefroren (nur AMD-Board): ausgeschlossene Ursachen
Alle einzeln getestet, keine hat es behoben:
- Cache/PAT weak-UC vs. strong-UC (auf strong UC via PCD+PWT umgestellt, PER
  PTE-RÜCKLESE BESTÄTIGT angewendet, UND huge-page-bewusstes Splitting
  nachgerüstet und verifiziert — kein Effekt trotz gründlicher, zweifach
  abgesicherter Umsetzung)
- EU3S-Bit (war schon korrekt gelöscht)
- MSI-X aktivieren (versucht, kein Effekt, wieder zurückgebaut)
- PCI-Power-Zyklus D0→D3hot→D0
- ACPI Power Resource für das xHCI-Gerät als reine Software-Flagge ohne
  bestätigten echten Hardwarebezug identifiziert (siehe Sackgassen-Abschnitt
  oben — nicht abschließend widerlegt, aber ohne AML-Interpreter nicht
  weiter prüfbar)
- IOMMU/AMD-Vi im BIOS deaktiviert — kein Effekt
- Doorbell-Register Posted-Write-Flush (nachgerüstet analog Linux'
  `xhci_ring_cmd_db`, allein kein Effekt)
- Reihenfolge IMAN.IE/USBCMD.INTE + Posted-Write-Flush exakt wie Linux'
  `xhci_enable_interrupter`/`xhci_run_finished` — kein Effekt
- HCRST komplett übersprungen, um den bereits laufenden Firmware-Zustand zu
  übernehmen — widerlegt: hat auf dem Intel-System ein zuvor zählendes
  MFINDEX kaputtgemacht, beweist also dass der Reset korrekt und nötig ist
- USBLEGCTLSTS-Clear (BIOS-SMI-Deaktivierung, Bug-A-Hauptkandidat der letzten
  Runde) — getestet, MFINDEX bleibt trotzdem bei 0
- PCIe Function-Level-Reset (FLR) — getestet, kein Effekt
- `XHCI_AMD_PLL_FIX`-artiger Ansatz — per Linux-Quellcode-Analyse ausgeschlossen,
  gilt nur für ältere AMD-Southbridges, siehe Sackgassen-Abschnitt

Bestätigt: Das UEFI-Setupmenü ist auf dem AMD-Board vollständig per USB-Maus/
-Tastatur bedienbar — die Firmware bringt denselben Controller vor der
OS-Übergabe also selbst erfolgreich hoch. Registerwerte (USBCMD, CONFIG, etc.)
stimmen exakt mit einer bekannt funktionierenden Linux-Sitzung überein.

**Aktuelle Einschätzung (Stand 06.09.):** Vermutlich KEIN versteckter
AMD-spezifischer Kniff (Linux braucht für genau diesen Chip keinen), sondern
eine eigene, noch nicht gefundene Abweichung von der Spezifikation in unserer
Bring-up-Reihenfolge. Die unterschiedlichen Fehlercodes je Port (4, -1, -102)
sprechen für einen grundsätzlich nicht richtig laufenden Controller statt
eines einzelnen falschen Registerwerts.

## Bug B — Address Device schlägt fehl (AMD + Intel identisch)
Per zusätzlicher Diagnose bestätigt: Der Port-Link-State ist unmittelbar nach
dem Reset gesund (U0, connected, enabled, PRC gesetzt) — noch bevor überhaupt
adressiert wird. Schließt den Reset-Schritt selbst als Ursache aus.

**Ursprünglicher Fix (EP0-Ring-Reset):** über einen passenden gelösten
OSDev-Forenthread identifiziert — die `BSR=1`-Sondierungsphase lässt ihren
`GET_DESCRIPTOR`-Transfer das Software-EP0-Ring-Tracking
(`g->ep0_ring_index`/`cycle`) stillschweigend weiterlaufen, ohne es vor dem
echten `BSR=0` Address-Device-Kommando zurückzusetzen. Fix setzt
`g->ep0_ring_index=0`/`cycle=1` direkt nach einem erfolgreichen echten
Address Device zurück.

**Seitdem ergänzt:** Reset Endpoint Command (Spec 4.6.8/4.8.3) nach
fehlgeschlagener BSR-Sondierung, sowie Reset Device Command (Slot-Ebene)
zwischen BSR-Sondierung und echter Adressvergabe (aus einem echten
Linux-dmesg-Mitschnitt auf genau dieser Hardware abgeschaut).

**Status 06.09.: Auf Intel wirksam beobachtet** ("USB-Geräte leuchten") —
noch NICHT bestätigt, ob es bis zur vollständigen Enumeration kommt (Deskriptor
lesen, endgültige Adresse, Konfiguration setzen). Auf AMD kann der Fix nicht
sinnvoll beurteilt werden, weil Bug A vermutlich jede echte Transaktion von
vornherein verhindert.

Zusätzlich aus dem Linux-Quellcode übernommen (nicht als eigentlicher Bug-B-
Fix bestätigt, aber der Vollständigkeit halber drin): Doorbell-Register
Posted-Write-Flush; `DNCTRL`-Schreibzugriff (Device Notification Control,
Function-Wake-Bit) exakt analog Linux' `xhci_init()`.

## Diagnose-Tools
- `serial_debug_print`/`putc` spiegeln zusätzlich auf die Bildschirmkonsole,
  sobald diese bereit ist (`console_ist_bereit()`), da Hardware-Tests keinen
  COM-Port haben
- Interruptfreie Pause-Punkte (reines PS/2-Port-Polling) mit ~6s-Timeout-
  Fallback an zentralen Stellen des xHCI-Bring-ups
- Bildschirm-Clear vor dem Detail-Log und vor der finalen Port-Zusammenfassung,
  damit das Log nicht wegscrollt, bevor es fotografiert werden kann
- Pro-Port-Diagnostik: PORTSC direkt nach Reset vs. nach allen Versuchen,
  der tatsächliche xHCI-Completion-Code der BSR-Sondierung (nicht nur
  Erfolg/Fehlschlag), MSI-X-Fähigkeit, PCI-Power-Zyklus-Ergebnis,
  PAT-Index/Cache-Stärke UND Huge-Page-Splitting-Status der MFINDEX-Registerseite
  (`kernel.c`, xHCI-Init-Block — zeigt HUGE-Bit, NOCACHE, WRITETHROUGH einzeln)

Per Linux-`dmesg` bestätigt: Geräte, die während des Linux-Boots angeschlossen
werden, nutzen denselben PCI-Controller (Bus 0x0A), den unser OS auswählt —
schließt "falscher xHCI-Controller gewählt" als Erklärung aus.

## Ausdrücklich ausprobiert und wieder verworfen (kein Erfolg, teils sogar schädlich)
- **Doppelter Port-Reset** zwischen Sondierung und echter Adressvergabe (Linux'
  "neues Enumerationsschema" nachgebildet) — hat auf echter Hardware nichts gebracht
  UND hat QEMU kaputtgemacht. Vollständig zurückgebaut.
- **1 Sekunde statt 100ms Reset-Recovery-Zeit** — keinerlei Unterschied auf beiden
  echten Systemen. Zeit ist nachweislich nicht der limitierende Faktor.
- **500ms statt 10ms Wartezeit vor der MFINDEX-Prüfung** — MFINDEX bleibt trotzdem
  bei 0x0 stehen.
- **ACPI `_PS0`/`_ON` tatsächlich ausführen** — bräuchte einen AML-Interpreter,
  eigenes großes Projekt, zurückgestellt.
- **`XHCI_AMD_PLL_FIX`-Ansatz** — per Linux-Quellcode ausgeschlossen (nur ältere
  Southbridges, nur Laufzeit-Ruckler, nicht Bring-up).

## Nächste sinnvolle Schritte (bei Wiederaufnahme)
1. **Intel-Board: bis zur vollständigen Enumeration weitertesten** — der
   Reset-Endpoint-Fix zeigt dort echten Fortschritt ("USB-Geräte leuchten"),
   aber ob Deskriptor/Konfiguration auch klappen, ist noch offen. Das ist
   vermutlich der schnellste Weg zu einem ersten funktionierenden End-zu-Ende-
   Ergebnis auf ECHTER Hardware.
2. **AMD/Bug A gezielt:** Da ein versteckter AMD-Quirk per Linux-Quellcode
   ausgeschlossen wurde, liegt der Fehler wahrscheinlich in unserer EIGENEN
   Bring-up-Reihenfolge — ein systematischer Reihenfolge-Vergleich gegen
   Linux' `xhci_run()`/`xhci_start()` (nicht nur einzelne Register, sondern
   die exakte AUFRUFREIHENFOLGE) wäre der nächste logische Schritt.
3. Echtes Analyse-Equipment (USB-Protokoll-Analyzer) wäre der zuverlässigste
   nächste Schritt für Bug A, falls Schritt 2 nichts bringt — zeigt, was
   wirklich auf dem Draht passiert.
4. Falls ein drittes System mit anderem Chipsatz verfügbar wird: gleiche
   Diagnose durchlaufen lassen, Ergebnis vergleichen.
5. **Wichtig, seit dieser Session (10.09.):** Der PS/2-vs-USB-Konflikt (siehe
   `usbcfg.h`) kann xHCI standardmäßig überspringen, wenn eine PS/2-Maus
   bestätigt wird — vor jedem Hardware-Test sicherstellen, dass entweder die
   BIOS-PS/2-Emulation aus ist ODER "USB trotzdem verwenden" (Systemsteuerung
   > USB) angehakt ist, sonst kommt xHCI gar nicht erst zum Zug.

## Warum das schwer ist (Kontext für spätere Sessions)
QEMU emuliert nur die Spezifikation, nicht die tatsächlichen Eigenheiten realer
Chips. Reale Betriebssysteme (Linux/Windows) haben jahrzehntelange, teils NDA-
geschützte Herstellerkontakte und riesige Testflotten — beides steht einem
Hobby-OS-Projekt nicht zur Verfügung. Der 800er-AMD-Chipsatz ist zudem sehr neu;
selbst die Linux-Community hat für ganz neue Chips manchmal noch keine
dokumentierten Quirks. Das Fehlen einer Lösung ist kein Zeichen von Fehlern in
der bisherigen Arbeit — im Gegenteil, die Diagnose war systematisch und hat 18
echte, unabhängig bestätigte Bugs zutage gefördert, plus einen echten
Durchbruch auf der Intel-Seite.

---

## Neue Session: echter Linux-Kernelquellcode als Referenz (xhci.c/.h,
xhci-mem.c, xhci-ring.c, xhci-pci.c vom Nutzer bereitgestellt)

**Wichtig:** Diese Dateien wurden NICHT ins Projekt kopiert (passen technisch
nicht, hängen an hunderten Linux-eigenen Bausteinen) — nur als Nachschlagewerk
genutzt, um unseren eigenen Code gegen bestätigt lauffähigen echten
Treibercode abzugleichen.

**Falsche Fährte, der Vollständigkeit halber:** `0x43FC`/`0x43FD` (genau die
Chip-ID des AMD-Testboards) taucht in `xhci-pci.c` als "handled by
xhci-pci-prom21" auf — sah zunächst nach einem versteckten Spezialtreiber für
genau diesen Chip aus. Nachgeschlagen: `xhci-pci-prom21` ist NUR ein
Temperatursensor-Treiber für den Chipsatz (Auszug aus der echten
Patch-Beschreibung: *"AMD Promontory 21 (PROM21) xHCI controllers use generic
xHCI operation"*) — die USB-Funktion läuft komplett über den normalen
generischen Pfad. Kein Fund.

**Echter Fund — ERST-Schreibreihenfolge gedreht:** `xhci-mem.c:
xhci_add_interrupter()` schreibt nachweislich **ERSTBA vor ERDP** (ERDP ganz
zuletzt, über `xhci_set_hc_event_deq()`). Unser Code hatte das seit einer
früheren Session GENAU UMGEKEHRT (ERDP vor ERSTBA) — begründet mit
Forenlogik zur Auslegung von Spezifikationsabschnitt 5.5.2.3.2, nicht mit
bestätigt lauffähigem Treibercode. `XHCI_FIX_ERST_ORDER` in `xhci.c` jetzt so
umgestellt, dass Wert `1` die Linux-bestätigte Reihenfolge (ERSTBA→ERDP)
aktiviert — die Bedeutung des Flags hat sich gedreht, der Zahlenwert blieb
bei 1. Da Command-Completions (Address Device, Bug B) UND alle Events
(einschließlich der MFINDEX-Wrap-Events, Bug A) über genau diesen Ring
laufen, könnte das beide Bugs gleichzeitig betreffen — aber **noch nicht auf
echter Hardware getestet.**

**Nächster Schritt:** Mit dem aktuellen Stand (ERST-Reihenfolge gedreht, plus
alle bisherigen Fixes) auf beiden Boards neu booten und Diagnosebildschirm
fotografieren.

---

## Hardware-Test der ERST-Reihenfolge (dieselbe Session, kurz danach)

**Ergebnis: negativ.** MFINDEX bleibt exakt bei `0 -> 0`, identisch zu vorher
(AMD-Board, `Vendor=0x1022 Device=0x43FC`). Die ERST-Reihenfolge war also
NICHT die Ursache — ehrlich als ausgeschlossen dokumentiert, nicht
stillschweigend fallengelassen.

**Neuer Datenpunkt aus diesem Test, der weiterhilft:** `IMAN=0x3` (Interrupt
Pending GESETZT) und `USBSTS=0x18` (PCD gesetzt) — der primäre Interrupter
hat also MINDESTENS EIN Event verarbeitet (vermutlich das Port-Status-Change-
Event vom Reset). Command-/Event-Verarbeitung funktioniert demnach zumindest
teilweise — nur der rohe MFINDEX-Zähler selbst tickt nie. Spricht dafür, dass
MFINDEX von einer eigenen, vom generischen Event-/Kommando-Pfad getrennten
internen Takt-/PLL-Domäne kommt.

**Zusätzlich in dieser Runde geprüft (alle fünf echten Treiberdateien:
xhci.c/.h, xhci-mem.c, xhci-ring.c, xhci-pci.c) und ausgeschlossen:**
- **AMD-PLL-Quirk** (`usb_amd_quirk_pll_check()`) — greift laut Quellcode nur
  für `SB700`(Rev≤0x3B)/`SB800`/`Hudson2`/`Bolton`, also Southbridge-
  Generationen von vor 2015. Der 800er-Chipsatz/Promontory-21 fällt da nicht
  rein; inhaltlich geht's beim Quirk ohnehin nur um Isochron-Stottern im
  Betrieb, nicht ums Bring-up.
- **`xhci-pci-prom21`** — sah zunächst nach einem versteckten Spezialtreiber
  für genau diese Chip-ID (`0x43FC`/`0x43FD`) aus. Tatsächlich nur ein
  Temperatursensor-Glue-Treiber, USB-Betrieb läuft laut Originalbeschreibung
  komplett über den generischen Pfad.
- **IMOD (Interrupt-Moderation)** — bei uns nicht gesetzt, betrifft aber nur
  Interrupt-Timing, nicht das MFINDEX-Zählen selbst.
- **Halt-vor-Reset-Reihenfolge** — bereits korrekt implementiert (USBCMD=0
  schreiben, auf STS_HALTED warten, ERST DANN HCRESET), exakt wie Linux'
  `xhci_halt()`+`xhci_reset()`.

**Weitere Änderung, ebenfalls getestet gegen Linux' echte `xhci_init()`:**
CONFIG→Command-Ring(CRCR)→DCBAAP→DNCTRL→Event-Ring — unser Code hatte
DCBAAP vor dem Command-Ring (was die reine Spezifikation, Abschnitt 4.2, so
empfiehlt), Linux macht es umgekehrt. Beide Register sind voneinander
unabhängig, diese Abweichung ist nach bestem Wissen folgenlos — trotzdem auf
Linux' Reihenfolge umgestellt, da kostenlos zu testen.

**Neu: `_PS0` jetzt per AML-Interpreter tatsächlich AUSGEFÜHRT statt nur
gelesen.** Eine frühere Session hatte `_PS0`/`_ON` des xHCI-ACPI-Geräts nur
von Auge im DSDT-Bytecode gelesen ("nur ein Debug-POST-Code an Port 0x80,
kein GPIO/EC") und als Sackgasse verworfen, weil kein AML-Interpreter
existierte. Jetzt gibt es einen (Stufe 1-5, siehe AML_STATUS.md) —
`xhci_acpi_ps0_versuchen()` in `xhci.c` sucht das ACPI-Gerät über `_ADR`
(Device<<16|Function, erster Treffer, keine Bus-Validierung — dieselbe
Einschränkung wie beim Touchpad-Code) und ruft `_PS0` vor jeglichem eigenen
Reset auf. **Noch nicht auf echter Hardware getestet.**

**Ehrlicher Zwischenstand:** Nach einem wirklich erschöpfenden Abgleich der
kompletten Registrierungsreihenfolge gegen fünf echte, vom Nutzer
bereitgestellte Linux-Kernquelldateien bleibt MFINDEX das einzige
Kernrätsel. Alles andere (Commands, Events, Port-Resets) funktioniert
zumindest teilweise. Die verbleibenden zwei ungetesteten Kandidaten (CONFIG/
CRCR-Reihenfolge, `_PS0`-Ausführung) sind beide eher schwach begründet als
die vorherigen — ehrlich gesagt könnte die Ursache jenseits dessen liegen,
was in Software überhaupt sichtbar/beeinflussbar ist (z.B. eine
Firmware-/AGESA-Eigenheit dieses sehr neuen Chipsatzes).

---

## Fundamentalerer Fund: Controller-AUSWAHL statt Bring-up-Reihenfolge

Nachdem die komplette Registerreihenfolge durchgeprüft war (s.o.) und nichts
Neues mehr zutage förderte, ein Schritt zurück: **das Log zeigt "xHCI-
Kandidaten gefunden: 4"** — vier separate xHCI-PCI-Funktionen auf diesem
AMD-Board (normal bei modernen Chipsätzen: oft eine Funktion für
CPU-eigene Ports, mehrere für Chipsatz-Ports). Unser Code wählt bisher
einfach die ERSTE im PCI-Bus-Scan (`pci_finde_klasse(0x0C,0x03,0)`
gefolgt vom ersten Treffer mit `prog_if==0x30`) — **ohne jede Prüfung, ob
das auch die Funktion ist, an der die physischen Ports hängen.**

**Hypothese:** Falls unsere gewählte Funktion nicht die "bestückte" ist,
programmiert sich diese trotzdem sauber (erklärt, warum CONFIG/DCBAAP/
Command-Ring/Events alle plausibel wirken), aber die Firmware/AGESA hält
den internen Mikroframe-Timer für eine nicht aktiv genutzte Funktion
absichtlich angehalten — würde GENAU das beobachtete Muster erklären
(alles programmierbar, MFINDEX aber tot).

**Umgesetzt (rein diagnostisch, KEINE Änderung an der Auswahl selbst):**
`xhci_init()` schreibt jetzt für den gewählten UND alle weiteren
Kandidaten Bus:Device.Function + Vendor:Device ins Log. Absichtlich noch
kein automatisches Durchprobieren aller 4 Controller — das wäre ein
größerer struktureller Eingriff (die gesamte Bring-up-Logik hängt an
statischen globalen Zustandsvariablen für GENAU einen Controller), erst
sinnvoll, wenn die Diagnosedaten die Hypothese stützen.

**Nächster Schritt:** Boot-Test, Log fotografieren. Falls möglich: mit
einem echten Linux (Live-USB o.ä.) auf demselben Board `lspci -nnk`
laufen lassen und vergleichen, welche der 4 Bus:Device.Function-Kombinationen
dort den tatsächlich funktionierenden USB-Controller darstellt (der, an
dem Maus/Tastatur laut Linux hängen). Stimmt unsere Wahl nicht überein,
ist das sehr wahrscheinlich die Ursache — dann lohnt sich der größere
Umbau zu "alle Kandidaten durchprobieren, bis MFINDEX zaehlt".

---

## Umgesetzt: automatisches Durchprobieren aller xHCI-Kandidaten

Der Nutzer äußerte die (plausible) Hypothese, dass die Chipsatz-Architektur
für eine bestimmte Anzahl "echter" aktiv genutzter Controller ausgelegt ist
und unsere bisherige "nimm einfach den ersten im PCI-Bus-Scan"-Wahl auf
einer nicht aktiv genutzten Funktion landen könnte — statt auf den nächsten
Boot-Test zu warten, direkt umgesetzt:

**Struktureller Umbau:** `xhci_init()` wurde in zwei Funktionen aufgeteilt:
- `xhci_versuch_controller()` (vormals der komplette Inhalt von
  `xhci_init()`) — bringt GENAU EINEN übergebenen Controller hoch, meldet
  über einen Ausgabeparameter, ob dessen MFINDEX tatsächlich zählt.
- `xhci_init()` (neu) — sammelt ALLE xHCI-PCI-Funktionen (`xhci_kandidaten_sammeln()`),
  loggt sie vollständig (Bus:Device.Function + Vendor:Device), und probiert
  sie der Reihe nach vollständig durch, bis einer MFINDEX zeigt. Zeigt
  keiner Aktivität, bleibt der zuletzt versuchte Zustand aktiv (kein
  schlechterer Ausgangspunkt als vorher).

Port-Enumeration/Address-Device-Logik (separate Funktion, unverändert) läuft
danach wie gehabt mit dem Zustand, den `xhci_init()` als aktiv hinterlässt —
kein Anpassungsbedarf dort, da beide Funktionen sich dieselben statischen
Modul-Register-Zeiger teilen.

**Noch nicht auf echter Hardware getestet.** Falls dies Bug A tatsächlich
löst, wäre das der bisher bedeutendste Fund in der gesamten Bug-Jagd —
falls nicht, bestätigt das Log jetzt zumindest zweifelsfrei, ob alle 4
Kandidaten gleichermaßen kein MFINDEX zeigen (was die Hypothese
widerlegen würde) oder ob tatsächlich einer davon funktioniert (was sie
bestätigen würde).

---

## Neuer Ansatz aus einem Nutzer-Einwand: `_OSI`

Auf den Einwand "es funktioniert doch nachweislich auf meinem anderen
Betriebssystem, mit denselben Controllern" — vollkommen berechtigt, und er
führt auf eine bisher übersehene Stelle: **`_OSI`**.

Fast jedes moderne BIOS/AGESA fragt in seinem ACPI-Code Dinge wie
`If (_OSI("Windows 2020")) { ... }` ab, um zwischen einem modernen und
einem älteren/generischen Initialisierungspfad zu verzweigen — inklusive
möglicher Takt-/Power-Einstellungen. Windows UND Linux beantworten das
praktisch immer mit "ja" (Linux tut das ausdrücklich und dokumentiert in
seiner eigenen `osi_setup_ids`-Tabelle, um vom Hersteller den best
unterstützten Codepfad zu bekommen). Unser Interpreter hatte `_OSI`
bisher gar nicht implementiert — jeder `If(_OSI(...))`-Zweig wäre als
"Objekt nicht gefunden" abgebrochen, was `_PS0`/`_INI`-Methoden in den
generischen/älteren Zweig zwingen könnte, während das andere,
nachweislich funktionierende Betriebssystem den modernen Zweig bekommt.

**Umgesetzt:**
- `_OSI(String)` in `aml_exec.c` als vom Host bereitgestellte Pseudo-
  Methode abgefangen — beantwortet jede `"Windows ..."`-Anfrage sowie das
  wörtliche `"Linux"` mit "ja", alles andere ehrlich mit "nein" (kein
  Rateversuch bei unbekannten Strings). Getestet: 3 Prüfungen (bekannte
  Windows-Version, "Linux", unbekannter String), alle bestanden.
- `xhci_acpi_ps0_versuchen()` erweitert: ruft jetzt zusätzlich `\_SB._INI`
  (global, einmalig pro Boot — nicht pro Kandidat-Versuch, trotz der
  neuen Retry-Schleife über mehrere Controller) UND die `_INI`-Methode
  des gefundenen xHCI-ACPI-Geräts selbst auf, VOR `_PS0` (entspricht der
  ACPI-Spezifikation, 6.5.3: `_INI` ist Teil der Geräteerkennung, vor
  Power-Management-Methoden).

**Noch nicht auf echter Hardware getestet.** Falls irgendwo im DSDT dieses
Boards ein `_OSI`-Check das Takt-/Power-Setup für die xHCI-Funktion
gate-hält, sollte das jetzt greifen.

---

## Fund durchs bloße Überfliegen des Quellcodes (statt gezielter Suche)

Auf Anregung des Nutzers ("überfliege den Quellcode, so findet man öfters
Fehler") — statt mit einer Hypothese im Kopf gezielt zu suchen, einfach
durch bisher nicht angeschaute Bereiche gelesen:

**Ausgeschlossen (stimmt bit-genau mit echtem Linux überein):** Input-
Context-Bitlayout (Slot-Context, EP0-Context), Address-Device-Kommando-TRB-
Konstruktion, Completion-Event-Auswertung (Slot-ID/Completion-Code-Position),
Reset-Recovery-Zeit, DCBAA-Indizierung/-Reihenfolge, TRB_IDT-Bit bei
Setup-Stage-TRBs, Root-Hub-Port-Nummer (0→1-basiert-Umrechnung — dieser
Bug war schon in einer früheren Session gefunden und gefixt).

**Echter Fund:** `auf_command_completion_warten()` und die Transfer-Event-
Warteschleife in `control_transfer_kern()` — beide zählten eine feste
**Iterationszahl** (5.000.000), nicht echte Zeit. Exakt dieselbe Bugklasse,
die beim Port-Reset-Warten auf dieser Hardware bereits nachweislich zu kurz
war (siehe weiter oben: der Port landete im Link-State "Disabled" statt
sich zu stabilisieren, bis auf eine echte 500ms-Zeitmessung umgestellt
wurde). `auf_command_completion_warten()` ist GENAU die Funktion, über die
Address Device auf seine Antwort wartet — und dort tritt Bug B auf.

**Eigener Fehler unterwegs gefangen, bevor er ausgeliefert wurde:** Der
naheliegende erste Fix-Versuch (`timer_get_ticks()` für eine echte
500ms-Grenze) wäre selbst kaputt gewesen — `xhci_init()` läuft komplett vor
`sti()`, aber `tick_count` wird nur im Timer-INTERRUPT hochgezählt und hätte
sich während der gesamten Wartezeit nie bewegt (effektiv eine Endlosschleife
statt eines Timeouts). Beim Kompilieren wäre das nicht aufgefallen — nur
beim tatsächlichen Hardware-Test. Stattdessen: dasselbe interruptunabhängige
Poll-Muster wie beim schon gefixten Port-Reset (`timer_busy_delay_ms()` in
einer Zählschleife, PIT-Kanal-2-Polling, kein Interrupt nötig).

**Noch nicht auf echter Hardware getestet.** Falls diese Zeitmessung
tatsächlich zu kurz war, um auf sehr schnellen/sehr langsamen realen
Prozessoren zuverlässig auf die Command-Completion zu warten, sollte Bug B
davon betroffen sein — auf BEIDEN Plattformen (Intel und AMD), da die
Ursache generisch im Wartemechanismus liegt, nicht in einer
herstellerspezifischen Eigenheit.


---

## PORTSC-Fund (24.09.): Port-Spannung wird nach jedem Reset selbst abgeschaltet

**Quelle des Fundes:** kein neuer Linux-Abgleich, sondern erneutes Lesen des
eigenen Port-Reset-Pfads mit Blick auf *Schreibzugriffe* auf PORTSC (bisher
wurde vor allem auf Lesewerte und Reihenfolgen geschaut).

**Fehler 1 — `PP=0` beim Quittieren von PRC (Bug-B-Hauptkandidat).**
`port_reset_impuls()` quittierte den Reset-Abschluss mit
`mmio_w32(PORTSC, abschluss_bit)`, also einem Wert, in dem **alle anderen
Bits 0** sind — auch `PP` (Bit 9, RWS). Auf Controllern mit Port Power
Control (`HCCPARAMS1.PPC=1`) schaltet das Schreiben von `PP=0` den Port ab.
Das Gerät verliert die Spannung direkt nach dem Reset, genau wenn es auf
Address Device / GET_DESCRIPTOR antworten müsste → `USB Transaction Error`
bzw. Timeout. Das erklärt:
- warum Bug B auf AMD *und* Intel identisch auftritt (kein Chipsatz-Detail),
- die frühere Beobachtung „PORTSC zeigt nach einem Fehlversuch `PP=0`“
  (dort fälschlich auf den Controller geschoben, siehe Kommentar in
  `port_reset_impuls()`),
- die Maus, deren LED nie wieder anging,
- warum QEMU nichts merkt (modelliert keine Port-Spannung).
Linux schreibt hier `xhci_port_state_to_neutral(temp) | PORT_RC`.

**Fehler 2 — `PED` (Bit 1, RW1C) wurde beim Read-Modify-Write mitgeschrieben.**
`portsc_schreiben_ohne_wc()` maskierte nur die Änderungsbits 17–23, nicht
`PED`. Eine gelesene `PED=1` zurückzuschreiben *deaktiviert* den Port.
Betraf das Setzen von `PP` und den Reset-Anstoß selbst.

**Fix:** neue Maske `XHCI_PORTSC_NEUTRAL_MASK` (= Linux `XHCI_PORT_RO |
XHCI_PORT_RWS` = `0x4E00FFE9`), Helfer `portsc_neutral_lesen()`; alle drei
Schreibstellen nutzen ihn und ODERn nur noch das eine gewollte Bit dazu.
Schalter `XHCI_FIX_PORTSC_NEUTRAL` (Standard 1) für isolierte Testläufe.
Getestet nur in einem nativen Minimalmodell (Bitverhalten), **nicht** auf
echter Hardware.

## Bug A: MFINDEX-Messung ist möglicherweise ein Messartefakt

MFINDEX wird bisher ausschließlich direkt nach `RS=1` gemessen — dann sind
nach HCRST alle Root-Ports noch deaktiviert. Die Spezifikation erlaubt das
Anhalten des Zählers ohne aktiven Port (`EU3S`), und Linux benötigt MFINDEX
für Control/Bulk/Interrupt gar nicht. „MFINDEX steht still ⇒ keine
Bus-Transaktion möglich“ war nie belegt.
**Neu:** `xhci_mfindex_nach_reset_loggen()` misst MFINDEX zusätzlich nach
jedem Port-Reset (Zeile `Port NN nach Reset: PORTSC=… MFINDEX a -> b`).
- zählt er dort → Bug A war ein Messartefakt, Bug A und B wären dieselbe
  Fehlerklasse (Port-Reset-Pfad),
- steht er auch dort still → Bug A ist echt und bleibt offen.

**Kandidatenwahl geändert:** Auswahlkriterium ist nicht mehr „MFINDEX zählt“,
sondern „mindestens ein Port mit angeschlossenem Gerät“ (Ports werden dafür
wie bei einem echten Hub-Start eingeschaltet). Vorher blieb bei „keiner
zählt“ der **zuletzt** versuchte Kandidat aktiv — also nicht der erste
(Bus 0x0A), den Linux nachweislich benutzt. Ohne Treffer wird jetzt wieder
Kandidat 1 hochgefahren.

## Nächster Test (beide Boards)
1. Log mit den neuen Zeilen fotografieren: `Kandidat N: Ports mit Gerät = …`
   und `Port NN nach Reset: … MFINDEX …`.
2. Auf dem Intel-Board zusätzlich prüfen, ob es jetzt bis zur vollständigen
   Enumeration kommt (Deskriptor, Adresse, Konfiguration, HID-Reports).
3. Zur Isolation: `XHCI_FIX_PORTSC_NEUTRAL` auf 0 setzen — verschwindet die
   Wirkung, ist der Fix die Ursache.


---

## Ergebnis Hardware-Test AMD (24.09., nach dem PORTSC-Fix)

**Beide Bugs auf dem AMD-Board (B850 Pro-A) erledigt.**

- **Bug B behoben:** Ports 7, 10 und 11 (Maske `0xC80`) — genau die, die vorher
  mit Code 4 / -1 / -102 scheiterten — enumerieren jetzt alle erfolgreich
  („Enumeration erfolgreich: 0xC80“). Vier Geräte erkannt: Massenspeicher
  (Samsung `04E8:1A23`), Hub (Genesys `05E3:0610`), Video-Klasse
  (Microdia `0C45:2283`), Bluetooth-Adapter (MediaTek `0E8D:0616`).
- **Bug A war ein Messartefakt:** `Port 07 nach Reset: PORTSC=0x00020E03
  MFINDEX 0x056E -> 0x0596 (zaehlt)` — 40 Ticks in 5 ms = exakt 125 µs pro
  Mikroframe. Der Zähler läuft, sobald ein Port aktiv ist; die Messung direkt
  nach `RS=1` (alle Ports deaktiviert) war irreführend. Die gesamte
  MFINDEX-Jagd (PAT/UC, MSI-X, FLR, IOMMU, ...) hat also nie ein echtes
  Problem verfolgt. Die Meldung im Bring-up-Log wurde entsprechend entschärft.
- **Kandidatenwahl:** `Kandidat 1: Ports mit Geraet = 03` — Bus 0x0A, wie von
  Linux benutzt.
- Nicht zweifelsfrei isoliert, ob allein der `PP=0`-Fix wirkt oder das
  Zusammenspiel mit den übrigen Fixes; Kontrolle wäre ein Testlauf mit
  `XHCI_FIX_PORTSC_NEUTRAL 0` (optional).
- **Offen:** Intel-Board erneut testen; auf dem AMD-Board war kein
  HID-Gerät (Klasse 3) unter den erkannten — HID-Betrieb per USB dort noch
  nicht gesehen.


---

## Mehr-Controller-Unterstützung (24.09., nach dem AMD-Test)

**Anlass:** Auf dem B850 Pro-A enumeriert der gewählte Controller (Bus 0x0A,
Chipsatz) sauber — aber nur Massenspeicher, Hub (+ Kind) und Bluetooth.
Tastatur und Maus (hinten am Board) tauchten nie auf: sie hängen an einem
der drei *anderen* xHCI-Controller (die Rückseite ist auf Chipsatz und CPU
verteilt). Bisher lief immer genau einer.

**Umbau (`xhci.c`, `usb.c`, `kernel.c`):**
- Gesamter Controller-Zustand in `struct xhci_ctrl`; `cc` zeigt auf den
  aktiven. Die alten Variablennamen sind als Makros auf `cc->s_…` gelegt,
  damit der übrige Code unverändert blieb (Feldnamen mit Präfix `s_`).
- Die bisherigen öffentlichen Funktionen heißen intern `…_c`
  (Einzel-Controller-Logik, unverändert). Die öffentlichen Namen sind
  dünne Wrapper, die zuerst den Controller wählen: Ports über eine
  durchnummerierte Liste (*virtuelle Ports*, `s_port_basis`), Geräte über
  ihre (global eindeutige) USB-Adresse, Adresse 0 über den Controller des
  zuletzt zurückgesetzten Ports (`enum_ctrl`).
- `xhci_init()` fährt jeden Kandidaten hoch, der anläuft, und behält alle.
  Nur der erste bekommt die interaktiven 6-s-Pausen. Auswahlkriterium
  (Geräte / MFINDEX) entfällt.
- `usb.c`: Portschleife nicht mehr auf 32 begrenzt; `USB_MAX_GERAETE` 8 → 16.
- Bildschirm-Zusammenfassung: eine Zeile je Controller, Port-Details nur für
  Controller mit angeschlossenen Geräten (Portnummern dort lokal).
- Schalter `XHCI_MEHRERE_CONTROLLER` (Standard 1); 0 = altes Verhalten.

**Risiko / ehrlicher Stand:** Nur Syntax geprüft, nie gebaut oder gebootet.
Die drei anderen Controller des B850 Pro-A wurden **noch nie** hochgefahren —
ein Bring-up-Problem dort ist möglich (dann zuerst `XHCI_MEHRERE_CONTROLLER 0`
zum Gegenprüfen). QEMU und das Intel-Board (je ein Controller) sollten sich
nicht ändern: virtuelle Portnummer = lokale Portnummer.

**Nächster Test (AMD):** Zusammenfassung fotografieren — Zeilen
`Controller N: … Ports=… Geraete-Maske=…`. Tastatur/Maus sollten in der
Geräteliste als Klasse 0x3 erscheinen und reagieren.


### Erster Mehr-Controller-Test (AMD, 24.09.): Controller 2 tot → Triple Fault

Controller 1 (Bus 0x0A) lief wie zuvor durch (`Ports mit Geraet = 03`).
Controller 2 (BAR0 `0xF4500000`) las **nur Einsen**: `Extended Cap: ID=0xFF
Offset=0xFFFC` — der Capability-Zeiger `0xFFFF * 4` lag weit außerhalb des
gemappten MMIO-Bereichs → Page-Fault → Triple Fault (roter Balken).
Ursache des toten MMIO unklar (Funktion abgeschaltet? per ACPI stromlos?
Speicher-Decode aus?).

**Fix:** Plausibilitätsprüfung direkt nach dem ersten MMIO-Zugriff
(CAPLENGTH, HCIVERSION, HCSPARAMS1); ein Controller, der nur Einsen liefert,
wird übersprungen (mit Diagnose-Zeile `PCI-Command=… CAPLENGTH=…
HCIVERSION=…`). Beide Extended-Capability-Schleifen brechen bei
Zeigern ≥ 0x8000 oder `0xFFFFFFFF` ab.


### QEMU: „Tastatur geht nicht“ (24.09.) — kein Regressionsfehler

Serieller Log zeigte `USB uebersprungen (PS/2-Maus bestaetigt)` und
`Keine SYSTEM.DAT - Ersteinrichtung`: Nach `make clean && make` fehlte die
Datei `C:\SYSTEM\USBCFG.DAT` („USB trotzdem verwenden“). QEMU hat immer eine
PS/2-Maus, also wird USB absichtlich übersprungen (siehe `usbcfg.h`). Weil
QEMU Tastaturereignisse vermutlich an das zuletzt angelegte Eingabegerät
schickt (die `usb-kbd`), bekam das Gastsystem gar keine Tasten mehr.
**Fix:** `make test-usb` / `make debug-usb` benutzen jetzt
`build/win95os-usbtest.img` — eine Kopie des Images mit vorbelegter
`USBCFG.DAT`. Das normale (Hardware-)Image bleibt unverändert.


### Zwei weitere Funde beim ersten echten `make test-usb`-Lauf (24.09., diese Sitzung)

**1. Gefundener, eigenständiger Bug: `USBCFG.DAT` wird zu früh gelesen —
der "USB trotzdem verwenden"-Schalter in der Systemsteuerung hat noch NIE
gewirkt, weder in QEMU noch auf echter Hardware.**

`usb_einstellungen_laden()` (kernel.c, direkt vor der xHCI/UHCI-Auswahl)
läuft **bevor** `vfs_init()` und weit bevor `vfs_laufwerk_mounten('C', …)`
(erst beim ATA/AHCI/NVMe-Abschnitt, hunderte Zeilen später). `vfs_open()`
schlägt also immer fehl (kein gemountetes Laufwerk), `usb_einstellungen_laden()`
fällt in diesem Fall auf die sichere Vorgabe (0) zurück — der gespeicherte
Wert wird nie gesehen. Das erklärte, warum mein vorbereitetes
`win95os-usbtest.img` (mit korrekt geschriebener `USBCFG.DAT`, per `mdir`/
`mtype` verifiziert: Datei da, Inhalt `01 00 00 00`) beim Testlauf trotzdem
"USB uebersprungen" zeigte.

Für DIESEN Testlauf habe ich das nur lokal mit einem
`#ifdef WIN95OS_QEMU_USBTEST_FORCE` umgangen (Kernel einmalig mit
`-DWIN95OS_QEMU_USBTEST_FORCE` gebaut, danach `kernel.c` wieder auf den
Originalzustand zurückgesetzt — im ausgelieferten Tarball ist davon nichts
mehr drin). Die eigentliche Ordnungs-Bug bleibt ungefixt, weil eine echte
Lösung eine Entscheidung braucht (siehe unten) und nicht in den xHCI-Bug-
Auftrag gehört, den du mir gegeben hast.

*Warum das noch niemandem aufgefallen ist:* Auf Hardware ohne PS/2-Maus
(oder ohne bestätigte PS/2-Maus) betrifft es nichts — dort läuft xHCI immer.
Es betrifft nur den Fall "PS/2-Maus funktioniert UND ich will USB trotzdem
erzwingen" — genau der QEMU-Testfall, den es vorher nie gab.

*Möglicher Fix (nicht umgesetzt, deine Entscheidung):* Den Lade-Aufruf und
die Skip-Entscheidung von der eigentlichen Controller-Initialisierung
trennen — d.h. xHCI/UHCI immer initialisieren (Hardware anfassen ist an
sich unschädlich), aber erst NACH dem C:-Mount entscheiden, ob die
Geräte-Enumeration (`usb_hc_registrieren()` + `usb_init()`) angestoßen
wird oder nicht. Das würde den Boot-Ablauf umstrukturieren — deshalb hier
nur dokumentiert, nicht angefasst.

**2. Echter, jetzt gefixter Bug in meiner eigenen Plausibilitätsprüfung
(Triple-Fault-Fix von heute): `HCIVERSION` kam unter QEMU immer als
`0x0000` zurück und ließ den sonst gesunden `qemu-xhci`-Controller als
"tot" aussehen.**

Ursache: `CAPLENGTH` (Byte 0) und `HCIVERSION` (Bytes 2–3) sind laut
xHCI-Spec EIN gemeinsames 32-Bit-Register (Byte 1 reserviert) — ich hatte
sie als zwei getrennte Zugriffe unterschiedlicher Breite gelesen (8-Bit,
dann 16-Bit an Offset+2). Unter QEMU kam `CAPLENGTH=0x40` korrekt an,
`HCIVERSION` aber immer `0x0000` — meine neue Plausibilitätsprüfung
(`hciversion < 0x0090`) hat den Controller deshalb fälschlich übersprungen.
**Fix:** ein einzelner 32-Bit-Read auf Offset 0x00, `caplength`/`hciversion`
per Software aus dem einen Wert extrahiert (siehe Kommentar im Code). Das
ist der spec-konforme, portablere Weg und war ohnehin nie hardware- oder
QEMU-getestet — reiner Vorteil, kein Kompromiss.

**Ergebnis nach beiden Fixes (mit dem lokalen `WIN95OS_QEMU_USBTEST_FORCE`-
Hack, um am Systemsteuerung-Bug vorbeizukommen):** vollständiger
`make test-usb`-Lauf, kein Absturz, alle vier QEMU-USB-Geräte enumeriert:

- Massenspeicher (`VID=46F4`) — als Laufwerksbuchstabe eingehängt
- Hub (`VID=0409 PID=55AA`, 8 Ports)
- Maus (`VID=0627 PID=0001`, HID-Protokoll 0x02)
- Tastatur (`VID=0627 PID=0001`, HID-Protokoll 0x01)

Damit ist bestätigt: der Mehr-Controller-Umbau verhält sich in QEMUs
Einzel-Controller-Fall wie vorher (keine Regression), der PORTSC-Fix stört
nichts, und die neue Plausibilitätsprüfung überspringt jetzt nur noch
wirklich tote Controller. Die drei zusätzlichen Controller des B850 Pro-A
sind damit aber weiterhin ungetestet — das geht nur auf der echten
Hardware.


### Erster Hardware-Test mit allen bisherigen Fixes (24.09., Intel-Board):
Controller 2 korrekt übersprungen (kein Triple Fault mehr!), 4 Geräte
enumeriert inkl. Maus (Razer, VID=0x1532) und Tastatur (Holtek, VID=0x4D9)
mit eingerichtetem Interrupt-Endpunkt. **Aber:** Maus reagierte nur ein
paar Sekunden, dann Stillstand — kein Absturz, einfach keine Bewegung mehr.

**Ursache gefunden: Link-TRB im Interrupt-Ring bekam das FALSCHE
Cycle-Bit.** Der Interrupt-Ring hat nur 7 nutzbare Plätze
(`XHCI_INTERRUPT_RING_TRBS=8`) — nach ein paar Sekunden echter
Mausbewegung ist eine volle Runde durch den Ring gelaufen, und genau da
lag der Fehler: Ein Link-TRB muss beim Durchlaufen laut xHCI-Spezifikation
das Cycle-Bit der GERADE ZU ENDE GEHENDEN Runde tragen (die Hardware
vergleicht es mit ihrem aktuellen Consumer-Cycle-State, der sich erst
NACH dem Durchlauf ändert) — der bisherige Code hat dem Link-TRB
faelschlich schon das Cycle-Bit der NÄCHSTEN Runde gegeben, weil er
denselben "flip"-Wert wie für den gerade neu bestückten Datenslot
verwendet hat. Die Hardware hielt den Ring dadurch schon nach der
allerersten Runde für ungültig/leer und blieb am Link-TRB für immer
hängen — lautlos, kein Fehler-Event, genau das gemeldete Symptom.
**Fix:** Link-TRB bekommt jetzt explizit das alte (gerade zu Ende gehende)
Cycle-Bit (`alter_cycle`), nicht das geflippte. Nur mit einer echten,
sich bewegenden Maus auf Hardware zu testen (QEMU generiert ohne
Host-Eingabe keine Bewegungsberichte) — bitte erneut prüfen, ob die Maus
jetzt durchgehend reagiert, auch nach mehreren Minuten Bewegung.


### ACPI Power-Resource-Aktivierung für Maus/Tastatur am Mainboard-USB-Anschluss (25.09.)

**Gemeldetes Symptom:** Maus/Tastatur funktionieren nur an den USB-Ports
des PC-Gehäuses (vermutlich hinter dem internen Genesys-Hub), aber NICHT
am direkten Mainboard-Rear-I/O-Anschluss.

**Vermutete Ursache (extern recherchiert, passt zu einem bekannten
AM5-Plattform-Verhalten):** Manche Boards haben mehrere xHCI-PCI-
Funktionen, von denen die Firmware nicht alle standardmäßig in D0
(voll eingeschaltet) belässt — manche bleiben in D3cold, bis ein
Betriebssystem die zugehörige ACPI-Power-Resource aktiviert
(`_PR0`-Liste auswerten, `_ON`/`_PS0` aufrufen). Windows/Linux machen
das automatisch beim Geräte-Enumerieren; unser von Grund auf
geschriebenes Betriebssystem hatte bisher nur einen bus-blinden
Best-Effort-Versuch (`xhci_acpi_ps0_versuchen()`), der bei
mehrdeutigen Device/Function-Nummern hinter verschiedenen PCI-Brücken
das falsche ACPI-Gerät treffen konnte.

**Fix (kernel/xhci.c):** Neue Funktionen `pci_bruecken_kette_ermitteln()`
und `acpi_pfad_fuer_pci_ermitteln()` rekonstruieren die ECHTE
PCI-Brücken-Kette von Bus 0 bis zum Ziel-Controller (über das
Secondary-Bus-Number-Register jeder gefundenen PCI-zu-PCI-Brücke,
Konfig-Offset 0x19) und laufen diese Kette Schritt für Schritt im
ACPI-Namespace-Katalog ab (`_ADR`-Abgleich pro Sprung, ausgehend von
`\_SB.PCI0`). Das behebt die Verwechslungsgefahr des alten
Verfahrens bei mehrstufiger Bus-Topologie. Schlägt die bus-bewusste
Auflösung fehl (z.B. weil der AML-Katalog wegen eines Parse-Abbruchs
unvollständig ist), fällt der Code automatisch auf das alte,
bus-blinde Verfahren zurück — kein Rückschritt, nur ein zusätzliches
Sicherheitsnetz.

**Dabei gefundener und behobener Parse-Abbruch:** Genau der eine
dokumentierte "1 TermList-Ebene(n) vorzeitig abgebrochen"-Abbruch aus
dem Hardware-Log (siehe oben) ließ sich jetzt mit einer neuen
Diagnose-Ausgabe (`Opcode=... Ext=... Pos=...`) exakt lokalisieren:
**`Ext=0x83`, das ist `ProcessorOp`** — ein seit ACPI 6.0 offiziell
veralteter, aber in der Praxis (u.a. in QEMUs eigenem DSDT für seine
CPU-Objekte) immer noch weit verbreiteter Opcode, der im Interpreter
komplett fehlte. In QEMU selbst reproduziert und bestätigt behoben:
vor dem Fix erschien exakt eine Abbruchzeile im Log, nach dem Fix
keine einzige mehr (0 Abbrüche, `kernel/aml.c`, neuer Fall
`AML_EXT_PROCESSOR` in `termlist_parsen()`, behandelt wie
`Device()`/`PowerResource()` als scope-artiges Konstrukt mit 6
Kopf-Bytes vor der TermList: ProcID(1)+PblkAddr(4)+PblkLen(1)).
Das ist zwar nicht zwingend derselbe Abbruch, der auf dem echten
B850-Board auftrat (jedes Board hat sein eigenes DSDT), aber
`Processor()` ist auf x86-Boards mit mehreren CPU-Kernen extrem
verbreitet — sehr wahrscheinlich exakt die gleiche Ursache.

**Zusätzlich ergänzt (kernel/aml.c, `termarg_ueberspringen()`):**
Coverage für bisher komplett fehlende, aber gängige AML-Opcodes, die
auf anderen Boards für ähnliche Abbrüche sorgen könnten:
`CondRefOf` (Ext 0x12), `ObjectType` (0x8E), `Match` (0x89), `Mid`
(0x9E), `ToString` (0x9C), `CopyObject` (0x9D).

**QEMU-Regressionstest:** `make test-usb` (headless) lief nach beiden
Fixes sauber durch, keine neuen Abstürze/Warnungen im Build, und die
Abbruchzeile ist komplett verschwunden. Die eigentliche
Power-Resource-Aktivierung selbst (`_PS0` am richtigen ACPI-Gerät)
lässt sich in QEMU NICHT sinnvoll testen, da QEMUs eigene ACPI-Tabellen
diese Art Power-Gating nicht nachbilden — das ist ausschließlich auf
der echten Hardware zu prüfen.

**Bitte auf der echten Hardware erneut testen:**
1. Funktioniert Maus/Tastatur jetzt auch am Mainboard-Rear-I/O-Anschluss
   (nicht nur am Gehäuse-Port)?
2. Zeigt der Boot-Log für den betroffenen Controller jetzt
   "ACPI-Geraet ueber Bruecken-Kette (bus-bewusst) gefunden" statt
   "Kein ACPI-Geraet mit passendem _ADR im AML-Katalog gefunden"?
3. Erscheint noch die Abbruchzeile "TermList-Ebene(n) vorzeitig
   abgebrochen" im Log? Falls ja, verrät die neue Diagnose-Zeile
   davor (`Opcode=... Ext=... Pos=...`) jetzt genau, welcher Opcode
   als nächstes fehlt.

## Zweiter Hardware-Test, selbes Intel-Board (25.09.): Link-TRB-Bug wieder aufgetreten trotz Fix vom Vortag

Quadrat hat auf dem PC (nicht dem Laptop — separates Gerät, separater
Bug) erneut getestet: xHCI-Bring-up sauber (4 Geräte enumeriert, u.a.
wieder Razer-Maus VID=0x1532 und Holtek-Tastatur VID=0x4D9 — offenbar
derselbe Intel-Rechner wie beim "Ersten Hardware-Test" oben), Maus/
Tastatur bekommen Strom und werden korrekt initialisiert. **Aber:**
exakt dasselbe Symptom wie vor dem Link-TRB-Fix vom Vortag — die Maus
bewegt sich ein paar Sekunden lang normal, dann bleibt der Cursor
stehen. Tastatur, Uhr und der Rest des Systems laufen währenddessen
unauffällig weiter (kein Freeze, kein Absturz — nur der Mausbericht-
Fluss stoppt).

**Das war unerwartet**, weil genau dieses Symptom der Grund für den
Link-TRB-Fix vom Vortag war (`alter_cycle` statt `alter_cycle^1` fürs
Link-TRB in `fremdes_event_weiterleiten()`, kernel/xhci.c) — jener Fix
ist nach wie vor korrekt und im Code, wurde aber vorher nie mit einer
echten, sich bewegenden Maus auf echter Hardware bestätigt (nur die
Logik geprüft). Erneute Code-Durchsicht von
`fremdes_event_weiterleiten()`, `interrupt_trb_bestuecken()` und
`xhci_interrupt_endpunkt_einrichten_c()` ergab: der Wert, den der Fix
vom Vortag ins Link-TRB schreibt, war die ganze Zeit korrekt — aber
der ZEITPUNKT dieser Schreiboperation hat dem eigentlichen Problem
praktisch kein Zeitpolster gelassen.

**Zweite, tiefere Ursache gefunden:** `alter_cycle` (das Cycle-Bit der
gerade zu Ende gehenden Ringrunde) ist für ALLE 7 nutzbaren Plätze
einer Runde identisch — es ändert sich nur einmal pro voller Runde.
Der bisherige Code hat das Link-TRB aber erst beim ALLERLETZTEN Platz
der Runde (Index `RING_TRBS-2`) aktualisiert — also genau in dem
Moment, in dem die Hardware (ohne auf Software zu warten) im
schlimmsten Fall augenblicklich weiter zum Link-TRB laufen kann.
Da dieses System Interrupt-Endpunkte nicht per Interrupt, sondern rein
per Hauptschleifen-Polling abarbeitet (`usb_hid_poll()` →
`xhci_interrupt_bericht_abholen_c()` → `interrupt_events_verarbeiten()`),
kann zwischen zwei Aufrufen beliebig viel Zeit vergehen (Fensterver-
waltung, Rendering, Dateisystem, ACPI, …). Eine echte Maus mit
kontinuierlicher Bewegung erzeugt ihre Berichte dagegen im festen,
sehr kurzen Endpunkt-Intervall (hier ~1 ms) — eine komplette Ring-
ladung (7 Berichte) kann in wenigen Millisekunden durchlaufen sein.
Sobald die Hauptschleife auch nur EIN einziges Mal länger braucht als
diese wenigen Millisekunden, während die Maus durchgehend bewegt wird,
gewinnt die Hardware das Rennen: sie erreicht das Link-TRB, bevor
Software das zum letzten Ringplatz gehörende Event überhaupt
verarbeitet und das Link-TRB aktualisiert hat. Die Hardware sieht dann
noch den alten (von der VORLETZTEN Runde stammenden, jetzt falschen)
Cycle-Wert im Link-TRB, hält den Ring für ungültig/leer und bleibt dort
dauerhaft stehen — exakt das gemeldete Symptom, und exakt reproduzierbar
nach "ein paar Sekunden" (der Zeit, bis die Hauptschleife einmal lang
genug ins Stocken gerät, während die Maus bewegt wird). Im bisherigen
QEMU-Test (`make test-usb`, ohne echte Mausbewegung) und in den
manuellen, eher zögerlichen Testbewegungen kam dieses enge Zeitfenster
nie zustande — deshalb blieb der Vortagesfix unauffällig, bis eine
echte, zügig bewegte Maus auf echter Hardware die Lücke aufdeckte.

**Fix (kernel/xhci.c, `fremdes_event_weiterleiten()`):** das Link-TRB
wird jetzt bei JEDEM verarbeiteten Bericht innerhalb einer Runde neu
geschrieben (nicht mehr nur beim letzten Platz). Der Wert (`alter_cycle`)
ist für jeden Platz derselben Runde ohnehin identisch, das wiederholte
Schreiben ist also reiner Zeitgewinn und komplett gefahrlos
(idempotent) — dadurch steht der für den nächsten Rundenwechsel nötige
Wert schon ab dem ERSTEN Platz der Runde bereit, bis zu `RING_TRBS-2`
(= 6) Berichte früher als vorher, statt erst im letztmöglichen
Augenblick. Das verwandelt ein Wettrennen mit praktisch keinem
Zeitpolster in eines mit fast einer vollen Ringladung Zeitpolster.

**Nicht behoben, weil kein zusätzliches Wettrennen an dieser Stelle
gefunden:** die Größe des Rings selbst (7 nutzbare Plätze) wurde nicht
angehoben — mit dem neuen, viel größeren Zeitpolster sollte das nicht
mehr nötig sein, aber falls das Problem auf echter Hardware trotzdem
weiter auftritt, wäre eine Ringvergrößerung (mehr nutzbare Plätze,
z.B. 15 statt 7) der nächste Ansatzpunkt, um noch mehr Polster zu
schaffen.

**QEMU-Regressionstest:** `make` (voller Rebuild) fehlerfrei, Boot in
QEMU (q35, Standard-PS/2-Pfad, kein xHCI-Gerät in dieser QEMU-
Konfiguration) läuft sauber bis zum Desktop durch, keine neuen
Warnungen. Das eigentliche Verhalten (Maus nach vielen Sekunden
kontinuierlicher Bewegung weiterhin reagierend) lässt sich in QEMU
nicht sinnvoll nachstellen, da QEMU ohne echte Host-Mausbewegung keine
kontinuierlichen Bewegungsberichte erzeugt — **bitte auf der echten
Hardware (dem PC mit Razer-Maus/Holtek-Tastatur) erneut und diesmal
möglichst mit LÄNGERER, zügiger, durchgehender Mausbewegung (nicht nur
ein kurzer Test) prüfen, ob der Cursor jetzt dauerhaft reagiert.**

## Dritter Hardware-Test (25.09., selber Tag, selbe Hardware): Besser, aber immer noch nicht weg

Ergebnis des Timing-Fixes von eben: Die Maus reagiert nach Quadrats
Test jetzt **ca. 10 Sekunden** lang (vorher: ca. 2 Sekunden), dann exakt
dasselbe Symptom — Cursor bleibt stehen, Tastatur/Uhr/Rest des Systems
laufen unauffällig weiter (bestätigt: kein Vollstillstand, nur der
Mausbericht-Fluss stoppt).

**Das ist genau das erwartete Bild, wenn die Ursachenanalyse vom
vorigen Fix stimmt, aber der Fix selbst nur ein WAHRSCHEINLICHKEITS-
Problem entschärft statt es strukturell zu beseitigen:** der Zeitfix
(Link-TRB schon ab dem ersten statt erst beim letzten Ringplatz jeder
Runde aktualisieren) verkleinert das Wettrennen-Zeitfenster erheblich,
aber das Grundproblem bleibt bestehen — dieses System pollt Interrupt-
Endpunkte rein über die Hauptschleife, ohne echten IRQ-Handler. EIN
einzelnes, hinreichend langes Hauptschleifen-Stocken (Fensterverwaltung,
Rendering, Dateisystem-Zugriff o.ä.) genügt jederzeit, um das Wettrennen
doch noch zu verlieren, egal wie früh das Link-TRB reaktiv aktualisiert
wird — nur die dafür nötige Stockdauer hat sich verändert: vorher musste
die Hauptschleife nur laenger als eine (7 Plätze kleine) Ringladung
brauchen, jetzt nur noch SELTENER, weil praktisch jedes Hauptschleifen-
Stocken kürzer ist als die Zeit für einen vollen (7-Platz-)Ringlauf bei
zügiger Mausbewegung war — 10 Sekunden echter, ununterbrochener Bewegung
sind aber offenbar immer noch lang genug, dass irgendwann ein einzelnes
Hauptschleifen-Stocken genau in dieses enge Fenster fällt.

**Zweiter, komplementärer Fix: Ringgröße selbst deutlich vergrößert.**
`XHCI_INTERRUPT_RING_TRBS` (kernel/xhci.c) von 8 (7 nutzbare Plätze) auf
**64 (63 nutzbare Plätze)** angehoben — passt weiterhin locker in die
eine DMA-Seite, die für den Ring ohnehin schon reserviert wird (64 TRBs
× 16 Byte = 1024 Byte von 4096 verfügbaren). Auswirkung: die Hardware
braucht jetzt **9× so lange**, um überhaupt eine volle Runde zu
durchlaufen und das Link-TRB zu erreichen — das Wettrennen existiert
grundsätzlich weiterhin (das ist bei einem rein Hauptschleifen-
gepollten System ohne echten IRQ-Handler kaum vollständig auszuschließen,
ohne die Architektur selbst zu ändern), aber ein einzelnes
Hauptschleifen-Stocken müsste jetzt länger sein als die Zeit für 63
statt 7 echte Mausberichte, um es noch zu verlieren — bei üblichen
USB-Interrupt-Intervallen (hier fest auf ~1 ms konfiguriert,
`xhci_interrupt_endpunkt_einrichten_c()`) wären das grob 63 statt 7
Millisekunden Dauerbewegung, die ein einzelnes Stocken überdauern
müsste. **Passend erhöht:** `usb_hid_poll()`s Abhol-Obergrenze pro
Hauptschleifendurchlauf (kernel/usb_hid.c), von 8 auf 63, damit die
jetzt tiefere Warteschlange auch wirklich in einem Rutsch leergeräumt
werden kann, statt künstlich über mehrere Durchläufe gestreckt zu
werden.

**Ehrlich offen:** Das ist eine weitere, deutliche Verbesserung der
Erfolgswahrscheinlichkeit, aber — anders als bei einem reinen
Logikfehler mit eindeutigem Vorher/Nachher — keine Garantie für
"Bug vollständig weg", solange die Architektur (Hauptschleifen-Polling
statt echter Interrupt-Behandlung für USB) unverändert bleibt. Eine
strukturell wasserdichte Lösung würde einen echten Interrupt-Handler
für xHCI-Events brauchen (aktuell bewusste Projektentscheidung, siehe
mehrere andere Stellen in diesem Dokument, die "Polling statt echter
Interrupts" ausdrücklich benennen) — das wäre ein deutlich größerer
Umbau, kein punktueller Fix mehr. **Test-Empfehlung an Quadrat:**
möglichst LANGE (deutlich über die bisherigen ~10 Sekunden hinaus,
idealerweise mehrere Minuten) durchgehende Mausbewegung, um zu sehen,
ob das Symptom jetzt gar nicht mehr auftritt oder nur noch sehr viel
seltener/später.

**Rückmeldung von Quadrat (nach diesen Fixes):** Maus UND Tastatur
funktionieren auf echter Hardware. Kein expliziter Vorher/Nachher-
Vergleich oder Langzeittest genannt — die obige "Ehrlich offen"-
Einschränkung (Polling statt echter Interrupts bleibt eine
grundsätzliche Restunsicherheit, kein wasserdichter Ausschluss) gilt
also unverändert weiter, aber die bisher dokumentierten Bug-A/B-Fixes
scheinen den praktischen Alltagsgebrauch nicht mehr sichtbar zu stören.


## 01.10.: ACPI-Stromversorgung war nie wirksam (Katalog leer) + _PR0 fehlte

**Befund:** (1) `acpi_init()`/`aml_katalog_aufbauen()` liefen in `kmain()` erst
NACH dem USB-Init. `xhci_acpi_ps0_versuchen()` sah deshalb immer einen leeren
AML-Katalog ("Kein ACPI-Geraet ... gefunden") — das `_PS0`-Ausfuehren aus dem
Abschnitt oben hat auf echter Hardware nie stattgefunden. (2) Auch mit Katalog
wuerde nur `_PS0` des Geraets selbst laufen, nie die `_PR0`-Power-Resources
(`_ON`) und nie die Eltern (Root Ports/Bruecken) — ACPI 6.5 Kap. 7 und Linux
(`acpi_device_set_power(D0)`) schalten zuerst Eltern/Resources, dann `_PS0`.
Passt zu den toten Controllern auf der Rueckseite (MMIO liest nur Einsen,
siehe "Erster Mehr-Controller-Test").

**Fix:** acpi_init + AML-Katalog vor den USB-Init verschoben (kernel.c);
neues Modul `acpi_power.c/h` (Eltern von der Wurzel her: `_PR0` -> `_STA`/`_ON`
je Power Resource, `_PS0` der Eltern; danach 150 ms warten); `aml.c` merkt
`_PR0` als Rohbytes (Package ist kein Interpreter-Wert) und ordnet
`Scope(\_SB.PCI0.XXXX){ Name(_PR0,...) }`-Ergaenzungen (SSDTs) dem schon
katalogisierten Device zu. Getestet nur in QEMU mit handgebautem SSDT
(`-acpitable`): `_PR0` -> `PWRX._ON` laeuft. Auf der Hardware ungetestet; auf
dem Bildschirm erscheinen `[acpi-power]`-Zeilen und `_PS0`-Meldungen.

## Bug C — Intel-Hang nach "[xhci] Ringe angelegt." (2018er i7-8700, Intel xHCI 8086:A2AF) — 02.10.2026
- Symptom: Boot bleibt nach "[xhci] Ringe angelegt." stehen. AMD-PC (2024) laeuft.
- Linux-Recherche (xhci-pci.c, xhci.c, pci-quirks.c, OSDev, Redox, ReactOS): kein bekannter Sonderfall fuer A2AF/Hang bei RS=1.
  Reihenfolge INTE -> IMAN.IE -> RS -> HALTED-Wait und BIOS-Handoff/SMI-Disable entsprechen Linux.
- Stufe 1 (nur Diagnose, kein Verhalten geaendert): Textzeilen "[xhci] Trace 1..7" vor/nach INTE, IMAN.IE, Rueckleser, RS=1, HALTED-Wait.
  Naechster Schritt: Foto vom Intel-PC; die letzte sichtbare Trace-Zeile zeigt die Haengestelle.
- Unbewiesene Hypothesen: blockierender MMIO-Zugriff, BIOS-SMI beim Setzen von RS, DMA-Zugriff des Controllers auf unerwarteten Speicher.

### Bug C — Ergebnis Trace-Test (08.10.2026)
- Intel-PC (i7-8700) bleibt bei **"Trace 5: vor RS=1 schreiben"** stehen; Trace 6 erscheint nie.
  Der Hang liegt also im Schreibzugriff auf USBCMD.RS=1 selbst (SMI, DMA-Zugriff oder Restzustand aus dem BIOS — unbewiesen).
- Stufe 2 (nur Diagnose, nur Lesezugriffe): vor RS=1 werden USBCMD, USBSTS, CONFIG, CRCR, DCBAAP, ERSTSZ/ERSTBA/ERDP,
  Scratchpad-Anzahl, physische DMA-Adressen und USBLEGSUP/USBLEGCTLSTS angezeigt, danach Pause (Taste/6 s). Foto -> Stufe 3 (Fix).
- Backup vor der Aenderung: /tmp/xhci.c.PRE_RSDIAG

### Bug C — Foto RS-Diagnose + Fund (08.10.2026)
- Foto (Intel i7-8700, 8086:A2AF) vor RS=1: USBCMD=0x4, USBSTS=0x11, CONFIG=0x40, DCBAAP/ERSTBA/ERDP/EventRing alle niedrig (0x102000..0x125000),
  34 Scratchpad-Seiten, "Keine Legacy-Support-Capability gefunden". Nach Trace 5 weiter Hang; der darunter stehende Text war ein alter Log (wird ueberschrieben).
- FUND: die Suchschleifen der Extended Capabilities (bios_handoff, superspeed_ports_ermitteln, RS-Diagnose) brachen bei `offset >= 0x8000` ab.
  Intel-PCH-xHCI legt die Liste (nach Erinnerung, nicht nachgeprueft) bei >= 0x8000 an -> auf Intel nie ein BIOS-Handoff (BIOS/SMM bleibt Besitzer,
  PS/2-Emulation aktiv) und keine SuperSpeed-Port-Erkennung. Starke, aber unbewiesene Hypothese fuer den Hang bei RS=1 (SMI).
- Aenderung: Grenze = XHCI_MMIO_MAP_GROESSE (0x20000, der gemappte Bereich). RS-Diagnose zeigt jetzt HCCPARAMS1 und die Cap-Liste (ID/Offset/dword0).
  QEMU (test-usb): unveraendert OK. Auf echter Hardware ungetestet. Backup: /tmp/xhci.c.PRE_CAPFIX
