# Retro Watch protocol / Retro-Watch-Protokoll

**The binding specification is not in this repository.** It is `docs/protokoll-v1.md` in the watch repository https://github.com/95projects/WATCH95OS . Win95OS follows it and only refers to it, so that there is one version.

**Die verbindliche Spezifikation steht nicht in diesem Repository.** Sie ist `docs/protokoll-v1.md` im Uhr-Repository https://github.com/95projects/WATCH95OS . Win95OS richtet sich danach und verweist nur darauf, damit es nur eine Fassung gibt.

## Where it is implemented here / Wo Win95OS es umsetzt

| File / Datei | Content / Inhalt |
|---|---|
| `kernel/uhr_protokoll.h` | frame, CRC, time, transliteration to ASCII / Rahmen, CRC, Zeit, Umschreiben nach ASCII |
| `kernel/uhr.c` | Bluetooth LE central, requests and replies / Zentrale, Anfragen und Antworten |
| `userprog/uhr.c` | program Watch / Programm Uhr |
| `tools/bt_dongle/uhr_peer.py` | simulated watch for QEMU / nachgebildete Uhr für QEMU |

## Win95OS specifics / Besonderheiten von Win95OS

- The watch gets local time; Win95OS converts. / Die Uhr bekommt Ortszeit; Win95OS rechnet um.
- A message is transliterated to ASCII (ä → ae). If that is more than 64 characters, nothing is sent and the program says so. / Eine Meldung wird nach ASCII umgeschrieben (ä → ae). Sind das mehr als 64 Zeichen, wird nichts gesendet, und das Programm sagt es.
- The program can hold 8 alarms, as the protocol allows. A watch may accept fewer (the current firmware: one) and reports that. / Das Programm kann 8 Wecker führen, so viele wie das Protokoll. Eine Uhr darf weniger annehmen (die jetzige Firmware: einen) und meldet das.

## Pairing and keys / Kopplung und Schlüssel

Pairing is started only by the user in Control Panel → Bluetooth. The pairing key is stored in `C:\WIN95OS\SYSTEM\BLUETOOTH.CFG` **unencrypted**: whoever can read that file can read the key. Keys are not written to any log and are not shown anywhere. The device address is shown only behind "Details >>".

Gekoppelt wird nur, wenn der Nutzer es in Systemsteuerung → Bluetooth anstößt. Der Kopplungsschlüssel liegt **unverschlüsselt** in `C:\WIN95OS\SYSTEM\BLUETOOTH.CFG`: wer die Datei lesen kann, kann den Schlüssel lesen. Schlüssel kommen in kein Log und werden nirgends angezeigt. Die Geräteadresse steht nur hinter „Details >>“.

## What is tested / Was getestet ist

**Only in QEMU**: against a simulated watch (`tools/bt_dongle/uhr_peer.py`, built on Google Bumble), and against the logic of the real firmware running on the development computer (`UHR_FIRMWARE=…/build/wirt`, built with `make wirt` in the watch repository). The simulated adapter reports encryption as successful **without checking the key**, so reconnecting with a stored key is **untested**. Nothing has been tested with a real watch or a real Bluetooth adapter.

**Nur in QEMU**: gegen eine nachgebildete Uhr (`tools/bt_dongle/uhr_peer.py`, auf Google Bumble) und gegen die Logik der echten Firmware, die auf dem Entwicklungsrechner läuft (`UHR_FIRMWARE=…/build/wirt`, gebaut mit `make wirt` im Uhr-Repository). Der nachgebildete Adapter meldet die Verschlüsselung als gelungen, **ohne den Schlüssel zu prüfen**; das Wiederverbinden mit gespeichertem Schlüssel ist deshalb **ungetestet**. Mit einer echten Uhr oder einem echten Bluetooth-Adapter ist nichts getestet.

Host test / Host-Test:

```
gcc -O2 -Wall -Ikernel -o /tmp/uhr_protokoll_test tools/uhr_protokoll_test.c && /tmp/uhr_protokoll_test
```
