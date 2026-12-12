# Win95OS-Konferenz — Server

Der Server reicht Bild, Ton und Meldungen innerhalb eines Raums weiter. Er laeuft auf einem Rechner deiner Wahl
(Python 3 und OpenSSL genuegen, nur Standardbibliothek), speichert nichts auf der Platte und verbindet sich mit
keinem anderen Dienst. Das Zertifikat erzeugst du selbst.

## Einrichten
1. `./konferenz_zertifikat.sh 192.168.1.20 konferenz.mein-heim.example`
   erzeugt `zertifikat.pem` und `schluessel.pem` (selbst signiert, 10 Jahre gueltig) fuer die genannten Adressen
   und gibt den SHA-256-Fingerabdruck aus. `schluessel.pem` verlaesst den Rechner nicht.
2. `python3 konferenz_server.py --port 8443`
   gibt beim Start denselben Fingerabdruck aus und meldet jedes Betreten/Verlassen eines Raums.

## Teilnehmen
- **Win95OS:** Programm *Konferenz* (KONFERENZ.ELF) starten, Server (`Adresse` oder `Adresse:Port`, ohne Angabe 8443),
  Raumname und Namen eintragen, *Raum betreten*. Beim ersten Mal zeigt das Programm den Fingerabdruck des vorgelegten
  Zertifikats; erst nach *Ja* wird er in `C:\KONFERENZ.DAT` gemerkt und verbunden. Danach verlangt jede Verbindung
  genau diesen Fingerabdruck. Weicht er ab, wird nicht verbunden, sondern gefragt.
- **Browser:** `https://<Adresse>:8443/` oeffnen. Der Browser meldet, dass er das selbst erzeugte Zertifikat nicht
  kennt; ob er trotzdem fortfaehrt, entscheidest du dort. Raumname und Namen eingeben, *Beitreten*; Kamera und Ton
  senden ist je ein Haekchen (ohne Haekchen: nur zusehen/zuhoeren).
- Wer denselben Raumnamen eingibt, ist im selben Raum. Der Raumname ist die einzige Zugangsbedingung.

## Von ausserhalb des eigenen Netzes
Der Server braucht dann eine von aussen erreichbare Adresse und eine Portweiterleitung im Router (Port 8443 auf den
Server-Rechner). Beides richtest du selbst ein; das Programm benutzt keinen Vermittlungsdienst.

## Protokoll (WebSocket ueber TLS, `wss://<Adresse>/ws?raum=<Raum>&name=<Name>`)
Binaere Nachrichten, erstes Byte = Typ. Server -> Teilnehmer: `0x12` eigene ID; `0x10 id name` Teilnehmer da;
`0x11 id` Teilnehmer weg; `0x20 id <JPEG>` Bild; `0x21 id <PCM>` Ton; Teilnehmer -> Server: `0x20 <JPEG>`,
`0x21 <PCM>` (der Server setzt die Absender-ID ein). Ton: 16 Bit little-endian, mono, 16 kHz. Bild: ein JPEG je
Nachricht (empfohlen: 320x240; Win95OS sendet den kleinsten MJPEG-Modus der Kamera ab 320 Pixel Breite).
`0x30` (Text) wird weitergereicht, aber noch von keinem Programm benutzt.

## Tests
`tests/wsclient.py` (Testteilnehmer, zaehlt Nachrichten je Absender) und `tests/browser_test.py` (Chromium mit
Fake-Kamera/-Mikrofon, Playwright) — beide gehen von `127.0.0.1:8443` und Raum `test` aus.
