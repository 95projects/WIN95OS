# PMM — Boot-Hänger auf echter Hardware mit viel RAM (32 GB)

## Meldung

Nach dem Ausliefern des NVMe-`dma_phys()`-Fixes (siehe NVME_STATUS.md)
testete Quadrat den neuen Build auf echter Hardware (ASRock B850 Pro-A,
32 GB RAM) — der Boot blieb direkt nach

```
PMM: bitmap @ 0x7E000000, 114688 bytes, scanning...
```

hängen. Nach 3 Minuten Warten (Feststelltaste testweise nicht
abgefragt, aber "wirklich eingefroren" laut Beschreibung) kein
Fortschritt. Dieselbe Hardware hatte zuvor (ältere Builds) erfolgreich
bis zum Desktop gebootet (Maus/Tastatur bestätigt) — also ein neues,
noch nicht erklärtes Problem.

## Ursache

`pmm_init()` (`kernel/pmm.c`), Schritt 4 ("Freien Speicher aus der
EFI Memory Map markieren"): Die Schleife lief für jede von der
Firmware gemeldete `EFI_CONVENTIONAL_MEMORY`/`EFI_BOOT_SERVICES_*`-
Region **unbegrenzt über `pages` (`NumberOfPages`)**, auch wenn die
gesamte Region längst oberhalb von `total_page_count` liegt (die
3,5-GB-Obergrenze, siehe `PMM_OBERGRENZE`, aus Sicherheitsgründen
gewählt, weil `vmm_init()` nur die ersten 4 GB als Identity Map
abbildet — echte RAM-Nutzung oberhalb 4 GB ist bewusst nicht Teil
dieses Projekts, siehe RAM_ERKENNUNG.md). Die Prüfung
`if (page_idx < total_page_count)` hat solche Seiten zwar korrekt
übersprungen — aber ERST INNERHALB der Schleife, nachdem jede einzelne
schon durchlaufen wurde.

Auf einem 32-GB-Board mit typischerweise aktiviertem "Above 4G
Decoding"/Resizable BAR (modernes AM5-Board, große GPU-/NVMe-BARs) kann
die UEFI-Firmware eine einzelne "nutzbare" Speicherregion melden, die
sich über ein riesiges Adressfenster erstreckt (kein echtes RAM,
sondern ein Adress-Decode-Fenster, das die Firmware trotzdem als
`EFI_CONVENTIONAL_MEMORY` klassifiziert). Auf QEMU (in dieser
Sandbox maximal ~3,5 GB testbar, siehe unten) kommt so etwas nie vor —
genau deshalb ist dieser Bug hier nie aufgefallen, obwohl der Code
schon länger so aussah.

**Ehrlich offen:** Ob GENAU dieser Mechanismus (Above-4G-
Decoding-Fenster) die konkrete Ursache auf Quadrats Board ist, ist eine
gut begründete, aber nicht per Speicherkarten-Dump bestätigte Diagnose.
Unabhängig vom genauen Auslöser ist die fehlende Schleifenbegrenzung
aber ein echter, im Code eindeutig nachweisbarer Fehler: JEDE von der
Firmware gemeldete Region mit sehr großem `NumberOfPages` (ob durch ein
Decode-Fenster, einen Firmware-Bug, oder schlicht sehr viel echtes RAM)
hätte denselben Effekt gehabt.

## Fix

Die Schleife berechnet jetzt vorab, wie viele Seiten einer Region
überhaupt noch innerhalb von `total_page_count` liegen
(`base_page >= total_page_count` → Region komplett überspringen;
sonst auf `total_page_count - base_page` kappen) und iteriert nur noch
über diese kleinere Zahl. Die Schleife kann dadurch nie mehr als
`total_page_count`-mal laufen (aktuell max. 917504, die
3,5-GB-Obergrenze) — unabhängig davon, was die Firmware an `pages`
für eine einzelne Region meldet.

## Getestet

- `make clean && make`: sauber, keine neuen Warnungen.
- QEMU-Regression: IDE mit 512 MB (Standardkonfiguration) UND mit
  3584 MB (= exakt an der PMM_OBERGRENZE, der größte in dieser Sandbox
  überhaupt allokierbare Wert, Host hat nur 7,8 GB) — beide sauber bis
  zum Desktop, Schreib-Selbsttest bestanden.
- QEMU mit echtem `-device nvme` (2048 MB): ebenfalls sauber bis zum
  Desktop.
- NICHT getestet: der eigentliche gemeldete Hänger selbst auf > 4 GB
  RAM (die Sandbox kann QEMU-Gästen nicht mehr als ~3,5 GB zuteilen,
  der Host hat nur 7,8 GB insgesamt) — die Behebung beruht auf
  Code-Audit + Begründung, nicht auf einem hier reproduzierten
  Fehlschlag.

## Für den nächsten Test

Bitte erneut auf der echten Hardware (32 GB) testen, ob der Boot jetzt
an dieser Stelle durchläuft. Falls er weiterhin dort hängt, wäre die
EFI-Speicherkarte selbst (Anzahl Einträge, größte gemeldete Region)
der nächste sinnvolle Debug-Schritt — z.B. durch ein zusätzliches
Boot-Log direkt nach dem Einlesen der Speicherkarte (vor der
Bitmap-Erstellung), das für jeden Eintrag Typ/Basis/Seitenzahl
ausgibt.
