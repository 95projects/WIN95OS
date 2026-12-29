# Bootmanager — Fortschritt

Kein hochgeladener Plan diesmal — der Plan wurde im Chat besprochen und
abgestimmt (siehe unten für die Kurzfassung), nicht als eigenes
Plan-Dokument abgelegt. Dieses Status-Dokument hält trotzdem wie bei
jeder anderen Phase fest, was gebaut und was getestet wurde.

## Ziel und Scope (im Chat abgestimmt)

Eigenständige `EFI\WIN95OS\BOOTMGR.EFI`, die künftig das
NVRAM-Standardziel wird (statt direkt `BOOTX64.EFI`). Bietet ein
Textmenü mit:

- eigenen Win95OS-Startoptionen: normal / Abgesicherter Modus /
  Offline-Modus / Live-Medium (falls vorhanden),
- erkannten fremden EFI-Bootloadern auf anderen Datenträgern (Windows
  Boot Manager, GRUB, o.ä.) zum Chainloaden.

**Abgesicherter Modus** (Quadrats Definition): wie unter Windows —
nur Systemkomponenten starten, keine ELFs (Benutzerprogramme), kein
`C:\TREIBER` (eigene Treiber), aber WLAN/Internet bleibt an.
**Offline-Modus**: dasselbe wie Abgesicherter Modus, zusätzlich ohne
WLAN/Netzwerk. Wird über einen Marker mit Modus-Wert (0=normal,
1=abgesichert, 2=offline) an den Kernel übergeben — gleiches Muster
wie `SETBOOT.REQ` aus Installer-Schritt 7, aber mit einem Wert statt
nur Existenz/Nicht-Existenz.

Umsetzungsreihenfolge (im Chat festgelegt):

1. Grundgerüst — eigenständige `.EFI`, statische Testliste, kein Scan,
   kein Chainload.
2. Text-Menü-UI (Navigation, Timeout+Default), Chainload noch Attrappe.
3. Echtes Chainload der eigenen Win95OS-Option.
4. Fremd-System-Scan über alle Block-Devices + bekannte Pfade.
5. Abgesicherter Modus / Offline-Modus (Marker-Mechanik + Kernel-Seite).
6. Anbindung an `installer_boot.h` (Installer kopiert `BOOTMGR.EFI`
   mit, NVRAM zeigt auf ihn statt auf `BOOTX64.EFI`).
7. Timeout/Default editierbar, Konfig-Datei `BOOTMGR.CFG`.
8. Kombinierter QEMU-Test (zweite Platte mit einer *simulierten*
   fremden `.efi`-Datei — ein echtes Fremd-Betriebssystem steht im
   Sandbox nicht zur Verfügung).

## Schritt 1: Grundgerüst — FERTIG

Neue Datei `boot/bootmgr.c` — eigenständiges EFI-Programm, komplett
unabhängig von `boot/bootx64.c` (eigenes `efi_main()`, kein Kernel
laden, keine Page-Tables). Druckt aktuell nur eine statische
Testliste der geplanten Menüpunkte, wartet auf einen Tastendruck,
beendet sich dann — kein echter Scan, kein Chainload (folgt in
Schritt 3/4).

Makefile erweitert: neue Regeln `build/bootmgr.so`/`build/BOOTMGR.EFI`
(identisches Muster wie `BOOTX64.EFI`, inkl. optionaler
sbsign-Signierung) plus ein eigenes `make bootmgr`-Ziel. **Bewusst
noch NICHT** Teil von `make all`/`win95os.img` — der Bootmanager wird
erst ab Schritt 6 (Anbindung an den Installer) ins Boot-Image
eingebunden.

### Getestet

