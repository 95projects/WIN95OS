# TLS 1.3 — Handshake-Fehler gegen RSA-Server (gefunden und behoben)

Betrifft: `kernel/thirdparty/mbedtls/include/mbedtls/mbedtls_config.h`
(die eigentliche, dauerhafte Fix-Zeile), sowie als reine Diagnose
`kernel/kernel.c` und `kernel/tls.c` (beide Aenderungen wieder
vollstaendig entfernt, siehe unten).

## Gemeldetes Symptom

Beim Oeffnen einer HTTPS-Seite im Browser schlaegt der TLS-Handshake
fehl, sobald der Server TLS 1.3 spricht — mit TLS 1.2 gegen denselben
Server geht es dagegen problemlos.

## Untersuchungsmethode

Da diese Sandbox keinen echten Internetzugang hat (der Proxy lehnt
beliebige Hosts ab, und selbst rohe TCP-Verbindungen zu echten IPs
werden von einem TLS-terminierenden Sandbox-Egress-Gateway abgefangen —
keine echte Gegenstelle erreichbar), wurde ein lokaler, kontrollierter
Testaufbau genutzt: zwei `openssl s_server`-Instanzen auf dem Host
(eine fest auf `-tls1_3`, eine fest auf `-tls1_2`, beide mit
selbstsigniertem Zertifikat), erreichbar aus dem QEMU-Gast ueber die
Standard-Gateway-Adresse `10.0.2.2`. Ein temporärer, klar
`#ifdef WIN95OS_QEMU_TLS13_DIAGTEST`-markierter Testblock in
`kernel.c` hat beide Server nacheinander per `http_get()` angefragt;
in `tls.c` wurde fuer denselben Testzeitraum die
Zertifikatspruefung testweise auf `MBEDTLS_SSL_VERIFY_NONE` gesetzt
(das selbstsignierte Testzertifikat steht ja nicht in unserer
Vertrauensliste). Diese Methode/der ganze Aufbau ist fuer kuenftige
TLS-Fehlersuche wiederverwendbar.

**Diese Testreproduktion ist reines Diagnosewerkzeug und nach Abschluss
der Untersuchung wieder vollstaendig entfernt** — `kernel.c`, `tls.c`
und das `Makefile` sind byte-identisch (per `md5sum`-Vergleich
bestaetigt) zum Stand vor dieser Untersuchung.

## Root Cause

Server-seitiges OpenSSL-Debug-Log zeigte den exakten Ablehnungsgrund:

```
SSL3 alert write:fatal:handshake failure
...tls_choose_sigalg:no suitable signature algorithm:../ssl/t1_lib.c:3252:
```

Die von unserem Client gesendete `signature_algorithms`-Erweiterung
enthielt nur ECDSA-Verfahren und die ALTEN RSA-PKCS#1-v1.5-Verfahren
(`rsa_pkcs1_sha256/384/512`) — laut RFC 8446 Abschnitt 4.2.3 sind
diese fuer die TLS-1.3-CertificateVerify-Signatur aber UNGUELTIG.
TLS 1.3 verlangt fuer RSA zwingend RSASSA-PSS
(`rsa_pss_rsae_sha256/384/512`), unabhaengig davon, ob der Server
selbst ueberhaupt "PSS" im eigenen Zertifikat stehen hat. Ein Server
mit reinem RSA-Zertifikat (die grosse Mehrheit) findet in unserer
Liste dadurch keinen einzigen fuer TLS 1.3 erlaubten Algorithmus und
lehnt komplett ab — TLS 1.2 ist von diesem RFC-1.3-spezifischen
Zwang nicht betroffen, daher funktionierte es dort.

