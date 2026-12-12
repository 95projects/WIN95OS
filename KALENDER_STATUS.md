# Kalender (userprog/kalender.c, 04.10.)

ELF-Programm `C:\Programme\KALENDER.ELF`, Rechenteil in `userlib/kalenderkern.h` (am PC gegen Python getestet:
`tools/kalender_test.c`, 25.933 Tage 1990-2060: Wochentag und ISO-Kalenderwoche fehlerfrei, Ostern und Feiertage fehlerfrei).

- Monatsansicht (Woche ab Montag), ISO-Kalenderwochen, heutiger Tag rot umrahmt, Wochenende/Feiertage rot.
- Feiertage: nur bundesweit einheitliche (Neujahr, Karfreitag, Ostersonntag/-montag, 1. Mai, Himmelfahrt,
  Pfingstsonntag/-montag, 3. Oktober, 1./2. Weihnachtstag). Keine Landesfeiertage (bewusste Vereinfachung).
  Faellt Himmelfahrt auf den 1. Mai (2008), steht "Tag der Arbeit".
- Termine: Textdatei, eine Zeile je Termin `JJJJ-MM-TT Text`, `0000-MM-TT` = jedes Jahr (Geburtstage).
  Standard `C:\KALENDER.KAL`, Doppelklick auf eine `.KAL`-Datei im Explorer oeffnet diese (explorer_datei_oeffnen + "Bekannt:"-Hinweis ergaenzt).
  Wird bei jeder Aenderung gespeichert; schlaegt das Speichern fehl, wird die Aenderung zurueckgenommen und gemeldet.
- Nicht lesbare Zeilen werden beim Laden gemeldet (und gehen beim naechsten Speichern verloren). Ist die Datei zu gross (>400 Termine), nur Ansicht.
- Tasten (alle auch als Knopf): Pfeile Tag/Woche, Strg+Pfeile Monat/Jahr, `,` `.` Monat, `h`/Pos1 heute, `n`/Enter neuer Termin
  (Strg+J = jaehrlich), Tab naechster Termin des Tages, Entf loeschen (zweimal), `v`/`f` vorheriger/folgender Tag mit Termin (bis 10 Jahre), `g` gehe zu Datum.
  Maus: Tag anklicken, Doppelklick = neuer Termin, Termin anklicken; Mausrad = Woche.
- Neuer Systemaufruf `SYS_DATUM` (143) / `datum_zeit()` in w95lib: liest die Systemuhr (RTC).
- Zeitraum 1900-2200.
