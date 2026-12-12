# Phase 9 (Installer) — Fortschritt

Plan: siehe hochgeladenes `PHASE9_PLAN.md`. Reihenfolge laut Abschnitt 10
des Plans, mit einer Ergänzung (Startauswahl-Fenster, siehe unten).

## Ergänzung zum Plan: freiwillige Installation (Startauswahl-Fenster)

Auf Quadrats Wunsch ist die Installation nicht mehr der einzige Weg —
genau wie bei einem Linux-Live-Stick gibt es beim allerersten Boot eine
Wahl: **installieren** oder **Live-System wie bisher ausprobieren**
(inkl. bewusst NICHT verworfener Änderungen — kein Overlay-Dateisystem,
das ist ein eigenes, größeres Feature und nicht Teil dieser Phase).

**Unterscheidung Live-Stick vs. frisch installierte Platte:** beide
haben beim ersten Boot keine `SYSTEM.DAT` — das bisherige Kriterium für
"Ersteinrichtung" reicht also nicht mehr aus. Neue Marker-Datei
`C:\WIN95OS\LIVEMEDIUM.DAT`, die im normalen Image-Build mit reinkommt,
aber **bewusst nicht** in der Dateikopierliste des Installers
(Plan-Abschnitt 8) enthalten sein wird:

```
fat32_write_enabled() && keine SYSTEM.DAT?
├─ LIVEMEDIUM.DAT vorhanden?
│    ├─ Ja  → neues Fenster "Installieren oder ausprobieren?"
│    │         [ Installieren ]  → Setup-Assistent (Plan-Abschnitt 9)
│    │         [ Live-System ausprobieren ] → wie bisher: Ersteinrichtung
│    └─ Nein → wie bisher: Ersteinrichtung direkt
└─ SYSTEM.DAT vorhanden + Anmeldung nötig → Login, unverändert
```

Hook-Punkt: `kernel.c`, Schritt 19 (aktuell Zeile ~1043), derselbe
`wm_modal_setzen()`-Fensterstil wie Ersteinrichtung/Login. Noch NICHT
umgesetzt — kommt zusammen mit Schritt 3 (Assistent-Oberfläche) des
Plans, da die Startauswahl vor dessen erster Seite steht.

## Schritt 1 (Plan-Abschnitt 10): `gpt.c` — nur Lesen — FERTIG

Neue Dateien `kernel/gpt.h`/`kernel/gpt.c`. Liest und prüft die
primäre GPT-Tabelle eines Datenträgers (Header bei LBA 1 + direkt
danach folgende Partitionseinträge):

- Signaturprüfung (`EFI PART`), Header-CRC32 (Feld selbst zählt dabei
  als 0, wie in der UEFI-Spezifikation vorgeschrieben)
- CRC32 der kompletten Eintragstabelle
- Erkennung der vier in Plan-Abschnitt 3 genannten Typ-GUIDs (ESP, MS
  Basic Data, MS Reserved, Windows Recovery) — Konstanten in der
  korrekten "gemischt-endian" On-Disk-Byte-Reihenfolge, mit der
  Umrechnung aus der üblichen Text-Schreibweise direkt im Kommentar
  daneben (nachprüfbar, keine Blackbox)
- Freie Bereiche zwischen den (sortierten) Partitionen berechnet
- Partitionsname aus UTF-16LE auf ASCII vereinfacht (nur für die
  Anzeige)

**Schreibt nirgends etwas** — reine Leseoperation, wie für Schritt 1
im Plan gefordert ("Völlig ungefährlich, gut testbar").

**Wiederverwendet:** `crc32_berechnen()` aus `crc32.c` (schon von
Phase 8.5/8.6 her vorhanden, exakt das richtige Polynom `0xEDB88320`)
— kein neuer CRC32-Code nötig.

### Getestet

- `make clean && make`: sauber, keine Warnungen (eine anfängliche
  "address of packed member"-Warnung wurde behoben, indem das
  Namensfeld byteweise statt über einen `uint16_t*` gelesen wird).
- **Echter Test außerhalb des Kernels** (Host-Testprogramm, analog zum
  bestehenden `treiber-sdk/treiber_test_lader.c`-Muster: `gpt.c` +
  `crc32.c` + `string.c` nativ kompiliert, `ata_read_sectors()` durch
  einen kleinen Shim ersetzt, der von einer echten Abbilddatei liest):
  - Echte, mit `sfdisk --label gpt` erzeugte 200-MB-Testplatte (ESP +
    Linux-Partition + Restlücke): Partitionen, Typen, Start/Ende und
    der freie Bereich am Ende (2015 Sektoren) wurden alle korrekt
    erkannt — stimmen exakt mit `sfdisk -d`s eigener Ausgabe überein.
  - Platte ohne Partitionstabelle (10 MB Nullen): korrekt als
    `gueltig=0` erkannt, kein Absturz.
  - Ein Byte in der Eintragstabelle verändert: CRC32-Prüfung schlägt
    korrekt fehl (`gueltig=0`).
  - Ein Byte im Header verändert: Header-CRC32-Prüfung schlägt
    korrekt fehl (`gueltig=0`).
- QEMU-Regression (IDE, Standard-Image): unverändert sauber bis zum
  Desktop — `gpt.c` ist einkompiliert, aber noch nirgends aufgerufen,
  wie erwartet keine Verhaltensänderung.

### Ehrlich offen

- Nur die **primäre** GPT-Kopie wird gelesen — die Sicherungskopie am
  Ende der Platte wird (noch) nicht mitgeprüft oder als Rückfallebene
  benutzt (Plan sagt das für Schritt 1 auch nicht, wäre aber ein
  sinnvoller späterer Zusatz).
- Nur 512-Byte-Sektoren angenommen, wie im Rest des Projekts (siehe
  Plan-Abschnitt 13, offener Punkt).
- Nicht innerhalb des laufenden Kernels/QEMU gegen eine echte
  GPT-Platte getestet — nur über das Host-Testprogramm. Sobald
  `gpt_lesen()` von der Datenträger-Erkennung (Schritt 2) aus
  aufgerufen wird, kommt ein echter In-Kernel-Test dazu.

## Schritt 2 (Plan-Abschnitt 10): Datenträger-Erkennung — FERTIG

Neue Dateien `kernel/installer.h`/`kernel/installer.c`. Baut die Liste
aller Platten fürs künftige Installer-UI (Schritt 3) auf:

- Läuft über `blockdev_anzahl()`/`blockdev_get()` (die dafür schon in
  Phase 8c angelegte Registry) — deckt damit automatisch ATA, AHCI,
  NVMe, USB-MSC und eigene Treiber ab, ohne pro Controller eigenen
  Code zu brauchen.
- Ruft pro Platte zusätzlich `gpt_lesen()` (Schritt 1) auf, damit die
  spätere UI direkt weiß, was schon drauf ist und wie viel frei ist.
- Markiert die **Boot-Platte** (`ist_bootmedium`) über einen neuen
  Vergleich `ata_drive == vfs_laufwerk_ata_drive('C')` — C: wird in
  kernel.c immer mit genau der Boot-Platten-Nummer gemountet, also
  ist keine eigene globale "Boot-Laufwerk"-Variable nötig. Dafür kam
  ein neuer, kleiner Getter `vfs_laufwerk_ata_drive(char buchstabe)`
  in `vfs.h`/`vfs.c` dazu (gibt -1 zurück, wenn der Buchstabe nicht
  oder als Netzlaufwerk gemountet ist). Das setzt direkt die
  Sicherheitsregel aus Plan-Abschnitt 2 um ("die Platte, von der
  gerade gebootet wurde, wird nie als Ziel angeboten") — die
  eigentliche UI-Ausgrauung kommt aber erst mit Schritt 3.

**Marker-Datei `LIVEMEDIUM.DAT` jetzt scharf geschaltet:** der
Makefile-Image-Build (`build/win95os.img`) legt `C:\WIN95OS\` an und
kopiert eine leere `LIVEMEDIUM.DAT` hinein — jedes normal gebaute
Image ist damit ab sofort als Live-Medium erkennbar. Der Installer
(sobald er in Schritt 6 Dateien kopiert) wird diese Datei bewusst NICHT
mitkopieren, wie in der Ergänzung oben beschrieben.

**Nur zu Testzwecken:** `kernel.c` (Schritt 19, direkt nach der
Ersteinrichtung/Login-Weiche) ruft `installer_platten_ermitteln()`
testweise auf und loggt jede gefundene Platte über
`serial_debug_print()`. Das hat keinen Einfluss auf das Boot-
Verhalten — sobald Schritt 3 eine echte UI dafür hat, wird dieser
Test-Block durch den echten Aufruf ersetzt.

### Getestet

- `make clean && make`: sauber, keine neuen Warnungen.
- QEMU, Standard-Image (1 Platte, AHCI): `[installer] name=ahci0
  BOOTMEDIUM GPT-gueltig` — korrekt als Boot-Platte mit gültigem GPT
  erkannt.
- QEMU mit einer zweiten, leeren 32-MB-Platte über `-device nvme`:
  zusätzlich `[installer] name=nvme0n1 kein-GPT` — die zweite Platte
  wird gefunden, korrekt NICHT als Boot-Platte markiert, und da sie
  leer ist (keine Partitionstabelle), korrekt als `kein-GPT` erkannt
  (Fall "ganze Platte ist frei" für Schritt 3).
- Normale QEMU-Regression (IDE, Standard-Image) weiterhin sauber bis
  zum Desktop, keine neuen Fehler/Panics.

### Ehrlich offen

- Nur die primäre GPT-Kopie pro Platte wird geprüft (siehe Schritt-1-
  Einschränkung oben) — gilt jetzt auch für alle über `installer.c`
  aufgezählten Platten.
- Noch keine echte UI — die Testausgabe über die serielle Konsole ist
  ein Zwischenschritt, kein fertiges Feature. Ohne angeschlossenes
  Serial-Terminal auf echter Hardware unsichtbar (dieselbe bekannte
  Lücke wie in NVME_STATUS.md dokumentiert).
- Auf echter Hardware mit mehr als einer Platte noch nicht getestet
  (nur QEMU mit zwei virtuellen Platten).

## Schritt 3 (Plan-Abschnitt 9): Assistent-Oberfläche — FERTIG (nur Anzeige)

Neue Dateien `kernel/setup.h`/`kernel/setup.c` (Assistent) plus die
Startauswahl-Fenster-Implementierung in `programme.c`
(`programm_startauswahl_open()`). Der Test-Log-Block aus Schritt 2 ist
jetzt durch die echte UI ersetzt — `kernel.c` (Schritt 19) prüft
`vfs_exists(INSTALLER_LIVEMEDIUM_PFAD)` und öffnet bei fehlender
SYSTEM.DAT entweder die Startauswahl (Live-Medium) oder wie bisher
direkt die Ersteinrichtung (frisch installierte Platte).

**Startauswahl-Fenster:** zwei Knöpfe, "Installieren" (öffnet
`setup_assistent_open()`) und "Live-System ausprobieren" (öffnet wie
bisher `programm_ersteinrichtung_open()`). Schließen-Knopf verhält
sich wie "Live-System ausprobieren" (harmloseste Variante, gleiches
Prinzip wie bei der bestehenden Ersteinrichtung).

**Assistent (setup.c):** alle fünf Bildschirme aus Plan-Abschnitt 9,
soweit ohne Schreibzugriff sinnvoll:

1. Willkommen (Version, Erklärung)
2. Datenträger wählen — Liste aus `installer_platten_ermitteln()`
   (Schritt 2), Boot-Datenträger ausgegraut + "(Installationsmedium)"
   markiert (per `wg_punkt(..., aktiv=0)`, Klick auf diese Zeile wird
   ignoriert)
3. Art wählen — "Ganze Platte" immer verfügbar; "Freien Speicherplatz
   nutzen" nur, wenn `gpt_lesen()` einen freien Bereich gefunden hat,
   sonst der ehrliche Hinweis aus Plan-Abschnitt 6 (kein
   NTFS-Verkleinern, stattdessen "Volume verkleinern" in Windows)
4. Größe festlegen — nur bei "Freier Speicherplatz", einfaches
   Zahlenfeld in GB, gegen den tatsächlich verfügbaren Platz geprüft
5. Zusammenfassung — fasst Ziel/Modus/Größe zusammen

**Ehrlicher Ersatz für "Fortschritt"/"Fertig":** da Partitionieren/
Formatieren/Kopieren (Schritte 4-7) noch nicht existieren, öffnet
"Jetzt installieren" auf der Zusammenfassung keinen vorgetäuschten
Fortschrittsbalken, sondern einen klar beschrifteten Hinweis-
Bildschirm ("Vorschau abgeschlossen — das eigentliche Partitionieren
usw. ist noch nicht umgesetzt, es wurde nichts verändert"). Danach
geht es normal mit der Ersteinrichtung weiter — kein Datenverlust
möglich, da dieser Schritt nirgends schreibt.

### Getestet

- `make clean && make`: sauber (ein selbstverursachter
  Makro-Namenskonflikt `SETUP_H` zwischen dem Include-Guard und der
  Fenster-Höhen-Konstante wurde gefunden und behoben, seitdem keine
  neuen Warnungen).
- QEMU-Regression (IDE, Standard-Image): weiterhin sauber, kein
  PANIC/EXCEPTION im seriellen Log.
- QEMU mit Screendumps über die HMP-Konsole (`-display none`,
  `-monitor unix:...`, `screendump`) visuell geprüft: Startauswahl
  erscheint korrekt beim Boot (serielles Log bestätigt "Live-Medium
  erkannt - Startauswahl"), beide Knöpfe korrekt gezeichnet. Ein
  echter Maus-Klick über die Monitor-Konsole (`mouse_move`/
  `mouse_button`) auf "Installieren" wurde erfolgreich durchgeführt
  und hat sichtbar den Setup-Assistenten mit dem Willkommen-Bildschirm
  geöffnet — die Klick-Weiterleitung (wm_client_offset/
  wg_knopf_getroffen, identisch zum bereits bewährten
  Ersteinrichtung-Muster) funktioniert also nachweislich end-to-end.

### Ehrlich offen

- Nur der Übergang Startauswahl → Setup-Willkommen wurde per echtem
  Maus-Klick verifiziert — die Klicks auf den weiteren Assistent-
  Bildschirmen (Datenträger/Art/Größe/Zusammenfassung) sind nicht
  einzeln durchgeklickt worden, da die QEMU-Monitor-Maussteuerung
  (relative PS/2-Bewegungen ohne Rückkanal zur tatsächlichen
  Cursor-Position) sich als unzuverlässig/zeitaufwendig herausstellte.
  Sie verwenden aber exakt dasselbe, bereits produktiv bewährte
  Widget-/Event-Muster wie die Ersteinrichtung und die bereits
  getestete Startauswahl.
- Die Datenträger-Liste (Schritt 2) und `gpt_lesen()` (Schritt 1)
  wurden unabhängig bereits gegengeprüft (siehe deren eigene
  Abschnitte oben) — der Assistent zeigt nur, was diese liefern.
- "Freien Speicherplatz nutzen" wurde noch nicht mit einer echten
  Platte getestet, die tatsächlich schon eine Partition plus freien
  Bereich hat (nur mit einer leeren Platte, bei der diese Option
  korrekt ausgeblendet blieb).

## Schritt 4 (Plan-Abschnitt 5): `mkfs_fat32.c` — FERTIG

Neue Dateien `kernel/mkfs_fat32.h`/`kernel/mkfs_fat32.c`. Erzeugt ein
leeres, spezifikationskonformes FAT32-Dateisystem in einer
existierenden Partition — Boot-Sektor + Sicherungskopie (Sektor 6),
FSInfo-Sektor, zwei leere FAT-Kopien mit den drei reservierten
Einträgen, leeres Wurzelverzeichnis (ein Cluster), Datenträger-
bezeichnung sowohl im BPB als auch als Verzeichniseintrag, Volume-ID
aus der RTC. Verwendet dieselbe `struct fat32_bpb` wie `fat32.c`
(kein doppeltes Feld-Layout).

**Reiner Formatierer** — legt selbst keine Partitionstabelle an
(Schritt 5) und kopiert keine Dateien (Schritt 6).

### Ein echter Bug, gefunden durch den Gegentest (nicht nur behauptet)

Der erste Entwurf wählte die Clustergröße rein nach Partitionsgröße
(4 KB unter 8 GB, wie in Microsofts Tabelle) — das ergibt bei einer
100-MB-ESP nur rund 25.600 Cluster, **unter** der von der
FAT32-Spezifikation verlangten Mindestanzahl von 65.525 Clustern.
So ein Dateisystem nennt sich zwar FAT32, ist aber technisch keins
mehr und wäre für andere Systeme (allen voran Windows) unlesbar —
genau die Falle, vor der Plan-Abschnitt 5 ausdrücklich warnt. Der
Fehler fiel erst auf, weil `fsck.vfat` (echtes `dosfstools`,
unabhängig von unserem eigenen Code) das erste Testabbild ablehnte
("Logical sector size is zero" — Symptom eines mit 0 Clustern
kollabierten Layouts). Behoben: `cluster_layout_waehlen()` probiert
jetzt Clustergrößen von groß (32 KB) nach klein (512 Byte) durch und
nimmt die größte, die noch mindestens 65.525 Cluster ergibt — große
Platten bekommen dadurch weiterhin große (schnelle) Cluster, kleine
Partitionen wie die ESP fallen automatisch auf kleinere Cluster
zurück, statt ein ungültiges Dateisystem zu erzeugen.

### Getestet (gegen echte, unabhängige Werkzeuge — nicht nur den eigenen Code)

Host-seitiges natives Testprogramm (wie schon bei `gpt.c`: `mkfs_fat32.c`
+ `string.c` nativ kompiliert, `ata_write_sectors()`/`ata_read_sectors()`
durch einen dateibasierten Shim ersetzt), Ergebnis jeweils mit
`fsck.vfat -v` (echtes `dosfstools`) und `mtools` (`mdir`) gegengeprüft:

- 100 MB (ESP-Größe): `fsck.vfat` meldet 0 Fehler, 1024-Byte-Cluster,
  101.587 Cluster — `mdir` zeigt das korrekte Label "WIN95OS" und
  eine plausible Seriennummer.
- 500 MB: 0 Fehler, automatisch 4-KB-Cluster gewählt.
- 8 GB: 0 Fehler, automatisch 32-KB-Cluster gewählt (bestätigt, dass
  große Platten weiterhin die großen, empfohlenen Clustergrößen
  bekommen, nicht durchgehend die kleinstmögliche).
- 10 MB (absichtlich zu klein): korrekt mit einer klaren Fehlermeldung
  abgelehnt, kein ungültiges Dateisystem geschrieben.
- `make clean && make`: sauber, keine neuen Warnungen. QEMU-Regression
  unverändert sauber (Modul ist einkompiliert, aber noch nirgends
  aufgerufen).

### Ehrlich offen

- Kein Rückweg-Test über den eigenen `fat32.c`-Treiber (nur gegen
  `fsck.vfat`/`mtools`, bewusst unabhängige externe Werkzeuge statt
  den eigenen Code gegen sich selbst zu prüfen) — ein In-Kernel-Mount-
  Test kommt automatisch dazu, sobald der Installer (spätere Schritte)
  eine frisch formatierte Partition tatsächlich mountet.
- Keine automatische Rückwärts-Korrektur, falls die Partitionsgröße
  unglücklich zur FAT-Größen-Formel passt (kommt laut Formel aus
  Plan/fatgen103 in der Praxis nicht vor, aber ungetestet für jede
  denkbare Sektorenzahl).
- Keine Sicherungskopie des FSInfo-Sektors (nur der Boot-Sektor hat
  laut Plan-Abschnitt 5 eine Kopie) — spezifikationskonform, aber
  manche andere mkfs-Werkzeuge legen zusätzlich eine an.

## Schritt 5 (Plan-Abschnitt 3+4): `gpt.c` — Schreiben — FERTIG

`gpt.c`/`gpt.h` um `gpt_schreiben()` erweitert: schreibt eine
komplette, spezifikationskonforme GPT-Partitionstabelle — Protective
MBR (LBA 0, Typ 0xEE), primärer Header + Eintragstabelle, UND die
Sicherungskopie ganz am Ende der Platte (beide Kopien immer zusammen,
kein Modus schreibt nur eine — genau die in Plan-Abschnitt 3 genannte
Falle). Nimmt eine einfache Liste `struct gpt_write_partition`
(Typ/Start/Ende/Name) entgegen; erzeugt selbst eine zufällige
Disk-GUID und je eine eindeutige GUID pro Partition über
`konten_zufallszahl()` (dieselbe RDRAND-mit-RTC-Fallback-Quelle wie
für Konto-Salts, siehe konten.h — keine zweite Zufallsquelle nötig).

**Sicherheitsprüfung vor jedem Schreibvorgang:** alle Partitionen
müssen vollständig im nutzbaren Bereich liegen und dürfen sich nicht
überlappen — bei einem Verstoß wird **nichts** geschrieben (alles oder
nichts), mit einer Fehlermeldung auf der seriellen Konsole, welche
Regel verletzt wurde.

**Schreibreihenfolge bewusst gewählt:** erst die Sicherungskopie
(Tabelle dann Header), dann erst die primäre Kopie. Bricht der Vorgang
mittendrin ab (Stromausfall, Fehler), bleibt so wenigstens eine
vollständige, gültige Kopie übrig (die Sicherung) statt einer
unvollständigen primären Tabelle ohne Sicherung.

### Getestet (gegen echte, unabhängige Werkzeuge)

Host-seitiges natives Testprogramm (wie `gpt.c`s Lese-Test und
`mkfs_fat32.c`): `gpt_schreiben()` auf ein 500-MB-Testabbild
angewendet (ESP 100 MB + Systempartition mit dem Rest), dann:

- **Eigener Leser (Rundreise):** `gpt_lesen()` erkennt beide
  Partitionen korrekt (Typ, Start/Ende, Name), Freiflächenberechnung
  stimmt.
- **`sfdisk -d`** (unabhängiges `util-linux`-Werkzeug): erkennt exakt
  dieselben zwei Partitionen mit korrekten Typ-GUIDs, Namen, Start/
  Größe — keine Warnung, kein CRC-Fehler.
- **`fdisk -l`** (zweites, unabhängiges Werkzeug): identisches
  Ergebnis, zeigt "EFI System" und "Microsoft basic data" korrekt an.
- Randfälle: überlappende Partitionen korrekt abgelehnt (nichts
  geschrieben), eine zu große Partition (über das Ende der Platte
  hinaus) korrekt abgelehnt, eine leere Partitionsliste (0 Einträge)
  erzeugt korrekt eine gültige, leere GPT-Tabelle.
- `make clean && make`: sauber, keine neuen Warnungen. QEMU-Regression
  unverändert sauber (Funktion ist einkompiliert, aber noch nirgends
  aus dem Kernel heraus aufgerufen).

### Ehrlich offen

- Feste Tabellengröße (128 Einträge à 128 Byte = 32 Sektoren) — wie im
  Plan-Mockup und bei praktisch jedem GPT-Werkzeug üblich, aber nicht
  konfigurierbar.
- Kein Zusammenführen mit einer vorhandenen Tabelle — `gpt_schreiben()`
  überschreibt immer die komplette Tabelle. Für "Freien Speicherplatz
  nutzen" (bestehende Windows-Partitionen erhalten) muss die
  aufrufende Installer-Logik selbst die zu erhaltenden Partitionen aus
  einem vorherigen `gpt_lesen()` in die neue Liste mit übernehmen —
  das macht `gpt.c` nicht automatisch.
- `konten_zufallszahl()` ist wie dort dokumentiert kein
  kryptografischer Zufall — für eindeutige (nicht geheime) GUIDs
  reicht das, wäre für einen sicherheitskritischen Zweck aber zu wenig.
- Nicht auf echter Hardware getestet — nur host-seitig und (die
  Regression) in QEMU.

## Schritt 6: Dateikopie mit Fortschritt — FERTIG

Neues Modul `installer_copy.h`/`installer_copy.c`. Kopiert
`C:\KERNEL.BIN`, `C:\WIN95OS\` und `C:\Programme\` (rekursiv) auf das
Ziellaufwerk, mit laufendem Fortschritt (Dateiname + Prozentwert über
einen Callback) und Sofort-Abbruch bei der ersten fehlgeschlagenen
Datei (Rückgabe -1, `status->fehler_datei` nennt genau welche — wie
von PHASE9_PLAN.md Abschnitt 8 verlangt). `BENUTZER\` und `TEMP\`
werden bewusst NICHT kopiert, sondern über eine eigene, einfache
Funktion (`installer_leere_ordner_anlegen()`) leer auf dem Ziel
angelegt — sonst würden die Benutzerkonten des laufenden Live-Systems
auf die frisch installierte Platte übernommen, das Gegenteil einer
sauberen Neuinstallation (Klammerhinweis "(leer, wird bei
Ersteinrichtung gefüllt)" im Plan). Die Live-Medium-Markerdatei
(`LIVEMEDIUM.DAT`) wird beim Zählen UND beim Kopieren automatisch
übersprungen. `BOOTX64.EFI` → ESP ist bewusst NICHT Teil dieses
Schritts — das hängt am Boot-Eintrag-Mechanismus und wandert zu
Schritt 7, wo die ESP ohnehin gemountet werden muss.

Wiederverwendet bewusst dieselben VFS-Grundfunktionen
(`vfs_open`/`vfs_create`/`vfs_read`/`vfs_write`/`vfs_mkdir`/
`vfs_opendir`/`vfs_readdir`) statt eines neuen Schreibpfads — kein
Ersatz für `vfs_kopieren_baum()` (Explorer), sondern ein eigenes
schlankes Modul daneben, weil Explorer-Kopieren keinen
Fortschritts-Callback und keine "bei erstem Fehler abbrechen,
genau melden welche Datei"-Semantik braucht.

### Getestet

- Host-native Cross-Checks für Schritt 4/5 galten nur dem FERTIGEN,
  leeren Dateisystem bzw. der Partitionstabelle — dieser Schritt ist
  der erste ECHTE Schreibzugriff über unseren eigenen vfs.c/fat32.c-
  Treiber auf ein von unserem eigenen `mkfs_fat32.c` formatiertes
  Dateisystem. Dafür ein temporärer Boot-Zeit-Testhaken in `kernel.c`
  (nach dem Muster des ursprünglichen Schritt-2-Testblocks): sucht
  eine zweite, von der Boot-Platte verschiedene Testplatte, formatiert
  und mountet sie als `Z:`, kopiert die Standardliste von `C:`, gibt
  über die serielle Konsole Fortschritt/Ergebnis aus — inzwischen
  wieder entfernt, sobald die echte Installer-UI (Schritt 7/8) den
  Aufruf an ihrer eigenen Stelle übernimmt. Ein dauerhafter manueller
  Testweg bleibt über den neuen Shell-Befehl `kopietest <ata_drive>`
  erhalten (selbes Muster wie `rawdir`/`cfgtest`/`kontentest`) — der
  wurde selbst nicht noch einmal per GUI-Automatisierung durchgeklickt
  (siehe Schritt 3: QEMU-Tastatur/Maus-Automatisierung durch die
  echte Oberfläche war dafür schon zu unzuverlässig), sondern nur der
  Boot-Zeit-Testhaken mit identischer zugrundeliegender Logik.
- QEMU mit zwei AHCI-Platten (Boot-Stick + leere 200-MB-Testplatte):
  Kopiervorgang lief vollständig durch ("FERTIG: alles erfolgreich"),
  danach normaler Weiterboot ohne Panic/Exception.
- Unabhängige Gegenprobe (nicht nur eigener `gpt_lesen()`-artiger
  Rundlauf): `mdir`/`mcopy` (echtes mtools) auf dem beschriebenen
  Testabbild zeigen exakt die erwartete Struktur (`KERNEL.BIN`,
  `WIN95OS\` leer, `Programme\` mit allen 6 mitgelieferten `.ELF`-
  Dateien in identischer Byte-Größe wie auf der Quelle, `BENUTZER\`
  und `TEMP\` leer). `md5sum` von Quelle und kopiertem `KERNEL.BIN`
  ist identisch (echter Byte-für-Byte-Vergleich, nicht nur Größe).
  `fsck.vfat -n` auf dem Ergebnis meldet ein sauberes Dateisystem,
  keine Fehler.
- Bestätigt, dass `LIVEMEDIUM.DAT` korrekt NIE mitkopiert wird
  (`WIN95OS\` landet leer auf dem Ziel, wie es sein muss).

### Zwei echte Bugs gefunden und behoben (nicht nur der eigentliche Schritt-6-Code)

Genau die Art Fund, die nur ein echter Schreibtest zutage fördert —
`fsck.vfat`/`mtools` allein (Schritt 4/5) hätten beide nie entdeckt,
weil sie nur das fertige Dateisystem prüfen, nie den Schreibpfad
unseres eigenen Treibers:

1. **`mkfs_fat32.c`/Schritt 4 nachträglich korrigiert:** die
   Clustergrößen-Tabelle (`cluster_layout_waehlen()`) probierte bisher
   bis zu 32 KB/Cluster (spezifikationskonform), aber `fat32.c` (der
   bestehende Treiber, Phase 3) liest/schreibt an 13 Stellen einen
   ganzen Cluster in feste 4096-Byte-Puffer auf dem Stack/als
   statische Variable — nie zuvor verletzt, weil bislang jedes
   gemountete Dateisystem zufällig höchstens 4-KB-Cluster hatte. Beim
   ersten Schreibversuch auf ein von unserem eigenen `mkfs_fat32.c`
   formatiertes 200-MB-Testabbild (das nach der alten Tabelle 32-KB-
   Cluster gewählt hätte) wäre das ein Stack-Puffer-Überlauf gewesen.
   Behoben durch Kappung der Kandidatenliste auf maximal 8
   Sektoren/Cluster (4 KB) — ein 13-Stellen-Umbau von `fat32.c` auf
   dynamische Puffergrößen wäre der "vollständigere" Fix, aber ein
   unnötiges Risiko für einen reifen, gut getesteten Treiber (dieselbe
   Abwägung wie schon bei `blockdev.h` dokumentiert). Die
   Mindestcluster-Regel bleibt trotzdem erfüllt (4-KB-Cluster reichen
   bis weit in den Terabyte-Bereich).
2. **`fat32.c`, drei Stellen:** `fat32_create_entry()`,
   `fat32_alloc_cluster()` und die Schreibschleife in
   `fat32_write_file()` ignorierten bislang den Rückgabewert von
   `fat_write()` — ein fehlgeschlagenes Schreiben (egal aus welchem
   Grund: `write_enabled` noch aus, Gerät weg, Grenze überschritten)
   wurde als Erfolg gemeldet. Sichtbar geworden, weil ein erster
   Entwurf des Testhakens (oben) versehentlich VOR
   `fat32_enable_write(1)` stand: `vfs_create()` meldete Erfolg, das
   sofort folgende `vfs_open()` fand die Datei aber nicht — denn sie
   war nie wirklich geschrieben worden. Der Testhaken-Fehler war
   schnell behoben (Reihenfolge korrigiert), der Treiberfehler ist
   aber unabhängig davon real und betraf jede einzelne Datei-/
   Verzeichnis-Anlage sowie jeden Datei-Schreibvorgang im ganzen
   Projekt, auf jedem Laufwerk — jetzt geben alle drei Stellen den
   Fehler ehrlich weiter, statt ihn zu verschlucken.

### Ehrlich offen

- `BOOTX64.EFI` → ESP nicht Teil dieses Schritts (siehe oben, Schritt 7).
- Kein Rollback bei einem Fehler mitten im Kopiervorgang — bereits
  kopierte Dateien bleiben auf dem Ziel liegen. Bei einer echten
  Installation entscheidet ohnehin der Nutzer im nächsten Schritt, ob
  erneut versucht oder abgebrochen wird ("Der Nutzer hat das letzte
  Wort").
- 16-KB-Blockgröße statt der ursprünglichen 512 Byte (Performance,
  siehe Kommentar in `installer_copy.c`) — willkürlich gewählt, nicht
  gegen andere Größen gemessen.
- `fat32.c`s Rückgabewert-Fix ist gezielt (drei konkret gefundene
  Stellen), keine systematische Durchsicht aller ~13 `fat_write()`-
  Aufrufstellen im Modul — eine (in `fat32_rename()`, Wiederherstellen
  des Erstellungsdatums nach einem Umbenennen) blieb bewusst
  unverändert, weil sie rein kosmetisch ist und der eigentliche
  Umbenennen-Vorgang zu dem Zeitpunkt schon erfolgreich war.
- Nicht auf echter Hardware getestet — nur QEMU (zwei AHCI-Platten)
  und die unabhängigen Host-Werkzeuge gegen das Testabbild.

## Schritt 6.5: Zusatzfund beim Testen von Schritt 7

Beim `fsck.fat`-Test einer von der Installationsroutine frisch
beschriebenen Zielplatte fiel auf: `fsck.fat -n` meldete "Free
cluster summary wrong" — die FSInfo-Zahl entsprach noch dem
Formatierzustand, obwohl längst Dateien draufgeschrieben waren. Grund:
`fat32_write_named()`/`fat32_delete()`/`fat32_delete_lang()`/
`fat32_mkdir()`/`fat32_rename()` aktualisieren FSInfo alle schon nach
ihrer jeweiligen Operation — nur der eigentliche `vfs_write()`-
Schreibstrom (`fat32_write_file()`, über den installer_copy.c/
installer_boot.c jede kopierte Datei schreiben) tat das bisher NICHT,
obwohl er über `fat32_alloc_cluster()` genauso neue Cluster belegt.
Auf der Boot-Platte C: fiel das nie auf, weil `kernel.c` dort beim
Mounten einmalig `fat32_update_fsinfo()` aufruft — das kaschierte die
Lücke, behob sie aber nicht. **Behoben:** ein `fat32_update_fsinfo()`-
Aufruf am Ende von `fat32_write_file()` (nur auf dem Erfolgspfad, nur
einmal pro fertig geschriebener Datei — NICHT pro Cluster, das wäre
bei mehrere-MB-großen Dateien wie `KERNEL.BIN` dieselbe Art
Performance-Falle wie schon bei der Blockgröße). `fat32_create_entry()`
blieb bewusst unangetastet (Randfall "Verzeichnis erweitern" kann
höchstens einen einzigen Cluster verfehlen lassen — Punktfix-vs-
Risiko-Abwägung wie beim mkfs_fat32.c-Cluster-Limit). Nach dem Fix:
`fsck.fat -n` meldet für dieselbe Zielplatte keine Diskrepanz mehr.

## Schritt 7: Boot-Eintrag — FERTIG

Neue Dateien `kernel/installer_boot.h`/`.c` sowie eine Erweiterung von
`boot/bootx64.c`. Macht ein installiertes Zielsystem bootfähig, wie in
PHASE9_PLAN.md Abschnitt 7 beschrieben:

- **Installer-Seite** (`installer_bootfaehig_machen()`): kopiert
  `BOOTX64.EFI` vom Live-Medium (`C:\EFI\BOOT\BOOTX64.EFI`) nach
  `EFI\WIN95OS\BOOTX64.EFI` auf der Ziel-ESP, legt dort eine leere
  Auftragsdatei `SETBOOT.REQ` an. Rückfallebene: kopiert zusätzlich
  nach `EFI\BOOT\BOOTX64.EFI` (dem firmware-weiten Standardpfad) — aber
  nur, wenn dort noch nichts liegt; liegt dort schon etwas (z.B. eine
  vorhandene Windows-Installation), wird nichts überschrieben, das
  Modul meldet den Konflikt nur zurück. Die Abwägung "sichern und den
  Nutzer fragen" gehört laut Plan nicht in dieses Low-Level-Modul,
  sondern in den interaktiven Assistenten aus Schritt 3.
- **Bootloader-Seite** (`process_setboot_request()` in
  `boot/bootx64.c`, aufgerufen als neuer Schritt "2b" in `efi_main()`,
  vor `ExitBootServices()`): prüft bei jedem Start, ob `SETBOOT.REQ`
  auf der ESP liegt, von der gerade gebootet wird. Falls ja: baut über
  `FileDevicePath()` den vollen Geräte+Dateipfad zu
  `EFI\WIN95OS\BOOTX64.EFI`, setzt von Hand einen `EFI_LOAD_OPTION`-
  Byte-Puffer zusammen (kein benanntes struct dafür in gnu-efi
  vorhanden), sucht einen freien `Boot####`-Slot, schreibt ihn per
  `RT->SetVariable()`, hängt ihn ans Ende von `BootOrder`
  (`LibInsertToTailOfBootOrder()`, bewusst ans Ende, nicht als neuen
  Standard — das wäre eine Entscheidung, die dem Nutzer zusteht) und
  löscht danach in jedem Fall (Erfolg oder Fehlschlag) die
  Auftragsdatei — sonst bliebe der Nutzer in einer stillen
  Endlosschleife hängen, die bei jedem weiteren Boot denselben
  aussichtslosen Versuch wiederholt.

### Echter Fund in einer Fremdbibliothek (nicht im eigenen Code)

Beim ersten Testlauf schlug das Anlegen des NVRAM-Eintrags mit
`EFI_INVALID_PARAMETER` fehl — obwohl `LibSetVariable()` (gnu-efi) laut
Header genau dafür da ist. Durch Disassemblieren von `misc.o` aus
`/usr/lib/libefi.a` gefunden: `LibSetVariable()` ruft
`RT->SetVariable()` intern mit fest einprogrammierten Attributen `0x6`
(`EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS`) auf
und lässt dabei `EFI_VARIABLE_NON_VOLATILE` (`0x1`) komplett weg — ein
Boot-Eintrag ohne dieses Bit ergibt für die Firmware keinen Sinn (er
müsste ja einen Kaltstart überleben) und wird von OVMF entsprechend
abgelehnt. Zum Vergleich: `LibInsertToTailOfBootOrder()` (dieselbe
Bibliothek, dieselbe Datei) verwendet für die `BootOrder`-Variable
korrekt `0x7` (inklusive NON_VOLATILE) — die Lücke steckt also
tatsächlich nur in `LibSetVariable()` selbst. **Behoben** durch einen
direkten `uefi_call_wrapper(RT->SetVariable, 5, ...)`-Aufruf mit den
richtigen Attributen, statt sich auf den fehlerhaften Helfer zu
verlassen.

### Getestet

- **Build:** Bootloader (`gcc -Wall -Wextra`) und Kernel bauen ohne
  eine einzige neue Warnung.
- **QEMU, zwei Platten** (Live-Medium als `satadisk`, 200-MB-Testplatte
  als `zieldisk`, beide an AHCI): temporärer Testhaken in `kernel.c`
  (identisch zum permanenten `boottest`-Shell-Kommando, aber
  automatisch bei jedem Boot) formatiert die Testplatte, kopiert die
  Standarddateien, legt `BENUTZER`/`TEMP` an und ruft anschließend
  `installer_bootfaehig_machen()` auf. Serielles Log bestätigt jeden
  Schritt inklusive erfolgreicher Rückfallkopie (die Testplatte war ja
  leer, `EFI\BOOT\` also frei).
- **Unabhängige Werkzeuge gegen das Testabbild:** `mdir` (mtools)
  bestätigt den erwarteten Baum (`EFI\WIN95OS\BOOTX64.EFI`,
  `EFI\WIN95OS\SETBOOT.REQ` mit 0 Byte, `EFI\BOOT\BOOTX64.EFI`);
  `md5sum` bestätigt Byte-Identität beider `BOOTX64.EFI`-Kopien mit dem
  Original auf dem Live-Medium (`c98ff78e...`); `fsck.fat -n` über ein
  Loop-Device meldet sauber (nach dem FSInfo-Fix oben, siehe Schritt
  6.5).
- **Der eigentliche NVRAM-Testlauf** (der Kern von Schritt 7): die
  Zielplatte allein (ohne Live-Medium) neu gebootet. Serielles Log
  zeigt exakt die erwartete Kette: `SETBOOT.REQ gefunden...` →
  `Boot-Eintrag 'Win95OS' angelegt (Boot0002).` — danach `EFI\WIN95OS\`
  enthält nur noch `BOOTX64.EFI`, `SETBOOT.REQ` ist weg (per `mdir`
  bestätigt). Ein dritter Boot mit demselben Abbild/derselben
  `OVMF_VARS.fd` zeigt keine erneute `SETBOOT.REQ`-Meldung mehr —
  korrekt idempotent, keine Endlosschleife. In allen drei Boots: 0
  PANIC/EXCEPTION-Treffer im seriellen Log, normaler Bootverlauf bis
  zur seriellen Konsole.
- Regressionstest auf dem normalen Ein-Platten-Image (Live-Medium)
  nach Entfernen des temporären Testhakens: weiterhin 0 PANIC/
  EXCEPTION, weiterhin `[OK] Live-Medium erkannt - Startauswahl`.

### Ehrlich offen

- Das "sichern und den Nutzer fragen"-Verhalten bei einem Konflikt auf
  `EFI\BOOT\BOOTX64.EFI` (z.B. vorhandenes Windows) ist NICHT
  implementiert — `installer_bootfaehig_machen()` meldet den Konflikt
  nur über `out_fallback_konflikt` zurück. Die eigentliche
  Nutzerinteraktion gehört laut eigener Einschätzung in den
  interaktiven Assistenten (Schritt 3), wurde dort aber noch nicht
  angebunden — diese Anbindung fehlt noch.
- Der neue Boot-Eintrag landet bewusst am ENDE der `BootOrder`, wird
  also nicht automatisch zum Standard-Bootziel. Ob das die richtige
  Voreinstellung ist (vs. an den Anfang setzen, vs. den Nutzer fragen),
  wurde nicht mit Quadrat abgestimmt — reine Einschätzung während der
  Umsetzung, "der Nutzer hat das letzte Wort" also hier noch nicht
  eingeholt.
- Kein Umgang mit einem bereits vollen NVRAM-Speicher jenseits der
  50000 Slots (0x0000–0xFFFE durchprobiert, was praktisch nie
  ausgeschöpft sein dürfte, aber ungetestet).
- Kein eigenes Boot-Menü (laut Plan explizit außerhalb von Phase 9).
- Das permanente `boottest`-Shell-Kommando (`kernel/shell.c`) wurde
  NICHT über die echte GUI erneut geprüft — wie schon `kopietest` in
  Schritt 6 aus denselben Gründen (Tastatur/Maus-Automatisierung durch
  die GUI unzuverlässig, siehe Schritt 3). Der eigentliche Testlauf
  dieser Sitzung lief über einen temporären, automatischen Testhaken in
  `kernel.c` (identische Logik), der nach dem Test wieder entfernt
  wurde.
- Nicht auf echter Hardware getestet — NVRAM-Schreibzugriffe sind auf
  echter Hardware nicht folgenlos wie in QEMU/OVMF (wo NVRAM nur die
  virtuelle `OVMF_VARS.fd` ist). Genau deshalb sieht PHASE9_PLAN.md
  Abschnitt 10 echte Hardware erst als letzten Schritt vor, mit
  abgeklemmten anderen Platten.

## Schritt 8: Assistent an echte Installation angebunden — FERTIG

`kernel/setup.c`/`.h` überarbeitet: der Assistent aus Schritt 3 (bis
dahin reine Anzeige, hat nie geschrieben) ruft jetzt bei "Jetzt
installieren" tatsächlich, synchron, in dieser Reihenfolge:
Partitionieren (`gpt_schreiben()`, Schritt 5), Formatieren
(`mkfs_fat32_formatieren()`, Schritt 4), Dateien kopieren mit
Live-Fortschritt (`installer_copy.h`, Schritt 6), bootfähig machen
(`installer_boot.h`, Schritt 7). Bricht bei jedem Fehler sofort ab,
zeigt die betroffene Datei/den betroffenen Schritt statt eine
erfolgreiche Installation vorzutäuschen (neuer Bildschirm
`SETUP_FEHLGESCHLAGEN`).

- **Fortschrittsanzeige während der Installation** (neuer Bildschirm
  `SETUP_INSTALLIEREN`): das Fenstersystem ist einfädig und
  kooperativ — `wm_update()` wird nur zwischen den Iterationen der
  Hauptschleife aufgerufen, ein langer synchroner Aufruf mitten in
  einem Knopf-Klick-Handler blockiert also normalerweise das ganze
  System bis er zurückkehrt, ohne dass währenddessen irgendetwas neu
  gezeichnet würde. Es gibt im Projekt auch noch keinen
  Fortschrittsbalken als Widget, und alle bisherigen langen Vorgänge
  (Defrag, Update, ScanDisk) zeigen deshalb während ihrer Laufzeit gar
  nichts an. Lösung: der Kopier-Fortschritt-Callback aus
  `installer_copy.h` ruft selbst direkt `wm_update(); fb_present();`
  auf (gedrosselt: nur bei Dateiwechsel oder jedem 8. Aufruf, um nicht
  bei jeder kopierten Datei einen vollen Redraw zu erzwingen) — zeigt
  aktuellen Dateinamen und Prozent an.
- **"Ganze Platte"-Variante**: eine einzelne ESP-Partition über den
  gesamten nutzbaren Bereich (`start_lba=34` bis `gesamt_sektoren-34`,
  die gleiche Formel wie in `kernel/shell.c:cmd_boottest()`).
- **"Freier Speicherplatz"-Variante**: bestehende Partitionen werden
  unverändert in den `gpt_schreiben()`-Aufruf übernommen, die neue
  ESP wird an den Anfang des größten freien Bereichs gelegt und auf
  die vom Nutzer gewünschte Größe begrenzt (mit einer defensiven
  Begrenzung auf das Ende des freien Bereichs als zusätzliche
  Absicherung, auch wenn `SETUP_GROESSE` die gewünschte Größe bereits
  vorher gegen den freien Bereich geprüft hat).
- Wie schon in Schritt 7 festgelegt: es wird ausschließlich auf die
  vom Nutzer gewählte ZIEL-Platte geschrieben, nie auf das
  Boot-/Live-Medium (`ist_bootmedium`-Prüfung aus `installer.h`) —
  der Kommentar in `setup.c`, der bisher (aus der Zeit der reinen
  Anzeige) noch behauptete, Schritt 3 schreibe nirgendwo, wurde
  entsprechend korrigiert.

### Getestet

- **Build:** `kernel/setup.c` einzeln mit `gcc -Wall -Wextra` geprüft
  (0 Fehler/Warnungen), danach vollständiger `make`-Lauf ohne eine
  einzige neue Warnung.
- **QEMU, zwei Platten, "ganze Platte"-Variante End-zu-Ende**: über
  einen temporären Testhaken in `kernel.c` (identische
  Partitionsgeometrie-Formel wie im echten Assistenten) durchgespielt:
  Partitionieren → Rücklesen+Vergleich via `gpt_lesen()` (Anzahl,
  Start-/End-LBA, Typ) → Formatieren → Mounten → Kopieren → leere
  Ordner anlegen → bootfähig machen → Aushängen. Unabhängige
  Werkzeuge gegen das Testabbild: `sfdisk -d` und `fdisk -l`
  (util-linux, nicht die eigene `gpt_lesen()`) bestätigen die
  GPT-Struktur; `mdir`/`mcopy` bestätigen den Dateibaum; `md5sum`
  bestätigt Byte-Identität kopierter Dateien; `fsck.fat -n` über ein
  Loop-Device mit Partitions-Offset meldet sauber.
- **Zweiter Boot der Zielplatte allein**: bestätigt, dass die
  komplette SETBOOT.REQ → NVRAM-Eintrag → Löschen-Kette auch mit
  dieser echten Partitions-Geometrie funktioniert (Schritt 6/7 hatten
  das nur mit der partitionslosen "Superfloppy"-Testplatte geprüft,
  nicht mit einer über `gpt_schreiben()` erzeugten GPT-Partition).
- **Regressionstest** auf dem normalen Ein-Platten-Image (Live-Medium)
  nach vollständigem Entfernen des temporären Testhakens aus
  `kernel.c`: 0 PANIC/EXCEPTION-Treffer, weiterhin
  `[OK] Live-Medium erkannt - Startauswahl`.

### Ehrlich offen

- Die **"Freier Speicherplatz"-Variante** wurde nur per Code-Review
  geprüft, NICHT End-zu-Ende in QEMU getestet (das würde eine
  Testplatte mit einer bereits vorhandenen "fremden" Partition
  voraussetzen, den Assistenten-Pfad dagegen laufen lassen und danach
  sowohl die unangetastete Alt-Partition als auch die neue Partition
  an der richtigen Stelle verifizieren). Das ist eine echte,
  ungetestete Lücke.
- Die **Live-Fortschrittsanzeige** (`wm_update()`/`fb_present()` direkt
  aus dem Kopier-Callback) wurde über die zugrundeliegende Logik des
  Testhakens durchlaufen, aber NICHT visuell bestätigt — der Testlauf
  war ein reiner Headless-QEMU-Lauf mit seriellem Log, kein
  Screenshot/keine optische Kontrolle des tatsächlich gerenderten
  Bildschirms.
- **Kein GUI-Maus-Klick-Durchlauf** durch den Assistenten selbst
  (bereits in Schritt 3 als unzuverlässig dokumentiert) — der Testlauf
  dieser Sitzung lief wie schon in Schritt 6/7 über einen temporären,
  automatischen Testhaken in `kernel.c` mit identischer Logik, der
  nach dem Test wieder vollständig entfernt wurde.
- Das "sichern und den Nutzer fragen"-Verhalten bei einem
  `EFI\BOOT\BOOTX64.EFI`-Konflikt (aus Schritt 7 offen gelassen) ist
  weiterhin NICHT umgesetzt — `setup.c` zeigt den Konflikt auf dem
  Erfolgsbildschirm nur als Hinweistext an, fragt aber nicht aktiv
  nach, ob überschrieben werden soll.
- Nicht auf echter Hardware getestet (siehe Begründung in Schritt 7 —
  gilt hier unverändert).

## Nächster Schritt

Ein eigener Boot-Manager wurde als mögliche, aber nicht fest
zugesagte nächste Aufgabe genannt ("vielleicht"). Noch nicht
begonnen — wartet auf Bestätigung.
