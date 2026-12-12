# SMP-Plan (Stand 18.10.2026) -- umgesetzt: Phase 0 (Messung), Phase 1, Phase 2 (ohne tickless Idle), Phase 3 teilweise (Wait-Queues)

Grundlage: Durchsicht von smp.c, smp_lock.h, task.c, idt.c, apic.c, syscall.c, SMP_STATUS.md. Nichts davon ist auf echter Mehrkern-Hardware gemessen;
QEMU-TCG ist nicht echt parallel. Entscheidung des Nutzers: KEIN Schalter fuer die Kernzahl -- die Kerne sind im Ressourcenmonitor sichtbar.

## Ausgangslage
- Eine globale rekursive Ticket-Sperre (kernel_lock) schuetzt Syscalls, Timer-/Tastatur-/Maus-IRQs, Heap, PMM, VFS, Treiber, Netz, GUI. Nur Ring-3-Code laeuft parallel.
- Alle Kernel-Hintergrundtasks halten kernel_lock und geben ihn nur beim Warten ab. Sie auf einen anderen Kern zu legen bringt allein fast nichts.
- Task -> Kern: einmalige Momentaufnahme bei der Erzeugung (bevorzugter_kern), keine Migration. Scheduler: eine globale Sperre (schedule_laeuft).

## Fehlt
IPIs (Wakeup, Funktionsaufruf, TLB-Shootdown), Per-CPU-Daten (smp_eigener_kern_index liest je Aufruf das LAPIC-ID-Register), Wait-Queues/Events statt Poll-Schleifen,
Run-Queue je Kern, feine Spinlocks (PMM, Heap, Log, Timer), Sperren-Statistik, tickless Idle, x2APIC (MADT Typ 9), mehr als 16 Kerne, mehrere I/O-APICs.

## Bugs/Risiken (aus dem Code gelesen, ungetestet)
1. Lange Haltezeit der grossen Sperre blockiert die BSP-IRQ-Handler (IF=0): Timerticks gehen verloren, Eingabe hakelt (ScanDisk/Defrag halten die Sperre die ganze Laufzeit).
2. Exception-Handler ohne Sperre (console_printf kollidiert mit dem Desktop); Ring-0-Exception haelt nur den eigenen Kern an.
3. Kernwahl racy und starr (zwei kurz nacheinander erzeugte Tasks landen auf demselben "freien" Kern; keine Migration).
4. Spaeter mit IPIs: Spinnen mit IF=0 kann zum Deadlock fuehren (A haelt Sperre und wartet auf B, B spinnt mit IF=0). Vorher loesen.
5. task_notbremse gab schedule_laeuft bedingungslos frei (Pfad ist abgeschaltet) -- ERLEDIGT: bei mehr als einem Kern kehrt sie sofort zurueck.
6. schedule_laeuft global + Scan ueber TASK_MAX unter dieser Sperre -- skaliert nicht auf viele Kerne.
7. I/O-APIC-Ziel war fest APIC-ID 0 -- ERLEDIGT: ID des Kerns, der apic_init() ausfuehrt (BSP). Weiter offen: nur der erste I/O-APIC.
8. Offen/unerklaert: QEMU -smp 2: Systemzaehler doppelt so schnell. Ursache nicht im Code gefunden; mit Zaehlern je Kern messen (Phase 0).
9. Idle: jeder Zusatzkern wacht 500x/s auf, kein IPI-Wakeup.
10. Verwaiste erste AP-Idle-Stack-Allokation ist seit den 128-KB-Task-Stacks 128 KB je Zusatzkern (ca. 2 MB bei 15 Kernen), harmlos.
11. vmm_kernel_abbildung_nachziehen laeuft im Page-Fault ohne Sperre (idempotente Schreibzugriffe, vermutlich unkritisch).

