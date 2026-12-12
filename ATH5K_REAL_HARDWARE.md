# ath5k — Status und Annahmen

Betrifft: `kernel/ath5k.c`, `kernel/wlan80211.c` (gemeinsame 802.11-
Schicht). Bisher auf KEINER Hardware getestet (keine passende Karte
vorhanden), kein QEMU-Testweg möglich (QEMU emuliert kein WLAN).

## Warum dieses Dokument existiert

Genau wie bei RTL8125 (siehe `RTL8125_REAL_HARDWARE.md`) ist dieser
Treiber aus öffentlichem Quellcode (Linux-Treiber `ath5k`, GPL) und
öffentlichem Wissen abgeleitet, nicht aus einer Herstellerspezifikation
verifiziert. Anders als bei RTL8125 ist hier aber ein Teil der
Register tatsächlich in einer öffentlichen, vollständig einsehbaren
Header-Datei dokumentiert — die Zuversicht ist deshalb ungleich über
den Treiber verteilt, siehe unten.

## Zuversicht nach Bereich

**Hoch — direkt aus der öffentlichen `reg.h` übernommen, Adressen
sind Fakten, keine Interpretation nötig:**
- Reset (`AR5K_RESET_CTL`), Aufwecken (`AR5K_SLEEP_CTL`)
- Stations-ID/MAC-Register (`AR5K_STA_ID0/1`)
- RX-Filter (`AR5K_RX_FILTER`), RX-Deskriptor-Zeiger (`AR5K_RXDP`)
- QCU-Basisadressen mit klarer Formel (`AR5K_QUEUE_TXDP(q) = 0x0800 + q*4`,
  `AR5K_QCU_TXE`/`TXD`)
- DCU-Basisadressen für Contention-Window/AIFS/Retry-Limits

**Niedrig — best-effort, NICHT bestätigt:**
- **Das komplette Deskriptor-Bit-Layout** (`struct ath5k_desc` in
  `ath5k.c`). Bekannt ist nur, dass echte ath5k-Ringe laut
  Datenstruktur-Kommentaren im Linux-Treiber **verkettete Listen**
  sind (jeder Deskriptor hat ein "link"-Feld zum nächsten), nicht ein
  impliziter Array-Ring wie bei RTL8125/e1000 — das haben wir
  übernommen. Welches Bit aber "fertig" bedeutet und wo genau die
  Länge steht, ist ein Analogieschluss aus den anderen Treibern
  dieses Projekts, nicht aus einer für ath5k bestätigten Quelle.
  **Das ist der wahrscheinlichste Ort für einen ersten Fehlschlag.**
- Das "Aufwecken" der TX-DMA nach dem Befüllen eines Deskriptors
  (aktuell: einfaches Schreiben auf `AR5K_QCU_TXE`) — echte Hardware
  braucht dafür laut einigen Quellen stattdessen ein explizites
  Verlinken im *vorherigen* Deskriptor, nicht nur ein Registerschreiben.
- Ob ein grober `AR5K_PHY_ACT_ENABLE`-Schreibvorgang (ohne jede
  Kalibrierung) überhaupt reicht, damit der Chip grundsätzlich
  sendet/empfängt, oder ob er ganz ohne die ausgelassene
  PHY-Kalibrierung (initvals.c/rfgain.h) stumm bleibt.

## Was bewusst NICHT gemacht wurde

- **Keine PHY-Kalibrierung** (initvals.c, rfgain.h, rfbuffer.h) —
  hunderte hartcodierte Registerwerte je nach Chip/Band/Kanal, siehe
  Chat-Verlauf. Ohne das ist Sendeleistung/Empfindlichkeit vermutlich
  falsch, selbst wenn der Rest funktioniert.
- **Keine EEPROM-Kalibrierungsdaten-Auswertung.** Die
  EEPROM-Zugriffsregister (`AR5K_EEPROM_BASE/DATA/CMD/STATUS`) sind
  zwar aus der `reg.h` bekannt, aber WO in der EEPROM-Wortfolge die
  eigene MAC-Adresse steht, ist es nicht — deshalb Ersatz-MAC statt
  echtem EEPROM-Lesen.
- **Kein Kanalwechsel** (`kanal_setzen` ist `NULL`) — braucht die
  PHY/Synthesizer-Ansteuerung, die ohne Kalibrierung nicht seriös
  geht. `wlan80211.c` scannt deshalb nur auf dem Kanal, auf dem die
  Karte nach dem Reset zufällig steht.
- **Keine Chip-Revisions-Erkennung** (`AR5K_SREV`) — der Treiber
  behandelt jede erkannte AR5211/AR5212-PCI-ID gleich, ohne nach
  genauer Silizium-Revision zu unterscheiden.

## Nächste Schritte bei einer Debug-Sitzung (sobald Hardware da ist)

1. Zuerst prüfen, ob nach dem Reset überhaupt ein stabiler Zustand
   erreicht wird (kein Hänger in der Reset-Warteschleife) — das
   bestätigt zumindest, dass die MMIO-BAR und `AR5K_RESET_CTL`
   stimmen.
2. Prüfen, ob beim Scannen (`wlan80211_scannen()`) überhaupt jemals
   ein Beacon ankommt — das würde den RX-Pfad UND das
   Deskriptor-Layout gleichzeitig grob bestätigen, ohne dass TX
   funktionieren muss.
3. Falls RX nichts liefert, aber der Chip nicht hängt: das
   Deskriptor-"fertig"-Bit zuerst verdächtigen (siehe oben,
   niedrigste Zuversicht).
4. Falls RX geht, aber kein Probe Request je beim AP ankommt (per
   zweitem Gerät/Sniffer prüfbar): das TX-DMA-"Aufwecken" verdächtigen.
5. Falls beides technisch läuft, aber die Reichweite/Zuverlässigkeit
   sehr schlecht ist: das spricht für "PHY-Kalibrierung fehlt" als
   nächsten, deutlich größeren Ausbauschritt — keine Registerbug,
   sondern die bewusst ausgeklammerte Baustelle.