**Warum das passierte:** mbedTLS unterstuetzt RSA-PSS grundsaetzlich
(`ssl_tls.c`: `ssl_preset_default_sig_algs[]` enthaelt die
PSS-Eintraege fertig vorbereitet), schaltet sie fuer TLS aber nur
frei, wenn `MBEDTLS_X509_RSASSA_PSS_SUPPORT` gesetzt ist. Unser
`crypto_config.h` hatte zwar `PSA_WANT_ALG_RSA_PSS` gesetzt — das
aktiviert aber nur den kryptografischen PSS-PRIMITIV, eine komplett
andere, nicht ueberlappende Konfigurationsebene. Die beiden Flags
wurden bisher nie zusammen gebraucht.

## Fix

Eine Zeile in `kernel/thirdparty/mbedtls/include/mbedtls/mbedtls_config.h`:

```c
#define MBEDTLS_X509_RSASSA_PSS_SUPPORT
```

## Build-System-Falle dabei entdeckt

Dieses Projekt hat **keine Header-Abhaengigkeitsverfolgung** im
Makefile (kein `-MMD`/`-MD`). Nach dem ersten Setzen des Fixes zeigte
ein plain `make` zwar `EXIT=0`, aber ein frischer QEMU-Test zeigte
BYTE-IDENTISCHE ClientHello-Daten wie vorher — `ssl_tls.o` und
verwandte `.o`-Dateien waren aelter als die geaenderte Header-Datei
und wurden von `make` stillschweigend wiederverwendet. Musste manuell
geloescht werden (`ssl_tls.o`, `ssl_tls12_client.o`,
`ssl_tls13_generic.o`, `ssl_tls13_server.o`, `x509.o`, `x509_crt.o`,
`x509_oid.o`), bevor der Fix tatsaechlich griff. Wer diesen Fix je
zurueckdreht oder aehnliche mbedTLS-Config-Aenderungen macht: nach
einer Header-Aenderung sicherheitshalber `make clean && make` statt
nur `make`.

## Verifikation

Nach vollstaendigem Rebuild und erneutem lokalen QEMU-Test zeigte das
Server-Debug-Log die `signature_algorithms`-Erweiterung jetzt mit
14 statt vorher 20 Bytes zusaetzlich inklusive der PSS-Eintraege
(`08 06 08 05 08 04` = `rsa_pss_rsae_sha512/384/256`), und der
TLS-1.3-Handshake gegen den lokalen Testserver lief vollstaendig
durch (ClientHello → ServerHello → Zertifikat → Finished →
Session-Ticket, sauberer `close notify`). Der `[diagtest]`-Testblock
meldete `TLS1.3 http_get: ERFOLG` (vorher `FEHLGESCHLAGEN`) —
TLS 1.2 gegen den zweiten Testserver war und blieb weiterhin
`ERFOLG`, also keine Regression.

**Nicht gesondert erneut unter TLS 1.3 getestet:** die Server-Rolle
(`tls_annehmen()`, eigene Identitaet in
`win95os_tls_server_identitaet.c`) — betrifft denselben
`MBEDTLS_X509_RSASSA_PSS_SUPPORT`-Schalter, sollte also ebenfalls
profitieren, wurde in dieser Sitzung aber nicht eigens durchgespielt.

## DuckDuckGo-Lite-Zertifikat — bereits abgedeckt, keine Ergaenzung noetig

Zusaetzliche Bitte: das DuckDuckGo(-Lite)-Zertifikat zur
Vertrauensliste (`kernel/mozilla_root_zertifikate.c`) hinzuzufuegen,
falls noch nicht vorhanden.

Recherche (per Web-Suche, da kein direkter Zugriff auf die echte
Seite moeglich ist): `*.duckduckgo.com` (das Wildcard-Zertifikat
deckt auch `lite.duckduckgo.com` ab) wird ueber eine DigiCert-
Zwischenzertifikatskette ausgestellt, die letztlich bei
**DigiCert Global Root G2** verankert ist. Dieses Wurzelzertifikat
ist bereits Teil unseres Bundles (`kernel/mozilla_root_zertifikate.c`,
Eintrag "DigiCert Global Root G2"). **Keine Aenderung noetig** —
DuckDuckGo/Lite sollte mit der aktuellen Vertrauensliste bereits
funktionieren (sofern der TLS-1.3-Fix oben aktiv ist; ohne ihn waere
vermutlich derselbe Handshake-Fehler aufgetreten, da DuckDuckGos
Zertifikatskette RSA-Zertifikate verwendet).