## Einteilung der Hintergrundtasks
- A Warten (dhcp_bg, dhcp_erneuern, arp_pruef, wlan_bg, konf_verbinden, browser_netz, mw_bg, DNS): Gewinn durch Wait-Queues, nicht durch Kernwechsel.
- B Rechnen (browser_seite, browser_bild, browser_vs, browser_video, vp_bg, vp_audio, klang): Gewinn nur mit "Rechenfenstern" (Sperre um reine Rechenabschnitte freigeben).
- C I/O (scandisk_bg, defrag_bg): erst nach eigener VFS-/Blockgeraet-Sperre.
- D GUI/Eingabe: bleibt auf dem BSP.

## Phasen
0. Messen: Sperren-Statistik (Haltezeit/Wartezeit/Maximum je Funktion) im Ressourcenmonitor, Zaehler je Kern (Ticks, IRQs, Wakeups), Stresstest smptest, QEMU -smp 4 (KVM falls moeglich).
1. Bugs: (1a erledigt: 5, 7) Exceptions mit Sperre und "alle Kerne anhalten"; ScanDisk/Defrag geben die Sperre blockweise ab; atomare Kernreservierung; MADT Typ 9, Kernzahl-Grenze melden.
2. Fundament: Per-CPU (GS/TSC_AUX), IPIs (mit Loesung fuer Punkt 4), Spinlocks als Blaetter unter der grossen Sperre mit fester Reihenfolge, tickless Idle.
3. Scheduler: Run-Queue je Kern + Work-Stealing, Wait-Queues/Events statt Poll-Schleifen (grosser praktischer Gewinn), schedule_laeuft entfaellt.
4. Rechenfenster fuer Klasse B, je Task einzeln, Reihenfolge: Video, Bilder, TLS, zuletzt JS/Layout. Braucht feinen Heap-Lock oder Per-Core-Caches.
5. Grosse Sperre verkleinern: Tastatur/Maus-IRQs ueber Ring-Puffer ohne grosse Sperre, eigene Locks fuer VFS/Blockgeraet, Netz, USB; GUI bleibt auf dem BSP.

Empfehlung: 0 und 1 zuerst, dann Wait-Queues (3), dann Klasse B einzeln, jeweils mit Hardware-Test nach jedem Schritt.

## Abgleich mit dem vorhandenen Code (nach Rueckfrage "vieles ist schon gebaut")
Geprueft per Suche im Code. Bereits vorhanden und vorher von mir zu pauschal als fehlend genannt:
- Datei-Syscalls (SYS_READ/SYS_WRITE) geben die Sperre schon stueckweise frei (SYS_DATEI_STUECK), ebenso SYS_YIELD/SYS_SLEEP/Event-Wait.
- Der Ressourcenmonitor zeigt je Kern Heartbeat und Auslastung (Idle-Task-Zeit je Kern) -- neu ist nur die Sperren-/IRQ-Messung darunter.
- task_block()/task_unblock() und TASK_STATE_BLOCKED existieren in task.c, werden aber ausserhalb von task.c nirgends benutzt: alle Wartestellen pollen mit task_yield(). Es gibt also einen Zustand, aber keine Wait-Queues.
- NMI-IPI (S3-Parken), INIT/SIPI, pro-Kern GDT/TSS/IDT, pro-Kern FPU-/NX-/PAT-Init, pro-Kern LAPIC-Timer sind vorhanden.
Weiter NICHT gefunden: IPI-Wakeup/Funktionsaufruf/TLB-Shootdown, Per-CPU-Daten (GS/TSC_AUX), Spinlocks als Blaetter (heap.c/pmm.c nehmen intern die grosse Sperre), Sperren-Statistik (jetzt neu), x2APIC. ScanDisk und Defrag halten die Sperre weiter ihre gesamte Laufzeit (programme.c, scandisk_hintergrund_entry / defrag_hintergrund_entry).

