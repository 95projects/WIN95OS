# RAM-Erkennung — Status

**Frage:** "Können wir das RAM erhöhen, vielleicht mit autonomer Erkennung?"

**Antwort:** Die autonome Erkennung gab es eigentlich schon —
`pmm_init()` (`pmm.c`) liest von Anfang an die echte UEFI-Speicherkarte
vom Bootloader. Sie wurde nur nie genutzt, weil eine fest
einprogrammierte Obergrenze von **512 MB** alles Weitere abschnitt,
egal wie viel RAM tatsächlich da war.

## Was gefunden wurde

```c
/* VORHER */
uint64_t max_addr = 0;
for (...) {
    uint64_t end = ...;
    if (end > max_addr) max_addr = end;   /* ALLE Eintraege, ungefiltert */
}
if (max_addr > 0x20000000ULL) max_addr = 0x20000000ULL;   /* fest 512 MB */
```

Die Berechnung nahm die höchste Adresse über **alle** Einträge der
Speicherkarte — auch MMIO-/Framebuffer-Bereiche, die kein echtes RAM
sind. Die 512-MB-Grenze war vermutlich eine grobe Notbremse dagegen,
keine echte, durchdachte Erkennung.

## Der Fix

Nur noch die Einträge zählen, die auch beim eigentlichen
Freimarkieren zählen (`EFI_CONVENTIONAL_MEMORY`,
`EFI_BOOT_SERVICES_CODE`, `EFI_BOOT_SERVICES_DATA`) — dieselbe
Filterung wird jetzt auch schon bei der Maximumsbestimmung
angewendet, nicht erst danach. MMIO/reservierte Bereiche tragen
dadurch gar nicht erst zum erkannten Maximum bei, unabhängig von
ihrer Adresse — eine echte Typ-basierte Erkennung statt einer
pauschalen Adressgrenze.

## Die verbleibende, bewusste Grenze: 3,5 GB statt unbegrenzt

`vmm_init()` (`vmm.c`) bildet aktuell nur die ersten **4 GB** als
Identity Map ab (2-MB-Huge-Pages, siehe dortiger Kommentar). RAM
oberhalb von 4 GB würde zwar jetzt korrekt ERKANNT, wäre aber nicht
sicher NUTZBAR — ein Zugriff auf nicht abgebildeten virtuellen
Speicher würde einen Page Fault auslösen.

Deshalb bleibt eine Obergrenze bestehen, jetzt aber bei **3584 MB
(3,5 GB)** statt 512 MB — ein Sicherheitsrand unterhalb der
4-GB-Grenze selbst, nicht mehr eine willkürliche, viel zu niedrige
Zahl.

**Für später (falls mehr als 3,5 GB gebraucht werden):** Die
Identity Map müsste erweitert werden — entweder auf mehr als 4 GB
pauschal (mehr Huge Pages, einfach aber verschwendet Seitentabellen-
Speicher für sehr grosse RAM-Mengen), oder auf echtes bedarfsweises
Abbilden (nur die Bereiche mappen, die tatsächlich gebraucht werden —
sauberer, aber mehr Aufwand). Nicht Teil dieser Änderung.

## QEMU-Testkonfiguration

`Makefile`: alle `-m 512M` auf `-m 2048M` angehoben — testet die
neue, höhere Grenze mit gutem Abstand über der alten 512-MB-Grenze,
ohne die neue 3584-MB-Obergrenze auszureizen.

## Auf echter Hardware

Läuft jetzt tatsächlich autonom — wie viel RAM der Ressourcenmonitor
anzeigt, hängt direkt von dem ab, was die UEFI-Firmware der jeweiligen
Maschine tatsächlich meldet (bis zur 3,5-GB-Grenze oben), nicht mehr
von einer festen Annahme.