## Nachtrag: sieben weitere Wurzelzertifikate ergaenzt (25.09., selber Tag)

Auf Quadrats Nachfrage, welche Zertifikate sich noch sinnvoll ergaenzen
liessen, wurden in zwei Schritten sieben weitere Root-CAs in
`kernel/mozilla_root_zertifikate.c` aufgenommen (Details/Begruendung je
Zertifikat siehe Kopfkommentar dort): ISRG Root X2, GTS Root R4,
DigiCert Global Root CA, Entrust Root Certification Authority,
SSL.com Root Certification Authority RSA, Buypass Class 2 Root CA,
Certum Trusted Network CA. Bundle jetzt 16 statt urspruenglich 9
Wurzelzertifikate.

**Bewusst NICHT ergaenzt:**
- Baltimore CyberTrust Root — bereits am 12.05.2025 abgelaufen.
- SSL.com Root Certification Authority ECC — keine mit einer zweiten,
  unabhaengigen Quelle gegenpruefbare PEM-Quelle gefunden (siehe unten,
  warum das hier zur festen Regel wurde).

### Wichtiger Vorfall waehrend der Arbeit: eigener Kopierfehler entdeckt und behoben

Beim Zusammenfuegen der Zertifikats-PEM-Bloecke per Skript (automatisches
Einfuegen neuer Bloecke vor dem Datei-Ende) wurde einmal versehentlich
das schliessende `-----END CERTIFICATE-----` samt Leerzeile des VORHER
letzten Zertifikats (Entrust) mitgeloescht, weil das Skript nach genau
dieser Zeichenfolge gesucht und sie durch die neuen Bloecke ersetzt hat,
ohne sie selbst wieder einzufuegen. Ergebnis: Entrusts Base64-Daten
liefen nahtlos in den Klartext-Namen des naechsten Zertifikats hinein --
ein klassischer "still im Hintergrund kaputter Datei-Zusammenbau"-Fehler,
der bei einem oberflaechlichen Blick nicht auffaellt.

**Wie es aufgefallen ist:** ein Selbsttest direkt nach dem Bauen (das
gesamte eingebettete Bundle aus der `.c`-Datei zurueck in eine `.pem`
extrahiert und mit `openssl crl2pkcs7`/`pkcs7 -print_certs` komplett neu
geparst) schlug mit `PEM routines: bad base64 decode` fehl, und der
QEMU-Boot-Log zeigte zusaetzlich `[tls] WARNUNG: Wurzelzertifikate
konnten nicht vollstaendig geladen werden.` -- beides waere in einem
ausgelieferten Build sonst erst aufgefallen, wenn ausgerechnet eine
HTTPS-Verbindung ueber Entrust haette validiert werden muessen.
**Behoben** durch Wiedereinfuegen der fehlenden `-----END
CERTIFICATE-----`-Zeile; danach parsten alle 16 Zertifikate sauber
einzeln UND im Gesamt-Bundle, und `[tls] bereit` erschien wieder ohne
Warnung im Boot-Log.