## Phase 0 -- umgesetzt (v15)
Ressourcenmonitor, Gruppe "Prozessorkerne", unter den Kernzeilen (nur bei mehr als einem Kern):
- Sperre: Erwerbungen; Warten max (gesamt / letzte Sekunde); Halten max gesamt und letzte Sekunde jeweils MIT Adresse der Funktion, die die Sperre genommen hat (mit `nm -n build/kernel.elf` einer Funktion zuordnen).
- IRQ wartet auf Sperre max (gesamt / letzte Sekunde): direkter Test von Verdacht 1 (IRQ-Handler blockiert, solange z.B. ScanDisk die Sperre haelt).
- Timer-Abstand max: Abstand zweier Timer-IRQ-Eintritte in us (Soll 10000); Timer-IRQ je Kern und Systemticks: klaeren den Doppeltakt in QEMU -smp 2 (Soll: nur der BSP zaehlt).
- Aufwachen (hlt-Rueckkehr) / Taskwechsel je Kern.
Einheit: TSC-Zyklen, umgerechnet mit einer 10-ms-Messung beim Start (smp_scheduling_aktivieren). Gemessen wird nur, das Verhalten bleibt unveraendert. Kosten: zwei rdtsc je Sperren-Erwerb.
Grenze: Die "Halten"-Adresse ist die Rueckkehradresse des kernel_lock()-Aufrufs (Kernel ohne -O: echter Aufruf, also die Stelle im Aufrufer). Nicht auf Hardware getestet, nur Syntax-Check; keine Host-Tests fuer die Formatierung.

## Phase 1 -- umgesetzt (Archiv "SMP Phase 1")
1. **Ring-3-Ausnahme unter der Kernel-Sperre**: die Ausgabe im Exception-Handler (idt.c) laeuft jetzt unter kernel_lock (task_exit gibt sie danach frei) und kollidiert nicht mehr mit dem Desktop auf einem anderen Kern.
2. **Ring-0-Ausnahme haelt alle Kerne an** (smp_andere_kerne_anhalten, NMI an alle anderen; der NMI-Pfad parkt sie mit smp_halt_nmi_behandeln). Meldung nennt den Kern. Es wird dabei bewusst KEINE Sperre genommen.
3. **Kernwahl** (task.c): zaehlt die schon auf einen Kern gelegten Tasks statt "laeuft dort gerade Idle"; zwei kurz nacheinander erzeugte Tasks verteilen sich. Nur Kerne, die wirklich schedulen (smp_kern_parkbar), kommen in Frage; bei Gleichstand ein Zusatzkern vor dem BSP.
4. **ScanDisk/Defrag geben die Sperre zwischendurch frei** (Haken scandisk_zwischenhalt/defrag_zwischenhalt, gesetzt in programme.c). Absicherung: fat32.c zaehlt jeden Schreibversuch (fat32_schreibzaehler). ScanDisk (liest nur) wiederholt bis zu 3-mal, wenn waehrenddessen jemand geschrieben hat (Rueckgabe -2); Defrag bricht in diesem Fall ab (Status "abgebrochen_fremd", Dialog sagt es; bis dahin verschobene Dateien sind vollstaendig verschoben, der Rest unveraendert). Schreibzugriffe an fat32.c vorbei (Rohzugriff) werden nicht gezaehlt.
5. **MADT**: Typ 9 (x2APIC) wird gelesen; Kerne mit APIC-ID ab 255 oder ueber der Grenze 16 werden gezaehlt und im Ressourcenmonitor genannt ("Nicht genutzt (MADT)") statt still verschwiegen. Die Grenze selbst ist unveraendert 16. Ein Rechner, dessen Firmware den Local APIC im x2APIC-Modus laesst, ist nicht abgedeckt (der Treiber nutzt nur den xAPIC-MMIO-Zugriff).
6. Aus Phase-1a: task_notbremse nur mit einem Kern, I/O-APIC-Ziel = BSP-ID.