## Nachtrag (17.10.2026): RAM bis 64 GB (Programmspeicher oberhalb von 4 GB)
Auf Wunsch ("RAM-Limit auf z.B. 64 GB erhoehen"). NICHT auf Hardware getestet, kein QEMU-/Kernel-Bau hier (nur `gcc -fsyntax-only` aller Kernel-Dateien und Rechnertests der neuen Logik).
- **PMM (`pmm.c`)** verwaltet jetzt bis `PMM_OBERGRENZE_HOCH` = 64 GB (vorher 3,5 GB). Die Obergrenze gilt je Eintrag der Speicherkarte: ein Firmware-Adressfenster weit oben (Start >= 64 GB) zaehlt nicht mit.
- **Bitmap:** Bis 4 GB wie immer direkt hinter dem Kernel. Bei mehr RAM (Bitmap 128 KB bis 2 MB) in einem freien `EFI_CONVENTIONAL_MEMORY`-Bereich unterhalb von 4 GB und oberhalb von 16 MB (`pmm_bitmap_platz_suchen`). Hinter dem Kernel ist nur der Rest der 2-MB-Ausrichtung frei; eine 2-MB-Bitmap haette dort die Seitentabellen des Bootloaders ueberschrieben. Findet sich kein Platz: Rueckfall auf 3,5 GB.
- **Abbildung (`vmm.c`, `vmm_hohes_ram_abbilden`)**: Der Bootloader bildet nur die ersten 4 GB ab. Der Kernel legt fuer jedes weitere Gigabyte ein Page Directory mit 2-MB-Seiten an (virt = phys, cachebar) -- NUR fuer Bereiche, die die Speicherkarte als RAM nennt, nach innen auf 2 MB gerundet (Raender gehen verloren, nie wird eine nicht abgebildete Seite vergeben). Bereits Abgebildetes wird nie ueberschrieben. Aufruf direkt nach `vmm_init()`, also vor dem ersten Programmstart (die Programm-Adressraeume kopieren die PDPT-Eintraege beim Start).
- **Allokator-Regeln (DMA-Sicherheit):** `pmm_alloc_page`/`_pages`/`_pages_ab` vergeben WEITERHIN NUR Seiten unterhalb von 4 GB (viele Geraete bekommen nur 32-Bit-Adressen; ein Puffer oben wuerde still falsche Speicherstellen treffen). Nur `pmm_alloc_page_hoch()` darf nach oben ausweichen und wird vom Benutzer-Heap der Programme (`userspace_heap_alloc`, z.B. Paint 92 MB) benutzt; Rueckfall wie bisher. Der Kernel-Heap (256 MB), Seitentabellen, Fensterpuffer, DMA bleiben unten.
- **Notausgang:** Im Abgesicherten und im Offline-Modus (`boot_modus != 0`) gilt wie frueher nur 3,5 GB und keine Hochabbildung. Haengt der Start, im Bootmanager "Abgesichert" waehlen.
- **Ausgabe:** Boot-Log "RAM oberhalb 4 GB abgebildet (Programmspeicher)" plus eine Zeile "+N MB oberhalb 4 GB, jetzt M MB frei"; der Ressourcenmonitor zeigt den neuen Wert.
- **Grenzen/offen:** Die Speicherkarte des Bootloaders hat hoechstens 256 Eintraege (`MAX_MEMORY_MAP_ENTRIES`, bootx64.c schneidet still ab); fehlende Eintraege heissen nur "weniger nutzbares RAM". Der Kernel-Heap bleibt bei hoechstens 256 MB (er muss unter 4 GB liegen). Die Suche nach freien Hochseiten merkt sich das erste Wort mit freien Seiten (O(1) im Mittel).
- **Tests (Rechner, nicht im Kernel):** `tools/pmm_test` (32-GB-Karte mit MMIO-Loch und 1-TB-Fenster, Abgesichert, 2-GB-Rechner, Zusammenfassen/Raender) und `tools/vmm_test` (Seitentabellen: 32 GB, schon Abgebildetes, kein Speicher fuer ein Verzeichnis, ohne Tabellen).

## Nachtrag 18.10.2026: Anzeige "Gesamt" war zu gross
Task-Manager, Systemsteuerung/System, Geraete-Manager und Ressourcenmonitor zeigten als Gesamtspeicher `pmm_total_pages()` -- das ist die Ausdehnung des Adressraums bis zur hoechsten nutzbaren Adresse (Groesse der Bitmap), also INKLUSIVE des PCI-/MMIO-Lochs unter 4 GB. QEMU mit 8 GB zeigte "10240 MB" (Loch 2 GB), reale Rechner mit 16 GB entsprechend etwa 1 GB zu viel; auch die Speicherauslastung im Ressourcenmonitor war damit zu niedrig. Jetzt gibt es `pmm_ram_pages()`: Summe der RAM-Eintraege der EFI-Speicherkarte (Loader, Boot-/Runtime-Dienste, freier Speicher, ACPI; ohne MMIO, reservierte Fenster, "Unusable"), begrenzt wie die Verwaltung (64 GB, im abgesicherten Modus 3,5 GB). `pmm_used_pages()` = RAM - frei. QEMU 8 GB: "7896 / 8191 MB frei" (1 MB Firmware-Reserve fehlt). Rechnertest: tools/pmm_test (8-GB-Rechner mit Loch).
