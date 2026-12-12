# HDMI/DisplayPort-Audio (GPU-Audio, z.B. "NVIDIA High Definition Audio") — Stand 03.10.2026

## Problem
Der HDA-Treiber nahm nur den ERSTEN HD-Audio-Controller (niedrigste PCI-Busnummer) und verlangte
einen Line-Out/Kopfhoerer-Pin. Ein GPU-Audio-Controller (NVIDIA, liegt auf Bus 1) hat nur
HDMI/DP-Pins -> Treiber gab auf und versuchte den eigentlichen Board-Codec (Realtek) gar nicht erst.

## Aenderung (kernel/hda.c) — Analog-Pfad unveraendert
- `hda_init()` probiert ALLE HDA-Controller durch, in zwei Durchgaengen:
  1. nur analog (Line-Out/Headphone) — wie bisher, Analog hat Vorrang
  2. nur wenn 1. nichts fand: auch HDMI/DisplayPort
- Pro Versuch wird der Zustand zurueckgesetzt (`hda_controller_versuchen()`); Log-Zeile
  `[hda] Controller VVVV:DDDD (Durchgang N)`.
- NVIDIA (10DE): Speicherzugriff im PCI-Command-Register, Kohaerenzbits (Config 0x4c/0x4d/0x4e)
  wie Linux. Im Durchgang 1 wartet der Treiber bis 100 ms auf einen spaet meldenden Codec.
- HDMI-Pin-Suche: Output-faehig + HDMI- (Bit 7) oder DP-Faehigkeit (Bit 24), Anschluss != "None";
  Pin mit erkanntem Monitor (Pin Sense, Presence) hat Vorrang. Log: `[hda] HDMI/DP-Pin NID xx ...`.
- Einrichtung: Power D0 entlang des Pfads, Pin-Control = Output-Enable, Konverter-Stream 1,
  DigEn, Kanalzahl 2, Audio-Infoframe (Typ 0x84, Stereo) per DIP-Verben.
- HDMI kennt nur Stereo und Raten ab 32 kHz: 8/11,025/16/22,05 kHz werden ganzzahlig hochgerechnet
  (Wert wiederholt), Mono wird auf beide Kanaele verdoppelt. Nur 16 Bit. Slotgroesse wird so
  gewaehlt, dass jeder Slot exakt gefuellt ist.
- Lautstaerke: HDMI-Codecs haben meist keinen Verstaerker -> dann Software-Lautstaerke.
- `hda_tick()`: Presence-Nachpruefung; Monitor neu erkannt -> Pin/Infoframe neu; anderer Pin mit
  Monitor -> Umschalten (kein Unsolicited-Response, nur alle ~2 s).
- Backend-Name im Audio-System: "HD-Audio (HDMI/DP)".

## Getestet
- QEMU intel-hda + hda-duplex: Analog-Pfad unveraendert ("[hda] Pfad gefunden ...").
- HDMI-Schreibpfad probeweise erzwungen (Testcode entfernt): 22050 Hz/Mono -> aufgenommene WAV
  44100 Hz/Stereo, korrekte Wellenform, L==R.
- NICHT getestet: echte NVIDIA-HDMI-Codecs (QEMU hat keinen HDMI-Codec). Die Verben folgen Linux'
  HDMI-Codec-Treiber, sind aber ungeprueft auf echter Hardware.

## Bekannte Grenzen
- Ton nur ueber HDMI/DP -> der Monitor braucht Lautsprecher/Kopfhoerer-Ausgang.
- Hat ein Board einen analogen Codec (Realtek mit Line-Out-Eintrag), gewinnt der — auch wenn dort nichts
  eingesteckt ist (Config-Default zaehlt, nicht der Stecker).
- Kein Multi-Stream/MST, kein Mehrkanal, kein Unsolicited-Response.

## Haenger-Schutz (Runde "Audio-Haenger", 2026-10-03)

Meldung von echter Hardware: beim Abspielen eines Klangs und danach beim
Herunterfahren/Neustart friert der PC ein. Ursache nicht bestaetigt, sehr
wahrscheinlich ein Stream, dessen LPIB sich auf dem Controller nicht
bewegt (die Warteschleife in hda_schreiben*() drehte dann endlos). Jetzt:
- `slot_frei_warten()`: bricht nach ~1 s ohne LPIB-Bewegung ab, schreibt
  `[hda] Stream haengt ... LPIB=.. CTL=..` auf COM1 (fuer die Diagnose).
- Nach 2 Haengern in Folge lehnt `hda_stream_konfigurieren()` ab: kein
  weiterer Versuch in dieser Sitzung (Klaenge werden still uebersprungen).
- wav.c bricht ab, wenn `audio_write()` < 0 liefert (sonst 1 s je Block).
- `codec_verb()`-Sperre wartet begrenzt statt endlos.
- `power_off()`/`power_reboot()` rufen `hda_abschalten()` (Stream stoppen,
  Wiedergabe sperren) — kein DMA mehr beim Reset.
Getestet in QEMU: normaler Startklang unveraendert; simulierter Haenger
(LPIB fest) -> eine Meldung, Boot laeuft weiter.

## Multicore-Haertung Klaenge (2026-10-03, zweite Runde)

- Startklang wird nicht mehr vor sti()/smp_scheduling_aktivieren() gestartet
  (dort lief die Klang-Task auf einem AP parallel zum Boot-Code), sondern
  nach dem ersten Redraw. Klang-Task laeuft auf Kern 0 (task_create_kernel_
  auf_kern), codec_verb()-Sperre ist atomar. Diagnose auf COM1: `[klang] ...`.
