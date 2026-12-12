# Audio-Rauschen und langsames Kabelnetz (Stand 19.10.2026)

## Audio: Rauschen
Befund (aus dem Code, nicht gemessen): `pfad_anwenden()` setzte JEDEN Verstaerker im HDA-Pfad (DAC, Mixer, Pin) auf "Prozent der Stufen". Bei 100 % standen also alle gleichzeitig auf Maximum; Pin-/Mixer-Verstaerker haben oft mehrere dB OBERHALB der 0-dB-Stufe. Das hebt das Grundrauschen des Codecs hoerbar an (Zischen, am deutlichsten in leisen Ausklaengen). Die mitgelieferten WAV-Dateien selbst sind sauber (44,1 kHz, 16 Bit, TPDF-Dither).
Aenderung (`kernel/hda.c`): genau EIN Verstaerker traegt die Lautstaerke (der dem DAC naechste Ausgangsverstaerker), alle anderen stehen auf ihrer 0-dB-Stufe (Offset aus den Amp-Caps). Der Traeger laeuft von 0 dB (100 %) abwaerts, 0,6 dB je Prozent, hoechstens 60 dB; 0 % = Stumm. Folge: kein Verstaerken ueber 0 dB mehr -- bei Bedarf ist die Lautstaerke also nicht hoeher als vorher, oft etwas leiser.
Nicht bestaetigt: ob das das Rauschen auf der echten Hardware beseitigt (QEMU emuliert keinen Rauschteppich; der Systemklang wird dort weiter mit unveraendertem Pegel ausgegeben, Spitze 19661 bei Lautstaerke 75). Diagnose: Systemsteuerung > Toene > Details zeigt eine neue Zeile "Amp NIDo*:gesetzt/0dB-Stufe/Stufenzahl" (o = Ausgang, i = Eingang, * = Lautstaerketraeger).
Weitere moegliche Ursachen, falls es weiter rauscht: Eingangsverstaerker/Mikrofon-Boost am Mixer (nicht im Wiedergabepfad, aber ueber Mixer-Schleife hoerbar), Codec-Stromsparmodus, Taktung des Controllers.

## Kabelnetz: 19 KB/s
QEMU (e1000, Nutzer-Netz): Seite mit 716 KB in unter 1 s; bei kuenstlich 70 ms Umlaufzeit (`filter-buffer`) 416 KB/s -- der Stack ist also grundsaetzlich nicht langsam. Der Unterschied zur echten Hardware sind Paketverluste/-umordnung und Segmentgroesse. Im TCP-Code gefunden (`kernel/tcp.c`):
1. Ausser der Reihe eingetroffene Segmente wurden NICHT bestaetigt (kein Duplicate-ACK). Ein einziger Verlust kostete damit einen Sender-Timeout (>= 200 ms, verdoppelt sich), danach lief nur ein Segment je Umlaufzeit nach. Es gab nur EINEN Zwischenspeicherplatz fuer Luecken.
2. Keine MSS-Option im SYN: Server schicken dann nur 536-Byte-Segmente (RFC 879) -- 2,7-mal so viele Pakete.
3. Empfangsfenster 32 KB.
Aenderung: Duplicate-ACK bei Luecken und Duplikaten, bis zu 4 Luecken-Bereiche direkt im Empfangspuffer (Fast Retransmit des Senders funktioniert), Ueberlappungen werden getrimmt, MSS 1460 im SYN, Fenster 60000 Byte. Rechnertest `tools/tcp_test/tcp_test.c` (Luecken, Umordnung, Ueberlappung, Duplikate, Lesen mitten in einer Luecke; schlaegt mit dem alten tcp.c fehl). QEMU bei 70 ms Umlaufzeit: 416 -> 707 KB/s.
Nicht bestaetigt: dass das die 19 KB/s auf dem B850-Board (vermutlich RTL8125) behebt. Neue Shell-Befehle zur Messung auf der echten Hardware:
- `netbench` -- Kryptoleistung der CPU (SHA-256, AES-128-GCM, ChaCha20-Poly1305, ECDH P-256 je Handshake).
- `netbench <ip> <port> <pfad>` -- zusaetzlich TCP-Durchsatz (HTTP-GET, 6 s), Zeit bis zum ersten Byte, laengste Pause zwischen Daten. Beispiel: auf einem PC im LAN `python3 -m http.server 8000` mit einer grossen Datei, dann `netbench 192.168.0.X 8000 /gross.bin`. Zeigt, ob Karte/TCP oder Verschluesselung/Browser der Engpass sind.
Der QEMU-Wert fuer AES-GCM (0,7 MB/s) ist wegen der CPU-Emulation nicht uebertragbar.

