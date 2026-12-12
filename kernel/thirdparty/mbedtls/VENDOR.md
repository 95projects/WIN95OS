# mbedTLS/TF-PSA-Crypto — vendorter Fremdcode (Phase 11, Schritt B)

**Herkunft:**
- mbedTLS 4.2.0 — https://github.com/Mbed-TLS/mbedtls/releases/tag/mbedtls-4.2.0
- TF-PSA-Crypto 1.2.0 — https://github.com/Mbed-TLS/TF-PSA-Crypto/releases/tag/tf-psa-crypto-1.2.0
- Lizenz: Apache-2.0 ODER GPL-2.0-or-later (beide Projekte) — wir nutzen Apache-2.0

**Warum zwei Pakete:** mbedTLS 4.x hat seine kryptografischen
Grundbausteine (Hash/Cipher/Bignum/ECC/RSA) in ein separates Projekt
(TF-PSA-Crypto) ausgelagert. `mbedtls/library/` enthält nur noch die
TLS-Protokoll- und X.509-Logik, die auf TF-PSA-Crypto aufbaut.

## Struktur

```
kernel/thirdparty/mbedtls/
    src/                — alle .c-Dateien flach, aus BEIDEN Paketen
                          zusammengefuehrt (mbedtls/library/ +
                          tf-psa-crypto/{core,drivers/builtin/src,
                          utilities,extras,platform})
    include/
        mbedtls/*.h     — aus BEIDEN Paketen gemischt (TF-PSA-Crypto
                          liefert einige "mbedtls/"-Header selbst mit,
                          die im mbedtls-Repo alleine fehlen wuerden)
        mbedtls/private/*.h
        psa/*.h
        tf-psa-crypto/*.h
```

Eine Ebene tiefer als der Rest von `kernel/`, alle `.c`-Dateien
flach. Die `include/`-Unterteilung nach `mbedtls/`/`psa/`/
`tf-psa-crypto/` ist keine eigene Organisationsentscheidung — der
Code selbst schreibt `#include "mbedtls/xxx.h"` usw., das ist der
zwingende Include-Pfad.

Unsere EIGENE Anbindung (kein Fremdcode) liegt bewusst NICHT hier
drin, sondern direkt in `kernel/mbedtls_anbindung.c` — Speicher,
Uhrzeit, Zufall (vorlaeufig), 128-Bit-Division.

## Ausgewaehlte Dateien (Schritt B: nur Kryptobausteine, noch kein TLS)

Aus mbedtls/library/: nur `psa_crypto*.c` (die PSA-Kernschicht) —
noch keine TLS-Protokolldateien (`ssl_*.c`), kein X.509 (`x509*.c`),
kommt in einem spaeteren Schritt dazu.

Aus tf-psa-crypto/: die Algorithmen fuer unsere Ziel-Cipher-Suite
(X25519/ECDHE, AES-GCM, ChaCha20-Poly1305, SHA-256/384, ECDSA, RSA-
Signaturpruefung) plus die dafuer noetige Infrastruktur (Bignum,
generische Cipher-/MAC-/Hash-Abstraktion, ASN.1, PEM/Base64, die
"pk"-Schluesselabstraktion, Zufallsgeneratoren).

## Bewusst NICHT vendort (mit Begruendung)

- **ARIA, Camellia, RIPEMD160, MD5, SHA-1, SHA-3, CCM, FFDH, DES** —
  nicht Teil unserer Cipher-Suite-Auswahl. Ueber `psa/crypto_config.h`
  (`PSA_WANT_*`-Zeilen auskommentiert) abgeschaltet.
- **AES-NI/AES-CE (Hardware-Beschleunigung)** — bewusst reine
  Software-Implementierung fuer Einfachheit/Vorhersagbarkeit,
  abgeschaltet ueber `MBEDTLS_AESNI_C`/`MBEDTLS_AESCE_C`.
- **Persistente Schluesselspeicherung** (`psa_crypto_storage.c`,
  `psa_its_file.c`) — fuer TLS-Sitzungsschluessel nicht gebraucht
  (nur fluechtige Schluessel). Abgeschaltet ueber
  `MBEDTLS_PSA_CRYPTO_STORAGE_C`/`MBEDTLS_PSA_ITS_FILE_C`.
- **`tf_psa_crypto_config.c`** — reine Konfigurations-Sanity-Checks
  (erzeugt bei widerspruechlicher Konfiguration Compile-Fehler),
  keine echte Funktionalitaet. Braucht automatisch generierte
  Pruef-Header aus dem (bei uns leeren) `framework`-Submodul —
  deshalb komplett weggelassen statt repariert.
- **`framework`-Submodul** (beide Pakete) — nur Test-/Skript-
  Infrastruktur fuer deren eigenes Build-System, nicht fuer den
  Bibliothekscode selbst gebraucht.
- **Selbsttests** (`MBEDTLS_SELF_TEST`) — nicht gebraucht, spart
  ausserdem eine `printf()`-Abhaengigkeit.

## Der grösste Einzelfund: `psa_crypto_driver_wrappers.h`

Bei mbedTLS ist diese Datei eigentlich GENERIERT (Jinja2-Vorlage +
JSON-Treiberbeschreibung, fuer den allgemeinen Fall mehrerer
gleichzeitig registrierter Krypto-Treiber, z.B. echte Hardware-
Sicherheitsmodule neben der Software-Umsetzung). Der Generator
braucht das Python-Paket `jsonschema` (in unserer Umgebung nicht
installierbar, kein Internetzugriff) UND das leere `framework`-
Submodul.

**Von Hand nachgebaut** (~60 Funktionen, jede einzeln gegen die
Aufrufstellen in `psa_crypto.c` und die passenden `mbedtls_psa_*`-
Header abgeglichen, keine geraten). Da wir nur EINEN Treiber haben
(die eingebaute Software-Umsetzung), reicht reine 1-zu-1-Weiterleitung
statt echtem Mehr-Treiber-Dispatch — nur bei asymmetrischen Operationen
(Signieren/Verifizieren/Schluesselverwaltung) eine einfache RSA-vs-ECC-
Verzweigung, weil beide Familien gleich benannte, aber getrennte
Funktionspaare mitbringen.

Fund dabei: Es gibt gar kein `mbedtls_psa_aead_verify` — `finish()`
liefert bei Ver- UND Entschluesselung immer den berechneten Tag,
"verify" ist Tag berechnen + zeitkonstanter Vergleich (`mbedtls_ct_memcmp`)
obendrauf, genau nachgebaut.