**Daraus mitgenommene, staerkere Pruefroutine fuer kuenftige
Zertifikats-Ergaenzungen:** jedes neu eingefuegte Zertifikat wird ab
sofort nicht nur einzeln per `openssl x509` geprueft, sondern zusaetzlich
(a) das gesamte fertig zusammengebaute `.c`-Array wird nach jeder
Aenderung wieder in eine `.pem`-Datei zurueckextrahiert und komplett neu
geparst (deckt genau diese Art von Zusammenbau-Fehler an der Nahtstelle
zwischen zwei Bloecken auf, die ein isolierter Einzeltest nie sieht),
und (b) der SHA-1-Fingerabdruck jedes heruntergeladenen Zertifikats wird
gegen einen strukturell unabhaengigen zweiten Beleg verglichen (z.B. die
e2encrypted.com-URL, deren Pfad-Bestandteil selbst der SHA-1-Hash des
echten Zertifikats ist) -- nicht nur gegen Fliesstext-Fingerabdruecke
einer einzelnen Webseite, die beim automatisierten Abrufen ebenfalls
fehlerhaft wiedergegeben werden koennten. Genau dieser zweite Punkt ist
auch der Grund, warum die SSL.com-ECC-Root diesmal aussen vor blieb:
keine Quelle bot dafuer einen solchen unabhaengig gegenpruefbaren Beleg.

## Nachtrag 3 (04.10.): HTTPS auf echter Hardware — TCP-Fenster und Wurzelzertifikate

Symptom (echte Hardware, RTL8125): HTTPS-Seiten im Browser oeffneten nicht.

**Nachgestellt in QEMU** mit demselben Testaufbau wie oben (lokale
`openssl s_server`, aus dem Gast ueber 10.0.2.2, Kette mit ~5 KB und
7 KB Zertifikatsdaten): RSA-2048, RSA-4096, ECDSA P-256/P-384, ChaCha20,
HelloRetryRequest (`-groups P-384`) und TLS 1.2 liefen alle durch --
aber jede Anfrage brauchte ~20 s (Handshake + Antwort), bei 100 Hz
gemessen: Stillstaende von exakt 4,6 s / 5 s / 10 s.

**Ursache (per pcap-Mitschnitt, `-object filter-dump`)**: Der TCP-Empfaenger
(`kernel/tcp.c`) hatte
1. nur 4 KB Empfangspuffer (Zertifikatskette + Records sind groesser),
2. nach dem Lesen NIE ein Fenster-Update gesendet -- der Sender sah
   Fenster 0/winzig und wartete auf seinen Persist-Timer,
3. keine Silly-Window-Vermeidung (Fenster < 1 Segment wurden gemeldet,
   wodurch der Sender nie ein volles Segment schicken wollte).
Bei echten Internet-Servern (laengere Ketten, echte Latenz) summierte
sich das zu Timeouts im Handshake.

**Fix** (`tcp.c`): `TCP_RECV_PUFFER` 4096 -> 16384; Fenster < 1460 Byte
werden als 0 gemeldet (RFC 1122 4.2.3.3); `tcp_lesen()` sendet einen
reinen ACK, sobald der Puffer wieder >= 1460 Byte frei hat. Ergebnis in
QEMU: ~2 s je HTTPS-Anfrage (davon ~1-1,5 s Krypto unter TCG), keine
Stillstaende mehr.

**Wurzelzertifikate**: waren nur 16 (Teilmenge). Ersetzt durch die volle
Liste (151 nicht abgelaufene Wurzeln, Quelle Debian/Ubuntu
`ca-certificates` 20240203 = Mozilla-Liste, vereinigt mit den bisherigen
einzeln geprueften Eintraegen). Fehlten u.a.: USERTrust ECC, Amazon Root
2-4, DigiCert G3/G5, GlobalSign ECC, D-TRUST, Telekom. Die Teilmenge
war eine bewusste Vorsichtsentscheidung (siehe Kopf von
`mozilla_root_zertifikate.c`); die Erweiterung ist ausdruecklich
dokumentiert und rueckgaengig zu machen.

**Nicht verifiziert**: echte Internet-Server (Sandbox hat kein Netz).
Zertifikatspruefung gegen echte Ketten ist nur ueber die gleiche
mbedTLS-Logik getestet, nicht gegen reale Seiten.
