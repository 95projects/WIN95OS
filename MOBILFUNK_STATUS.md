# Mobilfunk (Smartphone-Prototyp) — Stand

Dieses Dokument sagt ehrlich, was gebaut ist und was nur nach der Spezifikation geschrieben und **nicht an echter Hardware geprueft** ist.

## Stufe 1: Modem-Treiber (Dez 2026)

Dateien: `kernel/modem.c`, `kernel/modem.h`, `kernel/modem_at.h` (Rechenteil), Erweiterung von `kernel/usb_seriell.c`,
Tests `tools/modem_at_test.c`, Simulator `tools/modem_sim.py`.

- **Transport:** `usb_seriell.c`. Neu: Hersteller-Schnittstellen (Klasse FF) mit Bulk-Paar werden uebernommen, wenn ein Geraet
  mindestens zwei davon hat (Modems haben mehrere: Diagnose, GPS, AT ...). Weitere CDC-ACM-/Hersteller-Schnittstellen desselben
  Geraets werden als eigene Plaetze uebernommen. `usb_net` wird danach weiter fuer dasselbe Geraet gefragt, sodass eine
  Netzwerk-Schnittstelle (ECM/NCM/RNDIS) des Moduls nicht verloren geht. Modem-Schnittstellen belegen Plaetze von hinten
  (USB-COM8 abwaerts); das Terminal zeigt nur USB-COM1 bis USB-COM4 und blendet vom Modem belegte aus.
- **AT-Schnittstelle:** wird durch Ausprobieren gefunden: jede nicht geoeffnete serielle USB-Schnittstelle bekommt einmal
  `AT` + CR (115200 Baud, DTR gesetzt); antwortet sie mit `OK`, wird sie das Modem. Das gilt auch fuer fremde serielle Geraete
  (z. B. Arduino-Platinen koennen durch die DTR-Leitung neu starten).
- **Befehle:** Warteschlange mit Zeitgrenzen je Befehlsart, Endergebnisse OK/ERROR/+CME ERROR/+CMS ERROR/NO CARRIER/BUSY,
  Eingabeaufforderung `> ` fuer SMS-Text (nach AT+CMGS), unaufgeforderte Meldungen RING, +CLIP, +CMTI, +CREG, +CEREG.
- **Zustand:** SIM (+CPIN), Signal (+CSQ, Balken 0-5), Netz (+CREG, +CEREG, +COPS), Modellname (AT+CGMM). Abfrage alle 5 Sekunden.
  Nach "SIM bereit": +CLIP=1, +CMGF=0, +CNMI=2,1,0,0,0, +CREG=1, +CEREG=1.
- **Nur Standard-AT-Befehle** (3GPP TS 27.007 / 27.005). Keine Herstellerbefehle.
- **Datenverbindung:** nicht ueber PPP; das Modul muss als ECM/NCM/RNDIS-Netzwerkgeraet erscheinen (`usb_net.c`).
- **Datenschutz:** IMEI, IMSI, ICCID und eigene Nummer werden vom Treiber nicht abgefragt und nirgends protokolliert. Die
  Debug-Ausgabe auf der seriellen Konsole nennt nur Zustandszahlen und den Netznamen.

### Getestet
- Host-Test `tools/modem_at_test.c`: Zeilenleser, Klassifizierung, +CSQ, +CREG/+CEREG, +CPIN, +COPS, +CLIP, +CMTI, Fehlertexte (alles ok).
- QEMU (qemu-xhci + `usb-serial` + `tools/modem_sim.py`): AT-Schnittstelle wird gefunden, Zustand mit SIM bereit, SIM-PIN
  verlangt und SIM fehlt stimmt; kein PANIC. QEMU `usb-serial` verhaelt sich wie ein FTDI-Chip (zwei Statusbytes je Paket).

### Nicht getestet (nur nach Spezifikation)
- Alles an echter Hardware (SIM7600G-H-M.2, Waveshare-Platine). Wie die AT-Schnittstelle dort tatsaechlich gefunden wird
  (Reihenfolge der Schnittstellen, DTR-Verhalten) ist offen.
- Netzwerk-Schnittstelle des Moduls zusammen mit den seriellen Schnittstellen auf demselben Geraet.
- +CMTI-/RING-Ereignisse im Zusammenspiel mit den spaeteren Stufen (SMS, Anrufe).

## Stufe 2: Mobilfunk-Dienst und Oberflaeche

Dateien: `kernel/mobilfunk.c/.h` (Dienst), `kernel/mobilfunk_ui.c` (Fenster), Syscalls 237-244 in
`kernel/syscall_gui.c`, Wrapper in `userlib/w95lib.c/.h`, Symbol `SYM_MOBILFUNK` in `kernel/symbole.c`.

Was es gibt:
- Systemsteuerung "Mobilfunk" (klassisches Applet): Modul, SIM-Status, Netz (2G/3G/4G/5G), Signalbalken,
  PIN eingeben (maskiert), PIN vergessen, APN aendern, Datenverbindung ein/aus, optional PIN speichern.
- IMEI, IMSI, ICCID und eigene Nummer nur hinter "Details >>". Sie stehen in keinem Protokoll
  und werden beim Schliessen des Fensters verworfen.
- Tray-Symbol (Signalbalken, linkes Extra-Symbol). Es erscheint nur, wenn ein Modul gefunden wurde.
  Ein Klick oeffnet die Systemsteuerung "Mobilfunk".
- Desktop-Verknuepfung "Mobilfunk" (Rechtsklick > Neue Verknuepfung): gleicher Eintrag in `eingebaut[]` und
  `prog_namen[]` wie die uebrigen eingebauten Programme, dasselbe 32-px-Symbol wie das Applet.