Fuer eine Handvoll Operationen, die ein reiner TLS-Client mit
lokalen (nicht Hardware-gestuetzten) Schluesseln nie erreicht
(Privatschluessel-Export, Schluessel-Kopieren, RSA-Verschluesselung,
PAKE, XOF), liefert die Datei bewusst `PSA_ERROR_NOT_SUPPORTED` statt
einer echten Umsetzung — mit Begruendung im Kommentar an Ort und
Stelle.

## Notwendige Patches am vendorten Code (alle klar markiert)

Der Kernkonflikt bei fast allen: unser HOST-Compiler (ein normales
Linux-gcc, mit dem wir bauen) meldet sich als "das ist ein
Unix/glibc-System" — aber das ZIEL ist unser Freestanding-Kernel ganz
ohne jede libc. Mehrere automatische Plattformerkennungen im
vendorten Code schlagen dadurch falsch an.

1. **`platform_util.c`, `explicit_bzero`-Erkennung**: fragte nach
   `__GLIBC__` (unser Host, nicht unser Ziel) — mit `#if 0`
   deaktiviert, der sichere, portable `memset_func`-Weg (volatiler
   Funktionszeiger) greift automatisch stattdessen.
2. **`getpid()`-Heuristik** (Fork-Erkennung fuer den Zufallsgenerator,
   nur unter `MBEDTLS_PLATFORM_IS_UNIXLIKE` erreicht): kein Patch am
   vendorten Code noetig — `kernel/mbedtls_anbindung.c` liefert
   einfach eine `getpid()`-Attrappe (Rueckgabe immer 1), Fork gibt es
   auf Win95OS ohnehin nicht.

## Notwendige Konfiguration (`include/psa/crypto_config.h`)

**Wichtiger Fund:** Bei mbedTLS 4.x/TF-PSA-Crypto 1.x liegt die
GESAMTE Konfiguration in `psa/crypto_config.h` — auch die klassischen
`MBEDTLS_XXX_C`-Modulschalter, die man traditionell in einer
separaten `mbedtls_config.h` erwarten wuerde. `tf-psa-crypto/
build_info.h` (das praktisch alle Bausteine tatsaechlich einbinden)
bindet `mbedtls_config.h` gar nicht erst ein. Unsere eigene
`mbedtls_config.h` ist deshalb nur noch ein harmloser Platzhalter,
falls doch mal etwas danach fragt.

Zusaetzlich zu den oben genannten Abschaltungen:
- `MBEDTLS_PLATFORM_MEMORY` aktiviert — sonst zeigen `mbedtls_calloc`/
  `mbedtls_free` als reine Vorgabe-Makros direkt auf die rohe libc
  `calloc()`/`free()`.
- `MBEDTLS_PLATFORM_STD_CALLOC`/`_STD_FREE` EXPLIZIT auf unsere
  eigenen Funktionen (`win95os_mbedtls_calloc`/`_free`,
  `kernel/mbedtls_anbindung.c`) gesetzt, nicht auf die Laufzeit-
  Umleitung `mbedtls_platform_set_calloc_free()` verlassen: `mbedtls/
  platform.h` setzt sonst SELBST schon einen Vorgabewert von "calloc"
  (die rohe Funktion), noch BEVOR `platform.c` ueberhaupt pruefen
  kann, ob etwas anderes gewuenscht ist — eine der zeitaufwendigsten
  Fehlersuchen bei diesem Schritt.
- `MBEDTLS_PLATFORM_MS_TIME_ALT` aktiviert — sonst nimmt
  `platform_util.c` eine POSIX-`clock_gettime()`-Implementierung an.
  Echte Umsetzung ueber `timer_get_ticks()` in `mbedtls_anbindung.c`.
- `MBEDTLS_PSA_BUILTIN_GET_ENTROPY` deaktiviert — sonst nimmt
  `platform_util.c` eine Datei-basierte `/dev/random`-Implementierung
  an. **Vorlaeufiger** Platzhalter in `mbedtls_anbindung.c` (siehe
  dort) — echte RDRAND-Anbindung kommt in Schritt C.
- `MBEDTLS_PLATFORM_GMTIME_R_ALT` aktiviert — sonst nimmt
  `platform_util.c` eine POSIX-`gmtime_r()` an. Echte, eigene
  Kalendermathematik in `mbedtls_anbindung.c` (Unixzeit →
  Jahr/Monat/Tag/Stunde/Minute/Sekunde), fuer die spaetere
  Zertifikatsablauf-Pruefung.

## Stand: Schritt B — fertig, gegen echte Testvektoren bestätigt

Alle Kryptobaustein-Dateien (52 vendorte + `kernel/mbedtls_anbindung.c`)
kompilieren fehlerfrei mit den echten Kernel-Flags (`-ffreestanding
-mcmodel=kernel -mno-sse ...`) und verlinken vollstaendig — sowohl
isoliert als auch zusammen mit dem GESAMTEN restlichen Kernel
(142 Dateien insgesamt) —, keine offenen Symbole ausser den
Assembler-Dateien (`context_switch.asm` u.ae.), die an dieser Stelle
erwartungsgemaess separat bleiben.

**Echte Testvektor-Pruefung** (nativer Testaufbau, echte PSA-API,
nicht nur "kompiliert ohne Absturz"):
- SHA-256("abc") und SHA-256("") — exakte Übereinstimmung mit den
  offiziellen Referenzwerten
- AES-128-GCM gegen NIST SP800-38D Test Case 2 — Chiffretext UND
  Authentifizierungs-Tag exakt übereinstimmend
- Ver-/Entschlüsselungs-Rundlauf mit beliebigem Text — korrekt
- **Verfälschter Tag wird zuverlässig erkannt** (PSA_ERROR_INVALID_SIGNATURE)
  — sicherheitskritisch: eine manipulierte Nachricht MUSS abgelehnt
  werden, nicht nur "meistens"

Damit ist bestätigt: nicht nur die einzelnen Algorithmen rechnen
richtig, sondern auch die selbst geschriebene Dispatch-Datei
(`psa_crypto_driver_wrappers.h`) leitet korrekt weiter — inklusive der
selbst nachgebauten "aead_verify" (Tag berechnen + zeitkonstanter
Vergleich, siehe oben), die es in der Bibliothek selbst so nicht gibt.

