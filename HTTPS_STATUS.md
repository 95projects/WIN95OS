# HTTPS-Haertung – Status

## Ausgangslage
HTTP lief, HTTPS zu echten Seiten (Google, Amazon, …) nicht. Kein Internet in der Entwicklungsumgebung → Nachstellung in QEMU gegen eine lokale PKI
(Root → Intermediate → Leaf, Server mit python/openssl, lokaler DNS fuer `*.test`, Win95OS vertraut dem Test-Root nur im Testbau). Rig: `tools/tls_test/`.

## Gefundene und behobene Fehler
1. **Kein SNI** (Ursache fuer fast alle echten Seiten): `MBEDTLS_SSL_SERVER_NAME_INDICATION` fehlte in der gekuerzten Konfiguration. Zusatz: Extended Master Secret, Encrypt-then-MAC.
2. Weiterleitungen: relative, `//`, `?`-only; Fragmente; `../`. Lange URLs (Pfad 1600).
3. Antworten mit Status ≠ 200 oder gekuerzt wurden verworfen → jetzt angezeigt mit Hinweis.
4. Fehlermeldungen leer → konkrete Texte (Zertifikat abgelaufen/Name/nicht vertraut, DNS, Verbindung, Handshake, keine Antwort).
5. Adressleiste ohne Schema → `https://`.
6. Heap quadratisch (130 s fuer 1,2 MB) → neuer Allocator; Heap 16 MB reichte nicht → 64 MB-Stufe, DOM-Attribute dynamisch.

6b. UTF-8-Seiten erschienen mit kaputten Umlauten ("espaÃ±ol") → Umwandlung nach Latin-1 (`html_utf8_nach_latin1`), mehr Entities.

## Getestet (QEMU, virtio-net)
**Echte Seiten:** pypi.org (Fastly, SNI, echte Kette) und registry.npmjs.org liefen in QEMU (die Sandbox erlaubt nur wenige Domains; google/amazon/wikipedia sind gesperrt).
HTTPS mit Kette, Redirects (alle Arten), abgelaufenes/falsches/unbekanntes Zertifikat (Meldung), abgebrochene Verbindung, 404 mit Inhalt, 1,2-MB-Seite (Aufbau ca. 2 s, Scrollen), Adressvervollstaendigung, Boot ohne Regression.

## Nicht getestet / bekannte Grenzen
- google.com, amazon.de, wikipedia u. a. (in der Sandbox gesperrt) und echte Hardware. SNI-Fix und Fehlermeldungen sind aber genau der in QEMU reproduzierte Fall.
- Falsche RTC-Uhr auf echter Hardware laesst Zertifikate „noch nicht gueltig/abgelaufen“ erscheinen (Meldung nennt das Datum).
- Keine Cookies, kein JavaScript: Einwilligungsseiten, Logins, Bot-Schutz (Amazon 503) und JS-only-Seiten gehen nicht.
- Keine Zertifikatsausnahme-Oberflaeche. Link-Klick auf relative Links nach Redirect nur per Logik geprueft, nicht im GUI.
- Bekannt: Symbolleistenknoepfe „Neu laden“/„Favorit“ ueberlappen (vorbestehend).