- Eingehender Anruf: klassisches Fenster "Anruf" mit Annehmen/Abweisen. Angenommen wird nur durch den Nutzer.
  Das Fenster schliessen legt nicht auf. Eingehende SMS: Fenster "Neue SMS" (nur die Anzahl, kein Inhalt).
- Syscalls: Status, PIN, SMS senden/Ergebnis/holen/loeschen, Anruf, Einstellungen.
  Installierte (eingeschraenkte) Programme erhalten dafuer einen Fehler; eingebaute und portable Programme nicht.

Ehrlich gesagt:
- Eine gespeicherte PIN liegt unverschluesselt in `C:\WIN95OS\SYSTEM\MOBIL.CFG`. Das steht auch im Fenster.
- Die PIN-Eingabe verlangt 4 bis 8 Ziffern. Beim letzten Versuch (laut AT+CPINR) steht ein Hinweis im Fenster.
  Der PUK laesst sich hier nicht eingeben.
- Nichts davon wurde an echter Hardware geprueft. Getestet nur gegen `tools/modem_sim.py` in QEMU
  (qemu-xhci + usb-serial): PIN-Ablauf, Netzanzeige, Details, Anrufdialog (RING/+CLIP), Verknuepfung, Tray-Symbol.
- Nicht getestet: echte SMS-Postfachdaten (der Simulator liefert ein leeres AT+CMGL), Datenverbindung (AT+CGACT),
  Sprachverbindung. Notrufe sind nicht geprueft.
- SMS-Inhalte und Nummern gehen in kein Protokoll. Die Verarbeitung der SMS-PDUs kommt mit dem Programm Telefon (Stufe 3).

## Stufe 3: Programm Telefon (Dez 2026)

Das Programm **Telefon** (userprog/telefon.c) hat die Bereiche Anrufen, SMS und Anrufliste. Es steht unter Start > Programme > Zubehoer, in der
Schnellstart-Leiste der eingebauten Programme und per Win+R / "Ausfuehren" (Name "Telefon" oder "Phone"), auch unter der Richtlinie EinfacherDesktop.
Jede Tastenkombination gibt es zusaetzlich als Knopf (Symbolleiste aus leiste.h).

**Einbau.** TELEFON.ELF steckt fest in KERNEL.BIN (kernel/telefon_blob.asm, incbin) und wird mit dem vorhandenen ELF-Lader aus dem Speicher gestartet
(`elf_load_and_run_speicher`, nur die Quelle ist eine andere). Es liegt nicht unter C:\Programme oder C:\Pakete. Rechte: wie ein Programm von C:\.
Die Richtlinie "Programm gesperrt" gilt weiter.

**Dateien (Klartext, im Ordner des angemeldeten Benutzers).**
- NACHRICHTEN.SMS: Kopfzeile `WIN95OS-SMS 1`, je Zeile `art|status|JJJJMMTTHHMM|nummer|text`, hoechstens 200 Nachrichten.
- ANRUFE.DAT: Kopfzeile `WIN95OS-ANRUFE 1`, je Zeile `art|stempel|nummer|dauer`, hoechstens 100 Eintraege.
- Beides ist **unverschluesselt**: Nummern und Nachrichtentexte stehen lesbar in diesen Dateien. In Protokollen stehen weder Nummern noch SMS-Inhalte.
- Doppelklick auf eine .SMS-Datei im Explorer oeffnet das Telefon im Bereich SMS (eigenes Symbol, Zuordnung ueber explorer_zuordnung()).
  Laeuft das Telefon schon, wird nur sein Fenster nach vorn geholt und ein Hinweis gezeigt.

**SMS.** Berechnung nach 3GPP TS 23.038 / 23.040 in userlib/smskern.h (GSM-7 mit Erweiterungstabelle, UCS-2, verkettete SMS mit 153 bzw. 67 Zeichen je Teil).
Gesendet wird nur auf Knopfdruck. Fehler des Moduls (+CMS ERROR) erscheinen als Klartext. Eine empfangene SMS wird auf dem Modul erst geloescht, nachdem sie
sicher in NACHRICHTEN.SMS steht. Unvollstaendige verkettete SMS und nicht lesbare (z. B. binaere) Nachrichten bleiben auf dem Modul.
Das kleine Fenster "Neue SMS" hat einen Knopf "Oeffnen", der das Telefon startet.

**Anrufe.** Nur ueber AT-Befehle (ATD, ATA, AT+CHUP); Win95OS leitet keinen Ton durch. Notrufnummern werden wie jede Nummer gewaehlt;
Notrufe sind **nicht geprueft**, das steht dauerhaft im Fenster. Namen kommen lesend aus dem Adressbuch des Benutzers.
Ein eingehender Anruf zeigt weiter das klassische Fenster "Anruf" mit Annehmen / Abweisen.

**Geprueft.** Host-Test der SMS-Berechnung gegen eine unabhaengige Python-Umsetzung (tools/smskern_test.c, 281 Pruefungen).
QEMU gegen tools/modem_sim.py (Empfang, Senden, Loeschen auf dem Modul, eingehender Anruf, Annehmen, Anrufliste, .SMS im Explorer).
**Nicht an echter Hardware geprueft.**

## Aufwachen aus dem Standby (Dez 2026)
Optionen "Bei Anruf aus dem Standby aufwecken" und "Auch bei SMS aufwecken" (beide aus) in der Systemsteuerung. Beschreibung, Grenzen und Teststand: `RUHEZUSTAND_STATUS.md`. Ungetestet auf echter Hardware.