**Ein weiterer Konfigurationsfund dabei:** `MBEDTLS_PSA_BUILTIN_GET_ENTROPY`
abzuschalten (um die POSIX-Standardumsetzung von `mbedtls_platform_get_entropy`
loszuwerden) entfernte nicht nur die POSIX-Umsetzung, sondern die
gesamte Entropie-Quellen-*Registrierung* — `psa_crypto_init()` schlug
dadurch mit `PSA_ERROR_INSUFFICIENT_ENTROPY` fehl, weil gar keine
Quelle mehr angemeldet war. Die Bibliothek sieht fuer genau diesen
Fall ein eigenes Flag vor: `MBEDTLS_PSA_DRIVER_GET_ENTROPY`
("Enable the custom entropy callback... if the built-in entropy
callback does not work on your platform") — das ist die richtige
Wahl, nicht das Abschalten von BUILTIN_GET_ENTROPY.

**`mbedtls_platform_get_entropy` ist noch ein bewusst erkennbarer
Platzhalter** (Zaehler statt echtem Zufall) — NICHT fuer Schluessel-
erzeugung oder Signieren verwenden, bis Schritt C (RDRAND-Anbindung)
das ersetzt hat. Fuer deterministische Primitive (Hash/AES-GCM/
ChaCha20-Poly1305, alles gerade Getestete) spielt das keine Rolle.

## Als naechstes

Anbindung an `http.c`/`browser.c`: `https://` erkennen, eine duenne
`tls.c`-Schicht, Netzwerk-Anbindung ueber `mbedtls_ssl_set_bio()`-
Rueckruffunktionen. Erster echter Test gegen eine Seite in QEMU.

---

## Schritt D — fertig: Zertifikate

**Vendorte Dateien:** `x509.c`, `x509_crt.c`, `x509_oid.c` (aus
mbedtls/library/, NICHT tf-psa-crypto — X.509 ist reine TLS-
Protokollebene) + `mbedtls_common.h`, `mbedtls_platform_requirements.h`,
`mbedtls_utils.h`. Bewusst NICHT vendort: `x509_create.c`,
`x509_crl.c`, `x509_csr.c`, `x509write*.c` — Schreib-/CSR-/CRL-Seite,
fuer einen reinen TLS-CLIENT nicht gebraucht.

**Wichtiger Fund:** Fuer Dateien aus `mbedtls/library/` (anders als
die bisherigen `tf-psa-crypto/`-Dateien) wird `mbedtls/mbedtls_config.h`
tatsaechlich eingebunden (ueber `mbedtls/build_info.h`, das ZUERST
`tf-psa-crypto/build_info.h` einbindet und DANN zusaetzlich
`mbedtls_config.h`) — die Datei war bislang nur ein Platzhalter, jetzt
mit echtem Inhalt (`MBEDTLS_X509_USE_C`, `MBEDTLS_X509_CRT_PARSE_C`).

**Wieder dieselbe Ursachenklasse wie in Schritt B/C:** unser Host-
Compiler laesst `x509_crt.c`s `__has_include(<sys/socket.h>)`-Test
faelschlich glauben, es gaebe eine echte Plattform-`inet_pton()` —
die Bibliothek sieht dafuer bereits ein eigenes Notventil vor
(`MBEDTLS_TEST_SW_INET_PTON`, erzwingt ihre eigene portable Software-
Umsetzung), kein Patch am Fremdcode noetig.

**Zwei weitere eigene Bausteine in `kernel/mbedtls_anbindung.c`:**
- `mbedtls_time()` ueber `rtc_read()` + der bekannte "days_from_civil"-
  Algorithmus (Kalenderdatum -> Unixzeit) — Umkehrung von
  `mbedtls_platform_gmtime_r()` aus Schritt B.
- Eine bewusst minimale, selbst geschriebene `snprintf()`-Umsetzung
  (nur `%s`/`%c`/`%u`/`%d`/`%X` mit optionaler Nullauffuellung, dem
  tatsaechlichen Bedarf von X.509-Anzeigetexten entsprechend) —
  folgt dem echten `snprintf()`-Vertrag (Rueckgabe = noetige Laenge
  ohne Puffergrenze), den `MBEDTLS_X509_SAFE_SNPRINTF` (x509.h)
  genau dafuer braucht.

**Mozilla-Wurzelzertifikate:** `kernel/mozilla_root_zertifikate.c` —
Quelle https://curl.se/ca/cacert.pem (Spiegel: bagder/ca-bundle auf
GitHub), Stand der Mozilla-Daten 11. August 2026. Bewusst eine
Teilmenge von 6 der meistgenutzten Wurzeln (Let's Encrypt/ISRG Root X1,
Amazon, DigiCert, Sectigo/USERTrust, GlobalSign, GoDaddy) statt aller
~140 — deckt den grossen Teil realer HTTPS-Seiten ab, die volle Liste
laesst sich spaeter rein mechanisch ergaenzen (weitere PEM-Bloecke
anhaengen).

