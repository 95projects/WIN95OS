# HDA: Lautsprecher-Umschaltung (Laptops) - Stand Dez 2026
Neu: Pin-Geraet "Speaker" (Konfig Geraet 1) wird als eingebauter Lautsprecher erkannt (nur mit Ausgangsfaehigkeit und DAC-Pfad).
Auto-Mute: Kopfhoerer-/Line-Out-Buchse belegt (Pin-Sense) -> Buchse, sonst Lautsprecher. Buchsen ohne Erkennung gelten als immer aktiv.
Ohne Speaker-Pin (Desktop) bleibt das Verhalten unveraendert. Umschalten per Abfrage (~1 s), nicht per Unsolicited Response.
Beim Umschalten: alter Pin stumm + EAPD aus, neuer Pfad auf D0, EAPD an, Stream/Format/Lautstaerke neu.
UNGETESTET auf echter Laptop-Hardware (QEMU-Codec hat keinen Speaker-Pin; nur Regression des Desktop-Pfads geprueft).
Offen: herstellerspezifische GPIO-Verstaerker-Freigaben (Laptop-spezifisch, ohne Modell nicht blind machbar), Intel SOF / AMD ACP (DSP-Firmware).