### Zusaetzlich gefunden und behoben (kein SMP-Punkt)
- **Defrag konnte Dateisystem-Ketten zerstoeren.** defrag.c nahm den ERSTEN freien Cluster als Ziel und reservierte dort `laenge` Cluster, ohne zu pruefen, ob die ganze Strecke frei ist; set_cluster ueberschrieb die FAT-Eintraege belegter Cluster (Nachbardateien oder die eigene Kette) und verschob auch nach HINTEN. Im Rechnertest (tools/scandisk_test) stuerzte die alte Fassung beim Fall "Datei auf 4-5, nur Cluster 3 frei" ab (Lesen von Cluster 0x0FFFFFFF nach der zerstoerten Kette). Jetzt: Ziel = erste ganz freie Strecke ab der Kompaktierungsposition, nur wenn sie VOR der jetzigen Lage der Datei liegt; sonst bleibt die Datei, wo sie ist. Folge: weniger Luecken werden geschlossen als die alte Absicht, dafuer nichts mehr ueberschrieben. Auf echten Daten bitte nur mit Sicherung benutzen; auf Hardware nicht getestet.
- **ScanDisk zeigte bei Fehlschlag "Alles in Ordnung"** (Rueckgabe -1 wurde zu 0 Problemen). Jetzt eigener Zustand mit Text ("Keine Pruefung moeglich: ...").

## Phase 2 -- umgesetzt (Archiv "SMP Phase 2")
1. **Kern-Index ueber TSC_AUX** (smp.c): `smp_eigener_kern_index()` liest per `rdtscp` statt per LAPIC-MMIO + Suche; jeder Kern traegt Index+1 in TSC_AUX ein (BSP in smp_init, APs in ap_long_mode_entry). Wert 0 (nicht gesetzt, z.B. BSP nach dem Ruhezustand) oder CPU ohne RDTSCP -> alter Weg, also kein Funktionsverlust.
2. **IPI-Grundlage**: Vektor 82 (isr82 in isr_stubs.asm, IDT-Eintrag, Zweig in idt.c, ohne kernel_lock), `apic_ipi_senden()`, `smp_kern_aufwecken(k)`, pro Kern ein Flag `ipi_bereit` (der Kern setzt es selbst, nachdem IDT und Local APIC stehen; nach S3 wieder in s3.c). Kerne ohne Flag werden nie angefunkt.
3. **TLB-Shootdown** (`smp_tlb_shootdown(addr | ~0)`): ein offener Auftrag zur Zeit (Bitmaske der ausstehenden Kerne), Quittung per atomarem Loeschen des eigenen Bits. Eingehaengt in vmm.c: `vmm_map_page`, Unmap und das Aufspalten einer Huge-Page (MMIO-BAR nach dem Start -> andere Kerne kannten die alte cacheable 2-MB-Uebersetzung noch; vorher nur lokales Leeren). Ein Kern, der binnen ca. 200 ms nicht quittiert, wird abgemeldet und gezaehlt ("ohne Antwort") -- der Aufrufer haengt nie.
4. **IPI-Deadlock vermieden**: wartende Kerne beantworten Shootdowns selbst: `smp_ipi_poll()` laeuft in der Warteschleife von `kernel_lock()` und der Spinlocks (dort sind Interrupts aus) und im IPI-Handler; die Arbeit ist sperrenfrei.
5. **Blatt-Spinlocks** (`spinlock.h`): Ticket, irqsave, Wiedereintritt desselben Kerns erlaubt (NMI/Ausnahme), misst Erwerbungen und laengste Haltezeit. Reihenfolge: grosse Kernel-Sperre -> Heap -> PMM, nie umgekehrt; ein Blatt-Lock nimmt nie die grosse Sperre. Eingesetzt fuer **Heap** (kmalloc/kfree) und **PMM** (alle pmm_alloc/free): Speicherzugriffe warten nicht mehr auf die grosse Sperre. `heap_free_bytes/used_bytes` lesen weiter ohne Lock (nur Anzeige).
6. **Aufwecken**: `task_create_kernel` und `task_freigeben` wecken den Zielkern per IPI statt auf seinen naechsten Timer (2 ms) zu warten.
7. Ressourcenmonitor: neue Zeilen "IPI gesendet/empfangen/ohne Antwort", "Heap-Lock" und "PMM-Lock" (Erwerbungen, Halten max).