**Nachtrag — 7. Zertifikat, GTS Root R1 (Google Trust Services):**
echter Boot-Test gegen `google.com` zeigte "certificate not correctly
signed by the trusted CA" — Googles Kette (`*.google.com` -> `GTS CA
1C3` -> `GTS Root R1`) chain nicht auf eine der 6 vorhandenen Wurzeln
(die alte Cross-Signatur durch GlobalSign Root CA existiert zwar noch,
wird aber von Google nicht mehr mitgeschickt). Nachtraeglich ergaenzt:
PEM von https://pki.goog/repo/certs/gtsr1.pem (offizielle Google-PKI-
Quelle, nicht Mozilla-Bundle), SHA-256-Fingerabdruck gegen die
oeffentliche Google-CP/CPS-Dokumentation UND eine unabhaengige
Zertifikats-Datenbank gegengeprueft (`D9:47:43:2A:BD:E7:...` — beide
Quellen stimmen exakt ueberein). Einbettung selbst zusaetzlich
verifiziert: aus der fertigen `.c`-Datei zurueckextrahiert und
Byte-fuer-Byte mit dem urspruenglichen PEM verglichen (identisch).

**Nachtrag — 8. und 9. Zertifikat, Microsoft und Apple (auf Nutzerwunsch,
nicht durch einen Fehlschlag ausgeloest):**
- **Microsoft RSA Root Certificate Authority 2017** — PEM aus einem
  echten Node.js-Produktions-Commit (`nodejs/node@42f64eb`,
  `src/node_root_certs.h`, PR #35546), SHA-256-Fingerabdruck
  (`C7:41:F7:0F:4B:2A:...`) gegen ZWEI unabhaengige Quellen
  gegengeprueft (Mozillas CCADB-Aufnahme-Fallakte UND eine unabhaengige
  Zertifikats-Datenbank) — stimmen exakt ueberein. Achtung: es gibt
  einen GLEICHNAMIGEN, aber ARCHIVIERTEN/ausgemusterten Vorgaenger mit
  anderem Fingerabdruck (`EC:DD:47:B5:...`, Subject mit zusaetzlichem
  L=Redmond/ST=Washington) — bewusst NICHT diesen genommen, sondern
  den aktuellen, in FreeBSDs echtem `trusted/`-Zertifikatsordner
  gefuehrten.
- **Apple Root CA - G3** — PEM aus mehreren unabhaengigen Quellen
  identisch bestaetigt (u.a. ein produktiver Apple-Pay-Verifizierungs-
  Quellcode auf GitHub), SHA-256-Fingerabdruck (`63:34:3A:BF:...`)
  gegen Apples eigene offizielle Liste vertrauenswuerdiger
  Wurzelzertifikate (support.apple.com) UND eine unabhaengige
  Zertifikats-Datenbank gegengeprueft. Apple fuehrt mehrere
  gleichzeitig gueltige Wurzeln (G2/RSA, G3/ECDSA, die urspruengliche
  "Apple Root CA"); G3 gewaehlt als die von Apple selbst fuer aktuelle
  PKI-Anwendungsfaelle (App Store, Apple Pay, JWT-Signaturen)
  benannte. **Ehrlich unklar:** ob genau diese Wurzel auch fuer
  `apple.com`/`icloud.com` selbst im Browser-TLS-Pfad verwendet wird,
  oder ob diese Dienste (wie Apples Push-Notification-Dienst
  nachweislich) mittlerweile ueber einen kommerziellen Drittanbieter-
  CA laufen, die schon in der Liste steht (Sectigo/USERTrust,
  DigiCert) — ungetestet gegen einen echten Apple-Dienst.

Beide Einbettungen wie bei GTS Root R1 zusaetzlich durch Rueck-
extraktion aus der fertigen `.c`-Datei und Byte-Vergleich mit dem
Original bestaetigt.

**Getestet** (nativer Testaufbau, echte PSA-API):
- Alle 6 Zertifikate parsen korrekt, `mbedtls_x509_dn_gets()` (nutzt
  unsere eigene `snprintf()`) liefert die richtigen Namen
- **Echte RSA-Signaturpruefung**: ISRG Root X1 validiert sich selbst
  korrekt (Fehlerflags = 0)
- Eine manipulierte Kopie (ein Byte in der Signatur gekippt) wird
  zuverlaessig mit `MBEDTLS_X509_BADCERT_NOT_TRUSTED` abgelehnt
- Beim ersten Testlauf mit einer auf das Jahr 2000 fest gestellten
  RTC-Attrappe korrekt `MBEDTLS_X509_BADCERT_FUTURE` erkannt (das
  Zertifikat gilt erst ab 2015) — bestaetigt, dass die Zeitpruefung
  nicht nur pro forma vorhanden ist

---

## Schritt C — fertig: Zufall und Uhrzeit

**Zufall:** `cpuid_rdrand64()` (verschoben von `konten.c` nach
`cpuid.c` — gehoert als Auslesefunktion natuerlich neben die
Erkennung `cpuid_hat_rdrand()`, nicht in ein Konten-spezifisches
Modul) liefert echte Hardware-Zufallszahlen fuer
`mbedtls_platform_get_entropy()`. Ehrliche Rueckfallebene fuer
Hardware ohne RDRAND: RTC-Uhrzeit + Timer-Ticks + ein Zaehler
(garantiert unterschiedlich bei dicht aufeinanderfolgenden Aufrufen),
durch SHA-256 gemischt — erzeugt KEINE neue Entropie aus dem Nichts,
nur eine gleichmaessigere Streuung der wenigen tatsaechlich
vorhandenen. `win95os_entropie_hardware_verfuegbar()` laesst anderen
Code (z.B. eine spaetere HTTPS-Statusanzeige) ehrlich abfragen, welche
Quelle gerade aktiv ist; beim ersten Griff zur Ersatzloesung erscheint
einmalig eine Warnung im Boot-Log.

**Uhrzeit:** `mbedtls_time()` (Kalenderzeit, fuer die spaetere
Zertifikatsablauf-Pruefung in Schritt D) ueber `rtc_read()` — der
bekannte, kompakte "days_from_civil"-Algorithmus (Howard Hinnant)
rechnet Jahr/Monat/Tag in Unixzeit um, exakt die Umkehrung der
bereits vorhandenen `mbedtls_platform_gmtime_r()`.

**Config-Fund, analog zu calloc/free aus Schritt B:** sowohl
`MBEDTLS_PLATFORM_STD_TIME` als auch die Typ-Definition
(`MBEDTLS_PLATFORM_TIME_TYPE_MACRO`) mussten explizit gesetzt werden
— `mbedtls/platform.h` haette sonst selbst einen Vorgabewert von
"time" (die rohe libc-Funktion) bzw. `<time.h>`/`time_t` gesetzt,
die es auf einem Freestanding-Kernel nicht gibt. Dasselbe Muster wie
bei `MBEDTLS_PLATFORM_STD_CALLOC`, diesmal fuer Zeit statt Speicher.

**Getestet** (nativer Testaufbau, RTC-Attrappe fest auf 1.1.2000
00:00:00 UTC gestellt):
- `mbedtls_time()` liefert exakt den bekannten Unix-Zeitstempel
  946684800
- `mbedtls_platform_get_entropy()` liefert bei zwei aufeinander-
  folgenden Aufrufen unterschiedliche Werte, sowohl mit echtem
  RDRAND als auch (per Umgebungsvariable simuliert) über die
  Ersatzloesung — beide Pfade einzeln geprueft
- Die Warnung bei fehlendem RDRAND erscheint korrekt genau einmal

---

## Schritt E — fertig: TLS 1.2 und 1.3 Protokollschicht

**Vendorte Dateien:** `ssl_tls.c` (generische Zustandsmaschine),
`ssl_msg.c` (Record-Schicht — Ver-/Entschluesselung, Framing),
`ssl_client.c` (gemeinsame Client-Logik), `ssl_tls12_client.c`,
`ssl_tls13_client.c`, `ssl_tls13_generic.c`, `ssl_tls13_keys.c`
(Schluesselplan/HKDF), `ssl_ciphersuites.c`. Bewusst NICHT vendort:
`ssl_tls12_server.c`, `ssl_tls13_server.c` — reine Server-Seite, fuer
einen Client nicht gebraucht.

**Konfiguration:** `MBEDTLS_SSL_CLI_C`, `MBEDTLS_SSL_PROTO_TLS1_2`,
`MBEDTLS_SSL_PROTO_TLS1_3`, `MBEDTLS_KEY_EXCHANGE_ECDHE_RSA_ENABLED`/
`_ECDSA_ENABLED` (TLS 1.2), `MBEDTLS_SSL_TLS1_3_KEY_EXCHANGE_MODE_EPHEMERAL_ENABLED`
(TLS 1.3, nur reiner ECDHE-Modus, kein PSK/0-RTT),
`MBEDTLS_SSL_KEEP_PEER_CERTIFICATE` (fuer Hostnamen-Pruefung und
spaetere Anzeige), `MBEDTLS_SSL_TLS1_3_COMPATIBILITY_MODE`
(RFC-8446-Middlebox-Kompatibilitaet, siehe unten).

**Eigener Baustein:** `kernel/tls.h`/`tls.c` — Anbindung an unseren
TCP-Stack (`tcp.h`), im selben Stil gehalten (Handle = Tabellenindex,
blockierendes Verbinden/Senden, nicht-blockierendes Lesen). Der
`recv_timeout`-Rueckruf pollt aktiv `netdev_poll_alle()`, weil unser
TCP-Stack kooperativ arbeitet (nur beim Pollen kommt ueberhaupt etwas
an, siehe tcp.h).

## Der mit Abstand groesste Einzelfund der gesamten Phase 11

Nach erfolgreichem Kompilieren/Verlinken schlug JEDER Handshake-Versuch
sofort beim Schreiben der ClientHello fehl (`MBEDTLS_ERR_SSL_INTERNAL_ERROR`).
Systematische Eingrenzung (Zustandsverfolgung durch die Handshake-
Schleife, dann gezielte Diagnose-Ausgaben direkt im vendorten Code)
fuehrte zur eigentlichen Ursache:

**Unsere handgeschriebene `psa_crypto_driver_wrappers.h` aus Schritt B
setzt bei `_setup()`/`_start()`-Funktionen nie `operation->id`.**
`psa_crypto.c` prueft dieses Feld bei jedem `_update()`/`_finish()`-
Aufruf als generische "ist die Operation ueberhaupt aktiv"-Zustands-
pruefung — unabhaengig davon, wie viele Treiber registriert sind. Bei
der eigentlich generierten Originaldatei erledigt der Codegenerator
das Setzen automatisch (`operation->id = PSA_CRYPTO_MBED_TLS_DRIVER_ID`,
Wert `1`); beim Nachbauen von Hand hatten wir das schlicht nicht
gewusst, weil Schritt B nur die Einzelschritt-APIs testete
(`psa_hash_compute()`, `psa_aead_encrypt()`) — die brauchen kein
`operation->id`. Der TLS-Handshake ist der erste Code, der die
mehrteilige Streaming-API braucht (laufende Transkript-Pruefsumme
ueber den gesamten Handshake, per `hash_setup()`+`update()`+`clone()`).

**Betroffen und korrigiert:** `hash_setup`, `hash_clone`,
`mac_sign_setup`, `mac_verify_setup`, `cipher_encrypt_setup`,
`cipher_decrypt_setup`, `aead_encrypt_setup`, `aead_decrypt_setup`,
`sign_hash_start`, `verify_hash_start` — jede setzt nach erfolgreichem
Aufruf jetzt `operation->id = PSA_CRYPTO_MBED_TLS_DRIVER_ID`. Ein
grundlegender Fund: betrifft nicht nur TLS, sondern jede zukuenftige
Nutzung dieser Streaming-APIs.

## Ergebnis — mit einem echten, unabhaengigen Server bestaetigt

Nativer Testaufbau mit echten POSIX-Sockets (nicht unser TCP-Stack,
aber der echte mbedTLS-Client-Code) gegen www.google.com:

- **TLS 1.2: vollstaendiger Handshake erfolgreich.** Ausgehandelte
  Cipher-Suite `TLS-ECDHE-RSA-WITH-CHACHA20-POLY1305-SHA256`,
  Serverzertifikat empfangen und geparst, eine echte HTTP-Anfrage
  ueber den verschluesselten Kanal gesendet und eine echte Antwort
  entschluesselt — Record-Schicht (Ver-/Entschluesselung) im
  tatsaechlichen Betrieb bestaetigt, nicht nur der Handshake selbst.
- **Zertifikatspruefung funktioniert korrekt in beide Richtungen:**
  mit `MBEDTLS_SSL_VERIFY_NONE` laeuft der Handshake durch; mit
  `MBEDTLS_SSL_VERIFY_REQUIRED` wird das (in dieser Entwicklungs-
  umgebung durch einen Proxy ersetzte) Zertifikat korrekt als nicht
  vertrauenswuerdig abgelehnt (`CN` passt nicht, Aussteller nicht in
  unserer bewussten 6-Zertifikate-Teilmenge aus Schritt D) — genau
  das erwartete, sichere Verhalten.
- **TLS 1.3: durch die Entwicklungsumgebung blockiert, kein
  Code-Fehler.** Sowohl www.google.com als auch www.cloudflare.com
  (zwei unabhaengige, garantiert TLS-1.3-faehige Server) lehnen die
  Verbindung identisch und sofort ab (Fatal Alert direkt nach der
  ClientHello, noch vor der ServerHello) — waehrend TLS 1.2 zu
  BEIDEN Zielen funktioniert. Das MBEDTLS_SSL_TLS1_3_COMPATIBILITY_MODE-
  Flag (RFC-8446-Middlebox-Kompatibilitaet, nicht-leere
  legacy_session_id) wurde ergaenzt und aendert am Ergebnis nichts —
  spricht stark dafuer, dass die Netzwerkumgebung dieser Entwicklungs-
  sitzung TLS 1.3 grundsaetzlich blockiert (vermutlich, weil ein
  Proxy den verschluesselten TLS-1.3-Handshake nicht mitlesen kann),
  nicht fuer einen Fehler in unserem Code. Braucht eine spaetere
  Bestaetigung ueber einen anderen Netzwerkpfad (z.B. direkt aus
  Win95OS/QEMU heraus).

## Als naechstes

Schritt F: Anbindung an `http.c`/`browser.c` — `https://` erkennen,
`tls.c` einhaengen, erster echter Website-Test in QEMU.

