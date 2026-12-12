# Minimal-SMP — Status (Schritt A)

Betrifft: `kernel/smp.c`, `kernel/smp.h`, `kernel/smp_lock.h`,
`kernel/ap_trampoline.asm`, sowie die SMP-Erweiterungen in `apic.c`/
`apic.h` und `gdt.c`/`gdt.h`.

## Ziel von Schritt A (erreicht)

Kerne finden (MADT), aufwecken (INIT-SIPI-SIPI), jeder Kern mit
eigenem Stack/GDT/TSS, Nachweis unabhängiger paralleler Ausführung
per Heartbeat-Zähler pro Kern (sichtbar im Ressourcenmonitor: BSP und
jeder AP zählen unabhängig hoch).

**Architektur-Entscheidung (mit Quadrat besprochen):** eine globale
Kernel-Sperre (`smp_lock.h`) statt eines fest zugewiesenen "nur
Userspace"-Kerns. Ein fester Kernel-Kern hätte jeden Syscall in ein
Interprozessor-Interrupt-Relais verwandelt — die globale Sperre
erreicht dieselbe Sicherheit vor Race Conditions mit deutlich
weniger neuem Code und lässt Heap/VFS/Scheduler/Treiber unverändert.

## Was NICHT Teil von Schritt A ist (bewusst)

**Die globale Sperre ist definiert und funktionsfähig, aber NOCH
NICHT in `syscall.c` oder die IRQ-Weiterleitung in `idt.c`
eingehängt.** Das ist kein Versehen, sondern eine bewusste
Entscheidung, nachdem sich beim genauen Hinsehen ein echtes Problem
zeigte:

`task_exit()` (SYS_EXIT) und der Timer-IRQ (über `task_schedule()`)
rufen `context_switch()` auf — das wechselt den Stack und **kehrt nie
zur Aufrufstelle zurück**. Ein naives `kernel_lock()` am
Funktionsanfang und `kernel_unlock()` am Ende würde für genau diese
Pfade nie gelöst — die Sperre bliebe für immer zu, das System würde
sich beim ersten Task-Wechsel oder beim ersten `SYS_EXIT` aufhängen.