- GEFUNDEN + BEHOBEN (nicht durch Klaenge verursacht): In QEMU mit `-smp 2`
  blieb der Boot in ca. 3 von 8 Laeufen stehen (leerer Bildschirm). Mit
  `info registers -a` im Haengezustand: ein Kern in framebuffer.c
  vram_kopieren() mit laufend wachsendem Zaehler (schreibt Gigabytes durch
  den Speicher), der andere Kern wartet in kernel_lock(). Ursache:
  zeile_praesentieren() nahm an, `while (a[last]==b[last]) last--` terminiert
  immer — bei gleichzeitigem Zeichnen/Praesentieren eines zweiten Kerns gibt
  es evtl. keinen Unterschied mehr, `last` lief unter 0. Fix: `last > first`
  als Schranke + fb_present()/fb_present_rect() lassen nur einen Aufrufer
  gleichzeitig (zweiter ueberspringt, wartet nie). Danach 10/10 (smp 2) und
  8/8 (smp 4) Boots bis zum Desktop; vorher mit smp 1 nie, mit smp 2 ~40 %
  Ausfall. Echte Hardware ungetestet; die gemeldeten Freezes bei Klang und
  Herunterfahren/Neustart sind moeglicherweise dieselbe Ursache.

## Diagnose auf dem Bildschirm (2026-10-03, dritte Runde)

Echte Hardware (AMD-PC, NVIDIA-HDMI-Audio): Klang aus dem Klaenge-Dialog
blockiert 1-3 s, "Wiedergabe ok", aber stumm, danach erneut Einfrieren.
Deutung: der Stream-Stall-Schutz greift (LPIB bewegt sich nicht) und
wav_abspielen() meldete das bisher faelschlich als "ok". Jetzt:
- wav_abspielen() liefert WAV_FEHLER_HARDWARE bei Schreibfehler.
- Klaenge-Dialog zeigt nach einem Fehler 3 Zeilen Treiberdiagnose:
  LPIB, POS (DMA-Positionspuffer, neu), CTL, GCTL, FIFO, PCI-ID, HDMI/ANA.
- Fortschritt zaehlt, wenn LPIB ODER POS sich bewegt.
Moegliche Ursache (ungeprueft): GPU-HDMI-Audio laeuft ohne GPU-Treiber evtl.
gar nicht (Display-Engine muss Audio freigeben) — dann ist die Onboard-
Audio (Realtek o.ae., im BIOS aktivieren) der Weg.

## Brotkrumen (2026-10-03, vierte Runde)
Nach dem zweiten Klang stuerzt/friert der PC (echte Hardware). hda.c zeigt
jetzt bei jedem Schritt (cfg/sneu/wr/stille) eine gelbe Zeile oben links
(`HDA <Zaehler> <Schritt> <Wert>`), direkt praesentiert, bleibt bei Absturz
stehen. Abschalten: HDA_KRUMEN 0 in hda.c.

## Runde 5 (2026-10-03): Testen im Hintergrund, Stream-Stopp nach Spezifikation
Fotos von echter Hardware: LPIB laeuft (0x3015), Startklang endet sauber
(`stille ende`) — der DMA-Stream laeuft also. Stummheit: vermutlich
GPU-HDMI-Audio ohne GPU-Treiber (ungeprueft). Aenderungen:
- Testen-Knopf spielt per systemklang_datei_async() im Hintergrund (vorher
  blockierte der Dialog fuer die Klangdauer = "Einfrieren").
- stream_stoppen_warten(): RUN loeschen und warten, bis RUN=0 liest, vor
  Reset/Neuprogrammierung (vorher sofort weiter -> moegl. Absturz beim
  zweiten Klang); stream_reset_warten() mit langen SRST-Wartezeiten.

## Runde 6: Stummheit — Theorie "nur sehr leise"
Klaenge selbst: Spitze -4..-5 dBFS, RMS -14..-23 dBFS. HDMI-Weg ohne eigenen
Verstaerker -> nur Software-Lautstaerke (75 % Standard). Testversion mit
HDMI_TEST_ANHEBUNG 4 (+12 dB, hart begrenzt) in hda_schreiben_hdmi(). Wenn
damit hoerbar: Ursache war die Pegel/Monitorlautstaerke, dann eine saubere
Normalisierung statt der festen Anhebung einbauen.

## Runde 7: Ergebnis der Recherche — GPU-HDMI-Audio braucht den GPU-Treiber
Test mit +12 dB: weiterhin nichts zu hoeren -> Pegel ist nicht die Ursache
(HDMI_TEST_ANHEBUNG wieder auf 1). Der HDA-Stream laeuft (LPIB bewegt sich),
die Daten verlassen den Controller, kommen aber nicht aus der Grafikkarte.
Quellen: FreeBSD-Forum ("no audio with generic drivers because neither VGA
nor UEFI GOP allow (or require) it") und Arch-Forum ("NVIDIA drivers have to
be loaded"); nouveau programmiert HDA/ELD-Register der Display-Engine (SOR).
Folge: HDMI/DP-Audio einer Grafikkarte geht ohne GPU-Treiber i.d.R. nicht;
Codec-seitig laesst sich nichts mehr tun. Auswege: Onboard-Audio (analog,
im BIOS aktivieren), USB-Audio-Klassentreiber (neuer Treiber, xHCI isochron),
oder HDMI-Audio nur auf Hardware mit Display-Treiber (Intel iGPU/AMD).