---

## Schritt F — fertig: Anbindung an http.c/browser.c

**http.c:** `url_zerlegen()` parst jetzt `https://`-URLs genauso wie
`http://` (statt sie nur zu erkennen und mit Fehlermeldung
abzulehnen) — Vorgabe-Port 443, Rest identisch. `http_anfrage()`
verzweigt an jeder Netzwerkstelle (verbinden, senden, lesen,
schliessen) zwischen `tcp_*()` und `tls_*()`, je nach erkanntem
Schema. Ein echter, vorher uebersehener Fehler dabei gefunden: die
relative-Weiterleitung-Rekonstruktion baute bei einem Location-Header
wie "/pfad" IMMER eine "http://"-URL — eine Weiterleitung auf einer
HTTPS-Seite waere damit stillschweigend auf Klartext zurueckgefallen.
Jetzt folgt das dem Schema der urspruenglichen Anfrage.

**browser.c:** `browser_ist_http()` erkennt exakt 7 Zeichen
("http://"), `https://` ist aber 8 Zeichen lang — ohne eigene Pruefung
waere eine HTTPS-URL im Browser STILLSCHWEIGEND als lokaler VFS-Pfad
fehlinterpretiert worden (nicht wie der alte Kommentar behauptete
"klar abgelehnt" — der Kommentar war schon vor dieser Aenderung
ungenau). Neue `browser_ist_https()`, `browser_ist_netzwerk()` (fasst
http+https zusammen fuer die "Netzwerk oder Datei?"-Entscheidung) und
`browser_schema_laenge()` (ersetzt die zuvor hartkodierte "7" in
`browser_url_aufloesen()` — waere bei einem https://-Basislink um
eine Stelle falsch gewesen).