### Bewusst NICHT umgesetzt: tickless Idle
Der 2-ms-Timer der Zusatzkerne ist heute auch der Weg, auf dem ein auf einem Zusatzkern laufendes Programm sein naechstes Ereignis bemerkt (SYS_EVT_WAIT/SYS_SLEEP pollen mit task_yield; aeltere Notiz in apic.c: ein groesserer Takt liess Fenster nach jedem Klick Sekunden lang weiss). Ohne Wait-Queues, die den Kern beim Ereignis per IPI wecken (Phase 3), wuerde ein langsamerer Takt die Bedienung verzoegern. Deshalb bleibt der Takt; die IPI-Weckfunktion ist da und wird in Phase 3 benutzt.

### Grenzen
- Nicht auf Hardware getestet, nicht gebaut; nasm uebersetzt isr_stubs.asm, alle Kerneldateien `gcc -fsyntax-only` ohne Fehler. Host-Tests: spinlock_test (4 Threads: gegenseitiger Ausschluss, Wiedereintritt, Warte-Hook), pmm_test/vmm_test laufen weiter. Der Shootdown selbst (Assembler: invlpg/CR3, echte IPIs) ist nur lesend geprueft, nicht ausgefuehrt.
- Die Blatt-Locks halten Interrupts waehrend des Haltens aus; ein sehr langer kmalloc (lange Freiliste) verzoegert Interrupts auf diesem Kern entsprechend. "Heap-Lock: Halten max" im Ressourcenmonitor zeigt das.
- Ticket-Locks verhalten sich bei ueberbuchten Threads schlecht (im Rechnertest mit 6 Threads auf 4 CPUs blieb der Lauf stecken); im Kernel sind Kerne echte Kerne und Interrupts aus, dort tritt das nicht auf.

## Phase 3 -- teilweise umgesetzt (Archiv "SMP Phase 3 Wait Queues")
**Umgesetzt: Warten auf Ereignisse statt Poll-Schleifen.**
- API in task.h/task.c: `task_warten_anmelden(kanal, limit)`, `task_warten_abmelden()`, `task_warten_schlafen()`, `task_wecken(kanal)`. Muster: anmelden -> Bedingung pruefen -> schlafen (kein verlorener Weckruf). `task_wecken` ist atomar und sperrenfrei (auch aus Interrupt/ohne Kernel-Sperre) und weckt den Zielkern per IPI (Phase 2). Immer mit Zeitlimit als Netz.
- Scheduler (`task_schedule`): eine wartende Task (BLOCKED, wartet_auf gesetzt) wird im Rundlauf wieder bereit, wenn Weckruf da oder Zeitlimit erreicht ist, aber nur, wenn sie auf keinem Kern mehr laeuft (sonst wuerde ein anderer Kern ihren noch nicht gesicherten Kontext starten). Beim Abgeben wird ein schon eingetroffener Weckruf beruecksichtigt. Tasks, die aus anderem Grund BLOCKED sind (task_create_ruhend), bleiben unberuehrt.
- Eingehaengt: **SYS_SLEEP** (schlaeft mit Zeitlimit statt zu pollen) und **SYS_EVT_WAIT** (Ereigniswarten; `gui_push_event` weckt). Vorher haben beide in einer Schleife task_yield() gerufen: ein Programm, das nur auf ein Ereignis wartet, hat seinen Kern zu 100 % belegt (und im Ressourcenmonitor so angezeigt).
- Ressourcenmonitor: "Schlafen: n, geweckt a, Zeitlimit b". Viele "Zeitlimit"-Austritte bei EVT_WAIT (Limit 50 Ticks) waeren ein Hinweis auf fehlende Weckrufe; sie sind harmlos (die Schleife prueft dann neu), kosten aber bis zu 0,5 s Reaktionszeit.

