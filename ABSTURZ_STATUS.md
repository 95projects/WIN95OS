# Absturz-/Neustart-Untersuchung (viele Programme gleichzeitig)

Meldung: bei 5-10 gleichzeitig stark genutzten Programmen startet das System sauber neu.

Gefunden und behoben (per QEMU mit 12 Programmen gleichzeitig nachgestellt):
1. **Kernel-Seitenfehler in SYS_ALLOC** (kernel/pmm.c): Unter dem privaten Adressraum eines
   Programms fehlt die Identitaetsabbildung von 0x400000-0x5FFFFF. Gab pmm_alloc_page() dort
   eine Seite fuer eine Seitentabelle her, stuerzte der Kern beim Nullen ab. Bereich ist jetzt in
   pmm_init reserviert.
2. **System steht still bei grossen Reservierungen** (pmm.c/userspace.c): Die Suche nach freien
   Seiten war quadratisch, mit gehaltener Kernel-Sperre (Paint/Bildbetrachter holen je 92 MB).
   Jetzt werden volle 64er-Woerter uebersprungen; doppeltes Nullen entfernt.
3. **Haertung gegen stillen Neustart**: Double Fault laeuft jetzt auf eigenem Notfall-Stack
   (IST1, gdt.c/idt.c). Vorher fuehrte ein Kernel-Stackfehler zum Triple Fault = sauberer
   Reset ohne Meldung. Jetzt erscheint "EXCEPTION 08" mit RIP/RSP (Bildschirm + seriell).
   Kernel-Stacks der Tasks von 32 auf 64 KB.

Nicht bewiesen: dass 1-3 die Ursache auf echter Hardware sind. Wenn der Neustart weiter auftritt,
sollte jetzt stattdessen ein Fehlerbild mit EXCEPTION-Zeilen stehen bleiben -> bitte abfotografieren.

## Nachtrag (17.10.2026): Kernel-Task-Stack 64 -> 128 KB, Stack-Messung, Rechnung
Frage: Ist ein 64-KB-Stack fuer moderne Grossseiten zu knapp?
- **Seitengroesse kostet keinen Stack**: HTTP-Puffer, DOM, Bilder liegen auf dem Heap. Stack-Verbrauch haengt von der AUFRUFTIEFE ab. JavaScript laeuft auf einem eigenen 4-MB-Stack (`qg_aufruf`, Stack-Wechsel; Limit 4 MB - 96 KB). Die Hauptschleife hat mindestens 512 KB Reserve (bootx64.c, STACK-RESERVE).
- **Gemessen** (`gcc -fcallgraph-info=su -fstack-usage`, mit den echten Kernel-Flags, also OHNE `-O`: Frames sind groesser als bei optimiertem Code): tiefste statische Kette der Seiten-Task (`browser_seite_task_entry`) rund 12 KB, davon `http_anfrage` 1,8 KB, `tls_verbinden` 0,5 KB, mbedTLS-1.3-Schluesselableitung ca. 6 KB. Das ist eine UNTERE Schranke: Aufrufe ueber Funktionszeiger (Zertifikatspruefung RSA/ECDSA, Bignum) sieht der Aufrufgraph nicht. Eine fruehere Messung im Projekt (bootx64.c) nennt fuer einen TLS-Handshake "deutlich mehr als 20 KB".
- **Der Stackueberlauf, den wir gefunden haben, war keine Frage der Groesse, sondern Rekursion** (ARP-Wartezeit in der Empfangsschleife, siehe BROWSER_STATUS.md): Verschachtelung 22 x 3 KB = 66 KB.
- Jetzt: `TASK_KERNEL_STACK` 128 KB (Kosten: 64 KB mehr je Task aus dem Heap; Heap auf der Zielhardware 256 MB; TASK_MAX = 64 -> hoechstens 8 MB). Neue **Laufzeitmessung** (task.c): Stack mit Muster gefuellt, beim Freigeben wird der tiefste benutzte Punkt ermittelt; ein NEUER Hoechststand oder ein (fast) voller Stack steht in "Details >>" des Browsers ("Stack-Hoechststand Task, KB belegt von 128: <Name> <KB>", Anzeige-Text sagt noch "von 64", gemeint ist jetzt der Stack von 128 KB) und im seriellen Log. Ein Ueberlauf IN den Nachbarblock hinein bleibt unsichtbar; ein fast voller Stack wird gemeldet.
- Nicht gebaut (`gcc -fsyntax-only`), nicht auf Hardware getestet.

