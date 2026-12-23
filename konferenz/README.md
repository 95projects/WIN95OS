# Win95OS conference – server / Win95OS-Konferenz – Server

The server passes picture, sound and messages on within a room. It runs on a computer
of your choice (Python 3 and OpenSSL are enough, standard library only), stores nothing
on disk and connects to no other service. You create the certificate yourself.

Der Server reicht Bild, Ton und Meldungen innerhalb eines Raums weiter. Er läuft auf
einem Rechner deiner Wahl (Python 3 und OpenSSL genügen, nur Standardbibliothek),
speichert nichts auf der Platte und verbindet sich mit keinem anderen Dienst. Das
Zertifikat erzeugst du selbst.

## Setting up / Einrichten

```
./konferenz_zertifikat.sh 192.168.1.20 konferenz.mein-heim.example
python3 konferenz_server.py --port 8443
```

1. `konferenz_zertifikat.sh` creates `zertifikat.pem` and `schluessel.pem`
   (self-signed, valid 10 years) for the given addresses and prints the SHA-256
   fingerprint. `schluessel.pem` never leaves the computer.
2. `konferenz_server.py` prints the same fingerprint at start and reports every
   joining/leaving of a room.

1. `konferenz_zertifikat.sh` erzeugt `zertifikat.pem` und `schluessel.pem` (selbst
   signiert, 10 Jahre gültig) für die genannten Adressen und gibt den
   SHA-256-Fingerabdruck aus. `schluessel.pem` verlässt den Rechner nicht.
2. `konferenz_server.py` gibt beim Start denselben Fingerabdruck aus und meldet jedes
   Betreten/Verlassen eines Raums.

## Joining / Teilnehmen

- **Win95OS:** start the program *Konferenz* (KONFERENZ.ELF), enter the server
  (`address` or `address:port`, 8443 if none is given), room name and your name, then
  *Join room*. The first time, the program shows the fingerprint of
  the certificate presented; only after *Yes* is it remembered in `C:\KONFERENZ.DAT`
  and the connection made. After that every connection requires exactly this
  fingerprint. If it differs, the program does not connect but asks.
- **Browser:** open `https://<address>:8443/`. The browser reports that it does not know
  the self-made certificate; whether it continues anyway is decided there. Enter room
  name and name, *Beitreten* (join); sending camera and sound is one tick box each
  (without a tick: watch/listen only).
- Whoever enters the same room name is in the same room. The room name is the only
  access condition.

- **Win95OS:** Programm *Konferenz* (KONFERENZ.ELF) starten, Server (`Adresse` oder
  `Adresse:Port`, ohne Angabe 8443), Raumname und Namen eintragen, *Raum betreten*.
  Beim ersten Mal zeigt das Programm den Fingerabdruck des vorgelegten Zertifikats; erst
  nach *Ja* wird er in `C:\KONFERENZ.DAT` gemerkt und verbunden. Danach verlangt jede
  Verbindung genau diesen Fingerabdruck. Weicht er ab, wird nicht verbunden, sondern
  gefragt.
- **Browser:** `https://<Adresse>:8443/` öffnen. Der Browser meldet, dass er das selbst
  erzeugte Zertifikat nicht kennt; ob er trotzdem fortfährt, entscheidest du dort.
  Raumname und Namen eingeben, *Beitreten*; Kamera und Ton senden ist je ein Häkchen
  (ohne Häkchen: nur zusehen/zuhören).
- Wer denselben Raumnamen eingibt, ist im selben Raum. Der Raumname ist die einzige
  Zugangsbedingung.

## From outside your own network / Von außerhalb des eigenen Netzes

The server then needs an address reachable from outside and a port forwarding in the
router (port 8443 to the server computer). You set up both yourself; the program uses
no relay service.

Der Server braucht dann eine von außen erreichbare Adresse und eine Portweiterleitung
im Router (Port 8443 auf den Server-Rechner). Beides richtest du selbst ein; das
Programm benutzt keinen Vermittlungsdienst.

## Protocol / Protokoll

WebSocket over TLS / WebSocket über TLS: `wss://<address>/ws?raum=<room>&name=<name>`

Binary messages, first byte = type. Server → participant: `0x12` own ID; `0x10 id name`
participant here; `0x11 id` participant gone; `0x20 id <JPEG>` picture; `0x21 id <PCM>`
sound. Participant → server: `0x20 <JPEG>`, `0x21 <PCM>` (the server inserts the sender
ID). Sound: 16 bit little-endian, mono, 16 kHz. Picture: one JPEG per message (320×240
works well; Win95OS sends the camera's smallest MJPEG mode from 320 pixels width).
`0x30` (text) is passed on but not used by any program yet.

Binäre Nachrichten, erstes Byte = Typ. Server → Teilnehmer: `0x12` eigene ID;
`0x10 id name` Teilnehmer da; `0x11 id` Teilnehmer weg; `0x20 id <JPEG>` Bild;
`0x21 id <PCM>` Ton. Teilnehmer → Server: `0x20 <JPEG>`, `0x21 <PCM>` (der Server setzt
die Absender-ID ein). Ton: 16 Bit little-endian, mono, 16 kHz. Bild: ein JPEG je
Nachricht (320×240 passt gut; Win95OS sendet den kleinsten MJPEG-Modus der Kamera ab
320 Pixel Breite). `0x30` (Text) wird weitergereicht, aber noch von keinem Programm
benutzt.

## Tests

`tests/wsclient.py` (test participant, counts messages per sender) and
`tests/browser_test.py` (Chromium with fake camera/microphone, Playwright) – both
assume `127.0.0.1:8443` and room `test`.

`tests/wsclient.py` (Testteilnehmer, zählt Nachrichten je Absender) und
`tests/browser_test.py` (Chromium mit Fake-Kamera/-Mikrofon, Playwright) – beide gehen
von `127.0.0.1:8443` und Raum `test` aus.