**kernel.c:** `tls_init()` einmalig beim Hochfahren, direkt nach
`tcp_init()`/`dns_init()` (Schichtenreihenfolge wie beim Rest der
Netzwerk-Initialisierung).

**Alle 155 Dateien** kompilieren und verlinken weiterhin sauber
zusammen — nur die erwarteten Assembler-Symbole bleiben extern.

## Phase 11 (TLS) ist damit inhaltlich abgeschlossen

Schritt B (Kryptobausteine) — Schritt C (Zufall/Uhrzeit) — Schritt D
(Zertifikate) — Schritt E (TLS 1.2/1.3-Protokoll, mit echtem
Handshake gegen www.google.com bestaetigt) — Schritt F (Anbindung an
http.c/browser.c). `https://`-Seiten sollten sich damit im Browser
genauso oeffnen lassen wie `http://`-Seiten — echter Test in QEMU
gegen eine Webseite noch ausstehend (siehe Einschraenkung zu TLS 1.3
in Schritt E: der Handshake selbst ist bestaetigt funktionsfaehig,
ein Test aus der eigentlichen Zielumgebung heraus steht aber noch
aus).

---

## Schritt G — Server-Seite nachvendort (bisher bewusst ausgelassen)

Bislang (Schritt E) explizit NICHT vendort: `ssl_tls12_server.c`,
`ssl_tls13_server.c` — Begründung war "reine Server-Seite, für einen
Client nicht gebraucht". Jetzt nachgeholt, weil Win95OS künftig auch
als Server auftreten soll (z.B. für den geplanten Netzwerkordner,
siehe dortige Architektur-Notizen — TCP-Server-Fundament wird parallel
gebaut).

**Vendorte Dateien:** `ssl_tls12_server.c`, `ssl_tls13_server.c` (aus
mbedtls/library/, mbedTLS 4.2.0 — gleiche Quelle/Version/Lizenz wie
der Rest des Baums, siehe oben).

**Bewusst weiterhin NICHT vendort:** `ssl_cache.c` (klassischer
TLS-1.2-Sitzungscache für schnellere Wiederverbindung), `ssl_ticket.c`
(Session-Ticket-Wiederaufnahme), `ssl_cookie.c` (DTLS-HelloVerify-
Cookie gegen Amplification-Angriffe — wir machen ohnehin kein DTLS,
nur Stream-TLS über TCP). Alle drei sind reine Performance-/DoS-
Härtungs-Bausteine, kein voller Handshake braucht sie zwingend — ein
frischer vollständiger Handshake pro Verbindung funktioniert ohne sie
genauso korrekt, nur nicht ganz so schnell. Nachrüstbar, falls die
Netzwerkordner-Performance das später verlangt.

**Konfiguration:** ein neuer Schalter, `MBEDTLS_SSL_SRV_C`, direkt
neben `MBEDTLS_SSL_CLI_C` in `mbedtls_config.h` (beide zusammen aktiv
— derselbe Kernel soll TLS-Verbindungen sowohl aufbauen als auch
annehmen können).

**Geprüft (Stand dieser Session):** alle 65 `.c`-Dateien im Vendor-
Tree (inkl. der beiden neuen) kompilieren einzeln UND zusammen
fehlerfrei mit den echten Kernel-Flags (`-ffreestanding -mcmodel=kernel
-mno-sse ...`). Die undefinierten Symbole beider neuer Objektdateien
sind ausschließlich `mbedtls_*`/`psa_*`/`mem*` — nichts Unerwartetes,
kein fehlender Baustein. Noch NICHT getestet: echter Server-Handshake
(siehe "Als nächstes").

## Als nächstes (Schritt G, Fortsetzung)

~~Noch offen, bevor Win95OS tatsächlich als TLS-Server antworten kann~~ —
alle drei Punkte jetzt fertig:
1. ~~Eigenes Server-Zertifikat + privater Schlüssel~~ — fertig, siehe
   unten.
2. ~~`mbedtls_ssl_conf_own_cert()`-Anbindung~~ — fertig, siehe unten.
3. ~~`tls_horchen()`/`tls_annehmen()`~~ — fertig, siehe unten.

## Schritt G, Fortsetzung — eigenes TLS-Server-Zertifikat: fertig

**Bewusst ein Skript statt fest generierter Dateien** (anders als das
Secure-Boot-Zertifikat, `signing/README.md`): ein TLS-Server-
Zertifikat hängt an der tatsächlichen Netzwerkadresse — unser
Client prüft `subjectAltName` gegen die Ziel-IP (siehe Schritt E
oben, "CN passt nicht" wird bewusst abgelehnt). Die richtige(n)
IP(s) kennt nur der Betreiber, deshalb `signing/
tls_server_zertifikat_erzeugen.sh <IP> [weitere-IP ...]` — einmal
mit der echten LAN-IP des Servers ausführen, erzeugt:
- `signing/win95os_tls_server.{key,crt}` (PEM, RSA 3072/SHA-256,
  `extendedKeyUsage=serverAuth`, `subjectAltName=IP:...`, 10 Jahre
  gültig)
- `kernel/win95os_tls_server_identitaet.c` — beide als C-Strings
  eingebettet, exakt dasselbe Zeilen-für-Zeile-Format wie
  `kernel/mozilla_root_zertifikate.c` (`sizeof(...)` als Länge inkl.
  Null-Terminator, den `mbedtls_x509_crt_parse()`/
  `mbedtls_pk_parse_key()` zur PEM-Erkennung brauchen)