**Bewusst NICHT umgesetzt:**
- Run-Queue je Kern mit Work-Stealing und Wegfall von `schedule_laeuft`: das ist der riskanteste Teil des Scheduler-Umbaus und ohne Messwerte von echter Hardware (Phase 0) nicht zu begruenden. Kommt, wenn die Zahlen eine Schieflage zeigen.
- Tickless Idle: die Voraussetzung (Warten per IPI wecken) ist jetzt fuer SYS_EVT_WAIT/SYS_SLEEP da, aber die Zeitlimits muessten dann einen One-Shot-Timer fuer den fruehesten Ablauf programmieren; die uebrigen Polling-Schleifen (Netz, Medien: `task_yield(); hlt`) bleiben.
- Netzwarten (dhcp_warte_schritt, arp, dns): die Karten werden gepollt (keine Interrupts), das Warten kann nicht einfach schlafen.

**Grenzen:** Nicht gebaut, nicht auf Hardware getestet. Alle Kerneldateien `gcc -fsyntax-only` ohne Fehler. Das Weck-Protokoll ist nur durch Lesen und Durchdenken der Ablaeufe geprueft, nicht durch einen Test (task.c laesst sich wegen des Kontextwechsels nicht auf dem Rechner laufen lassen).

## QEMU-Test (18.10.2026) -- siehe QEMU_TEST_SMP.md
Phasen 0-3 liefen in QEMU (4 Kerne, TCG) ohne Ausnahme. Dabei gefunden und behoben: Defrag-Haltezeit 55 s (Pausen zu grob), ScanDisk-Pausen zu grob, doppelter Systemtakt (PIT-Mode 3), DHCP-Antworten bei gesetzter IP verworfen (UDP-Pruefsumme). Groesste verbleibende Quellen langer Wartezeiten: die Hauptschleife (haelt die Sperre je Durchlauf) und Plattenzugriffe unter der Sperre.

## Phase 4 -- teilweise umgesetzt (Archiv "SMP Phase 4 Rechenfenster Bilder")
**Durchsicht der Kandidaten (Klasse B):**
- Videoplayer (vp_bg): nimmt die Kernel-Sperre gar nicht (kein kernel_lock in videoplayer.c) -- rechnet also schon ohne Sperre. Er liest Dateien (vfs) und ruft wm_mark_dirty() ohne Sperre auf; das ist eine bestehende Unsicherheit (Wettlauf mit der Hauptschleife), keine Aenderung hier.
- Bilddekodierung PNG/JPEG (browser_bild, browser_vs): reiner Rechenkern ohne geteilten Zustand (nm: nur zwei Zaehler), Speicher ueber kmalloc/PMM (seit Phase 2 eigene Locks). -> UMGESETZT.
- SVG (svg.c, html_dokument_parsen): statische Puffer, nicht wiederbetretbar -> bleibt unter der Sperre.
- JS (QuickJS), Layout, Rendering: greifen auf das DOM/den Fenstermanager zu, den die Hauptschleife gleichzeitig benutzt -> nicht ohne Sperre moeglich.
- TLS/mbedtls: gemeinsame Zustaende (DRBG, tls_konfiguration, Tabelle), Netz-Callbacks brauchen die Sperre; ginge nur mit einer eigenen TLS-Sperre und Callbacks, die die Kernel-Sperre kurz wieder nehmen; nicht testbar ohne HTTPS-Gegenstelle mit eigener CA -> nicht gemacht.
**Umgesetzt:** `browserbild_dekodieren_ohne_sperre()` (browserbild.c): gibt die Kernel-Sperre fuer die Dauer der Dekodierung ganz frei (SVG ausgenommen), `browser_bild_holen_und_dekodieren()` benutzt es, wenn der aufrufende Task der Netz-Hintergrund-Task ist (`netdev_ist_bg_task()`); die Hauptschleife dekodiert unveraendert unter der Sperre. Der Decoder gibt weiter ueber BD_TICK/netdev_bg_schritt() die CPU ab.
**Messung in QEMU (TCG, ein Lauf je Variante, Seite mit 3 PNG je 1,2 MB, Ressourcenmonitor > Datei > Messwerte zuruecksetzen vorher):** Warten auf die Sperre max 35,9 -> 33,4 ms; IRQ wartet max 35,9 -> 13,1 ms; Timer-Abstand max 70,6 -> 48,3 ms; Halten max 334 -> 318 ms (beides die Hauptschleife, `kmain`). Einzelne TCG-Laeufe schwanken, die Verbesserung ist also Richtung, kein Beweis. Das Bild wird korrekt dargestellt.
**Was die Messung zeigt:** der Dekoder war schon weitgehend kooperativ (Sperre alle ca. 16000 Schritte frei); der groesste Block ist die HAUPTSCHLEIFE selbst: 318-334 ms fuer einen Durchlauf mit den grossen Bildern (Layout, Neuzeichnen, Skalieren) unter der Sperre. Das ist Phase 5.
**Neu im Ressourcenmonitor:** Datei > "Messwerte zuruecksetzen" (nur die Hoechstwerte und ihre Aufrufstellen auf 0).

