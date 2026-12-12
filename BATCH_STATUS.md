# Batchdateien (.BAT / .CMD)

Stand: Phase 9. Code: `kernel/batch.c`, Anbindung in `kernel/shell.c` (Fehlerlevel, Warten auf
Rueckfragen, Skript-Suche), `kernel/explorer.c` (Doppelklick).

## Aufruf
- Doppelklick im Explorer: Eingabeaufforderung oeffnet im Ordner der Datei, die Datei laeuft.
- In der Eingabeaufforderung: `name`, `name.bat`, `name.cmd` (eingebaute Befehle haben Vorrang).
- Esc bricht ab. `pause` wartet auf eine Taste.

## Unterstuetzt
`@`, `echo on|off|Text|.`, `rem`, `::`, `:marke`, `goto marke|:eof`, `set`, `set NAME=`, `set /a`
(+ - * / % und Klammern, `+=` usw.), `if [not] exist|defined|errorlevel|a==b|equ neq lss leq gtr geq`
(`/i`), `for %%x in (Liste)` (mit `*` und `?`), `for /l`, `call datei` / `call :marke`, `shift`,
`pause`, `title`, `start`, `exit /b [n]`. Platzhalter `%1`-`%9`, `%*`, `%NAME%`, `%ERRORLEVEL%`,
`%CD%`, `%RANDOM%`, `%~dp0 %~n0 %~x0 %~nx0 %~f0 %~1`, `%%`.
Alle anderen Zeilen gehen an die Eingabeaufforderung — Warnstufen und Kontenrechte gelten damit
wie bei Handeingabe; der Interpreter wartet auf deren Rueckfragen.

## Grenzen (ehrlich)
- Keine Klammerbloecke `( ... )`, kein `else`: die Datei bricht mit Meldung ab.
- Kein `for /f`, `for /d`, `set /p`; `setlocal`/`endlocal` wirkungslos (Variablen global, bleiben
  bis zum Schliessen der Eingabeaufforderung).
- `%ERRORLEVEL%` ist eine Naeherung: eingebaute Befehle liefern keinen Rueckgabewert, deshalb wird
  er 1, wenn die Ausgabe eine Fehlermeldung enthaelt ("nicht gefunden", "Fehler", ...).
- Dateien bis 16 KB, Zeilen bis 255 Zeichen, bis 4 ineinander aufgerufene Dateien, 32 Variablen.
- Ein Programm (.ELF), das in der Batchdatei gestartet wird, laeuft parallel weiter; es wird nicht
  abgewartet.

## Geprueft
- Der Interpreter (`batch.c`) wurde auf dem Entwicklungsrechner gegen Attrappen von Shell und
  Dateisystem mit einem Testskript durchgespielt (Variablen, Rechnen, if/goto-Schleife, for mit
  Platzhaltern und /l, call mit Marke und Datei, %~-Formen, pause, Abbruch bei fehlender Marke und
  bei Klammerbloecken). Auf echter Hardware / im laufenden Kernel NICHT geprueft.

## Doppelklick-Erkennung (Explorer)
Neu: `.BAT .CMD` (Batch), `.WPD` (WordPad), Textformate im Editor: `.MD .C .H .JS .CSS .JSON .XML .CSV
.PY .SH .REG .PS1 .VBS`. Diese Skripte werden NICHT ausgefuehrt, nur angezeigt. Der Hinweis
"Bekannt: ..." fuer unbekannte Endungen ist ergaenzt und bricht jetzt um.