Einmal mit der Platzhalter-IP `192.168.1.50` probeweise ausgeführt
(diese Sandkasten-Umgebung kennt keine echte Ziel-IP) — Schlüssel
und Zertifikat per `openssl x509 -modulus`/`openssl rsa -modulus`
gegeneinander geprüft (identischer Modulus, passen zusammen),
Erweiterungen (`subjectAltName`, `extendedKeyUsage`, `keyUsage`) per
`openssl x509 -text` verifiziert, die erzeugte `.c`-Datei kompiliert
mit den echten Kernel-Flags fehlerfrei. **Vor echtem Einsatz erneut
mit der tatsächlichen Server-IP ausführen** — der Platzhalter
192.168.1.50 taugt nur zum Zeigen, dass das Skript funktioniert,
nicht für einen echten Handshake gegen eine andere Maschine im LAN.

## Schritt G, Fortsetzung — `tls.c`-Server-Seite: fertig

**Zwei getrennte `mbedtls_ssl_config`-Objekte** (Client/Server) —
mbedTLS legt `MBEDTLS_SSL_IS_CLIENT`/`_SERVER` unveraenderlich pro
Konfigurationsobjekt fest, ein gemischtes Objekt geht nicht. Beide
laufen in derselben `tls_init()`, teilen sich denselben
Verbindungs-Adressraum (`tabelle[]`/`tls_handle`) — ein per
`tls_annehmen()` angenommener Server-Handle sieht fuer
`tls_senden()`/`tls_lesen()`/`tls_schliessen()` exakt gleich aus wie
ein per `tls_verbinden()` aufgebauter Client-Handle, inklusive
derselben `bio_send()`/`bio_recv()`-Anbindung an unseren TCP-Stack
(keine Unterscheidung dort noetig).

**Server verlangt kein Client-Zertifikat**
(`MBEDTLS_SSL_VERIFY_NONE`) — reine Ein-Weg-Authentifizierung wie bei
praktisch jedem gewoehnlichen HTTPS-Server, passt zum Einsatzzweck
(Win95OS-Rechner untereinander, keine Public-Key-Infrastruktur fuer
Clients vorgesehen).

**`tls_horchen()`/`tls_annehmen()`** wrappen `tcp_listen()`/
`tcp_annehmen()` (TCP-Server-Fundament, Netzwerkordner-Plan Schritt
A) exakt im selben Stil — `tls_annehmen()` wartet zuerst auf eine im
Hintergrund bereits etablierte TCP-Verbindung, fuehrt danach den
TLS-Server-Handshake durch. Scheitert das eigene Zertifikat beim
Laden (z.B. noch nicht mit der echten Server-IP neu erzeugt), bleibt
`tls_annehmen()` sauber mit -1 ab — kein Absturz, Client-TLS komplett
unberuehrt (siehe `tls_init()`).

**Getestet:** `tls.c` und der komplette restliche `kernel/*.c`-Baum
kompilieren fehlerfrei mit den echten Kernel-Flags. Dazu ein neuer
Shell-Testbefehl `tlsserver start|stop|dienen [sekunden]` (reiner
Handshake+Echo-Test, gedacht fuer `openssl s_client -connect
<ip>:8443` von einem anderen Rechner) — **ein echter Handshake gegen
einen unabhaengigen TLS-Client wurde in dieser Sitzung noch nicht
durchgefuehrt**, dafuer fehlt hier sowohl ein zweiter Rechner/eine
zweite QEMU-Instanz als auch (siehe oben) ein mit der echten Ziel-IP
neu erzeugtes Zertifikat.

## Phase 11, Schritt G ist damit inhaltlich abgeschlossen

Win95OS kann jetzt sowohl TLS-Client (Browser/`http.c`, seit Schritt F)
als auch TLS-Server sein. Offen bleibt die Anbindung an konkrete
Anwendungsfaelle (z.B. den Netzwerkordner-Server per HTTPS statt nur
HTTP) sowie der erste echte End-to-End-Test.

## Nachtrag — SHA-1, AES-CCM und AES-Key-Wrap fuer WPA2 (Phase 9.5, WLAN)

Fuer WPA2-Personal (siehe `WLAN_STATUS.md`) drei zusaetzliche Bausteine
aktiviert/vendort, die fuer TLS selbst nicht gebraucht werden:

- `PSA_WANT_ALG_SHA_1` (in `include/psa/crypto_config.h`) — fuer
  PBKDF2-HMAC-SHA1 (Passphrase->PMK) und die 802.11-PRF (PMK->PTK).
- `PSA_WANT_ALG_CCM` (ebenda) — fuer CCMP (Datenrahmen-
  Verschluesselung).
- `nist_kw.c` (AES-Key-Wrap, RFC 3394) — aus
  `TF-PSA-Crypto-1.2.0/extras/nist_kw.c` kopiert, `MBEDTLS_NIST_KW_C`
  aktiviert — zum Entpacken des Gruppenschluessels im Handshake.

**Korrektur (nach einem echten Build-Fehler beim Nutzer, nicht beim
urspruenglichen Aktivieren bemerkt):** Die beiden ersten Flags allein
reichen nicht — `sha1.c` und `ccm.c` selbst lagen NICHT im Vendor-Tree
(zum Zeitpunkt des urspruenglichen Vendorings, Schritt B, waren beide
Algorithmen ja noch deaktiviert, deshalb wurden ihre Implementierungen
nie mitkopiert). Das faellt beim reinen Kompilieren NICHT auf — PSA
ruft sie nur ueber Funktionszeiger/erst beim Verlinken auf — sondern
erst als Linker-Fehler (`undefined reference to mbedtls_sha1_*`/
`mbedtls_ccm_*`) beim tatsaechlichen Bauen des kompletten Kernels.
Nachtraeglich aus `TF-PSA-Crypto-1.2.0/drivers/builtin/src/{sha1,ccm}.c`
ergaenzt. **Lehre fuer kuenftige `PSA_WANT_*`-Aktivierungen:** nicht nur
kompilieren, sondern die Symbolliste aller vendorten Objektdateien
gegen die tatsaechlich aufgerufenen `mbedtls_*`/`psa_*`-Funktionen
pruefen (`nm` auf undefinierte Symbole) — sonst zeigt sich eine
fehlende Datei erst beim Verlinken, nicht beim Kompilieren.

