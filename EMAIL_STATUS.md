# E-Mail-Programm (EMAIL.ELF)

Outlook-aehnliches Programm: verbindet sich ueber IMAP (Abruf) und SMTP (Senden) mit einem Postfach, zeigt Ordner, Nachrichtenliste und Text.

## Dateien
- `userprog/email.c` - Oberflaeche (Postfach, Schreiben, Konten, Dialoge), Netz-Anbindung an `netz_*`
- `userlib/maillib.h` - Bibliothek ohne libc: Base64/Quoted-Printable/UTF-8/Latin-1/modifiziertes UTF-7, MIME-Baum lesen (RFC 2047, HTML -> Text,
  Anhaenge), IMAP-Client, SMTP-Client, Nachricht bauen
- Systemaufrufe 190/191 (`netz_verbinden_pruef_start`, `netz_fehler`), 192/193 (`netz_klartext_start`, `netz_hochstufen_start`; STARTTLS: erst nur TCP, dann TLS auf derselben Verbindung; Kernel: `tls_klartext_verbinden`, `tls_hochstufen`): TLS mit Pruefung der Zertifikatskette und des Hostnamens gegen die eingebetteten Wurzeln
- Konfiguration: `C:\EMAIL.CFG` (Text; Kennwort im Klartext, wenn gespeichert - sonst wird beim Verbinden gefragt)
- Explorer: Doppelklick auf `.EML` oeffnet die Datei in EMAIL.ELF

## Bedienung (jede Taste auch als Knopf in der Leiste)
Strg+R Abrufen, Strg+N Neu, Strg+A Antworten, Strg+E Allen, Strg+W Weiterleiten, Entf Loeschen, Strg+U gelesen/ungelesen, Strg+F Suchen (auf dem Server),
Strg+M aeltere Nachrichten, Strg+T Anhaenge (speichern), Strg+S Nachricht als .EML, Strg+O .EML oeffnen, Strg+K Konten, F1 Hilfe.
Schreiben: Tab naechstes Feld, Strg+Enter Senden, Strg+T Anhang, Strg+D Anhang entfernen, Esc Abbrechen.

## Konten und Anbieter
Vorbelegt (IMAP 993 / SMTP 465, TLS ab der ersten Zeile): Gmail, GMX, Posteo, mailbox.org, T-Online, Fastmail, Yahoo; iCloud (IMAP 993, SMTP 587 STARTTLS); Proton Bridge (STARTTLS 1143/1025); beliebige eigene Server. Je Konto waehlbar: TLS direkt oder STARTTLS (`imap_sicherheit=`/`smtp_sicherheit=` in EMAIL.CFG). Eine Verbindung ganz ohne Verschluesselung gibt es nicht.
- Gmail, Yahoo, Fastmail: nur mit App-Kennwort (das normale Kennwort lehnen die Server ab). GMX: IMAP muss im Konto freigeschaltet sein.
- iCloud: App-spezifisches Kennwort. Proton: nur ueber die Proton Bridge, die auf einem Rechner im Netz laufen und fuer das Netz freigegeben sein muss; Benutzername/Kennwort stehen in der Bridge. Das Bridge-Zertifikat ist selbst erzeugt: beim ersten Mal erscheint der Fingerabdruck zur Rueckfrage, danach wird nur noch er geprueft.
- **Nicht moeglich**: OAuth2 (Microsoft-Privatkonten Outlook.com/Hotmail/Live; Google ohne App-Kennwort). Das Konto-Fenster sagt das bei diesen Adressen.
- STARTTLS: Ein Zertifikatsfehler im Pruefmodus fuehrt zu genau einer Wiederholung im Messmodus mit Rueckfrage (Fingerabdruck). Getestet nur gegen einen Test-Server mit vorgeschaltetem STARTTLS-Proxy (IMAP + SMTP, Anmelden, Lesen, Senden, Kopie ablegen), nicht gegen echte Anbieter oder eine echte Proton Bridge.

## Zertifikate
Normal wird die Kette gegen die eingebetteten Wurzeln und der Hostname geprueft. Schlaegt das mit einem Zertifikatsfehler fehl (oder ist der Server eine IP-Adresse),
zeigt das Programm Grund und SHA-256-Fingerabdruck und fragt; bei "Vertrauen" wird der Fingerabdruck im Konto gespeichert und danach nur noch er geprueft.
Aendert er sich, fragt das Programm erneut. "Zertifikate vergessen" im Konto-Fenster loescht die gespeicherten Fingerabdruecke.

## Verhalten im Einzelnen
- Liste: die neuesten 150 Nachrichten, Strg+M laedt weitere 150 aeltere. Nachrichten werden bis 8 MB geholt (Rest abgeschnitten, mit Hinweis), Anhaenge bis 8 MB zusammen beim Senden.
- Lesen: Text; HTML-Mails werden in Text umgewandelt (keine Bilder, kein Layout, mit Hinweis). Anhaenge: Liste, Speichern mit Dateidialog (Namensvorschlag im 8.3-Format,
  weil das Dateisystem keine langen Namen liest).
- Loeschen: in den Papierkorb-Ordner des Kontos (erkannt ueber das SPECIAL-USE-Attribut oder gaengige Namen); ohne Papierkorb oder im Papierkorb selbst endgueltig. Immer mit Rueckfrage.
- Senden: Text plus Anhaenge (multipart/mixed, 7bit oder UTF-8/Base64), Empfaenger An/Cc/Bcc. Danach Kopie in "Gesendet" (APPEND), ausser bei Gmail (legt sie selbst ab).
  Datum steht mit "-0000" im Kopf (Zone unbekannt, die Systemuhr hat keine). Entwuerfe werden nicht gespeichert; Weiterleiten nimmt Anhaenge der Originalnachricht nicht mit (steht im Text).