## Netzwerkkarte nach Linux-Neustart wecken (13.11.2026)
- Beobachtung: nach einem Neustart aus Linux kein DHCP mehr (eth0 vorhanden, kein Link). Linux schaltet beim Herunterfahren den PHY ab (BMCR Power-Down) und laesst die Karte teils in D3; ohne Stromunterbrechung bleibt das so.
- `pci_bus_mastering_aktivieren` (alle PCI-Geraete): steht PMCSR nicht auf D0, wird D0 gesetzt und 20 ms gewartet (Meldung auf der seriellen Schnittstelle).
- PHY-Wecken je Treiber: rtl8125 (OCP 0xA400, PMCH |= 0xC0), rtl8168 (ab XID 0x4C0 OCP, sonst PHYAR 0x60 Seite 0; PMCH ab XID 0x500), e1000 klassisch (MDIO-Adresse 1); i219 und igc hatten das schon. BMCR: Power-Down/Isolate aus, Autoneg an + neu starten.
- In QEMU geprueft (e1000, virtio): DHCP wie vorher. Echte Hardware (RTL8125, ASRock B850 Pro-A) steht aus.

## TCP neu (Netzwerk-Schneller)
`kernel/tcp.c` neu geschrieben:
- Empfangspuffer auf dem Heap (64 KB bis 1 MB je nach RAM, zusammen hoechstens Heap/8), Fensterskalierung (RFC 7323), SACK beim Empfang (RFC 2018, bis 4 Bloecke). Das angebotene Fenster schrumpft nicht mehr durch Daten ausser der Reihe.
- Sendepuffer (rcap/4, mind. 16 KB): `tcp_senden` kehrt zurueck, sobald die Daten im Puffer sind; gesendet wird im Hintergrund ueber `tcp_bedienen()` (aus `netdev_poll_alle`). Gleitendes Fenster mit MSS der Gegenseite, Slow Start/Congestion Avoidance (RFC 5681).
- RTT/RTO nach RFC 6298 (Karn), Fast Retransmit, NewReno (RFC 6582). SACK wird beim Senden noch nicht ausgewertet (bei Verlust Reno-Verhalten).
- Messung QEMU mit ca. 40 ms: herunter 2334 KB/s (vorher 1412), hoch 3056 KB/s (vorher ca. 13). Ohne Verzoegerung 13-21 MB/s herunter, 26-31 MB/s hoch.
- `netbench hoch <ip> <port> <KB>` (POST) und `netbench tls <ip> <port> <pfad>` (HTTPS, SHA-256 des Inhalts) sowie TCP-Statistikzeilen.
- AES-NI (mbedTLS `MBEDTLS_AESNI_C`, `aesni.c`, mit `-maes -mpclmul`): AES-GCM mit Hardware, sonst Software-Fallback. QEMU: HTTPS 5,9-6,8 MB/s statt 4,1.
- Prueftool auf dem Host: zwei Kopien von `tcp.c` gegeneinander ueber eine simulierte Leitung (Verlust, Umordnung, Warteschlange) -- Daten byteweise, FIN und SACK geprueft.