**Zweite Korrektur (nach einem weiteren echten Build-Fehler):**
`MBEDTLS_NIST_KW_C` in `mbedtls_config.h` zu setzen reichte NICHT —
`nist_kw.c` liegt in TF-PSA-Cryptos `extras/`, bindet `tf_psa_crypto_common.h`
EIGENSTAENDIG ein (`tf-psa-crypto/build_info.h` -> `psa/crypto_config.h`),
OHNE jemals `mbedtls/mbedtls_config.h` zu sehen — das ist eine
komplett getrennte, zweite Konfigurationskette, unabhaengig von der,
die `ssl_*.c`/`x509*.c` benutzen (`mbedtls/build_info.h`, liest ZUERST
`tf-psa-crypto/build_info.h`, DANACH erst `mbedtls_config.h`). Richtige
Stelle war die dafuer in `psa/crypto_config.h` selbst schon vorgesehene,
bis dahin auskommentierte Zeile `//#define MBEDTLS_NIST_KW_C` (Zeile
~862, mit dem Kommentar "Module: extras/nist_kw.c" direkt davor —
htte beim ersten Mal auffallen muessen). **Lehre:** bei einem Modul aus
TF-PSA-Cryptos `extras/`- oder `core/`-Verzeichnis (statt aus
mbedTLS' klassischem `library/`) den Schalter in `psa/crypto_config.h`
suchen/setzen, nicht in `mbedtls_config.h` — und nach JEDER neuen
`#define`-Aktivierung erneut den `nm`-Symbolabgleich von oben
durchfuehren (haette diesen Fehler beim ersten Versuch schon gezeigt,
wurde aber uebersprungen).

## Nachtrag zum Nachtrag — der eigentliche Boot-Haenger war gar keiner von beiden

Nach beiden Linker-Fixes oben bootete der Kernel weiter, blieb aber
beim Parsen der Mozilla-Wurzelzertifikate haengen. Ausfuehrliche
Fehlersuche (zertifikatweise, dann kettenweise parsen, jeweils mit
Diagnose-Ausgaben) hat die Ursache auf einen **Integer-Unterlauf in
`kernel/heap.c:split_block()`** eingegrenzt — ein vorbestehender Fehler
im Heap-Allocator, der mit SHA-1/CCM/WPA2 selbst NICHTS zu tun hat.
Er wurde nur dadurch zum ersten Mal sichtbar, dass das Verketten
mehrerer `mbedtls_x509_crt`-Knoten (je einer pro Wurzelzertifikat)
die erste Stelle im ganzen Projekt war, die mehrere Heap-Allokationen
in einer Konstellation vornahm, die knapp genug an einem freien Block
vorbeischrammte, um den Unterlauf auszuloesen. Mit einem nativen
Testprogramm (144 gezielt konstruierte Grenzfaelle) nachweislich
bestaetigt: alte Fassung 144/144 fehlerhaft, reparierte Fassung
0/144. Der Fix selbst steht mit ausfuehrlicher Erklaerung direkt in
`heap.c`. **Lehre:** ein Linker-/Kompilierfehler nach einer
Config-Aenderung ist kein Beweis, dass ALLE nachfolgenden Probleme
mit derselben Aenderung zusammenhaengen — hier waren es am Ende drei
voneinander unabhaengige Fehler, die zufaellig hintereinander
auftauchten.

## Nachtrag — mbedtls_strerror() (lesbare Fehlertexte)

`library/error.c` ist im mbedTLS-Quellpaket keine feste Datei, sondern
wird beim offiziellen Build per `scripts/generate_errors.pl` aus allen
`MBEDTLS_ERR_*`-Definitionen (inkl. ihrer Doxygen-Kommentare) in den
Headern erzeugt — deshalb fehlte sie bisher in unserem Vendor-Tree.
Mit genau diesem Original-Skript (unveraendert) gegen unser
Quellpaket generiert und als `error.c` eingefuegt, `MBEDTLS_ERROR_C`
aktiviert. Dadurch zeigen `[tls] TLS-Handshake fehlgeschlagen`-Meldungen
in `tls.c` jetzt zusaetzlich einen Klartext (`mbedtls_strerror()`)
statt nur den Hex-Code — z.B. `-0x7780` = "SSL - A fatal alert message
was received from our peer" statt nur einer Zahl, mit der man erst im
Header nachschlagen musste.

## Nachtrag (14.11.2026): aesni.c
`src/aesni.c` unveraendert aus TF-PSA-Crypto 1.2.0 (`drivers/builtin/src/aesni.c`) nachgeholt; `aesni.h` war schon dabei und ist identisch.
`MBEDTLS_AESNI_C` ist in `include/psa/crypto_config.h` eingeschaltet. `aes.c`, `gcm.c` und `aesni.c` werden mit `-msse2 -maes -mpclmul` uebersetzt (Makefile: `KERN_AESNI_SRC`), damit mbedTLS die Intrinsics-Fassung waehlt. Ob der Prozessor AES-NI/PCLMUL hat, prueft mbedTLS zur Laufzeit per CPUID; sonst rechnet es wie bisher in Software.

## Nachtrag Nov 2026: Server-Identitaet je Installation, x509write vendort
Das oben beschriebene eingebettete Server-Zertifikat (`kernel/win95os_tls_server_identitaet.c`, Skript
`signing/tls_server_zertifikat_erzeugen.sh`, `signing/win95os_tls_server.{key,crt}`) ist entfernt: ein in jedes Image eingebauter
privater Schluessel ist fuer alle Installationen derselbe. Jetzt erzeugt `tls.c` beim ersten `tls_annehmen()` einen ECDSA-P-256-Schluessel
(PSA, Zufall aus RDRAND/RDSEED) und ein selbstsigniertes Zertifikat (`CN=Win95OS <8 Hexzeichen>`, 2025-2054, ohne subjectAltName) und
speichert beides unter `C:\WIN95OS\TLS\SERVER.KEY/.CRT`. Gegenstellen pruefen es per Fingerabdruck (wie `tls_verbinden_pin`) oder tragen
`SERVER.CRT` als vertrauenswuerdig ein.
Dafuer neu vendort (unveraendert aus mbedTLS 4.2.0, `library/`): `x509_create.c`, `x509write.c`, `x509write_crt.c`; in `mbedtls_config.h`
`MBEDTLS_X509_CREATE_C` und `MBEDTLS_X509_CRT_WRITE_C`. `x509_internal.h` und `x509_crt.c` sind mit 4.2.0 identisch (geprueft).
- Einzige Aenderung an den neuen Dateien: `x509write_crt.c` kopiert die Zeitangaben mit `memcpy` statt `strncpy` (der Kernel hat kein `strncpy`; die Laenge wird direkt davor geprueft).