## Phase 5 -- gemessen, nur der sichere Teil umgesetzt (Archiv "SMP Phase 5 Timer ohne Sperre")
**Messung zuerst (QEMU, Ressourcenmonitor, neue Zeile "Schleife laengster Abschnitt" = vorhandene Haenger-Diagnose, jetzt mit Marken im Browser-Tick):** Der 318-334-ms-Block der Hauptschleife beim Laden grosser Bilder ist `browser: Seite aufbauen` (browser_seite_tick: HTML/CSS/Layout) -- reine Rechenzeit, nicht Warten. QEMU-TCG ist gegenueber der Hardware um den Faktor 20-50 langsamer; auf echter Hardware sind das Groessenordnung 10 ms. Eine Zerlegung der Hauptschleife haette also kaum sichtbaren Nutzen und ein hohes Risiko (Fenstermanager/DOM werden dort gleichzeitig benutzt). NICHT gemacht.
**Umgesetzt:** der Timer-Interrupt (IRQ0) nimmt die grosse Sperre nicht mehr (idt.c), solange die PS/2-Sonde aus ist (Standard): timer_irq_handler() zaehlt nur tick_count hoch (ein Schreiber: der BSP). Vorher konnte ein Zusatzkern, der die Sperre lange hielt, Ticks verzoegern/verschlucken (die Systemzeit lief nach, siehe Phase-0-Messung "IRQ wartet auf Sperre"). Messung: "IRQ wartet auf Sperre max" 5-13 ms -> 0,07 ms (jetzt nur noch Tastatur/Maus).
**Bleibt (mit Begruendung):**
- Tastatur-/Maus-IRQs brauchen die Sperre weiter (die Zustandsabfragen der Programme auf Zusatzkernen lesen dieselben Daten); lock-freie Ringpuffer waeren der naechste Schritt.
- Lueckenhafte Ticks entstehen noch, wenn der BSP selbst in kernel_lock() wartet: dort sind Interrupts aus (noetig, siehe smp_lock.h "Selbst-Deadlock"). Im Test: Timer-Abstand max ca. 63 ms ~ Wartezeit auf die Sperre (32 ms) plus TCG-Schwankung. Loesung nur zusammen mit lock-freien Tastatur-/Maus-IRQs (dann darf die Warteschleife Interrupts zulassen).
- Eigene Locks fuer VFS/Blockgeraet, Netz, USB: nicht begruendet durch Messdaten (die Wartezeiten kommen von Hauptschleife und Plattenzugriffen unter der Sperre, in QEMU 30-70 ms, auf Hardware kleiner); erst angehen, wenn die Messwerte von echter Hardware es verlangen.
**Empfehlung:** auf der echten Hardware Ressourcenmonitor oeffnen, "Messwerte zuruecksetzen", die problematische Aktion ausfuehren, ablesen: "Halten max ... bei <Adresse>", "Warten max", "Timer-Abstand max", "Schleife laengster Abschnitt". Mit diesen Zahlen laesst sich entscheiden, ob Phase 5b (lock-freie Eingabe-IRQs, Plattenzugriffe ohne Sperre) lohnt.