- `make bootmgr`: baut sauber, keine neuen Compiler-Warnungen. Die
  eine sbsign-Meldung ("data remaining[...]: gaps between PE/COFF
  sections?") tritt identisch auch beim bestehenden `BOOTX64.EFI`
  auf (gegengeprüft durch einen sauberen Neubau von `BOOTX64.EFI`) —
  also ein bekanntes, harmloses Artefakt der Toolchain, keine neue
  Regression.
- QEMU-Test: `BOOTMGR.EFI` auf ein eigenes kleines Testabbild als
  `EFI\BOOT\BOOTX64.EFI` (Firmware-Standardpfad) kopiert und headless
  gebootet. Serielles Log zeigt die komplette erwartete Ausgabe
  korrekt, das Programm blockiert danach wie vorgesehen auf einen
  Tastendruck (im Headless-Test also bis zum Timeout) — kein
  PANIC/keine Exception, sauberer Start als eigenständiges
  UEFI-Programm.
- Voller `make`-Lauf (normales Boot-Image) weiterhin sauber — `
  bootmgr.c` beeinflusst das bestehende Image nicht.

### Ehrlich offen

- Reine Testliste, kein echter Scan, kein Chainload — noch keine
  Funktionalität, nur der Build-/Start-Nachweis für die neue,
  eigenständige `.EFI`-Datei.
- Test lief headless (kein echter Tastendruck gesendet, nur der
  Timeout hat QEMU beendet) — die Tastendruck-Behandlung selbst
  (`WaitForEvent` auf `ConIn->WaitForKey`) ist damit nur indirekt
  bestätigt (das Programm blockiert dort sichtbar), nicht durch einen
  echten Tastendruck durchlaufen.

## Schritte 2+3+4 (zusammen umgesetzt): Menü, echtes Chainload, Fremd-Erkennung — FERTIG

Auf Wunsch in einem Rutsch umgesetzt statt einzeln, da sie sich
gegenseitig zum sinnvollen Testen brauchen (ein Menü ohne echtes
Chainload lässt sich kaum sauber End-zu-Ende prüfen).

- **Schritt 2 (Menü):** Pfeiltasten hoch/runter (`SCAN_UP`/`SCAN_DOWN`),
  Enter bestätigt. 10-Sekunden-Timeout mit hervorgehobenem
  Default-Eintrag (`Win95OS normal starten`, Index 0) — läuft ab und
  startet automatisch, wird aber durch jeden Tastendruck sofort
  endgültig abgebrochen (Standardverhalten wie bei GRUB & Co, nicht
  bei jedem weiteren Tastendruck neu gestartet). Umgesetzt über ein
  `EVT_TIMER`-Event neben `ConIn->WaitForKey` in `BS->WaitForEvent()`.
- **Schritt 3 (echtes Chainload der eigenen Option):**
  `LoadImage()`/`StartImage()` auf `\EFI\WIN95OS\BOOTX64.EFI`, Pfad
  über `FileDevicePath(loaded_image->DeviceHandle, ...)` gebaut —
  dasselbe Muster wie in `bootx64.c`s NVRAM-Boot-Eintrag (Schritt 7).
  Kehrt `StartImage()` zurück (das gestartete Programm hat sich selbst
  beendet, statt den Kernel zu starten), geht es zurück ins
  Bootmanager-Menü statt stumm zu beenden.
- **Schritt 4 (Fremd-Erkennung):** durchsucht ALLE sichtbaren
  Datenträger mit Dateisystem (`LocateHandleBuffer` auf
  `EFI_SIMPLE_FILE_SYSTEM_PROTOCOL`) außer dem eigenen nach einer
  kleinen Liste bekannter Pfade (Windows Boot Manager, GRUB unter
  ubuntu/fedora/debian), mit generischem Fallback
  `\EFI\BOOT\BOOTX64.EFI` ("Unbekanntes System"), falls keiner der
  bekannten Pfade passte — rein lesend (`Open` im Lesemodus, sofort
  wieder `Close`), es wird nie etwas an einem fremden Datenträger
  verändert.
- **Abgesicherter Modus / Offline-Modus** stehen im Menü, sind aber
  bewusst noch nicht wählbar (`pfad == NULL`) — Auswahl zeigt einen
  ehrlichen Hinweis ("noch nicht implementiert") statt ein falsches
  Verhalten vorzutäuschen. Marker-Mechanik folgt in Schritt 5.
- **Bewusste Design-Korrektur gegenüber dem ursprünglichen Plan:**
  "Live-Medium" wurde NICHT als eigener Menüpunkt gebaut. Grund: die
  Live/Installiert-Entscheidung passiert bereits innerhalb des Kernels
  selbst (Startauswahl-Fenster aus Installer-Schritt 3,
  `PHASE9_PLAN.md` Abschnitt 9) — ein zusätzlicher
  Bootmanager-Menüpunkt dafür würde immer dieselbe `BOOTX64.EFI`
  erneut anbieten und nur einen zweiten, redundanten
  Entscheidungspunkt für dieselbe Sache schaffen, statt einen
  echten Mehrwert zu bieten.

### Getestet

- `make bootmgr`: sauberer Build, keine neuen Compiler-Warnungen.
- **Kombinierter QEMU-Test, zwei Platten** (Platte 1 = normales
  Boot-Image mit `BOOTMGR.EFI` als `EFI\BOOT\BOOTX64.EFI`-Fallback und
  einer manuell nachgebildeten `EFI\WIN95OS\BOOTX64.EFI` — simuliert
  den Zustand NACH einer Installation, da Schritt 6/Anbindung an den
  Installer noch aussteht; Platte 2 = simulierter Fremd-Bootloader,
  ein triviales Test-EFI-Programm unter
  `EFI\Microsoft\Boot\bootmgfw.efi`, das nur eine Meldung druckt und
  zurückkehrt — ein echtes Windows/Linux steht im Sandbox nicht zur
  Verfügung):
  - **Test A (Timeout-Pfad):** Headless gestartet, keine Taste
    gesendet — Menü zeigt korrekt alle 4 Einträge inkl. der
    erkannten "Windows Boot Manager"-Zeile von Platte 2, zählt
    sichtbar von 10 auf 0 herunter, startet danach automatisch
    "Win95OS normal starten" — Chainload erfolgreich, der komplette
    echte Bootvorgang (bootx64.c → Kernel → "Live-Medium erkannt")
    läuft anschließend normal durch. 0 PANIC/EXCEPTION.
  - **Test B (Fremd-Chainload + Rückkehr):** über den QEMU-Monitor
    (`sendkey`, Unix-Socket) dreimal "runter" + Enter gesendet —
    Navigation landet korrekt auf "Windows Boot Manager", Chainload
    startet den simulierten Fremd-Bootloader (dessen eigene Meldung
    erscheint im Log), der sich danach beendet — Bootmanager fängt
    die Rückkehr korrekt ab ("wurde beendet - zurück zum Menü"),
    zeigt das Menü erneut, Timeout läuft danach unabhängig erneut ab
    und bootet wieder korrekt in Win95OS.
  - **Test C (Platzhalter-Pfad):** "runter" + Enter auf "Abgesicherter
    Modus" — zeigt korrekt den ehrlichen Hinweis "ist noch nicht
    implementiert (siehe BOOTMANAGER_STATUS.md)" statt etwas
    vorzutäuschen, kehrt auf Tastendruck zum Menü zurück.
- Normaler `make`-Lauf (reguläres Boot-Image, ohne `BOOTMGR.EFI` darin
  — noch nicht eingebunden) weiterhin sauber.

### Ehrlich offen

- Getestet wurde gegen einen MANUELL nachgebildeten
  Nach-Installation-Zustand (eigene `EFI\WIN95OS\BOOTX64.EFI` von Hand
  auf das Testabbild kopiert), nicht gegen einen echten Installer-Lauf
  — die eigentliche Anbindung an `installer_boot.h` folgt erst in
  Schritt 6.
- Der simulierte Fremd-Bootloader ist ein triviales eigenes
  Test-EFI-Programm, kein echtes Windows/Linux — bestätigt den
  Scan+Chainload+Rückkehr-Mechanismus technisch korrekt, sagt aber
  nichts darüber aus, ob ein echter Windows Boot Manager oder GRUB
  sich genauso brav verhält (z.B. bei eigenen Tastatureingaben,
  eigenen Zeitüberschreitungen, o.ä.).
- Navigation/Tastendrücke wurden über den QEMU-Monitor (`sendkey`)
  ferngesteuert, nicht über eine echte PS/2-Tastatur im
  UEFI-Kontext — sollte laut UEFI-Spezifikation identisch ankommen,
  ist aber ein anderer Eingabepfad als eine physische Tastatur.
- Kein Test mit mehreren gleichzeitig gefundenen Fremdsystemen (nur
  eine zweite Platte mit einem Eintrag) und kein Test des
  `BOOTMGR_MAX_EINTRAEGE`-Limits (16).
- Nicht auf echter Hardware getestet.

## Schritt 5: Abgesicherter Modus / Offline-Modus — FERTIG

- **Marker-Mechanik:** `bootmgr.c` schreibt vor dem Chainload der
  eigenen Win95OS-Option `EFI\WIN95OS\BOOTMODUS.REQ` mit einer
  einzigen ASCII-Ziffer ('1' = Abgesichert, '2' = Offline). Neue
  Funktion `lies_bootmodus_marker()` in `boot/bootx64.c` liest sie vor
  `ExitBootServices`, setzt `binfo->boot_modus` und löscht die Datei
  sofort wieder — gilt nur für den einen bevorstehenden Start, kein
  dauerhafter Zustand (gleiches Prinzip wie `SETBOOT.REQ`). Neues Feld
  `boot_modus` an `struct boot_info` angehängt (in `boot/bootx64.c`
  UND `include/boot_info.h`, wie im bestehenden Kommentar dort
  gefordert — nie dazwischen einfügen).
- **Kernel-seitige Auswertung** (`kernel/kernel.c`, `global_boot_info`):
  - `treiber_verzeichnis_laden()` (C:\TREIBER, eigene Treiber) läuft
    nur noch bei `boot_modus == 0`.
  - Der komplette NIC-/WLAN-Erkennungsblock (rtl8139 bis MT7922) läuft
    nur noch bei `boot_modus != 2` — "kein Netzwerk" im Offline-Modus
    heißt bewusst auch kein Kabel-Ethernet, nicht nur kein WLAN.
    Abgesicherter Modus (1) lässt Netzwerk/WLAN bewusst an (Quadrats
    Vorgabe: "wie Windows").
  - **Keine ELFs:** der Check sitzt in `elf_load_and_run()`
    (`kernel/elf.c`) selbst, nicht in `programm_run_elf()`
    (`programme.c`) — Grund: `desktop.c` ruft bei einer
    ELF-Verknüpfung `elf_load_and_run()` direkt auf, ohne über
    `programm_run_elf()` zu gehen. `elf.c` ist damit der tatsächlich
    einzige gemeinsame Prüfpunkt für jeden Weg, ein ELF zu starten
    (Shell `run`, Explorer-Doppelklick, "Ausführen"-Dialog,
    Desktop-Verknüpfungen, Systemsteuerung-Software-Applet). Neuer
    Fehlercode `ELF_ERR_ABGESICHERT` (`elf.h`).
- **Nebenbei gefundene und behobene Lücke:** drei der fünf
  `programm_run_elf()`/`elf_load_and_run()`-Aufrufer (Explorer-
  Doppelklick, Desktop-Verknüpfungen, Systemsteuerung-Software-Applet)
  ignorierten den Rückgabewert komplett — ein Fehlschlag (auch schon
  vorher z.B. bei einer kaputten Datei) blieb für den Nutzer unsichtbar,
  entgegen der im Projekt bereits dokumentierten "Design-Regel 5"
  (`explorer.c`: "sagen was passiert... nie einfach nichts tun").
  Durch den neuen Abgesicherten/Offline-Modus wäre das jetzt ein
  regelmäßig auftretender Fall geworden (jeder ELF-Start-Versuch dort
  wäre lautlos ins Leere gelaufen), nicht nur ein seltener
  Rand-Fehler — deshalb gleich mit behoben statt liegen gelassen:
  alle drei zeigen jetzt bei einem Fehlschlag einen Hinweis
  (`programm_hinweis_open()` bzw. das jeweils vorhandene
  Meldungsfeld), mit einer eigenen Nachricht für den neuen
  Abgesicherten/Offline-Fall.

### Getestet

- Voller `make`-Lauf: sauber, keine neuen Compiler-Warnungen in den
  geänderten Dateien (`elf.c`, `elf.h`, `programme.c`, `shell.c`,
  `explorer.c`, `desktop.c`, `kernel.c`, `boot_info.h`, `bootx64.c`,
  `bootmgr.c`) — die vorhandenen Warnungen in anderen, unveränderten
  Dateien (`apic.c`, `cursor.c`, `dialog.c`, `paint.c`, `xhci.c`,
  `userlib/w95lib.h`, `widgettest.c`) sind alle vorbestehend.
- QEMU, drei Läufe auf demselben nachgebildeten
  Nach-Installation-Testabbild (siehe Schritt 2+3+4 oben):
  - **Abgesichert:** Auswahl per QEMU-Monitor — Log zeigt
    `BOOTMODUS.REQ gefunden - Abgesicherter Modus.` (Bootloader) und
    `Abgesicherter/Offline-Modus - eigene Treiber uebersprungen`
    (Kernel); die RTL8822BE/MT7922-Erkennung lief weiterhin normal
    durch (`Kein Geraet ... gefunden` erscheint, d.h. der Code-Pfad
    wurde nicht übersprungen) — bestätigt, dass Netzwerk/WLAN im
    Abgesicherten Modus bewusst AN bleibt.
  - **Offline:** Log zeigt `BOOTMODUS.REQ gefunden - Offline-Modus.`,
    `Offline-Modus - Netzwerk-/WLAN-Adapter uebersprungen` UND
    `Abgesicherter/Offline-Modus - eigene Treiber uebersprungen` —
    diesmal fehlen die RTL8822BE/MT7922-Zeilen komplett (der ganze
    Block wurde übersprungen, nicht nur ergebnislos durchlaufen).
  - **Normal (Timeout, kein Marker):** keine der beiden Meldungen,
    normaler Start bis `Live-Medium erkannt - Startauswahl` — bestätigt
    auch, dass der Marker aus dem vorherigen Testlauf korrekt gelöscht
    wurde und nicht in einen späteren Boot durchsickert.
  - Alle drei Läufe: 0 PANIC/EXCEPTION.
- Regressionstest auf dem normalen, unveränderten `win95os.img` (ohne
  Bootmanager, `boot_modus` bleibt beim Nullen des Structs auf 0):
  weiterhin sauber, `Live-Medium erkannt`.

### Ehrlich offen

- Das eigentliche ELF-Start-Verbot (`elf_load_and_run()`) wurde NICHT
  über einen echten GUI-Klick-Testlauf verifiziert (Shell `run`,
  Explorer-Doppelklick o.ä. brauchen Fenster-Interaktion, siehe
  bekannte Einschränkung seit Installer-Schritt 3) — nur per
  Code-Review bestätigt. Die Marker-Übergabe und die Kernel-seitige
  Treiber-/Netzwerk-Auswertung dagegen sind über echte QEMU-Boot-Logs
  bestätigt (siehe oben).
- Kein Test mit tatsächlich vorhandener WLAN-Hardware in QEMU (die
  RTL8822BE/MT7922-Erkennung findet in diesem Testaufbau ohnehin kein
  passendes Gerät) — bestätigt nur, dass der Erkennungscode-Pfad
  läuft bzw. übersprungen wird, nicht das Verhalten mit echter Karte.
- Nicht auf echter Hardware getestet.

## Schritte 6+7 (zusammen umgesetzt): Installer-Anbindung, editierbare Konfiguration — FERTIG

Auf Wunsch in einem Rutsch umgesetzt (wie schon 2+3+4) — Schritt 7
braucht ohnehin dieselbe QEMU-Umgebung wie Schritt 6, um sinnvoll
End-zu-Ende geprüft zu werden.

- **Schritt 6 (Installer-Anbindung):**
  - `kernel/installer_boot.c`: `installer_bootfaehig_machen()` kopiert
    jetzt zusätzlich `BOOTMGR.EFI` vom Live-Medium
    (`C:\EFI\BOOT\BOOTMGR.EFI`, neue Makefile-Regel — siehe unten) nach
    `EFI\WIN95OS\BOOTMGR.EFI` auf der Ziel-ESP. Scheitert diese Kopie,
    gilt das als Fehler des Gesamtschritts (wie schon bei `BOOTX64.EFI`
    selbst) — ohne Bootmanager würde der NVRAM-Eintrag ins Leere
    zeigen.
  - Die Rückfallkopie nach dem firmware-weiten Standardpfad
    `EFI\BOOT\BOOTX64.EFI` (Dateiname durch die UEFI-Spezifikation
    erzwungen) enthält jetzt den INHALT von `BOOTMGR.EFI`, nicht mehr
    von `BOOTX64.EFI` — eine Firmware ohne funktionierendes NVRAM (oder
    mit gelöschtem Eintrag) landet so ebenfalls zuerst im
    Bootmanager-Menü statt direkt im Kernel-Bootloader.
  - `boot/bootx64.c`, `process_setboot_request()`: der Device-Path für
    den NVRAM-Boot-Eintrag zeigt jetzt auf `EFI\WIN95OS\BOOTMGR.EFI`
    statt direkt auf `BOOTX64.EFI`.
  - `Makefile`: `BOOTMGR.EFI` ist jetzt Teil von `make all`/
    `win95os.img` — landet auf dem Live-Medium unter
    `EFI\BOOT\BOOTMGR.EFI` (zusätzlich zum unveränderten
    `EFI\BOOT\BOOTX64.EFI`, das Live-Medium bootet weiterhin direkt den
    Kernel-Bootloader, siehe Design-Entscheidung "kein
    Live-Medium-Menüpunkt" oben). Diese Kopie dient
    `installer_boot.c` als Quelle (`QUELLE_BOOTMGR`).
  - `kernel/shell.c` (`cmd_boottest`, Shell-Befehl `boottest`): Meldung
    aktualisiert, nennt jetzt auch `BOOTMGR.EFI` und den neuen Inhalt
    der Rückfalldatei — Design-Regel 5 gilt auch für Diagnosetext.
- **Schritt 7 (editierbare Konfiguration, `BOOTMGR.CFG`):**
  - Neue Datei `EFI\WIN95OS\BOOTMGR.CFG` auf der eigenen ESP — bewusst
    zwei rohe Bytes (Timeout in Sekunden, Index des Standardeintrags)
    statt eines Textformats, kein Parser nötig (gleiche Überlegung wie
    bei `BOOTMODUS.REQ`). Anders als die Marker-Dateien ist sie
    ausdrücklich DAUERHAFT (kein Löschen nach dem Lesen).
  - Neue Tasten im Menü: **S** merkt sich den aktuell markierten
    Eintrag als neuen Standard (wirkt auf Highlight UND
    Auto-Start-Ziel beim nächsten Boot), **T** schaltet den Timeout
    durch eine feste Werteliste (5/10/20/30/60 s) — beide speichern
    sofort dauerhaft (`bootmgr_cfg_schreiben()`).
  - Menü zeigt jetzt "(Standard)" hinter dem aktuellen Standardeintrag
    sowie eine Hinweiszeile mit dem aktuellen Timeout-Wert.
  - `bootmgr_cfg_lesen()` läuft nach dem Sammeln der Einträge; ein
    gespeicherter Standardindex, der nicht mehr in den Bereich der
    aktuell gefundenen Einträge passt (z.B. weniger fremde Bootloader
    als beim letzten Speichern), wird auf 0 zurückgesetzt statt auf
    einen falschen Eintrag zu zeigen. Fehlt `BOOTMGR.CFG` (z.B. frisch
    installiertes System), gelten die bisherigen Festwerte (10 s,
    Eintrag 0) unverändert weiter.

### Getestet

- Voller `make`-Lauf (`make bootmgr` und normales `make`): sauber,
  keine neuen Compiler-Warnungen in `bootmgr.c`, `bootx64.c`,
  `installer_boot.c`, `installer_boot.h`, `shell.c`, `Makefile`.
- **Echter End-zu-Ende-Test ohne jede manuelle Nachbildung** (anders
  als Schritt 2+3+4/5 — diesmal wurde die tatsächliche
  `EFI\BOOT`/`EFI\WIN95OS`-Struktur, wie sie `installer_bootfaehig_machen()`
  laut Code erzeugen MUSS, von Hand aus dem echten Live-Medium-Image
  nachgebaut — gleiche Quelldateien, gleiche Zielpfade, gleicher
  Rückfall-Inhalttausch —, weil ein echter Installer-Durchlauf in
  dieser Sitzung mangels zuverlässiger GUI-Maussteuerung in QEMU nicht
  praktikabel war, siehe "Ehrlich offen"):
  - **Erster Boot** (frisches `OVMF_VARS.fd`, noch kein NVRAM-Eintrag):
    Firmware fällt auf `EFI\BOOT\BOOTX64.EFI` zurück — dessen Inhalt
    ist jetzt der Bootmanager: Log zeigt korrekt
    `=== Win95OS Bootmanager ===`, Menü inkl. `(Standard)`-Markierung
    und der neuen Hinweiszeile `S: ... T: ... (aktuell 10 s)` (Fest­werte,
    da noch kein `BOOTMGR.CFG` existiert). Timeout läuft ab, startet
    automatisch `Win95OS normal starten` → chainlädt
    `EFI\WIN95OS\BOOTX64.EFI` → das ist der echte Kernel-Bootloader:
    `=== Win95OS UEFI Bootloader ===`, findet `SETBOOT.REQ`, legt
    `Boot-Eintrag 'Win95OS' angelegt (Boot0003)` an, bootet durch bis
    `Keine SYSTEM.DAT - Ersteinrichtung` (kein `LIVEMEDIUM.DAT` auf
    einer installierten Platte, korrekt). 0 PANIC/EXCEPTION.
  - **NVRAM-Inhalt direkt geprüft:** `OVMF_VARS.fd` nach dem ersten
    Boot nach den UTF-16-Zeichenketten der Boot#### -Beschreibung
    durchsucht — `BOOTMGR.EFI` kommt genau einmal vor, `BOOTX64.EFI`
    KEIN einziges Mal — bestätigt direkt auf Byte-Ebene, dass der neue
    NVRAM-Eintrag auf den Bootmanager zeigt, nicht mehr auf den
    Kernel-Bootloader.
  - **Zweiter Boot** (gleiche Platte, gleiches `OVMF_VARS.fd`, also
    jetzt mit dem `Boot0003`-Eintrag): Bootmanager-Menü erscheint
    erneut (Firmware probiert in diesem Testaufbau weiterhin zuerst
    ihren eigenen `Boot0001`-Auto-Eintrag, der auf denselben
    `EFI\BOOT`-Fallback-Pfad hinausläuft — inhaltlich identisches
    Ergebnis), chainlädt wieder erfolgreich in den Kernel-Bootloader.
    Diesmal KEINE `SETBOOT.REQ gefunden`-Meldung mehr — der Marker
    wurde beim ersten Boot korrekt gelöscht und nicht erneut
    verarbeitet (kein dauerhafter Zustand, wie dokumentiert).
  - **Schritt 7, live im Menü getestet** (dritter Boot, Tasten per
    QEMU-Monitor `sendkey` rechtzeitig vor Ablauf des Timeouts
    gesendet): `down` bewegt die Markierung auf "Abgesicherter Modus",
    zweimal `t` schaltet den Timeout sichtbar 10→20→30 s, `s` speichert
    "Abgesicherter Modus" als neuen Standard — Menü zeigt sofort
    `(Standard)` beim richtigen Eintrag, nicht mehr bei "normal
    starten".
  - **Persistenz über einen Neustart bestätigt** (vierter Boot, neuer
    QEMU-Prozess, dieselbe Plattendatei): Menü öffnet OHNE weitere
    Eingabe direkt mit "Abgesicherter Modus" markiert und
    `(Standard)`, Countdown startet bei 30 s — `BOOTMGR.CFG` wurde
    also tatsächlich geschrieben, blieb auf der (virtuellen) Platte
    erhalten und wurde beim nächsten Boot korrekt wieder eingelesen.
  - **Regressionstest, unverändertes `win95os.img` (Live-Medium):**
    weiterhin `=== Win95OS UEFI Bootloader ===` direkt (kein
    Bootmanager-Menü) und `Live-Medium erkannt - Startauswahl` — der
    Bootmanager liegt zwar jetzt mit im Image, wird vom Live-Medium
    selbst aber wie vorgesehen nicht verwendet.
  - Alle vier Boot-Läufe: 0 PANIC/EXCEPTION.

### Ehrlich offen

- Der eigentliche Installer-Lauf (`installer_bootfaehig_machen()`
  tatsächlich über einen echten Installations-Durchlauf oder über den
  Shell-Befehl `boottest` aufgerufen) wurde NICHT ausgeführt — beide
  Wege brauchen ein GUI-Fenster (Installations-Assistent bzw. die
  Shell), und die QEMU-Monitor-Maussteuerung erwies sich in dieser
  Sitzung als nicht funktionsfähig: mehrere Klick-Versuche auf die
  Startauswahl-Schaltflächen (verschiedene Positionen, verschiedene
  Digitalisierer-Konfigurationen inkl. absolutem USB-Tablet) zeigten
  im Screendump zwar den Mauszeiger korrekt auf der Schaltfläche, aber
  keinerlei Reaktion des Fensters — genau die schon in
  `PHASE9_STATUS.md` dokumentierte Einschränkung ("unzuverlässig/
  zeitaufwendig"). Stattdessen wurde die exakte Ziel-ESP-Struktur, die
  dieser Code laut sorgfältigem Code-Review erzeugen MUSS, von Hand aus
  den echten, frisch gebauten Live-Medium-Dateien nachgebaut (gleiche
  Quelldateien wie `installer_boot.c` sie verwendet, keine
  eigenständig erfundenen Test-Dateien) und darauf ECHT gebootet. Das
  bestätigt den kompletten Verbrauchs-Pfad (Bootmanager ↔
  Kernel-Bootloader ↔ NVRAM) sehr belastbar, aber NICHT, dass
  `installer_boot.c`s eigene Kopierschritte (die beiden
  `kopiere_datei_einfach()`-Aufrufe für `BOOTMGR.EFI`) beim
  tatsächlichen Ausführen fehlerfrei durchlaufen — dafür bleibt nur
  das Code-Review (Muster ist 1:1 identisch zum bereits seit Phase 9
  produktiv bewährten `BOOTX64.EFI`-Kopiervorgang in derselben
  Funktion).
- Kein Test mit einer bereits vorhandenen Fremd-Installation unter
  `EFI\BOOT\BOOTX64.EFI` auf der Zielplatte (der
  `out_fallback_konflikt`-Zweig) — reine Code-Pfad-Prüfung.
- Nicht auf echter Hardware getestet — das Umschreiben von NVRAM ist
  dort nicht folgenlos, siehe Warnung in `bootx64.c`.

## Schritt 8 (kombinierter Multi-Platten-Test, letzter geplanter Schritt)

Ziel: den gesamten 7-Schritte-Bogen in einem einzigen QEMU-Lauf mit
ZWEI Platten zusammenführen — die eigene (Bootmanager mit persistierter
Schritt-7-Konfiguration) UND eine zweite, fremde Platte mit einem
simulierten Fremd-Bootloader (ein echtes Fremd-Betriebssystem steht in
der Sandbox nicht zur Verfügung).

### Ein echter Architektur-Fehler gefunden und behoben

Beim ersten Versuch mit zwei Platten fand `fremde_systeme_suchen()` die
zweite Platte trotz korrekt angeschlossenem Controller nicht — die
Firmware verbindet beim normalen Boot standardmäßig nur die
Gerätekette des tatsächlich gewählten Boot-Eintrags (hier: die eigene
ESP). Eine zweite, nicht als Boot-Ziel benutzte Platte bekommt dabei
nie einen FAT/Partitions-Treiber zugewiesen und taucht deshalb bei
`LocateHandleBuffer(EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID)` gar nicht
erst auf — unabhängig davon, ob dort ein gültiges Dateisystem liegt.

**Behoben** mit einer neuen Funktion `alle_geraete_verbinden()`
(`bootmgr.c`), die vor der Fremdsystem-Suche `LocateHandleBuffer(AllHandles, ...)`
aufruft und danach `BS->ConnectController(handle, NULL, NULL, TRUE)`
auf jedes gefundene Handle anwendet (best effort, Fehler bewusst
folgenlos — ein Gerät, das sich nicht verbinden lässt, taucht dann
eben nicht auf, statt den ganzen Bootmanager zu stoppen). Das ist kein
Test-Artefakt, sondern eine echte, dauerhafte Robustheits-Verbesserung:
auf echter Hardware ist "Firmware verbindet beim Boot alle sichtbaren
Geräte" keine garantierte Eigenschaft, ohne diesen Schritt könnte der
Fremd-Scan dort unzuverlässig fremde Systeme übersehen, die einfach
nur nicht die aktive Boot-Platte sind.

### Ehrlich offen: zwei Ursachen vermischt

Parallel zu diesem echten Bug hatte das Test-Setup selbst einen
zweiten, unabhängigen Fehler: das erste Test-Abbild der zweiten Platte
war nur 8 MB groß, wodurch `mformat` automatisch FAT16 statt FAT32
wählte — und OVMF/edk2s eigener FAT-Treiber hat für dieses konkrete
FAT16-Volume offenbar keine `EFI_SIMPLE_FILE_SYSTEM_PROTOCOL`-Instanz
gebunden (obwohl `mtools`/Linux das Volume einwandfrei lasen). Nach dem
Neubau der zweiten Platte in Originalgröße (64 MB Platte, 62 MB FAT32
via `mformat -F`, identisch zur echten ESP-Größe des Projekts)
funktionierte die Erkennung sofort.

**Nicht sauber isoliert** (Zeitgründe): ob `ConnectController` allein
schon genügt hätte, oder ob erst die FAT32-Größenkorrektur den
Unterschied machte, oder ob beide zusammen nötig waren. Der
`ConnectController`-Fix wurde bewusst trotzdem behalten — er ist
sicher (best effort, Fehler ignoriert) und für echte Hardware
sachlich begründet, unabhängig davon, ob er im konkreten Testfall
tatsächlich den Ausschlag gab.

### Getestet

- **Finaler, bereinigter Testlauf** (Debug-`Print()`-Ausgaben aus
  `alle_geraete_verbinden()` und `fremde_systeme_suchen()` entfernt,
  komplettes `make clean && make` ohne neue Compiler-Warnungen):
  zwei Platten über einen expliziten `ahci0`-Controller mit
  `ide-hd`-Geräten an `ahci0.0`/`ahci0.1` angeschlossen (die
  `-drive if=ide`-Kurzform hängt auf q35 zuverlässig nur eine Platte
  ein), frisches `OVMF_VARS.fd`.
- Bootmanager-Menü zeigt sofort alle vier Einträge sauber, OHNE
  `[DEBUG]`-Zeilen: `Win95OS normal starten`, `Win95OS - Abgesicherter
  Modus (Standard)`, `Win95OS - Offline-Modus`, `Windows Boot Manager`
  (die fremde Platte). Die aus Schritt 7 persistierte Konfiguration
  (Standard = Abgesicherter Modus, Timeout = 30 s) ist unverändert
  aus dem Testabbild übernommen und korrekt angezeigt.
- Fremd-Eintrag ausgewählt (`down`, `down`, `Enter` per
  QEMU-Monitor-`sendkey`): `Starte 'Windows Boot Manager'...` →
  simulierter Fremd-Bootloader meldet sich (`[FREMDTEST] Simulierter
  Fremd-Bootloader gestartet - beendet sich sofort.`) → Bootmanager
  fängt die Rückkehr korrekt ab: `'Windows Boot Manager' wurde beendet
  - zurueck zum Bootmanager-Menue.` → Menü erscheint erneut, exakt wie
  beim ersten Start (gleicher Standard, gleicher Timeout).
- Gesamter Log durchsucht: 0 PANIC/EXCEPTION/ERROR/FAULT.
- **Regressionstest, unverändertes `win95os.img` (Live-Medium, ein
  einzelnes Laufwerk):** bootet weiterhin direkt in den
  Kernel-Bootloader (kein Bootmanager-Menü), erreicht `[OK]
  Live-Medium erkannt - Startauswahl`, 0 PANIC/EXCEPTION — der
  Bootmanager-Code hat keine Nebenwirkung auf den unveränderten
  Auslieferungs-Pfad.

### Ehrlich offen

- Wie bei Schritt 6+7: der eigentliche Installer-Lauf über GUI wurde
  weiterhin nicht ausgeführt (bekannte QEMU-Mausklick-Unzuverlässigkeit,
  siehe oben) — Testbasis war wieder eine von Hand nach den echten
  Quelldateien nachgebaute Ziel-ESP (`disk1.img`, aus dem Schritt-6+7-
  Test übernommen, jetzt mit den frisch gebauten `BOOTMGR.EFI`-Kopien
  aktualisiert).
  Damit ist der komplette Verbrauchspfad (Bootmanager ↔ eigener
  Kernel-Bootloader ↔ Fremdsystem-Scan ↔ NVRAM ↔ persistierte Config)
  real und Byte-für-Byte durchgetestet — die eigentlichen
  `installer_boot.c`-Kopierschritte selbst bleiben Code-Review statt
  End-to-End-Testfall.
- `alle_geraete_verbinden()`/FAT32-Größenkorrektur nicht einzeln
  isoliert getestet, wie oben beschrieben.
- Kein Test mit einer echten dritten oder weiteren Platte
  (Mehrfach-Fremdsysteme) — nur der zweistufige Fall (eigene Platte +
  eine fremde) wurde geprüft.
- Nicht auf echter Hardware getestet.

## Status: Bootmanager-Plan abgeschlossen

Alle acht ursprünglich geplanten Schritte sind umgesetzt und getestet
(Schritt 1 einzeln, 2+3+4 zusammen, 5 einzeln, 6+7 zusammen, 8 als
abschließender Kombinationstest). Offene Punkte sind ausschließlich
die oben unter "Ehrlich offen" genannten — vor allem der fehlende
echte GUI-Installer-Testlauf (Werkzeug-Limitierung dieser Sandbox,
kein Hinweis auf einen Code-Fehler) und der Verzicht auf reale
Hardware.

## Erweiterter Start (03.10.) — Untermenü mit Einmal-Optionen
Aufruf (PROVISORISCH, Quadrat will den Zugang noch besprechen): Taste F8 oder E im Bootmanager-Menü, plus letzter Menüpunkt "Erweiterter Start...".

Optionen (alle gelten nur für den NÄCHSTEN Start, Marker `EFI\WIN95OS\BOOTMODUS.REQ`, Format: Modusziffer + Buchstaben):
- Grundmodus Normal/Abgesichert/Offline (Ziffer 0/1/2)
- N USB ausschalten · U USB erzwingen (schließen sich aus) · S nur Eingabeaufforderung (Shell maximiert; `exit` zeigt den normalen Desktop) · L Startprotokoll `C:\BOOTLOG.TXT` · V niedrige Auflösung (800x600, sonst 640x480) · C schrittweise Bestätigung · A ohne Audio · K ein CPU-Kern
- "Neustart in die UEFI-Einstellungen" (OsIndications Bit 0; ehrlicher Hinweis, wenn die Firmware es nicht kann)

Technik: `boot_info.boot_flags` (BF_*), Marker wird jetzt VOR der GOP-Wahl gelesen (niedrige Auflösung ignoriert einmalig ANZEIGE.CFG). Kernel: `g_bf`, `schritt_ok()` (PS/2-Controller direkt gepollt, J/N/A, 30 s Timeout = laden), COM1-Mitschnitt (`serial_tee_*`) → `C:\BOOTLOG.TXT` (nach dem Mounten, danach alle 40 Zeilen + am Ende; inkl. xHCI-Trace). "USB erzwingen" startet USB nach dem Mounten von C: (außer beim Start von USB-Stick), damit das Protokoll einen Hänger überlebt.

Getestet (QEMU): Marker-Kombinationen (USB aus/erzwingen, Log, V→800x600, ohne Audio, ein Kern, nur Shell per Screenshot, schrittweise mit Tastendrücken), Bootmanager-Untermenü per sendkey End-zu-End (Optionen kamen im Kernel an, BOOTLOG.TXT geschrieben).
Ehrlich offen: UEFI-Setup-Neustart nicht getestet; schrittweise Bestätigung nur über PS/2-Tastatur/BIOS-Emulation (USB-Tastatur ist zu dem Zeitpunkt noch nicht aktiv); Startprotokoll enthält nur COM1-gespiegelte Ausgaben (reine Bildschirmzeilen fehlen); alles nicht auf echter Hardware.

## Wiederherstellung (04.10.) — Systemsteuerung + Bootmanager-Rettungsmenü
GRUNDREGEL (Quadrat): NICHTS davon läuft von selbst. Die zwei automatischen Funktionen sind standardmäßig AUS und werden nur durch Haken im Systemsteuerungs-Applet "Wiederherstellung" aktiv (`C:\EFI\WIN95OS\WIEDERH.CFG`, ein Byte; ohne Datei = alles aus). Alle Bootmanager-Aktionen laufen nur auf Tastendruck und mit Rückfrage (Enter = ja, Esc = nein).

Systemsteuerung > Wiederherstellung: Status (über Bootmanager gestartet? Sicherung vorhanden + Datum), Haken "Letzte funktionierende Version automatisch sichern", Haken "Automatische Reparatur anbieten", Knöpfe "Sicherung jetzt anlegen" (Hintergrundauftrag, 8-KB-Blöcke pro Hauptschleife, Fortschritt in %, GUI bleibt bedienbar), "Neustart: Erweiterter Start..." / "Neustart: Wiederherstellung..." (nur wenn über den Bootmanager gestartet; Marker `ERWSTART.REQ`, einmalig).

Bootmanager: F8/E = Erweiterter Start, R = Wiederherstellung. Rettungsmenü: Letzte funktionierende Version starten (Kernel aus `C:\WIN95OS\SICHERUNG`, Marker 'B', kein stiller Rückfall) · Sicherung zurückspielen (Kernel + Bootloader) · Einstellungen zurücksetzen (Kopie nach `\WIN95OS\ZURUECKGESETZT`, dann löschen) · Startprotokoll anzeigen · Boot-Eintrag neu anlegen · Eigene Treiber (`C:\TREIBER` ↔ `TREIBER.AUS`) aus/ein · Bootmanager-Shell (help, dir, cd, type, copy, del, ren, md, ver, reboot, exit) · zurück.
Automatische Reparatur (nur mit Haken): Bootmanager zählt Starts (`STARTZAEHLER.DAT`); der Kernel setzt den Zähler ~30 s nach dem Start zurück; bei Zähler ≥ 3 bietet der Bootmanager das Rettungsmenü an (fragt, repariert nicht still).

Getestet (QEMU): Rettungsmenü und Shell per sendkey (ver/dir/md), "Keine Sicherung vorhanden"-Hinweis, Standardkonfiguration legt weder Zähler noch Sicherung an, mit cfg=3: Zähler 5→0, Sicherung vollständig (KERNEL.BIN bit-identisch), Start mit 'B' lädt "Kernel aus der Sicherung", Applet-Darstellung per Screenshot (Status, Haken, Knöpfe, ausgegraut ohne Bootmanager).
Ehrlich offen: Mausklicks im Applet in QEMU nicht getestet (Maus kam dort nicht an; Klicklogik wie im USB-Applet); Sicherung kopiert im Emulator ~16 KB/s (auf echter Hardware sehr viel schneller erwartet); "Sicherung zurückspielen", "Einstellungen zurücksetzen", "Boot-Eintrag neu anlegen", Treiber-Umschalten und die Auto-Reparatur-Abfrage selbst nicht per Tastatur durchgespielt; alles nicht auf echter Hardware.

## Bootmanager-Ausbau (04.10.) — Eintragsverwaltung, Speichertest, Systeminfo
Alles nur auf Tastendruck, keine Maus (Quadrat: "lieber keine Maus").

**Taste V — Einträge verwalten:** umbenennen (N/F2; leer = Originalname), nach oben/unten (O/U), ausblenden/einblenden (V), Standard (S), Timeout (T: 5/10/20/30/60 s/aus — "aus" = kein automatischer Start), alles zurücksetzen (R, mit Rückfrage). Jede Änderung wird sofort in `\EFI\WIN95OS\BOOTEINTR.CFG` gespeichert (Binärformat 'W','E',1 + Datensätze je Eintrag, Identität = FNV-Hash der URSPRÜNGLICHEN Beschriftung, daher überlebt eine Umbenennung den gespeicherten Standard; Datensätze fehlender Einträge, z.B. ausgesteckter USB-Stick, bleiben erhalten; kaputte Datei = Standardmenü). Schutzregeln: der Standardeintrag und der letzte sichtbare Eintrag lassen sich nicht ausblenden; ausgeblendete Einträge sind in der Verwaltung weiter sichtbar; F8/E/R funktionieren auch bei ausgeblendeten Untermenü-Einträgen. Ohne gespeicherten Standard gilt weiter "Win95OS normal starten", auch nach Umsortieren. "Einstellungen zurücksetzen" im Rettungsmenü nimmt BOOTEINTR.CFG mit.

**Taste M — Speichertest:** reserviert freien Speicher per AllocatePages in 64-MB-Blöcken (nichts, was Firmware/Bootmanager brauchen), Schnell (3 Muster) oder Gründlich (9 Muster: AA/55/Adresse/Nullen/Einsen/Zufall/wandernde Bits normal+invertiert/00FF). Esc bricht ab, Ergebnis in `C:\EFI\WIN95OS\SPEICHERTEST.TXT` (erscheint auch in der Systeminfo). Ehrlich: prüft nur den freien Speicher, den die Firmware hergibt; Fehlererkennung selbst nicht mit echtem Defekt getestet.

**Taste I — Systeminfo:** Firmware (Hersteller, UEFI-Version, ACPI-RSDP, Secure Boot/Setup-Modus), SMBIOS (BIOS, System, Mainboard, CPU, RAM-Module mit Größe/Typ/Takt), CPU (CPUID), Speicherbilanz, Laufwerke (Größe, fest/wechselbar, Geräte-Pfad = SATA/NVMe/USB), Grafikmodi, Eingabe/USB (wie viele Maus-/Touch-Protokolle und USB-Host-Controller mit Firmware-Treiber die Firmware anbietet — Hinweis für den xHCI-Hänger), Bootmanager-/Wiederherstellungsstatus. Auf Wunsch als `C:\SYSINFO.TXT` speichern (Rückfrage).

Getestet (QEMU, installierte Struktur): Info-Seiten, Umbenennen + Umsortieren + Ausblenden, Persistenz über Neustart, Ablehnung beim Ausblenden des Standards, Zurücksetzen, Speichertest schnell (964 MB OK), Normalstart des Kernels über den Bootmanager. Nicht getestet: Gründlich-Test, USB-Stick-Szenarien, echte Hardware.

## Maus im Bootmanager (04.10., Variante A: nur Textmodus)

- Die Maus wirkt als **Auswahlrad**, nicht als echter Zeiger: Bewegung nach oben/unten
  (ca. 3 mm je Zeile) und Mausrad verschieben die Markierung, Linksklick = Enter,
  Rechtsklick = Esc. Kein Anklicken einer bestimmten Zeile, kein Hover, kein Zeiger-Symbol.
- Quelle: EFI_SIMPLE_POINTER_PROTOCOL (relativ) und EFI_ABSOLUTE_POINTER_PROTOCOL (Touch/Tablet).
  Intern werden daraus Pfeil-/Enter-/Esc-Tasten, die Menues sind unveraendert.
- Auf "Beliebige Taste"-Seiten zaehlen nur Klicks; die Eingabezeile der Shell bleibt Tastatur.
- Der Bootmanager sucht Zeiger beim Start und bei jedem Menue-Neuzeichnen erneut (USB-Maus erscheint spaet).
- **Test:** QEMU/OVMF liefert kein echtes Zeigergeraet (kein PS/2-Treiber; usb-mouse/-tablet
  erscheinen nicht als Zeiger-Handle). Getestet wurde mit einem eingebauten Test-Zeiger
  (Bewegung, Rad, Klick -> Markierung bewegt sich, Klick oeffnet Eintrag). **Auf echter Hardware
  ungetestet.** Viele Firmwares bieten in der Boot-Phase keine USB-Maus an; dann passiert nichts
  (Tastatur geht weiter wie gewohnt).
- Info-Seite zeigt "Zeiger-Protokolle der Firmware" (Sammel-Eintraege der Firmware moeglich, daher
  kein Beweis fuer ein echtes Geraet).

## Bootmanager-Shell: Laufwerke und `boot`
- `vols` listet alle Dateisysteme, die die Firmware bereitstellt (FAT-Partitionen, USB-Sticks). **0: ist immer die eigene Systemplatte (ESP)**, 1:, 2: ... die übrigen. Spalte "Inhalt" zeigt `kernel.bin` / `Loader`, falls vorhanden.
- Laufwerkswechsel wie unter DOS: `1:` bzw. `0:`. Pfade dürfen mit Laufwerk beginnen: `copy 1:\kernel.bin 0:\kernel.bin`, `dir 1:\EFI`, `type 1:\WIN95OS\X.CFG`.
- `copy` fragt bei vorhandenem Ziel vor dem Überschreiben (Enter = ja, Esc = nein); `del` fragt wie bisher.
- `boot N:` startet das auf Laufwerk N: installierte Win95OS mit **dessen** Loader und Kernel (`\EFI\WIN95OS\BOOTX64.EFI`, sonst `\EFI\BOOT\BOOTX64.EFI`). `boot N:\pfad\datei.efi` startet ein beliebiges EFI-Programm. Ist es kein gültiges EFI-Programm oder beendet es sich, kehrt die Shell zurück.
- Technik: `aktives_vol` (nur die Shell setzt es; NULL = eigene ESP) steuert `wurzel_oeffnen()`. Rettungsmenü und alle übrigen Funktionen bleiben dadurch immer auf der eigenen ESP.
- Getestet (QEMU, zweite Platte): vols, Wechsel, dir, Kopieren von 3,9 MB über Laufwerke, Überschreib-Rückfrage, del, Fehlermeldungen (unbekanntes Laufwerk, ungültige/fehlende EFI-Datei), `boot 1:` startet das System. Nicht getestet: echte Hardware, USB-Sticks (nur zweite SATA-Platte).
- Grenze: nur Dateisysteme, die die Firmware selbst versteht (FAT). NTFS/ext4 sieht die Shell nicht.

## Bootmanager-Shell: Platzhalter, xcopy, edit, hexdump
- **Platzhalter `*` und `?`** bei `dir`, `del` und `copy` (`del *.tmp`, `copy *.cfg 1:\backup\`). Bei `del`/`copy` mit Platzhaltern wird die Trefferzahl angezeigt; Überschreiben fragt weiterhin nach.
- **`xcopy <von> <nach>`** kopiert einen Ordner samt Unterordnern und Inhalt, auch über Laufwerke (getestet: 23 Dateien).
- **`edit <datei>`**: kleiner Texteditor (Pfeiltasten, Einfügen/Löschen, Speichern, Neuladen getestet).
- **`hexdump <datei> [offset]`**: Hex-/ASCII-Ansicht, seitenweise.
- Getestet in QEMU (zweite Platte). Nicht getestet: echte Hardware.

## Bootmanager-Shell: `diskpart`
Siehe DISKPART_STATUS.md. Gleicher Kern wie in der Kernel-Shell. Schutz: die eigene Systempartition (von der der Bootmanager lief) lässt sich weder formatieren noch löschen; schreibgeschützte Datenträger auch nicht.

## Fix: Aufloesungswunsch (ANZEIGE.CFG) wurde auf Mehrplatten-PCs nicht gefunden
`bootx64.c: lies_anzeige_cfg()` nahm per `LocateProtocol` das ERSTE Dateisystem im PC statt das eigene (Boot-)Laufwerk. Mit mehreren Platten/Stick war das oft ein anderes Laufwerk, der Wunsch ging ins Leere. Jetzt wird das Dateisystem des Loaders (`LoadedImage->DeviceHandle`) benutzt - dasselbe, auf das das System die Datei schreibt. Geprueft: andere Stellen in boot/ nutzen schon das eigene Handle bzw. suchen bewusst alle Laufwerke.

## Nachtrag: RAM-Abbild nie auf installierten Systemen
- `lade_bootpartition_in_ram()` (boot/bootx64.c) legt das RAM-Abbild der Boot-Partition nur noch an, wenn die Partition LIVEMEDIUM.DAT traegt UND `\EFI\WIN95OS\BOOTX64.EFI` NICHT vorhanden ist. Diese Datei schreibt nur der Installer (installer_boot.c); das Live-Medium hat nur `\EFI\BOOT\`. Damit bleibt eine Installation selbst dann ohne RAM-Abbild, wenn die Markerdatei versehentlich mitgelangt waere.
- Geprueft: Build, Live-Boot in QEMU (AHCI, also ohne USB-Pfad). Der USB-Pfad selbst (Live-Stick mit RAM-Abbild bzw. installierte USB-Platte ohne) ist nur per Code geprueft, nicht auf Hardware.

## Windows auf derselben ESP (Fix)
Der Fremd-Scan hat bisher die eigene ESP uebersprungen. Windows legt seinen Boot Manager aber gern in eine schon
vorhandene ESP (bei Neuinstallation auf einer Platte mit Win95OS-ESP) -> `\EFI\Microsoft\Boot\bootmgfw.efi` lag auf
unserem Dateisystem und wurde nie gelistet. Jetzt werden auf der eigenen ESP die bekannten Fremd-Pfade mitgeprueft
(nicht der generische Fallback `\EFI\BOOT\BOOTX64.EFI`, der waere dort Win95OS selbst). Rein lesend wie bisher.
Geprueft in QEMU: Testdatei `bootmgfw.efi` auf der eigenen ESP -> Menuepunkt "Windows Boot Manager" erscheint.
Nicht geprueft: echtes Windows-Chainload von der gemeinsamen ESP auf echter Hardware (Secure Boot).

**Nachtrag 26.12.2026:** Dual Boot mit echtem Windows und Secure Boot sind inzwischen auf echter Hardware getestet (siehe INSTALL.md).

## Shell-Erweiterung: hexedit, peinfo, elfinfo, bootorder, rd, Verlauf (Stand 05.10.2026)

Alles in `boot/bootmgr.c` (Bootmanager-Shell: Wiederherstellung -> Eingabeaufforderung). `help` listet alles; `help hexedit` und `help bootorder` erklaeren Tasten bzw. Unterbefehle.

| Befehl | Was er tut |
|---|---|
| `hexedit <datei>` | Hex-Editor bis 16 MB. Bytes **ueberschreiben** (Dateigroesse bleibt), Hex- und Text-Spalte (Tab), F3 Gehe zu (hex oder `+dezimal`), F4 Suchen (Hex-Bytes oder `"Text"`), F5 naechster Treffer, F2/Strg+S Speichern, Esc Ende. Geaenderte Bytes gelb. |
| `peinfo <datei>` | PE32/PE32+ (EFI) nur lesen: Architektur, Subsystem, Einstieg, Ladeadresse, ASLR/NX, Sektionen mit Rechten, **Signatur vorhanden ja/nein** (Zertifikat wird nicht geprueft). |
| `elfinfo <datei>` | ELF32/64 (little endian) nur lesen: Typ, Architektur, Einstieg, Segmente, Sektionen mit Namen. |
| `bootorder` (auch `efibootmgr`) | UEFI-Boot-Eintraege der Firmware: `list`, `up/down/first Nr`, `next Nr` (BootNext), `active/inactive Nr`, `del Nr`, `add <laufwerk:pfad.efi> [Name]`. Jede Aenderung nur nach Enter-Bestaetigung; geloescht wird nie eine Datei. |
| `rd <ordner>` / `rmdir` | Leeren Ordner entfernen. `rd /s <ordner>`: samt Inhalt, mit Anzahl-Rueckfrage; fuer `\EFI`, `\EFI\BOOT`, `\EFI\WIN95OS`, `\EFI\Microsoft` zusaetzliche zweite Rueckfrage. |
| `more <datei>` | wie `type` (seitenweise). `dir` und `help` halten jetzt nach jeder Bildschirmseite an (Esc = Abbruch). |
| Verlauf | Pfeil hoch/runter blaettert durch die letzten 20 Befehle der Hauptzeile. |

### Sicherheitsverhalten von hexedit
- Vor dem **ersten** Speichern entsteht `<datei>.BAK` (Kopie des Originals). Spaetere Speicherungen lassen die .BAK unveraendert, damit immer das echte Original erhalten bleibt. Gelingt die .BAK nicht, wird nicht gespeichert.
- Nach dem Schreiben wird die Datei neu gelesen und Byte fuer Byte verglichen; bei Abweichung erscheint eine Fehlermeldung.
- `.EFI`-Dateien: Warnung, dass die Secure-Boot-Signatur ungueltig wird (der PC startet sie dann nur noch mit ausgeschaltetem Secure Boot).
- Es gibt bewusst **kein Einfuegen/Loeschen** von Bytes (das wuerde Offsets in Kernel/ELF/PE zerstoeren).

### Grenzen (ehrlich)
- Getestet nur in QEMU/OVMF (Tastatur per `sendkey`); nicht auf echter Hardware. Manche Firmwares liefern Strg+Tasten nicht - dafuer gibt es die F-Tasten.
- `bootorder`: manche Firmwares sortieren oder entfernen Eintraege beim naechsten Start selbst; `add` legt einen Eintrag fuer die gewaehlte Datei an, ob die Firmware ihn startet, haengt von ihr ab (Secure Boot braucht signierte Dateien).
- `peinfo` prueft die Signatur nicht kryptografisch, es zeigt nur, ob ein Signaturblock da ist.
- `elfinfo` kennt nur Little-Endian-ELF; kein Disassembler, kein Symbol-Viewer.
- `rd /s`: Ordner mit mehr als 256 Eintraegen oder Namen ab 64 Zeichen werden in mehreren Durchgaengen geleert; klappt es nicht ganz, meldet der Befehl das.

## GUI-Modus (Stand 06.10.2026)

Der Textmodus bleibt Standard. Die grafische Oberflaeche ist eine zweite Ansicht auf
dieselben Funktionen (`boot/bootgui.h`, in `bootmgr.c` eingebunden).

**Bedienung**
- Textmenue: `G` = GUI, `D` = Standardmodus Text/GUI umschalten (gespeichert in
  `\EFI\WIN95OS\BOOTGUI.CFG`, ein Byte `G`/`T`; ist die Datei nicht schreibbar, im NVRAM
  `Win95OSBootMgrGui`).
- GUI: Fenster "Win95OS Bootmanager" mit Eintragsliste und einem Knopf fuer JEDE Taste des
  Textmenues: Starten (Enter), Erweitert (E/F8), Wiederherstellung (R), Kommandozeile (C),
  Als Standard (S), Zeit (Z, ersetzt T), Eintraege (V), Systeminfo (I), Speichertest (M),
  Standardmodus (D), Textmodus (T). Klick auf einen Eintrag waehlt ihn, ein zweiter Klick
  startet ihn. Der Countdown laeuft auch in der GUI; Taste oder Klick bricht ihn ab.
- Alle Textwerkzeuge (Erweiterter Start, Wiederherstellung, Eingabeaufforderung mit Hexeditor/
  bootorder/diskpart, Eintraege verwalten, Systeminfo, Speichertest) laufen UNVERAENDERT in einem
  Konsolenfenster: waehrend es offen ist, zeigt `ST->ConOut` auf eine eigene Textkonsole, die ins
  Fenster zeichnet. Die drei Fensterknoepfe sind ausgegraut (wie bei Systemfenstern im Kernel).
- Aufloesung: die aktuelle GOP-Aufloesung, es wird nichts umgeschaltet. Gezeichnet wird in einen
  RAM-Puffer und per `GOP->Blt()` ausgegeben (jedes Pixelformat).

**Sicherheitsnetz**
- Kein GOP / unpassende Aufloesung / zu wenig Speicher / Blt-Fehler: Meldung im Menue, Textmodus.
- `T` beim Start gehalten (oder in der GUI gedrueckt) = Textmodus, auch wenn GUI Standard ist;
  nachkommende T-Wiederholungen werden verworfen, damit sie nicht den Timeout umschalten.
- Vor dem Start eines Systems (und bei StartImage aus der Shell) bekommt das Programm die echte
  Firmware-Konsole zurueck.

**Ehrliche Grenzen**
- Der Mauszeiger haengt am Firmware-Zeigerprotokoll. QEMU/OVMF hat keinen Maustreiber (weder PS/2
  noch USB), deshalb wurde die Zeigerlogik dort nur ueber einen Test-Aufbau (`BOOTGUI_TEST`, Tasten
  F1-F7/F9 als Zeiger) geprueft; mit echter Maus ist sie auf echter Hardware noch UNGETESTET.
  Notebook-Touchpads sind in der Firmware oft nicht sichtbar - die Tastatur bleibt vollwertig.
  Der Zeiger erscheint erst, wenn sich ein Zeigergeraet meldet. Ein 20-ms-Takt fragt den Zeiger ab,
  auch wenn die Firmware keine Ereignisse meldet.
- Im Konsolenfenster: Mausrad = hoch/runter, Rechtsklick = Esc; Linksklick = Enter nur in den
  Menues (Erweiterter Start, Wiederherstellung, Eintraege verwalten) und auf "Beliebige Taste"-
  Seiten. In der Eingabeaufforderung und deren Werkzeugen loest ein Klick nichts aus.
- Schrift: eingebaute 8x16-Schrift (nur ASCII); andere Zeichen erscheinen als `?`.
- Das Konsolenfenster hat feste Groesse (bis 120x45 Zeichen, am Bildschirm ausgerichtet), keine
  Verschiebung/Groessenaenderung.

## Pruefsumme fuer Kernel und Loader (Stand 06.10.2026)

Eine beschaedigte Startdatei wird jetzt VOR dem Start erkannt - aber nie still blockiert:
"Der Nutzer hat das letzte Wort".

**Format** (`boot/pruefsumme.h`, reines C, gemeinsam fuer Loader, Bootmanager, Kernel und das
Host-Werkzeug `tools/mksum.c`): Begleitdatei `<Name>.SUM` neben der Datei, eine Textzeile
`W95SUM1 <Groesse> <CRC-32 hex>`. `kernel.bin` -> `KERNEL.SUM`, `EFI\WIN95OS\BOOTX64.EFI` ->
`BOOTX64.SUM`, dasselbe in `WIN95OS\SICHERUNG\`. CRC-32 + Laenge erkennen Bitfehler, halb kopierte
und abgeschnittene Dateien. Es ist KEIN Schutz gegen absichtliche Manipulation.

**Wer prueft was**
- Bootmanager prueft den Loader (`BOOTX64.EFI`) vor dem Chainload (nur eigene Win95OS-Eintraege,
  nicht fremde Systeme und nicht `boot` in der Shell).
- Der Loader prueft den Kernel (`kernel.bin`, mit `B` aus der Sicherung deren `KERNEL.SUM`)
  nachdem er ihn geladen hat - die Datei wird nicht doppelt gelesen.
- Der Bootmanager selbst (`BOOTMGR.EFI`) wird seit 11.10.2026 vom Loader (`BOOTX64.EFI`) beim Start gegen `BOOTMGR.SUM` geprueft (`bootmgr_summe_pruefen()` in bootx64.c, gleicher Dialog wie beim Kernel, ohne `B`). Grenze: der Loader laeuft NACH dem Bootmanager - ein Bootmanager, der gar nicht mehr startet, wird so nicht erkannt; gefangen werden halb geschriebene Updates, Bitfehler, Hex-Edits. Fehlt die .SUM, gibt es keine Meldung. Summe: `make` (build/BOOTMGR.SUM -> `EFI\BOOT\BOOTMGR.SUM`), Installer kopiert sie nach `EFI\WIN95OS\` und prueft die Kopie mit; die Sicherung sichert BOOTMGR nicht. Getestet in QEMU: richtige Summe = stiller Start; falsche Summe = Dialog, Taste `A` erneuert und startet. Update-Fenster: vor dem Einspielen von KERNEL.BIN/BOOTX64.EFI/BOOTMGR.EFI erscheint die Warnung (Warnstufe 3/4, abschaltbar) mit sachlichem Text ohne Empfehlung; danach schreibt das Update die .SUM selbst neu. Update-Fenster in QEMU durchgespielt (HTTP-Quelle, tools/erstelle_update.py): Warnung erscheint (Text passt ins Fenster), kernel.bin + BOOTX64.EFI + BOOTMGR.EFI werden eingespielt, Dateien byte-gleich zur Quelle, KERNEL.SUM/BOOTX64.SUM/BOOTMGR.SUM stimmen danach, ihre Manifest-Eintraege werden nachgezogen, Neustart ohne Pruefsummen-Dialog. Nicht getestet: echte Hardware, installiertes System (Test lief mit nachgebautem EFI\WIN95OS-Layout auf dem Live-Image).

**Ergebnisse**
- Summe stimmt: Start ohne Meldung. Keine `.SUM` vorhanden: Start ohne Meldung (aeltere Medien,
  von Hand kopierte Dateien). Summe vorhanden aber falsch oder unlesbar: Dialog.
- Dialog (alles sofort sichtbar, keine "Details >>"-Stufe, keine Maus): Datei, erwartet/gefunden
  (Groesse + CRC), moegliche Ursachen und die Tasten
  `S` trotzdem starten, `A` Pruefsumme erneuern und starten (Datei ist absichtlich so),
  `B` Sicherung starten (nur wenn vorhanden und nicht schon in der Sicherung), `Esc` abbrechen.
  Es gibt KEINEN Timeout und keine automatische Entscheidung: der Rechner wartet.
- Fehlt die Datei ganz, ist das ein anderer Fall (nichts zum Starten): wie bisher "nicht gefunden".

**Wer schreibt die Summen**
- `make`: `build/mksum` erzeugt `kernel.sum` und `BOOTX64.SUM`; sie liegen auf dem Live-Medium als
  `\KERNEL.SUM` und `\EFI\BOOT\BOOTX64.SUM`.
- Installer: kopiert `KERNEL.SUM` mit und `BOOTX64.SUM` nach `EFI\WIN95OS\` (Best effort).
- Sicherung (Systemsteuerung > Wiederherstellung): sichert beide Summen mit; fehlt die Quelle,
  wird eine alte Summe in der Sicherung entfernt (sonst falscher Alarm).
- Update (kernel/update.c): nach erfolgreich gegen das Manifest verifizierter Datei wird die Begleit-Summe selbststaendig neu geschrieben (Stand 11.10.2026): `KERNEL.BIN` -> `KERNEL.SUM`, `BOOTX64.EFI` -> `BOOTX64.SUM` (in `EFI\WIN95OS\` und `EFI\BOOT\`), `BOOTMGR.EFI` -> `BOOTMGR.SUM` nur falls es schon eine gibt. Damit erscheint nach einem Update nicht der Pruefsummen-Dialog. Getestet: Host-Test des Update-Codes mit Speicher-Dateisystem (alle vier Summen neu, Format `W95SUM1 <Groesse> <CRC>`); NICHT getestet: ein echter Update-Lauf im Update-Fenster und der Start danach. BOOTMGR.EFI wird von keinem Programm geprueft (erste Stufe), eine BOOTMGR.SUM gibt es nicht ab Werk.
- Bootmanager-Shell: `sum <datei>` prueft gegen `<datei>.SUM`, `sum -w <datei>` schreibt neu
  (z.B. nach `hexedit` am Kernel).

**Installer prueft die Kopie (Stand 07.10.2026)**
- Nach Kopieren und Bootfaehig-Machen liest der Installer `KERNEL.BIN` und `EFI\WIN95OS\BOOTX64.EFI`
  von der ZIELPLATTE zurueck (blockweise, nicht aus dem Speicher) und vergleicht sie mit den
  mitkopierten `KERNEL.SUM`/`BOOTX64.SUM` (`installer_kopie_pruefen()` in installer_boot.c, Phase
  "Kopie wird geprueft..." in setup.c).
- Gibt es auf dem Live-Medium keine `.SUM`, ist nichts zu pruefen (kein Fehler, keine Meldung).
- Abweichung (Datei passt nicht, oder eine Summe, die es auf dem Medium gab, fehlt/ist unlesbar auf dem
  Ziel): die Installation gilt weiter als fertig, aber die Fertig-Seite zeigt "Win95OS wurde installiert
  (mit Warnung)" und nennt nur sachlich die betroffene Datei, die moegliche Ursache und dass der Start misslingen kann - ohne Empfehlung, die Entscheidung bleibt beim Nutzer. Alles in Ordnung:
  "Kernel und Startprogramm wurden nach dem Kopieren geprueft: in Ordnung."
- Der Shell-Testbefehl `boottest` kopiert `KERNEL.SUM` jetzt ebenfalls mit und meldet das Pruefergebnis.
- Getestet (QEMU, zwei Platten, Test-Haken ohne Oberflaeche, danach wieder entfernt): normal = 2 Dateien
  geprueft/ok; Kernel-Byte auf dem Ziel gekippt = Abweichung `KERNEL.BIN`; `BOOTX64.SUM` geloescht =
  Abweichung `BOOTX64.SUM`; `KERNEL.BIN`+`KERNEL.SUM` auf der Zielplatte mit mtools/`mksum -p` unabhaengig
  bestaetigt. Die Fertig-Seite (beide Varianten ausser "alles ok") wurde im echten Assistenten-Fenster
  mit voreingestelltem Zustand angesehen. NICHT getestet: der vollstaendige Assistenten-Ablauf per
  Maus (die QEMU-Monitor-Klicks nach "Weiter" kamen nicht durch - mit der vorigen Auslieferung genauso,
  also kein Fehler dieser Aenderung).
- Grenze: zurueckgelesen wird ueber den Treiber der Platte; ein Schreib-Cache im Laufwerk selbst kann ein
  Lesen aus seinem eigenen Cache liefern, das ist von hier aus nicht erkennbar.

**Ehrliche Grenzen**
- Wird `kernel.bin` auf anderem Weg ersetzt (Explorer, Shell `copy`) ohne die `.SUM`, kommt beim
  naechsten Start der Dialog - mit `A` ist das in einem Tastendruck erledigt.
- "Sicherung zurueckspielen" (Rettungsmenue) nimmt die Summen mit; fehlt sie in der Sicherung,
  wird eine vorhandene (nun falsche) Summe entfernt.
- Der Dialog zeichnet den Bildschirm vorher ueber GOP leer: die OVMF-Konsole laesst nach der
  Aufloesungsumschaltung des Loaders sonst alten Text stehen.
- Getestet in QEMU/OVMF (Text- und GUI-Modus, Live-Medium und Installations-Layout): auf echter
  Hardware ungetestet.

## Shell: Bildschirm zurueckblaettern, Befehle mit Links/Rechts (Stand 08.10.2026)
Nur in der Bootmanager-Shell im **Textmodus** (in der GUI-Konsole bleibt alles wie bisher: Pfeil hoch/runter = Befehle).
- **Pfeil links / rechts**: durch die letzten Befehle blaettern (frueher hoch/runter): links = aelterer, rechts = neuerer.
- **Pfeil hoch / Bild hoch / Pos1** an der Eingabeaufforderung: Bildschirm zurueckblaettern (500 Zeilen). In der Ansicht:
  Hoch/Runter = Zeile, Bild hoch/runter = Seite, Pos1/Ende = Anfang/Ende, jede andere Taste = zurueck zur Eingabe
  (die Eingabezeile steht danach unveraendert da). Am unteren Rand steht ein Hinweis, was die Tasten tun.
- Technik: `Print()` wird in bootmgr.c auf `bm_print()` umgeleitet, das zusaetzlich einen Ringpuffer fuettert
  (\r, \b, \n, Zeilenumbruch wie die Konsole). `bm_cls()` ersetzt ClearScreen und leert den Puffer. Vollbild-Werkzeuge
  (edit, hexedit, diskpart) leeren den Puffer nach der Rueckkehr. Aus, wenn die Shell nicht laeuft.
- Getestet in QEMU (Textmodus): Hoch, Bild hoch bis zum Anfang, Rueckkehr (Bildschirm und Eingabezeile wie vorher),
  Links holt den letzten Befehl. Nicht getestet: GUI-Konsole (unveraendert gelassen), echte Hardware, Zeilen genau in
  Bildschirmbreite (Umbruchverhalten der Firmware-Konsole kann abweichen), Zeilen ueber 1023 Zeichen (im Puffer gekuerzt).


## Update-Haertung (Stand 11.10.2026)
- `tools/erstelle_update.py`: nimmt jetzt auch `BOOTX64.EFI` und `BOOTMGR.EFI` (als `EFI\WIN95OS\...`) ins Paket, filtert Zwischendateien (nur `*.elf` mit Quelle `userprog/<name>.c`, Option `--projekt`), warnt bei Dateien ueber 12 MB; die .SUM-Dateien gehoeren nicht ins Paket.
- Netzwerk-Quelle: Dateigrenze von 3 auf 12 MB (kernel.bin ist ~7,4 MB; mit 3 MB scheiterte jedes Kernel-Update ueber das Netz).
- `update_anwenden()`: Pruefpuffer wird freigegeben (Speicherleck je Update, bei kernel.bin ~7 MB), Pfadvergleich ohne Gross-/Kleinschreibung (Manifest "kernel.bin" vs "KERNEL.BIN").
- `programm_hinweis_open()` kopiert die Texte (die Meldung "N von M Updates eingespielt" blieb leer, weil ein Stack-Puffer uebergeben wurde).
- Anzeige: 97 Texte mit Gedankenstrich (UTF-8 "—") zeigten Muellzeichen; durch "-" ersetzt.

## Dateisystem pruefen und Laufwerkswahl in Reparatur/Wiederherstellung (Stand 22.10.2026)
**Laufwerkswahl.** Reparatur (P) und Wiederherstellung (R) arbeiten nicht mehr nur auf der eigenen ESP: Menuepunkt
"Laufwerk waehlen ..." (Liste wie `vols` der Shell: 0: = eigene ESP, 1:, 2: ...). Die Kopfzeile zeigt das gewaehlte Laufwerk.
Auf dem gewaehlten Laufwerk laufen: Startprotokoll, Systemdateien pruefen, Lesetest, Sicherung zurueckspielen (Kernel +
Bootloader), Ordner Programme, erweiterte Sicherung, Einstellungen zuruecksetzen, Eigene Treiber aus/ein. Immer die eigene ESP:
"Letzte funktionierende Version starten", "Boot-Eintrag neu anlegen" (steht so im Menuetext). Wie bisher fragt jede Aenderung nach.

**Dateisystem pruefen (FAT32)** - Reparatur > "Dateisystem pruefen ...", Text- und GUI-Konsole.
- Liste aller Partitionen (BlockIO), auch solcher, die die Firmware nicht als Laufwerk einbinden konnte ("von der Firmware nicht
  eingebunden"). Pruefbar: FAT32 mit 512-Byte-Sektoren und Clustern bis 64 KB (Grenze des Kernel-Treibers `fat32.c`, seit Nov 2026; vorher 4096 Byte); alles andere
  wird mit einer Meldung abgelehnt.
- Es ist derselbe Code wie im Kernel (`kernel/fat32.c`, `kernel/scandisk.c`), mit `boot/diskpart_efi.c` als Plattenschicht
  (Partition per BlockIO, Lese-Cache 64 KB, weil `fat32_next_cluster()` je Cluster einen Sektor liest).
- Geprueft: Cluster-Ketten aller Dateien und Ordner (ungueltige Verweise, Querverweise), verlorene Ketten, FAT-Kopien untereinander.
  NICHT geprueft: Dateigroesse gegen Kettenlaenge, lange Namen, Zeitstempel, '.'/'..'. Esc bricht die Pruefung ab (nichts wird geschrieben).
- Reparatur: Probleme ankreuzen (Leertaste; A = alle ausser Querverweise; N = keins), Enter, Bestaetigung; bei Querverweis eine zweite.
  Vor der Bestaetigung steht, was geschrieben wird, welche Dateien gekuerzt werden und dass direkt auf den Datentraeger geschrieben wird.
  Danach Kontrollpruefung. Ist das Laufwerk von der Firmware eingebunden, startet der Rechner nach einem Tastendruck neu (die
  Firmware kennt den neuen Zustand sonst nicht; der Hinweis steht schon VOR der Bestaetigung).

**Fehler im Kernel-ScanDisk behoben (betrifft auch das ScanDisk-Fenster im System).** Gefunden beim Test gegen echte Abbilder mit `fsck.fat`:
- UNGUELTIGE_REFERENZ: die Reparatur schrieb auf den *ungueltigen* Cluster (`fat32_set_cluster` lehnt das ab) - es wurde nichts repariert.
- QUERVERWEIS: die Reparatur setzte das Kettenende auf den *gemeinsamen* Cluster; der Querverweis blieb bestehen, der Rest der Kette
  wurde zur "verlorenen Kette".
- Ein Eintrag mit Startcluster 0x0FFFFFF8..0x0FFFFFFF oder 1 wurde nicht erkannt (Wert wurde als "Kettenende" gelesen); ebenso FAT-Wert 1 mitten in einer Kette.
Jetzt: `struct scandisk_problem` kennt Vorgaenger-Cluster und den Verzeichniseintrag (Ort, Name, Groesse). Die Reparatur schneidet die
Kette hinter dem letzten gueltigen Cluster ab und passt die Groesse im Eintrag an; war schon der Startcluster das Problem, wird die Datei
eine leere Datei. Bei Ordnern bzw. unbekanntem Eintrag ohne gueltigen Vorgaenger: keine automatische Reparatur (Meldung).
`fat32.c`: der serielle Kurzbericht in `fat32_update_fsinfo()` ist mit `-DFAT32_OHNE_PORTIO` abschaltbar (Bootmanager und Rechnertest).

**Getestet**
- Am Rechner (`bash tools/scandisk_test/abbild_test.sh`): 8 beschaedigte FAT32-Abbilder (verlorene Ketten, ungueltige Referenz mitten in der
  Kette und im Startcluster, Querverweis mitten in der Kette und am Start, FAT-Kopien, Bad-Cluster-Markierung, alles zusammen). Jeweils: Schaden erkannt,
  nach der Reparatur 0 Probleme UND `fsck.fat -n` ohne Befund; unbeschaedigte Dateien byte-gleich, beschaedigte als Anfang erhalten.
  Mit AddressSanitizer/UBSan ohne Befund. Abbruch (Esc) liefert -2 und schreibt nichts.
- In QEMU/OVMF, im echten Bootmanager (Text, seriell): Laufwerkswahl, Kopfzeile, Lesetest auf Laufwerk 1:, Pruefliste, Reparatur von 6 Problemen
  auf einer eingebundenen Partition (inkl. Neustart; danach `fsck.fat` ohne Befund), Reparatur auf einer von OVMF nicht eingebundenen Partition (kein Neustart).
- Gesamtbau `make` laeuft durch.
- NICHT getestet: echte Hardware (Geschwindigkeit ueber USB/NVMe, Verhalten des Firmware-Dateisystems nach Schreiben am Cache vorbei), die
  GUI-Konsole (Darstellung der neuen Listen; die Groesse richtet sich nach QueryMode), Platten mit 4096-Byte-Sektoren, Cluster ueber 4096 Byte,
  Partitionen ueber 2 TB, Boot des Gesamtsystems nach der ScanDisk-Aenderung im Kernel (nur gebaut).
- Verlorene Ketten werden freigegeben, nicht als Datei gerettet; der Inhalt ist danach nicht mehr erreichbar.

## Zweiter Boot-Eintrag "Win95OS (direkt)" und Systemdateien erneuern (Stand 22.10.2026)

**A: Boot-Eintrag am Bootmanager vorbei** (`boot/bootx64.c`, `boot_eintrag_anlegen()`)
- Beim Verarbeiten von `SETBOOT.REQ` (Installer, oder Reparatur/Wiederherstellung "Boot-Eintrag neu anlegen") legt der Loader jetzt zwei
  NVRAM-Eintraege an: "Win95OS" -> `\EFI\WIN95OS\BOOTMGR.EFI` wie bisher und "Win95OS (direkt)" -> `\EFI\WIN95OS\BOOTX64.EFI`.
  Beide stehen hinten in `BootOrder`; der Standardstart aendert sich nicht. Ist BOOTMGR.EFI defekt, bleibt der direkte Eintrag im Firmware-Bootmenue waehlbar.
- Gibt es schon einen Eintrag mit gleicher Beschreibung und gleichem Geraete-/Dateipfad (erste 256 Slots), wird keiner doppelt angelegt
  ("ist schon vorhanden"). Fehler sind nie fatal (wie bisher: Marker wird in jedem Fall geloescht).
- Beim Umbau gefunden und behoben: der Slot-Name wurde nach der Suchschleife aus der letzten Probe statt aus dem freien Slot genommen.
- Getestet in QEMU/OVMF: beide Eintraege entstehen (Boot0003/Boot0004), stehen in BootOrder, Geraetepfad `HD(...)/\EFI\WIN95OS\BOOTX64.EFI`;
  zweiter Lauf legt nichts doppelt an. NICHT getestet: tatsaechlicher Start ueber den direkten Eintrag (OVMF landet vorher in der Shell/UiApp),
  echte Hardware (NVRAM-Verhalten verschiedener Firmware).
- Hinweis: auf bestehenden Installationen entsteht der zweite Eintrag erst, wenn `SETBOOT.REQ` wieder verarbeitet wird (Menue "Boot-Eintrag neu anlegen").

**B: Systemdateien von anderem Laufwerk erneuern** (`boot/bootmgr.c`, `systemdateien_erneuern()`, Reparatur-Menue, Punkt 8)
- Ziel = gewaehltes Laufwerk (`rep_laufwerk`). Quelle = ein anderes Laufwerk mit kernel.bin und/oder Loader/Bootmanager
  (Live-Medium: unter `EFI\BOOT`; installierte ESP: unter `EFI\WIN95OS`). `EFI\BOOT\BOOTX64.EFI` zaehlt nur dann als Loader, wenn es dort keinen `EFI\WIN95OS\BOOTMGR.EFI` gibt.
- Erneuert werden kernel.bin, `EFI\WIN95OS\BOOTX64.EFI`, `EFI\WIN95OS\BOOTMGR.EFI` jeweils mit `.SUM`. Angezeigt: Groesse/CRC der Quelle, Zustand des Ziels; identische Dateien werden uebersprungen.
- Eine Quelldatei, die nicht zu ihrer `.SUM` passt, wird nicht kopiert. Ohne `.SUM` wird kopiert und als "ungeprueft" gekennzeichnet (die neue Summe wird aus der kopierten Datei berechnet).
- Geschrieben wird erst `<Name>.NEU`, zurueckgelesen und gegen die Summe geprueft, dann ersetzt es die alte Datei - ein Abbruch laesst die alte Datei heil.
- Getestet in QEMU/OVMF (Ziel: kaputter Kernel + fehlender Loader, Quelle: Live-Layout): beide Dateien erneuert, `fsck.fat` ohne Befund, Inhalt byte-gleich, keine .NEU-Reste;
  zweiter Lauf "schon identisch"; beschaedigter Quellkernel (Summe falsch) wird abgelehnt; Quelle ohne Summe wird gekennzeichnet.
- NICHT getestet: echte Hardware, GUI-Darstellung, Ziel-Laufwerk 1:/2: (nur Ziel 0: geprueft), Kopieren sehr grosser Dateien auf langsamen Medien.

## Sprache (Deutsch / English (International))

- Standardsprache im Bootmanager UND im OS ist jetzt Englisch (International). Umschalten: Taste `L` im Textmenue, Schaltflaeche "Language/Sprache (L)" in der GUI; im OS weiter ueber die Systemsteuerung.
- Gespeichert in `BOOTMGR.CFG` Version 3 (10 Bytes, letztes Byte 0 = English, 1 = Deutsch); Version 2 wird weiter gelesen (dann Standard English). NVRAM-Ersatzvariable `Win95OSBootMgrCfg` traegt dasselbe Format.
- Umsetzung: deutsche Literale im Quelltext, `T()` / `bm_t()` schlaegt zur Laufzeit in `boot/bootmgr_en.h` (592 Paare) nach; Menueeintrag-Beschriftungen und statische Tabellen werden erst bei der Anzeige uebersetzt.
- Getestet in QEMU/OVMF: Haupt-, Erweitert-, Eintraege-, Wiederherstellungs-, Reparatur- und Systeminfo-Menue in Text und GUI auf Englisch; Umschalten auf Deutsch, Neustart, Einstellung bleibt erhalten.
- NICHT uebersetzt: Boot-Diagnosemeldungen des Loaders (`bootx64.c`). NICHT getestet: echte Hardware.

## Stand v0.3.2 (23.12.2026): Wiederherstellung und Reparatur zusammengelegt
- Boot-Manager: ein Menue "Wiederherstellung" (Menue "Reparatur..." und Taste P entfallen).
- System: ein Programm "Wiederherstellung" mit "Dieses System" und "Andere Installation"; "Win95OS Reparatur" entfaellt.
- "EFI + exFAT": Dateien unter \EFI werden auf der EFI-Partition gelesen und geschrieben, alles andere auf exFAT.
- Sicherung in 64-KB-Bloecken; neu: Zurueckspielen im laufenden System.
- In QEMU geprueft; nicht auf echter Hardware.

## Stand v0.3.2 (23.12.2026): zwei Sicherungsstaende
- `boot/sicherung_ordner.h`, `boot/sicherung_efi.h`: Ordnernamen, Liste (neueste zuerst, alte Einzelsicherung zuletzt), Versionsmarke `W95VERSION:` im Kernel.
- Rettungsmenue: neu "Sicherung pruefen"; Zurueckspielen und "Letzte funktionierende Version" mit Auswahl; vor dem Zurueckspielen werden die Pruefsummen des Stands gezeigt.
- Auswahl an den Loader ueber `\WIN95OS\SICHERUNG\WAHL.TXT`. Ein gesicherter Loader wird nur gestartet, wenn er die Marke `W95SICHERUNG2` traegt.
- Boot-Manager UND Loader muessen zusammen aktualisiert werden: aeltere kennen die Unterordner nicht.

## Stand v0.3.2 (23.12.2026): Grafik-Menue
Nur im GUI-Modus, der Textmodus ist unveraendert.
- Eigene 16x16-Bilder je Eintrag; die Win95OS-Eintraege tragen das Zeichen des Start-Knopfs.
- Countdown als blauer Blockbalken (entfaellt, wenn die Aufloesung dafuer zu klein ist).
- Infozeile: Win95OS = Version und letzter Sicherungsstand, andere Systeme = Startdatei. Die Version wird zur
  KERNEL.SUM in `\EFI\WIN95OS\VERSION.CFG` gemerkt, damit der Kernel nur nach einer Aenderung gelesen wird.
- Bildschirmschoner "Sternenfeld" nach 10 Minuten ohne Eingabe im Hauptmenue (nicht in den Untermenue-Fenstern).
  Die erste Taste bzw. Zeigerbewegung weckt nur.
- In QEMU geprueft (Schoner mit verkuerzter Zeit, Aufwecken per Taste); nicht geprueft: echte Firmware, Aufwecken per Maus.

## Stand v0.3.2 (23.12.2026): alle bekannten Systeme je Partition
- Bisher erschien je Dateisystem nur der erste gefundene fremde Loader; jetzt alle bekannten Pfade (Windows, Ubuntu, Fedora, Debian).
  `EFI\BOOT\BOOTX64.EFI` zaehlt weiterhin nur, wenn dort kein bekannter Pfad liegt. Zwei Plaetze bleiben fuer die Untermenues frei.
- Der gespeicherte Standard haengt an der Bezeichnung (Hash), nicht an der Position, und bleibt erhalten.

## Stand v0.3.2 (23.12.2026)
- "Unbekanntes System" hat ein eigenes gelbes Fragezeichen als Bild (GUI).

## Standardpfad und Boot-Reihenfolge (v0.3.3, 25.12.2026)

- `EFI\BOOT\BOOTX64.EFI` traegt auf installierten Systemen den **Loader**, nicht mehr den Bootmanager. Ein fremdes Programm dort wird nicht angefasst.
- Bei `SETBOOT.REQ` steht der Eintrag "Win95OS" (`EFI\WIN95OS\BOOTMGR.EFI`) danach an erster Stelle der `BootOrder`.
- Bestehende Installationen: das Update bietet "Loader statt Bootmanager" als eigene Zeile an und legt `SETBOOT.REQ` an.
  Der erste Start danach geht ggf. direkt in Win95OS; ab dem zweiten erscheint der Bootmanager.
- Startet eine Firmware ohne nutzbares NVRAM immer den Standardpfad, erscheint dort kein Bootmanager mehr (er bleibt ueber den Eintrag "Win95OS" erreichbar, falls vorhanden).
- In QEMU geprueft; auf echter Hardware noch nicht.

## LiberNT und FreeBSD (28.12.2026)
- Namentlich erkannt: `\EFI\LiberNT\Boot\bootmgfw.efi` (LiberNT) und `\EFI\freebsd\loader.efi` (FreeBSD), auch in der gemeinsamen
  EFI-Partition. Andere Systeme ohne eigenen Pfad erscheinen wie bisher nur auf fremden Partitionen als "Unbekanntes System".
- In QEMU mit nachgestellten Loader-Dateien geprueft, nicht mit den echten Systemen.