- Fehler: ein Satz sichtbar, Serverantworten und technische Einzelheiten hinter "Details >>".
- Jede Netzoperation hat 45 s Zeitlimit je Antwort; Esc bricht ab.

## Nicht vorhanden
Ordner anlegen/verschieben/umbenennen, Markieren mit Stern, Regeln, Adressbuch-Anbindung, Kalender, Entwuerfe, Bilder/Layout in HTML-Mails, Signaturen, S/MIME/PGP,
mehrere Konten gleichzeitig verbunden, Hintergrund-Abruf/Benachrichtigung (Abruf nur auf Knopfdruck), POP3.

## Getestet
- Host (Linux): MIME-Dekodierung gegen die Python-`email`-Bibliothek an einem Korpus aus Test-Mails (QP/Base64, Latin-1/UTF-8/cp1252, multipart, geschachtelt, rfc822, HTML, abgeschnitten),
  IMAP gegen einen Test-Server (Anmeldung PLAIN/LOGIN, Ordner mit UTF-7, Bereichsabruf, Literale, Suche, Flags, Loeschen, APPEND), SMTP gegen einen Test-Server (Ablehnung je Empfaenger, falsches Kennwort, Anhaenge),
  erzeugte Nachrichten von Python wieder gelesen; Fuzzing mit ASAN/UBSAN ohne Befund.
- QEMU (Win95OS-Image, e1000/virtio, DHCP, Nutzer-Netz): kompletter Ablauf gegen die Test-Server hinter selbst signiertem TLS auf 10.0.2.2:993/465 - Zertifikats-Rueckfrage und Speichern des Fingerabdrucks,
  Anmeldung, Ordnerliste, 150 Nachrichten, Lesen, Suche, Anhang speichern (byte-identisch), Loeschen in den Papierkorb, Antworten, Neu mit Anhang, Senden (Test-Server nahm die Nachricht korrekt an),
  Kopie in Gesendet, .EML speichern und oeffnen, Konto-Fenster mit Erstkonto.
- **Nicht getestet**: gegen einen echten Anbieter (Gmail, GMX, Posteo ...) - die Sandbox hat keinen Zugang zu deren Servern. Die Protokollabfolge entspricht RFC 3501/4954/5321 und den
  dokumentierten Servereinstellungen, aber Eigenheiten echter Server (z. B. Gmail-Ordnernamen, Antwortformate, Ratenbegrenzung, Anmeldeschutz des Anbieters) sind ungeprueft.
  Ebenfalls nicht: echte Hardware, Anbieter-Zertifikatsketten gegen die eingebetteten Wurzeln.

## Konten-Fenster: Pruefungen
- Meldet sich auf dem IMAP-Port ein SMTP-Server (220) oder POP3-Server (+OK), sagt die Fehlermeldung das ausdruecklich.
- "Fertig" prueft Ports (IMAP 25/465/587, SMTP 993/143/995/110) und vertauschte Servernamen; der Nutzer entscheidet ("Trotzdem speichern" / "Zurueck").
- Anbieter-Voreinstellung und Benutzername werden auch beim Verlassen des Adressfeldes per Klick/Enter und bei "Fertig" ergaenzt, wenn die Server leer sind.
- Gmail: nur mit App-Kennwort (2-Faktor noetig); normales Kennwort und OAuth2 gehen nicht.

## Google-Anmeldung (OAuth2 / XOAUTH2)
- Konten-Fenster, Knopf "Mit Google anmelden (OAuth2)". Gebraucht wird ein eigener OAuth-Client (Typ Desktop-App, Bereich https://mail.google.com/) aus der Google Cloud Console; Client-ID und -Secret werden abgefragt und im Konto gespeichert.
- Ablauf: Browser oeffnet die Google-Anmeldeseite (Systemaufrufe oauth_start/oauth_ergebnis/oauth_ende, kernel/oauth_fang.c). Die Weiterleitung nach http://127.0.0.1 wird abgefangen, nicht geladen; es gibt keinen lauschenden Anschluss. Danach Token-Austausch ueber HTTPS bei oauth2.googleapis.com (PKCE-Methode "plain").
- C:\EMAIL.CFG: google_client, google_secret, google_token (Aktualisierungs-Token, Klartext).
- Vor jeder Verbindung wird ein Zugriffstoken geholt; IMAP "AUTHENTICATE XOAUTH2", SMTP "AUTH XOAUTH2" (maillib.h: ein "Kennwort" mit fuehrendem \x01 ist ein Token).
- Grenzen: Ohne Pruefung durch Google bleibt der Client im Testmodus; Aktualisierungs-Tokens laufen dann nach 7 Tagen ab (Anmeldung erneuern). Nicht gegen echtes Google getestet (Sandbox ohne Zugang).

## Microsoft-Anmeldung (Outlook.com / Hotmail / Live)
- Gleicher Ablauf wie bei Google, Anbieter wird aus Adresse/IMAP-Server erraten (Konto-Datei: google_anbieter=microsoft).
- Endpunkte: login.microsoftonline.com/consumers/oauth2/v2.0/authorize und /token; Bereiche IMAP.AccessAsUser.All, SMTP.Send, offline_access; Weiterleitung http://localhost (Port beliebig). Oeffentlicher Client, kein Secret; die Client-ID stammt aus einer eigenen App-Registrierung im Azure-Portal (persoenliche Microsoft-Konten zugelassen).
- Voreinstellung "Outlook.com": IMAP outlook.office365.com:993 (TLS), SMTP smtp-mail.outlook.com:587 (STARTTLS).
- Microsoft tauscht Aktualisierungs-Tokens teilweise aus; ein neues Token wird sofort in C:\EMAIL.CFG gespeichert.
- Nicht gegen echtes Microsoft getestet.