## Haenger-Bericht (24.10.2026): "System friert ein, Uhr steht" auf echter Hardware
Beobachtung (Foto, Browser, www.gmail.com): DNS-Timeout, Kartenneustart eth0 Nr. 2, Namensaufloesung danach wieder da; die alte Seite (example.com) steht noch, Statuszeile "Loading ...". Danach friert das System nach 5-10 s ganz ein (Maus und Uhr stehen, auch nach Minuten kein Weiterlaufen). example.com laedt. Das ist NICHT Skriptlaufzeit (die Seite wurde nie aufgebaut).
Gelesen/ausgeschlossen: Timer-IRQ0 zaehlt Ticks ohne Kernel-Sperre; Wartepunkte im Netz (netdev_poll_alle, tls) geben die Sperre ab, wenn sie in der Ladetask laufen. Die Ursache ist damit NICHT gefunden.
Neu: Haenger-Waechter (kernel/smp.c, haenger_waechter) im Leerlauf-Zweig jedes Zusatzkerns, ohne Sperre: steht der Herzschlag der Hauptschleife (smp_bsp_heartbeat_tick) 6 s still, schreibt EIN Kern einen roten Bericht oben links ins Bild (console_bericht_zeigen): letzte fertige Marke der Hauptschleife (die Schleife steckt im Abschnitt DANACH), Sperre naechste/dran/Besitzer/Tiefe, Halter-RIP (+ Bezugsadresse smp_bsp_heartbeat_tick zum Umrechnen), Haltezeit, Herzschlaege und Timer-IRQs je Kern, Ticks. Auch auf der seriellen Konsole ("[haenger] Bericht ausgegeben").
Test in QEMU (4 Kerne, Hauptschleife kuenstlich angehalten): Bericht erscheint nach 6 s. Grenzen: braucht mindestens 2 Kerne; erscheint nichts, sind entweder alle Kerne mit Interrupts aus blockiert oder nur ein Kern vorhanden - auch das ist eine Aussage.

### Erster echter Hänger-Bericht (24.10.2026, google.com/gmail/youtube geladen, DNS-Timeouts im Details)
Bericht: Hauptschleife nach Marke `energie_tick` stehengeblieben; Sperre naechste/dran 12816/12814 (2 Wartende), Besitzer Kern 1, Tiefe 1, seit 5984 ms gehalten; Timer-IRQ nur auf Kern 0 (Ticks laufen, 5817); Bezugsadresse stimmt exakt mit meinem Build ueberein (smp_bsp_heartbeat_tick = FFFFFFFF801AF6E7), also sind Adressen aufloesbar. Halter-RIP FFFFFFFF8013E60D = `kernel_lock_wieder_holen`+0x16: eine Hintergrund-Task (netdev_bg_schritt) hat nach einer Abgabe die Sperre zurueckgeholt und rechnet/wartet seitdem ohne erneut abzugeben. Die Hauptschleife (Kern 0) und ein weiterer Kern warten in kernel_lock mit Interrupts aus.
Neu: Sonde im Bericht (IPI an den Halter-Kern, IPI-Handler speichert RIP und 40 Stapelworte in g_sonde_*): "Halter-Kern N jetzt RIP ..." + "Stapel ..." (nur Kernadressen, untere 32 Bit, Praefix FFFFFFFF80...). Antwortet der Halter nicht, hat er Interrupts aus. Im Test (QEMU, 4 Kerne) zeigt sie RIP und Stapel des kuenstlich haengenden Kerns.

## Ursache gefunden (24.10.2026, echte Hardware)
Hänger-Bericht nach "Per DHCP konfigurieren" im Netzwerk-Programm: Halter-Kern 1 stand in `tls_verbinden_roh` (tls.c, mbedtls_ssl_handshake) und hielt
die große Kernel-Sperre ~6 s. Auf echter Hardware dauern die Langzahl-Rechnungen (RSA/ECC, Zertifikatsprüfung) Sekunden, und zwischen den
bio_recv-Aufrufen gab der Task die Sperre nie frei -> Hauptschleife, Uhr, Maus warten.
Korrektur: `win95os_krypto_pause()` (mbedtls_anbindung.c) wird in `mbedtls_mpi_core_mul`, `mbedtls_mpi_core_montmul` und `mbedtls_mpi_mul_mpi` aufgerufen und
gibt alle ~20 ms (2 Ticks) über `netdev_bg_schritt()` die Sperre kurz frei (nur Hintergrund-/Koop-Tasks). Im Emulator getestet (TLS-Handshake läuft bis zur
Zertifikatsprüfung); auf echter Hardware noch zu bestätigen.
Zweiter Befund (Foto 21:33): DNS-Anfrage "Senden fehlgeschlagen" bei 45 empfangenen Rahmen -> Sendeweg der Karte klemmt zeitweise (noch offen).

## DNS-Diagnose (24.10.2026)
Unter "Details >>" steht bei einem DNS-Fehler jetzt zuerst "Grund, gesendet", dann Legende+Name, Sendefehler/Heap, Rahmen beim Warten/gesamt, DNS-Antworten
(alle / zu spaet), falsche ID / letzte Flags, letzte Antwort rcode/ancount. Grund: 2 Port, 3 Abbruch, 4 Zeit, 5 Antwort ohne Adresse, 6 Senden.
Frühere Lesart "Senden fehlgeschlagen" war falsch (Sendefehler = 0, Wert war am Rand abgeschnitten).

## YouTube / DNS (24.10.2026, spaet)
- Foto "Details >>": DNS-Antworten 14, zu spaet 0, falsche ID 0, Flags 33155 (NXDOMAIN), 0 Antworten -> der erste Server sagte
  "Name existiert nicht" (rr4---sn-...googlevideo.com), und dns.c brach danach ab. Jetzt: NXDOMAIN eines Servers ist nicht endgueltig,
  die weiteren Server (Zweit-DNS, Gateway, 1.1.1.1) werden noch gefragt.
- Haenger-Kasten bei YouTube: Halter-Kern steckte in der JS-Elementsuche (js_dom.c sammeln/comp_parse). Unterbrechen mitten in der Suche
  ist nicht sicher (gemeinsame Trefferliste dn_treffer) - noch offen.
