# ath9k — Status und Annahmen

Betrifft: `kernel/ath9k.c`, `kernel/wlan80211.c` (gemeinsame 802.11-
Schicht). Bisher auf KEINER Hardware getestet, kein QEMU-Testweg
möglich. Gleiches Format wie `ATH5K_REAL_HARDWARE.md` — bitte dort
zuerst lesen, dieses Dokument beschreibt nur die UNTERSCHIEDE.

## Verhältnis zu ath5k

`ath9k.c` ist strukturell fast identisch zu `ath5k.c` (aus dieser
Datei abgeleitet) — Atheros hat das MAC-DMA-Basisregister-Layout über
Chip-Generationen beibehalten. Das ist auch der einzige Teil, der für
ath9k selbst UNABHÄNGIG bestätigt ist:

**Bestätigt (aus der öffentlichen ath9k-`reg.h`, identisch zu
ath5k):** `AR_CR` (0x0008), `AR_RXDP` (0x000C), `AR_CFG` (0x0014),
`AR_RXCFG` (0x0034), sowie die grundsätzliche Interrupt-Bit-Struktur
(`ATH9K_INT_*`, sehr ähnlich zu `AR5K_ISR_*`).

**NUR ANGENOMMEN, nicht einzeln für ath9k bestätigt** (1:1 aus
ath5k.c übernommen, weil in dieser Session keine ath9k-`mac.h`
abgerufen wurde): Stations-ID-Register, RX-Filter-Register,
QCU/DCU-Warteschlangenregister mit ihren Adressformeln, Reset-/
Sleep-Control-Register. Das ist eine schwächere Zuversichtsstufe als
bei ath5k.c, wo zumindest die grundlegenden PCU/QCU/DCU-Adressen aus
der tatsächlichen Registerdatei stammen.

## Zusätzliche Unsicherheit gegenüber ath5k

Das echte ath9k-Deskriptor-Format heißt **`ar5416_desc`** und ist
laut Linux-Treiber-Datenstrukturübersicht deutlich komplexer als das
von ath5k — es transportiert 802.11n-Ratenserien (mehrere
Sende-Versuche mit unterschiedlichen Datenraten) und
Aggregations-Informationen. Dieser Treiber baut das NICHT nach,
sondern verwendet dasselbe stark vereinfachte Control-/Status-Wort
wie `ath5k.c`. Die Wahrscheinlichkeit, dass echte Hardware damit
etwas Sinnvolles anfängt, ist dadurch NIEDRIGER als bei ath5k — hier
ist die Lücke zwischen "was wir schreiben" und "was der Chip
erwartet" am größten in diesem ganzen WLAN-Projekt.

## Geräte-ID-Liste

`AR5416 (0x0023), AR5418 (0x0024), AR9160 (0x0027), AR9280 (0x0029),
AR9285 (0x002A), AR9287 (0x002B)` — best-effort aus allgemeinem
Wissen, nicht aus einer bestätigten Quelle wie der PCI-ID-Tabelle
selbst. Die neuere AR9300-Familie ist bewusst ausgeschlossen
(anderes Deskriptor-Format, `ar9003_desc`).

## Nächste Schritte bei einer Debug-Sitzung

Dieselbe Reihenfolge wie in `ATH5K_REAL_HARDWARE.md` beschrieben —
zusätzlich: Wenn RX/TX auf einer ath9k-Karte gar nicht anspringt,
obwohl derselbe Ansatz bei einer ath5k-Karte (falls verfügbar)
funktioniert, ist das ein starkes Signal, dass das vereinfachte
Deskriptor-Format hier tatsächlich zu weit vom echten `ar5416_desc`
entfernt liegt — dann führt an einer echten `ar5416_desc`-Umsetzung
vermutlich kein Weg vorbei.