`task.c` hat für sein eigenes, ähnliches Problem (`schedule_laeuft`)
bereits eine funktionierende Lösung: die Sperre wird nicht an der
ursprünglichen Aufrufstelle gelöst, sondern von der Task, zu der
zurückgewechselt wird ("Hier läuft die Task weiter, die
zurückgewechselt wurde. Sie löst die Sperre."). Eine korrekte
Einbindung der Kernel-Sperre in Syscalls/IRQs müsste demselben Muster
folgen — das ist eine eigene, sorgfältige Aufgabe für sich, keine
Fleißarbeit.

**Ob das aktuell überhaupt ein Problem ist: Nein — noch nicht.** In
Schritt A empfangen die APs nie Interrupts (sie rufen nie `sti()`
auf, siehe `ap_kern_hauptschleife()` in `smp.c`) und führen nie
Syscalls aus (sie sind nicht in den Scheduler eingebunden). Sie
berühren aktuell **keinen** gemeinsamen Kernel-Zustand außer ihrem
eigenen Heartbeat-Zähler (unabhängig, kein Sperrbedarf) und einmalig
beim Start einen `serial_debug_print()` (bereits korrekt mit der
Sperre umschlossen, siehe `smp.c` — dieser Aufruf kehrt immer normal
zurück). Es gibt also noch keine echte Nebenläufigkeit, vor der die
Sperre schützen müsste.

**Schritt B** (nicht Teil dieser Sitzung): den Scheduler so
erweitern, dass er Tasks tatsächlich über mehrere Kerne verteilt.
Erst dann wird die korrekte Sperren-Integration in Syscalls/IRQs
wirklich nötig — und muss dann dem `schedule_laeuft`-Muster folgen,
nicht dem naiven Lock/Unlock-Paar.

## Zuversicht

**Hoch** — kompiliert sauber mit `gcc` wie jede andere Datei dieses
Projekts: `smp.c`, `smp.h`, `smp_lock.h`, die SMP-Erweiterungen in
`apic.c`/`gdt.c`, die Einhängung in `kernel.c`, die
Ressourcenmonitor-Anzeige.

**Nicht verifizierbar in dieser Umgebung, höchstes Risiko im ganzen
Projekt** — `ap_trampoline.asm`: kein `nasm` in der
Entwicklungsumgebung verfügbar (siehe Datei-Kopfkommentar), deshalb
konnte dieser Realmode→Long-Mode-Übergang **nie assembliert, nie
gelinkt, nie ausgeführt** werden, nicht einmal in QEMU. Jede andere
Datei dieses Projekts wurde zumindest mit `gcc` compile-geprüft —
dieser eine 16-Bit-Assembler-Block nicht einmal das.

### Nachtrag: erster echter Build-Fehler gefunden und behoben

Beim ersten tatsächlichen `make`-Lauf bei Quadrat (mit echtem `nasm`)
zeigte sich sofort ein handfester Linker-Fehler: `relocation
truncated to fit`. Ursache: `ap_trampoline.asm` wurde wie jede andere
`.asm`-Datei direkt in den Hauptkernel gelinkt (bei
`0xFFFFFFFF80000000`) — aber 16-Bit-Realmode-Code kann Adressen in
dieser Größenordnung gar nicht kodieren.

**Fix:** Die Datei bekommt jetzt einen eigenen Mini-Link bei der
tatsächlichen Zieladresse (`0x8000`, eigenes Linker-Skript
`kernel/ap_trampoline.ld`), wird danach zu einem reinen Byte-Block
(`objcopy -O binary`) und über eine neue Wrapper-Datei
(`ap_trampoline_blob.asm`, `incbin`) in den Hauptkernel eingebettet.
Die Referenz auf `ap_long_mode_entry()` (vorher eine normale
Linker-Referenz, dasselbe Problem in Miniatur) wurde durch einen zur
Laufzeit gepatchten Zeiger ersetzt — genau dieselbe Technik, die
schon für `CR3` verwendet wurde. Die beiden Patch-Offsets
(`ap_patch_cr3`, `ap_patch_entry_addr`) werden automatisch per `nm`
aus dem Mini-Link ausgelesen (`kernel/ap_trampoline_offsets.h`,
generiert) — keine von Hand gepflegten Adresszahlen, die stillschweigend
veralten könnten.

**Wichtig: Das behebt den BUILD-Fehler, nicht automatisch jede
Unsicherheit.** Der eigentliche 16-Bit→64-Bit-Übergangscode selbst
(GDT-Laden, `jmp dword 0x08:...`, die Adressierungsart bei
`mov rax, [ap_patch_entry_addr]`) ist dadurch zum ersten Mal
tatsächlich assemblierbar und linkbar — aber ob er auf echter
Hardware/in QEMU tatsächlich korrekt ausführt, ist weiterhin nicht
bestätigt. Der nächste `make test-smp`-Lauf ist der eigentliche Test.

### Nachtrag 2: erster echter `test-smp`-Lauf — Totalabsturz, Checkpoints eingebaut

Der erste tatsächliche `make test-smp`-Lauf bei Quadrat zeigte: das
ganze System bootet in einer Endlosschleife komplett neu (fünfmal im
Log), jedes Mal bricht die serielle Ausgabe exakt nach
`[apic] Local APIC + I/O APIC aktiv... [OK] APIC aktiv` ab — **kein
einziges `[smp]`-Log erscheint, nicht mal "MADT meldet nur einen
Kern."**. In QEMU deutet ein kompletter, sofortiger VM-Neustart fast
immer auf einen **Triple Fault** hin — vermutlich ausgeloest von
einem geweckten Kern irgendwo im Realmode→Long-Mode-Uebergang.

**Zur Eingrenzung wurden serielle Ein-Zeichen-Checkpoints eingebaut**,
die bei jedem größeren Schritt ein Zeichen auf COM1 schreiben —
sichtbar in derselben seriellen Ausgabe wie alles andere:

| Zeichen | Bedeutung |
|---|---|
| `1` | Trampolin-Start, `cli` ausgefuehrt |
| `2` | Eigener Stack gesetzt |
| `3` | PAE aktiviert (CR4) |
| `4` | CR3 geladen |
| `5` | EFER.LME gesetzt (Long Mode angefordert) |
| `6` | Temporaere GDT geladen |
| `7` | CR0.PE+PG gesetzt, direkt vor dem Far Jump |
| `8` | **Far Jump erfolgreich** — erste Instruktion im 64-Bit-Modus |
| `9` | Datensegmente gesetzt, direkt vor dem Sprung nach C |
| `A` | Erste Zeile in `ap_long_mode_entry()` (C) erreicht |
| `B` | Eigene APIC-ID gefunden |
| `?` | Eigene APIC-ID NICHT in der Kernliste gefunden (sollte nie erscheinen) |
| `C` | Eigener Stack-Top bekannt, direkt vor dem Stack-Wechsel |
| `D` | Stack-Wechsel ueberstanden, Kern laeuft auf eigenem Stack |
| `E` | Eigene GDT/TSS geladen, direkt vor der ersten Kernel-Sperre |
| `[smp] Kern hat sich gemeldet.` | Schritt A vollstaendig erfolgreich |

**So lesen:** Das letzte erschienene Zeichen vor dem Neustart zeigt
genau, wo es hakt. Erscheint z.B. `1234567` aber nie `8`, liegt der
Fehler im Far Jump selbst (GDT-Eintrag `ap_gdt_tabelle`, Selektor
`0x08`, oder die berechnete `ap_gdt_ptr`-Basisadresse). Erscheint gar
nichts (nicht mal `1`), hat schon INIT-SIPI-SIPI selbst nicht
funktioniert, oder das Trampolin liegt nicht dort, wo es sollte
(`AP_TRAMPOLINE_ZIEL_PHYS`-Uebereinstimmung pruefen). Noch nicht
erneut getestet — das ist der Stand fuer den naechsten Anlauf.

### Nachtrag 3: `123456` erscheint, `7` nie — CR3-Hexdump eingebaut

Zweiter echter Testlauf: die Ausgabe zeigt `123456`, danach sofort
Neustart. Checkpoint 6 (GDT geladen) erscheint, Checkpoint 7 (direkt
NACH `mov cr0, eax`, das Paging aktiviert) nie — der Absturz sitzt
exakt in der Aktivierung von Paging selbst oder im allerersten
Befehlsabruf danach.

**Führende Vermutung:** `AP_PATCH_CR3_OFFSET` (automatisch per `nm`
aus `kernel/ap_trampoline_offsets.h` erzeugt, siehe Nachtrag 1) ist
falsch — dann würde CR3 mit einem Müllwert (z.B. 0) geladen. Das
reine Registerschreiben (`mov cr3, eax`, Checkpoint 4 erscheint ja!)
fällt dabei nicht auf, aber sobald Paging aktiv wird, versucht die
CPU sofort, über diesen (falschen) Wert Seitentabellen
nachzuschlagen — Fehlschlag dort bedeutet: nicht mal der nächste
Befehlsabruf gelingt mehr, und ohne gültigen Page-Fault-Handler
(die alte Realmode-IVT ist zu diesem Zeitpunkt noch aktiv) folgt
sofort ein Triple Fault.

**Eingebaut:** ein Hexdump des tatsächlich geladenen CR3-Werts (8
Hex-Ziffern über COM1), direkt VOR dem eigentlichen `mov cr3, eax` —
sitzt jetzt zwischen Checkpoint 3 und 4 in der seriellen Ausgabe.
Zeigt der nächste Testlauf dort `00000000` oder sonst etwas, das
nicht zur `PML4 @ 0x...`-Adresse aus dem UEFI-Bootloader-Log passt,
ist die Offset-Berechnung im Makefile (`nm`-Auswertung) bestätigt der
Übeltäter — dann als nächstes den Inhalt von
`kernel/ap_trampoline_offsets.h` nach einem lokalen Build direkt
mitschicken, um die tatsächlich erzeugten Offset-Werte zu sehen.

### Nachtrag 4: CR3-Hexdump zeigt `00000000` — aber die Offsets stimmen

Dritter Testlauf: `12300000000456` — der CR3-Hexdump zeigt
**`00000000`**, bestätigt den Verdacht aus Nachtrag 3. ABER: der
Vergleich von `kernel/ap_trampoline_offsets.h`
(`AP_PATCH_CR3_OFFSET = (0x80b8 - 0x8000)`) mit `nm
build/ap_trampoline_mini.elf` (`ap_patch_cr3` tatsächlich bei
`0x80b8`) zeigt — **die Offset-Berechnung ist korrekt.** Kein Bug in
der `nm`-Auswertung, entgegen der ursprünglichen Vermutung.

Das Problem sitzt also NICHT in der Offset-Berechnung selbst, sondern
irgendwo zwischen dem Schreiben des Patches (BSP, in `smp_init()`)
und dem Lesen (AP, in `ap_trampoline.asm`) — trotz augenscheinlich
korrekter Adress-Arithmetik auf beiden Seiten.

**Eingebaut:** eine sofortige Rücklese-Prüfung direkt in `smp.c`,
NOCH auf dem BSP, unmittelbar nach dem CR3-Patch-Schreibvorgang
(`smp_debug_hex32()` + `serial_debug_print()`). Gibt aus:
`[smp] Trampolin kopiert (XX Byte), CR3 gepatcht: geschrieben=XXXXXXXX
zurueckgelesen=XXXXXXXX`.

**Was die nächste Ausgabe zeigen wird:**
- Steht dort schon `zurueckgelesen=00000000` (obwohl `geschrieben=`
  die echte PML4-Adresse zeigt) — dann schlägt schon der SCHREIB-
  vorgang auf dem BSP fehl, obwohl kein Absturz passiert (z.B. weil
  `ziel + AP_PATCH_CR3_OFFSET` doch nicht dorthin zeigt, wo gedacht —
  dann als nächstes prüfen, ob `blob_groesse` (auch mit ausgegeben)
  plausibel ist, und ob `ap_trampoline_start`/`ap_trampoline_end` aus
  `ap_trampoline_blob.asm` wirklich denselben Inhalt wie
  `build/ap_trampoline.bin` haben — z.B. per `objdump -s -j .rodata
  build/kernel.bin` grob gegenpruefen).
- Steht dort `zurueckgelesen=<echte PML4-Adresse>` (also korrekt!) —
  dann ist der Schreibvorgang auf dem BSP nachweislich in Ordnung,
  und das Problem liegt beim LESEN durch den geweckten Kern selbst
  (z.B. eine Cache-Kohärenz-Eigenheit, oder der AP liest tatsächlich
  von einer anderen effektiven Adresse als angenommen — dann müsste
  als nächstes die Segmentierung/Adressierung im 16-Bit-Teil von
  `ap_trampoline.asm` nochmal genau durchdacht werden, nicht mehr die
  Offset-Berechnung).

### Nachtrag 5: Root Cause gefunden — DS=CS war der Bug, nicht die Offsets

Vierter Testlauf bestätigte: `geschrieben=1E0CB000
zurueckgelesen=1E0CB000` auf dem BSP — der Schreibvorgang ist zu 100%
korrekt. Der Fehler saß beim LESEN durch den geweckten Kern, wie in
Nachtrag 4 als zweite Möglichkeit vorhergesagt.

**Root Cause:** `ap_trampoline.asm` setzte `DS = CS` (Kommentar:
"damit alle [label]-Referenzen einfache, kleine, positionsunabhängige
Offsets bleiben"). Das war korrekt für eine FRÜHERE Version dieser
Datei, die NIE ohne eigenen Link assembliert wurde — dort wären
Labels tatsächlich kleine Datei-relative Offsets ab 0 gewesen. Seit
dem Mini-Link-Umbau (Nachtrag 1) sind alle Labels aber ABSOLUTE
Adressen (`nm` zeigt `ap_patch_cr3 @ 0x80b8`, nicht `0x00b8`) — mit
`DS=CS=0x800` (Segmentbasis `0x8000`) addierte die CPU diese Basis
zu einer bereits absoluten Adresse ein ZWEITES Mal: effektive Adresse
`0x8000+0x80b8=0x101b8` statt der beabsichtigten `0x80b8`. Genau
dieselbe doppelte Verschiebung betraf auch den Stack-Pointer
(`SS=CS` + `ap_boot_stack_top`, ebenfalls ein absolutes Label).

**Warum `1`–`6` trotzdem erschienen:** Keine dieser Zwischenschritte
(CR4/EFER/GDT-Laden) griff auf `[label]`-Speicheradressen zu — nur
der eine Lesezugriff `mov eax, [ap_patch_cr3]` war betroffen. Der
`ap_gdt_ptr`-Wert selbst war nie falsch, weil er über eine
Label-DIFFERENZ (`ap_gdt_tabelle - ap_trampoline_start`) plus eine
explizite Konstante berechnet wird — komplett unabhängig von
Segmentregistern.

**Fix:** `DS`/`SS` werden jetzt auf `0` gesetzt statt auf `CS` — die
Labels sind ja bereits vollständige physische Adressen, brauchen also
keine zusätzliche Segmentbasis mehr. Noch nicht erneut getestet — das
ist der Stand für den nächsten Anlauf. Die CR3-Hexdump- und
Rücklese-Diagnosen (Nachtrag 3/4) bleiben vorerst im Code, um den Fix
zu bestätigen.

## Nächste Schritte bei einer Test-/Debug-Sitzung

1. Zuerst mit `make test-smp` (siehe Makefile) in echtem QEMU mit
   `-smp 2` oder `-smp 4` prüfen, ob überhaupt ein zweiter Kern sich
   meldet (`serial_debug_print("[smp] Kern hat sich gemeldet.")`
   auf der seriellen Konsole) — das bestätigt gleichzeitig MADT-
   Parsing, INIT-SIPI-SIPI-Versand UND den kompletten
   Trampolin-Code auf einen Schlag.
2. Falls kein AP sich meldet: zuerst `AP_TRAMPOLINE_ZIEL_PHYS`
   (0x8000, muss in `ap_trampoline.asm` UND `smp.c` übereinstimmen)
   und die tatsächliche `nasm`-Assemblierung des Trampolins prüfen
   (Bytes im Speicher an 0x8000 nach dem Kopieren inspizieren).
3. Falls ein AP sich meldet, aber sofort abstürzt: den
   Long-Mode-Übergang im Trampolin verdächtigen (GDT-Ladung, CR3-
   Patch-Offset).
4. Erst wenn Schritt A zuverlässig läuft: Schritt B (Scheduler-
   Integration) angehen — mit der Sperren-Einbindung nach dem
   `schedule_laeuft`-Muster, nicht vorher.

---

## Schritt B — Scheduler-Integration (umgesetzt)

Tasks werden jetzt tatsächlich auf mehrere Kerne verteilt: jeder
zusätzliche Kern bekommt eine eigene Idle-Task, einen eigenen
Local-APIC-Timer, eigene Interrupts — und nimmt am ganz normalen
Rundlauf-Scheduler teil, nicht nur an einem Heartbeat-Nachweis.

### Die wichtigsten Entscheidungen

**Getrennter Interrupt-Vektor für den Verdrängungs-Timer (81, nicht
der PIT-Weg).** Der bestehende `tick_count` in `timer.c` ist die
Grundlage für JEDEN Timeout im gesamten Projekt (TCP, DNS, DHCP,
ICMP, USB-Polling). Hätte der Verdrängungs-Timer zusätzlicher Kerne
denselben `timer_irq_handler()` aufgerufen, hätte JEDER Kern diesen
Zähler unabhängig und nicht-atomar erhöht — die Systemuhr wäre
unbrauchbar geworden, nicht nur für SMP, sondern für alles. Der neue
Vektor ruft ausschließlich `task_schedule()` auf, rührt `tick_count`
nie an.

**Kein Kalibrieren des Local-APIC-Timers.** Der Anfangszählerwert
(`APIC_TIMER_ANFANGSZAEHLER` in `apic.c`) ist großzügig fest gewählt,
nicht gegen den PIT kalibriert — das Intervall ist deshalb nur
ungefähr. Für den einzigen Zweck (gelegentlich prüfen, ob
umgeschaltet werden soll) reicht das.

**Pro Kern eine eigene Idle-Task statt einer geteilten.** `current_task`
ist jetzt ein Array pro Kern (`current_task_pro_kern[]`, per Makro
transparent für den restlichen Code in `task.c`) — zwei Kerne dürfen
nie dieselbe "aktuell laufende Task" glauben. Jede Idle-Task trägt ein
neues `ist_idle`-Feld statt der alten festen `TASK_IDLE_ID` — der
Rundlauf überspringt jede so markierte Task, fällt aber nur auf die
EIGENE Idle-Task des jeweiligen Kerns zurück.

**Die allgemeine Kernel-Sperre ist jetzt REKURSIV** (`smp_lock.h`,
umbenannt von einem einfachen Spinlock). Grund: `SYS_YIELD` hält die
Sperre schon (über den `syscall_handler()`-Wrapper), ruft aber intern
`task_yield()` auf, das wiederum `kfree()`-Zugriffe schützen muss —
ein nicht-wiedereintrittsfähiger Lock hätte sich hier selbst
blockiert. Jetzt: derselbe Kern darf beliebig verschachtelt sperren
(ein Zähler steigt), ein ANDERER Kern wartet weiterhin echt.

**"Weg 2" statt eines grundlegenden Umbaus** (mit Quadrat besprochen):
Die Sperre sitzt gezielt NUR an den tatsächlich Heap-anfassenden
Stellen (`task_ressourcen_freigeben()`, `task_create_kernel()`,
`task_create_user()`) — nicht als "der Kernel hält die Sperre
standardmäßig, gibt sie nur beim Yield ab"-Prinzip. Kleinerer
Eingriff, schützt aber genau die Stellen, an denen zwei Kerne
tatsächlich denselben Speicher anfassen könnten.

**Zusätzlich lock-geschützt:** der bestehende PIT/Tastatur/Maus-
IRQ-Dispatch in `idt.c` (vorher nur mein neuer AP-Vektor war
geschützt — echte Lücke, die sich beim genauen Hinsehen zeigte und
noch in derselben Sitzung geschlossen wurde).

### Bekannte, bewusst nicht geschlossene Lücke

`task_notbremse()` (der Not-Aus für eine hängende Hauptschleife,
siehe `timer.c`) schaltet direkt zurück auf Task 0, ohne die
allgemeine Sperre gesondert zu behandeln. Das ist ein bereits vor
dieser Sitzung bestehender, seltener Nofall-Pfad (nicht Teil des
normalen Betriebs) und bleibt bewusst unangetastet — ein Eingriff
hier hätte das Risiko erhöht, ohne einen in der Praxis relevanten
Fall abzudecken.

### Konsistenz-Nachbesserung: preemption_on gilt jetzt auch für APs

Der neue AP-Verdrängungs-Vektor rief `task_schedule()` anfangs
IMMER auf, unabhängig von `preemption_on` (das auf dem BSP bewusst
standardmäßig AUS ist — siehe `timer.c`-Kommentar zur Stack-Sicherheit
bei erzwungener Verdrängung). Das war eine Inkonsistenz: zusätzliche
Kerne hätten strenger/anders verdrängt als der BSP, obwohl dieselbe
zugrunde liegende Mechanik (`context_switch()` aus einem Interrupt
heraus) betroffen ist. Jetzt fragt der AP-Vektor ebenfalls
`timer_get_preemption()` ab. Das kostet nichts an Funktionalität:
bereite Tasks werden trotzdem verteilt, weil jede Idle-Task über
`idle_task_entry()` ohnehin regelmäßig `task_yield()` aufruft — das
läuft unabhängig von `preemption_on`. Nur das erzwungene Unterbrechen
einer bereits laufenden, nicht von sich aus abgebenden Task bleibt
opt-in, auf jedem Kern gleich.

### Kleine bekannte Ineffizienz: verwaister Stack der ersten AP-Idle-Task

`task_ap_idle_erstellen()` legt für jede Idle-Task einen frisch
allozierten Kernel-Stack an (wie jede normale Task). Beim ALLERERSTEN
`task_schedule()`-Aufruf auf diesem Kern wird aber — genau wie bei
Task 0 (`kernel_main`) beim allerersten Umschalten überhaupt — der
gerade AKTIVE Stack (der ursprüngliche AP-Boot-Stack aus
`ap_kern_hauptschleife()`) in `tasks[idle_id].rsp` gespeichert, nicht
der eigens vorbereitete. Der frisch angelegte Stack wird dadurch nie
benutzt und nie freigegeben — ein einmaliger, sehr kleiner Verlust
(8 KB) pro zusätzlichem Kern beim Hochfahren, kein wiederkehrendes
Leck. Funktional kein Problem (folgt demselben, bereits bewährten
Muster wie Task 0), nur nicht ganz sparsam.

### Zuversicht (Schritt B)

Kompiliert sauber wie alles andere. Der Local-APIC-Timer-Teil
(`apic_timer_lokal_starten()`) ist wie das restliche SMP-Fundament
NIE auf echter Hardware oder in QEMU gelaufen (siehe `ap_trampoline.asm`-
Einschränkung oben — ohne funktionierenden Kern-Start kommt der
Timer-Code nie zur Ausführung). Die Logik selbst (rekursive Sperre,
Pro-Kern-Idle-Tasks, getrennter Vektor) folgt etabliertem Wissen über
Spinlocks/APIC-Timer, ist aber wie der Rest von Schritt A
unverifiziert.

---

## "Mittleres SMP" — echte Kern-Zuweisung für Hintergrundaufgaben

Nach Schritt A+B (Minimal-SMP) zeigte sich beim Nachdenken über den
tatsächlichen Nutzen: Präemption ist entgegen einem veralteten
Kommentar in `timer.c` tatsächlich seit jeher standardmäßig AN
(`kernel.c`, `timer_set_preemption(1)` vor `sti()`) — der
AP-Verdrängungs-Vektor prüft also längst periodisch nach Arbeit.
Der eigentliche Grund, warum zusätzliche Kerne trotzdem nie etwas zu
tun hatten: Dieses Projekt ist ein interaktiver Desktop ohne
rechenintensive Hintergrundaufgaben — es gab schlicht nie etwas zu
verteilen.

**Echter, konkreter Fall gefunden:** ScanDisk und Defragmentierung
liefen bisher komplett synchron im BSP-Klick-Handler und froren dabei
den gesamten Desktop ein.

**Umgesetzt:**
- Neues Feld `struct task.ohne_bsp` (`task.h`) — eine so markierte
  Task wird vom BSP beim Auswählen übersprungen (`task_schedule()`,
  `task.c`), läuft also garantiert auf einem zusätzlichen Kern.
  Fällt auf normales BSP-Verhalten zurück, wenn gar kein
  zusätzlicher Kern existiert (sonst liefe die Task nie).
- ScanDisk (`scandisk_hintergrund_entry()`) und Defragmentierung
  (`defrag_hintergrund_entry()`) laufen jetzt als eigene, so
  markierte Tasks statt synchron im Klick-Handler.
- **Wichtiger Sicherheitsaspekt dabei gefunden und behoben:** Beide
  Funktionen greifen direkt auf VFS/FAT32 zu (und Defrag zusätzlich
  auf den Fenstermanager, für den Ergebnis-Dialog) — das ist NICHT
  automatisch durch die allgemeine Kernel-Sperre geschützt, weil der
  Desktop (Task 0) dieselben Funktionen auch DIREKT aufruft, nicht
  nur über Syscalls. Beide Hintergrund-Tasks halten deshalb
  `kernel_lock()` für ihre GESAMTE Laufzeit.
- **Bewusste Einschränkung (Weg 1 von zwei besprochenen Optionen):**
  Da Maus/Tastatur-IRQs über denselben gesperrten Pfad laufen
  (`idt.c`), können sie während des Laufs spürbar hakeln — ein
  wirklich durchgehend flüssiger Desktop bräuchte periodisches
  Loslassen der Sperre innerhalb von `scandisk.c`/`defrag.c` selbst
  (Weg 2, nicht umgesetzt). Trotzdem ein echter Fortschritt: das
  System bleibt korrekt, alles was NICHT über den gesperrten Pfad
  läuft (z.B. das eigene Hauptschleifen-Polling des Kernels) läuft
  auf dem BSP normal weiter, und es friert nicht mehr alles
  komplett ein wie vorher.

**Für später (echtes/volles SMP):** eine allgemeine Platzierungs-
strategie für beliebige neue Tasks (nicht nur die zwei fest
verdrahteten Fälle hier), und/oder Weg 2 oben für einen wirklich
durchgehend reaktionsschnellen Desktop auch während länger
laufender Hintergrundaufgaben.

### Nachtrag: von fest verdrahtet zu dynamisch

Die erste Fassung markierte ScanDisk/Defrag einfach fest mit einem
"ohne_bsp"-Flag — jede zukünftige Hintergrundaufgabe hätte densel­ben
Mechanismus von Hand nachbauen müssen. Jetzt ersetzt:

- `struct task.bevorzugter_kern` (task.h) statt `ohne_bsp` — eine
  Task läuft nur auf GENAU diesem Kern, nicht mehr pauschal
  "irgendein Kern außer dem BSP".
- `task_hintergrund_erstellen()` (task.c) — EINE allgemeine,
  wiederverwendbare Funktion. Ermittelt bei jedem Aufruf live, welcher
  Kern gerade am wenigsten zu tun hat (`wenigsten_ausgelasteten_kern_ermitteln()`,
  über das schon vorhandene `ist_idle`-Signal jeder Kern-eigenen
  aktuellen Task — bewusst keine feine Auslastungs-Prozentzahl, die
  lebt in programme.c/resmon, task.c soll nicht von UI-Code abhängen).
  Zusätzliche Kerne werden dabei bevorzugt vor dem BSP geprüft, aber
  wenn ausnahmsweise alle anderen gerade beschäftigt sind UND der BSP
  frei ist, ist auch der BSP eine gültige, bewusst getroffene Wahl —
  keine absolute Regel mehr.
- ScanDisk/Defrag rufen jetzt nur noch diese eine Funktion auf,
  genau wie jede künftige Hintergrundaufgabe auch — kein Wissen über
  den Mechanismus dahinter nötig.

**Bewusste Grenze dieser Stufe:** Die Wahl ist eine Momentaufnahme
beim Erstellen, keine laufende Lastverfolgung — ändert sich die Last
kurz danach, bleibt die Task trotzdem bei ihrer einmal getroffenen
Kern-Wahl (kein Nachjustieren/Migrieren einer bereits laufenden
Task). Echte, laufende Lastverteilung wäre der nächste Schritt
Richtung "voll".

### Nachtrag 2: keine halbe Sache — gilt jetzt für ALLE Tasks

Kurz darauf der berechtigte Einwand: Nur ScanDisk/Defrag über eine
eigene Funktion (`task_hintergrund_erstellen()`) zu bedienen heißt,
dass jedes künftige rechenintensive Programm den Mechanismus von
Hand nachbauen müsste — sonst passiert von selbst nichts.

**Fix:** `task_hintergrund_erstellen()` entfernt, die Logik direkt in
`task_create_kernel()` selbst verschoben. Jede neue Task — auch jedes
ganz normale, über `elf.c` gestartete Programm (Notepad, Paint, …) —
bekommt jetzt automatisch den gerade freiesten Kern zugewiesen, ohne
dass der Aufrufer davon wissen muss. ScanDisk/Defrag rufen jetzt
schlicht `task_create_kernel()` auf wie jedes andere Programm auch.

Für Idle-Tasks (`task_ap_idle_erstellen()`) bewusst KEIN Sonderfall
nötig: `task_schedule()` überspringt jede als `ist_idle` markierte
Task schon VOR der `bevorzugter_kern`-Prüfung — eine dort trotzdem
gesetzte Kern-Präferenz ist folgenlos, weil dieser Code-Pfad für
Idle-Tasks nie erreicht wird.

---

## Echter Bug gefunden und behoben: Verdraengung aus dem Interrupt heraus

**Gemeldetes Symptom:** Beim Starten von ScanDisk (2 simulierte Kerne)
blieb der BSP bei normaler Auslastung, der Zusatzkern zeigte aber
durchgehend 0% — obwohl ScanDisk dort hätte laufen sollen.

**Ursache, nach vollständiger Verfolgung des Ablaufs gefunden:**
`context_switch()` (`context_switch.asm`) ist ein einfacher,
kooperativer Wechsel (push/pop Register + `ret`) — sicher, wenn er
aus normalem C-Code aufgerufen wird, **nicht sicher**, wenn er
DIREKT aus einem Interrupt-Handler heraus einen echten Wechsel
auslöst.

Der AP-Verdrängungs-Vektor (`isr81`/`idt.c`) tat genau das: rief
`task_schedule()` direkt im Interrupt-Handler auf. Für die HINFAHRT
(Wechsel zu einer frischen Task) war das durch `task_entry_trampolin()`
sauber gelöst (löst die gehaltene Sperre stellvertretend). Für die
RÜCKFAHRT (Monate äh Ticks später, wenn die Task fertig ist und der
Kontext genau hierher zurückspringt) war das aber NICHT bedacht: Der
`kernel_unlock()` im Interrupt-Handler lief dann ein ZWEITES Mal,
obwohl das Trampolin die Sperre schon längst korrekt gelöst hatte —
verfälscht die Tiefenzählung in `smp_lock.h` dauerhaft.

**Warum das erst jetzt auffiel:** Das war der allererste Fall, in dem
ein Zusatzkern tatsächlich eine ECHTE Task übernommen hat (durch
"mittleres SMP" — vorher fand `task_schedule()` auf einem Zusatzkern
nie etwas zu tun, der Pfad wurde nie wirklich durchlaufen).

**Der Fix:** Verdrängung aus dem Interrupt-Kontext komplett entfernt,
sowohl beim AP-Vektor (`idt.c`) als auch beim BSP-PIT-Pfad
(`timer.c`, dieselbe Gefahr galt dort genauso, seit "mittleres SMP"
auch dem BSP Tasks zuweisen kann). Beide Interrupt-Handler wecken den
jeweiligen Kern jetzt nur noch auf — das eigentliche, SICHERE
Umschalten passiert danach kooperativ:
- BSP: `kernel.c`s Hauptschleife ruft ohnehin bei jedem Durchlauf
  `task_yield()` auf — unverändert, kein Verlust an
  Reaktionsfähigkeit.
- AP: `ap_kern_hauptschleife()` (`smp.c`) ruft jetzt nach jedem
  Aufwachen aus `hlt` `task_yield()` auf — genau das Muster, das der
  BSP über `idle_task_entry()` schon immer nutzt.

`timer_set_preemption()`/"preempt on|off" bleiben als Schalter
bestehen, wirken sich aber nicht mehr auf einen echten Kontextwechsel
aus — beide Interrupt-Pfade lösen keinen mehr aus. Kooperatives
Umschalten (das eigentlich Tragende hier) läuft unabhängig davon
immer.

**Noch zu bestätigen:** Ob damit auch die gemeldete 0%-Anzeige
tatsächlich verschwindet — die Herleitung passt (korrekte
Sperren-/Zustandsbuchhaltung ist Voraussetzung für korrekte
Ticks-Buchhaltung), aber ungetestet bis zum nächsten `make test-smp`.

## Kritischer Fund — Selbst-Deadlock in kernel_lock()/kernel_unlock() (smp_lock.h)

Nach einem kompletten Einfrieren auf echter Laptop-Hardware direkt
nach dem Boot (Uhr blieb stehen, kein Neuzeichnen mehr, mehrere
Minuten gewartet) gefunden: **`kernel_lock()` und `kernel_unlock()`
ließen Interrupts während ihrer nicht-atomaren Übergangsphase
zugelassen** — ein waschechter Selbst-Deadlock, der **keinen zweiten
Kern braucht**:

- `kernel_lock()`: zwischen "Flag per `test_and_set` gewonnen" und
  "als Besitzer eingetragen" (`g_kernel_lock_besitzer = mein_kern`)
  klafft eine Lücke. Feuert in genau dieser Lücke ein Interrupt AUF
  DEMSELBEN KERN, dessen Handler seinerseits `kernel_lock()`
  aufruft, sieht der sich noch nicht als Besitzer (der Eintrag fehlt
  ja noch), findet das Flag aber schon belegt (von sich selbst!) und
  wartet in der Spin-Schleife auf dessen Freigabe — die nie kommt,
  weil der unterbrochene äußere Aufruf erst nach Rückkehr aus dem
  Interrupt weiterläuft.
- `kernel_unlock()`: spiegelbildlich dieselbe Lücke zwischen
  "Tiefenzähler auf 0" und "als frei eintragen" — ein Interrupt dort
  kann die Sperre vorzeitig freigeben (an einen dritten Kern), worauf
  der ursprüngliche Aufruf sie beim Zurückkehren ein zweites Mal
  freigibt. Zwei Kerne glauben dann beide, sie zu besitzen.
- Zusätzlich: selbst der schnelle Rekursionspfad (`tiefe++` bei
  bereits eigenem Besitz) ist kein Ein-Schritt-Vorgang und konnte bei
  einem Interrupt mittendrin eine Erhöhung verlieren.

**Warum das nie in QEMU auffiel, aber auf echter Hardware sofort:**
die Lücke ist nur ein paar Prozessortakte breit — auf echter Hardware
mit ihrem viel unregelmäßigeren Interrupt-Timing (echter Timer-Jitter,
ein echtes Touchpad mit eigenen Interrupts) ungleich wahrscheinlicher
zu treffen als im ruhigeren, vorhersagbareren QEMU-Testbetrieb.

**Fix:** Interrupts (`cli`/`popfq`-Wiederherstellung) für die Dauer
der jeweiligen kritischen Phase sperren, in allen drei betroffenen
Stellen (`kernel_lock()`-Vollpfad, `kernel_lock()`-Rekursionspfad,
`kernel_unlock()`).

**Verifiziert** (kein reales `cli` im Userspace ausführbar, siehe
unten) mit einem nativen Test, der die Sperrenlogik 1:1 in Userspace
nachbaut und `cli`/`sti` durch `sigprocmask()` ersetzt (funktional
dasselbe Prinzip: Interrupt-Zustellung fürs eigene "Kern"/Thread
zeitweise unterdrücken) — ein Signal-Handler simuliert dabei den
Interrupt und ruft reentrant `kernel_lock()`/`kernel_unlock()` auf,
mit einer künstlich verlängerten Lücke (300ms `nanosleep()` statt
weniger Takte), damit der Treffer garantiert statt zufällig ist:
- **Alte Fassung:** hängt zuverlässig (mit `timeout` abgebrochen).
- **Reparierte Fassung:** kein Hänger — das Signal wird korrekt erst
  NACH der kritischen Phase zugestellt.

Die tatsächliche `cli`/`popfq`-Assembly selbst wurde separat per
`gcc -S` auf korrekte Paarung geprüft (lässt sich mangels Ring-0 nicht
direkt in dieser Umgebung ausführen — `cli` ist eine privilegierte
Instruktion, ein Ausführungsversuch im Userspace erzeugt sofort einen
Schutzfehler, was selbst schon bestätigt, dass die Instruktion
syntaktisch korrekt erzeugt wurde).

**Ehrlich offen:** Der komplette `smp.o`-Baustein selbst ließ sich in
dieser Sandbox nicht bauen (fehlender generierter Header aus dem
Trampolin-Assembler, der nur über das volle `make` entsteht) — die
Reparatur ist also nur isoliert (Logik + Assembly-Syntax), nicht im
vollständigen Kernel-Kontext getestet. Bitte nach dem nächsten
Boot-Test auf dem Laptop bestätigen, dass das Einfrieren wirklich
verschwunden ist.


## Nachtrag (25.09.): Neuer Freeze-Report ("Boot bis Desktop, ein Neuzeichnen, dann Stillstand") — zwei weitere echte Bugs gefunden

Gemeldetes Symptom auf dem Laptop: bootet erfolgreich bis zum Desktop,
zeichnet sich einmal neu, dann komplettes Einfrieren. Das ist WEITER
als der oben dokumentierte Freeze (der hing schon vor jedem Redraw),
also entweder derselbe Bug an leicht anderer Stelle oder ein neuer.

Diesmal konnte der SMP-Code erstmals ÜBERHAUPT unter echten mehreren
virtuellen CPUs getestet werden (`qemu-system-x86_64 -smp 4`, vorher
immer nur Einzelkern in QEMU) — bisher unmöglich, weil `smp.o` in der
Sandbox laut obigem Absatz nicht baubar war; jetzt mit vollem `make`
kein Problem mehr. Kein Absturz in 60s Boot+Leerlauf am Ersteinrichtungs-
Dialog mit 4 Kernen — aber QEMUs Standard-TCG ist nicht echt parallel
(zeitscheiben-basiert), reale Daten-Wettlaufsituationen zwischen
Kernen zeigen sich darin nur eingeschränkt. Kein Ersatz für den
Hardware-Test, aber immerhin ein erster Rauchtest, den es vorher nie
gab.

**Bug 1 (kernel/smp.c) — der 1-Sekunden-Timeout beim AP-Start war
kaputt.** `while (!g_kerne[index].lebt && timer_get_ticks() - start < 100) { }`
verlässt sich auf `timer_get_ticks()` (interrupt-getriebener Zähler,
siehe timer.c) — aber an dieser Stelle in `smp_init()` sind Interrupts
auf dem BSP noch AUS (das globale `sti()` in kernel.c passiert bewusst
viel später). Der Zähler tickt hier also NIE, die Bedingung
`timer_get_ticks() - start < 100` ist IMMER wahr. Meldet sich ein Kern
NICHT (echte Hardware-Timing-Eigenart bei INIT-SIPI-SIPI, die QEMUs
virtuelle APs offenbar nie zeigen — deshalb nie aufgefallen), spinnt
diese Schleife seither ENDLOS statt nach 1s aufzugeben — kompletter,
für den Nutzer unerklärlicher Boot-Stillstand, ganz ohne Fehlermeldung.
**Fix:** derselbe interrupt-unabhängige PIT-Kanal-2-Busy-Wait wie schon
für die SIPI-Verzögerungen selbst (`timer_busy_delay_ms()`), in 1ms-
Häppchen mit Zwischenprüfung von `lebt`, statt eine volle Sekunde blind
zu warten.

**Bug 2 (kernel/kernel.c) — `smp_scheduling_aktivieren()` lief viel zu
früh.** Bisher direkt nach `smp_init()`, lange BEVOR der BSP selbst
sein eigenes `sti()` ausführt. Ab dem Aufruf aktivieren betroffene APs
aber SOFORT ihren eigenen Verdrängungs-Timer + eigenes `sti()` und
fangen an, ECHT PARALLEL zum BSP zu planen (`task_yield()` in
`ap_kern_hauptschleife()`) — während der BSP zwischen diesem Aufruf und
seinem eigenen `sti()` noch ein gutes Stück sequenziellen, NICHT über
`kernel_lock()` abgesicherten Boot-Code durchläuft (VFS-Mount, Treiber
laden, Netzwerkkonfiguration, Ersteinrichtung/Login-Fenster anlegen...).
Ein bisher unentdecktes Zeitfenster für genau die Art von Race, die auf
echter Mehrkern-Hardware erstmals auftreten kann, aber in einer bisher
immer nur einkernigen QEMU-Testumgebung nie sichtbar wurde. **Fix:**
`smp_scheduling_aktivieren()` jetzt erst unmittelbar vor dem eigenen
`sti()` des BSP aufgerufen — schliesst das Zeitfenster praktisch
vollständig, statt es über einen guten Teil des Boot-Vorgangs offen zu
lassen. Rein zeitliche Verschiebung, keine Funktionsänderung sonst.

**Ehrlich offen:** Beide Fixes sind logisch klar begründete, reale
Bugs (nicht nur Vermutungen — der kaputte Timeout lässt sich direkt am
Code ablesen: `timer_get_ticks()` kann vor dem globalen `sti()`
unmöglich hochzählen). Ob einer von beiden GENAU den gemeldeten Freeze
("ein Redraw, dann Stillstand") erklärt, lässt sich ohne Hardware-Test
nicht mit Sicherheit sagen — Bug 1 würde eher den Boot schon VOR dem
Desktop anhalten (nur falls ein Kern nicht rechtzeitig antwortet), Bug
2 passt zeitlich besser (Race-Fenster liegt genau zwischen SMP-Start
und Desktop). Falls der Laptop nach diesem Fix immer noch an
derselben Stelle einfriert, bitte mitteilen: wie viele Kerne hat die
CPU (inkl. Hyperthreading), und tritt es auch mit "preempt off" in der
Eingabeaufforderung auf (das würde SMP als Ursache ausschliessen und
wieder auf den ORIGINAL-Freeze weiter oben zurücklenken)?

## Bug 3 (kernel/entry.asm) — Stack überschrieb .bss, zum zweiten Mal (2026-09-26)

Beim Bughunt zu einem in der Cloud-Sandbox reproduzierbaren stillen
VM-Reset beim SMP-Kernstart (nicht auf echter Hardware — dort wachen
die Kerne offenbar schnell genug auf) stellte sich heraus: dieselbe
Bugklasse, die weiter oben in diesem Dokument schon einmal auftrat
("Stack überschreibt beim Hinunterwachsen die .bss"), ist ein zweites
Mal passiert. Der Stack-Anfang stand fest auf `0xFFFFFFFF80200000`
(2 MB hinter Kernelbeginn) — das war ausreichend, als dieser Wert
gesetzt wurde, aber der Kernel ist seitdem (u.a. durch mbedtls/TLS,
Sound-Subsystem) auf über 4 MB (`_kernel_end` ≈ 0x429000) gewachsen.
Konkret betroffen: `apic.c`'s `lokale_apic_anzahl`, nur ~6.8 KB unter
dem alten Stack-Anfang gelegen, wurde von einem tiefen Aufruf (der
mbedtls-Entropie-Ersatzroutine kurz vor `apic_init()`) mit Stack-Müll
überschrieben — `apic_lokale_kerne()` lieferte dadurch einen auf
`APIC_MAX_KERNE` (16) gekappten Zufallswert statt der echten
Kernanzahl, `smp_init()` versuchte in der Folge, bis zu 16 nie
existierende "Kerne" per INIT-SIPI-SIPI zu wecken — was in QEMUs
verschachtelter Virtualisierung irgendwann einen stillen VM-Reset
auslöste. Diagnose-Prints (inzwischen wieder entfernt) bestätigten den
Ausgangswert von `lokale_apic_anzahl` bereits als Müll VOR jeder
MADT-Verarbeitung.

**Fix, diesmal systemisch statt ein dritter Magic-Wert:** `entry.asm`
liest jetzt `boot_info->kernel_size` (vom Bootloader ohnehin schon auf
ein Vielfaches von 2 MB aufgerundet UND exakt in dieser Größe
gemappt/allokiert, siehe `boot/bootx64.c`) und setzt RSP auf
`KERNEL_VIRT_BASE + kernel_size` — den tatsächlichen oberen Rand des
bereits gemappten Bereichs. Wächst der Kernel künftig weiter, wächst
dieser Wert automatisch mit; kein erneuter fester Wert mehr nötig.
QEMU-Test: `-smp 2` meldet den zweiten Kern jetzt korrekt
("Kern hat sich gemeldet.", "SMP: 2 Kern(e) aktiv"), kein Reset mehr,
40s Dauertest ohne Absturz bis zum Startauswahl-Dialog. Ein separat
beobachteter APIC-EOI-Page-Fault-Absturz (vermutlich dieselbe Ursache,
eine andere nahe .bss-Variable betreffend) trat in denselben Testläufen
ebenfalls nicht mehr auf.

## Nachtrag 17.10.2026: Phase 0 des SMP-Plans (Messung)
Siehe SMP_PLAN.md. Neu: Sperren-Statistik in smp_lock.h (g_lock_stat), Messung der IRQ-Wartezeit/Timer-Abstaende in idt.c, Zaehler fuer Aufwachen/Taskwechsel je Kern, Anzeige im Ressourcenmonitor (Fenster dafuer 680 statt 530 hoch). Verhalten unveraendert.

## Nachtrag 18.10.2026: Phase 1 des SMP-Plans
Siehe SMP_PLAN.md (Abschnitt "Phase 1"). Ausnahmen mit Sperre bzw. alle Kerne anhalten, Kernwahl nach Zahl der gelegten Tasks, ScanDisk/Defrag mit Zwischenhalt und Erkennung fremder Schreibzugriffe, MADT Typ 9 + Meldung nicht genutzter Kerne. Dabei fand der Rechnertest einen Datenzerstoerungs-Fehler in defrag.c (behoben).

## Nachtrag 18.10.2026: Phase 2 des SMP-Plans
Siehe SMP_PLAN.md (Abschnitt "Phase 2"): rdtscp-Kernindex, IPI-Vektor 82 mit Aufwecken und TLB-Shootdown (eingehaengt in vmm.c), Blatt-Spinlocks fuer Heap und PMM, IPI-Deadlock-Vermeidung ueber smp_ipi_poll() in den Warteschleifen. Tickless Idle bewusst verschoben auf Phase 3.

## Nachtrag 18.10.2026: Phase 3 des SMP-Plans (teilweise)
Wait-Queue-API (task_warten_*/task_wecken), Scheduler setzt wartende Tasks bei Weckruf/Zeitlimit wieder bereit, SYS_SLEEP und SYS_EVT_WAIT schlafen statt zu pollen. Run-Queue je Kern/Work-Stealing und tickless Idle bewusst zurueckgestellt, siehe SMP_PLAN.md.

## Nachtrag 18.10.2026: Phase 4/5
Rechenfenster fuer die Bilddekodierung, Timer-IRQ ohne Kernel-Sperre, Ressourcenmonitor: Messwerte zuruecksetzen und "Schleife laengster Abschnitt". Absturz beim Seitenladen (Task vor der Fertigstellung freigegeben) behoben. Siehe SMP_PLAN.md und QEMU_TEST_SMP.md.

### Verdraengung von Benutzerprogrammen (16.11.2026)
Der Zeitgeber-Interrupt (BSP: IRQ 0, Zusatzkerne: lokaler Verdraengungs-Timer) ruft `task_benutzer_verdraengen(frame)`
(task.c): war der Kern in Ring 3, gibt der Thread per `task_yield()` ab. Das ist kein Wechsel mitten im Kerncode (die
Bedenken in timer.c/idt.c): der Thread haelt keine Kernel-Sperre, sein Rahmen liegt oben auf dem eigenen Kernstapel -
genau wie bei einem blockierenden Systemaufruf (Windows-Stub per #UD -> w_blockieren -> task_yield). Vorher hielt eine
Rechenschleife ohne Systemaufrufe ihren Kern fuer immer (Go: Stop-the-world wartete endlos). Gilt nur bei
`preemption_on` ("preempt off" schaltet es ab, die Notbremse ebenfalls).
