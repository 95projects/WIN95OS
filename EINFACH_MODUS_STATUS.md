# Richtlinien fuer einfache Konten (Einfach-Modus) - Status

## Schluessel (Registry, DWORD 1 = aktiv; Listen REG_MULTI_SZ)
Pfade: `HKLM\SOFTWARE\Policies\Win95OS\<Bereich>` (alle Konten) und `HKCU\Software\Policies\Win95OS\<Bereich>` (nur das angemeldete Konto; aendern darf nur ein Administrator).

| Bereich | Wert | Art | Wirkung |
|---|---|---|---|
| System | NurErlaubteProgramme | DWORD | nur Programme aus ErlaubteProgramme starten (nur Standard-/Gastkonten) |
| System | ErlaubteProgramme | Liste | z.B. `Editor`, `Paint`, `SNAKE.ELF` (Anzeigename oder ELF-Name, ".ELF" egal) |
| System | GesperrteProgramme | Liste | wie bisher; gilt jetzt auch fuer eingebaute Programme per Anzeigename |
| System | EinfacherDesktop | DWORD | Startmenue > Programme zeigt nur Zubehoer, Explorer, Browser (nur Standard-/Gastkonten) |
| System | Bildschirmzeit | DWORD | Minuten pro Tag, 0/fehlt = unbegrenzt (nur Standard-/Gastkonten) |
| Browser | NurErlaubteWebseiten | DWORD | nur Adressen aus ErlaubteWebseiten laden |
| Browser | ErlaubteWebseiten | Liste | Rechnername, z.B. `example.com` (gilt auch fuer www.example.com und Unterseiten) |
| Browser | GesperrteWebseiten | Liste | Rechnername wie oben |

Dazu die bisherigen: KeinCmd, KeinTaskManager, KeinAusfuehren, KeineSystemsteuerung, KeineSuche, KeinRegistryEditor, KeinBrowser (Bereich System).

## Regeln pro Konto (dritte Ebene)
Neben `HKLM\SOFTWARE\Policies\Win95OS\<Bereich>` (alle Konten) und `HKCU\Software\Policies\Win95OS\<Bereich>` (Konto des Administrators selbst) gibt es:
`HKLM\SOFTWARE\Policies\Win95OS\Konten\<Kontoname>\System` und `...\Konten\<Kontoname>\Browser` - gilt nur, wenn genau dieses Konto angemeldet ist. Schreiben darf nur ein Administrator (liegt unter HKLM).
Alle Werte und Listen der Tabelle oben gibt es dort ebenfalls. Eine Richtlinie gilt, wenn sie auf einer der drei Ebenen gesetzt ist; bei der Bildschirmzeit gewinnt die genaueste Ebene (Konto, dann Benutzer, dann Computer).
Im Editor: Knopf "Konto..." oeffnet eine Auswahl der vorhandenen Konten (Systemaufruf SYS_KONTEN 211, userlib: `konto_name(index, name, max)`, liefert nur Namen und Kontoart aus SYSTEM.DAT) oder Namenseingabe (Gross-/Kleinschreibung egal; ein unbekannter Name wird mit Hinweis akzeptiert); die dritte Spalte "Konto" und die Listen ("Gilt fuer: Konto") betreffen dann nur dieses Konto.

## Verhalten
- Administratoren (und "Ohne Anmeldung") sind von NurErlaubteProgramme, EinfacherDesktop und Bildschirmzeit ausgenommen: sie koennen so jede Richtlinie zuruecknehmen. Die Sperrlisten und Webseiten-Regeln gelten fuer alle.
- gpedit.elf wird nie gesperrt.
- Gesperrtes zeigt einen Hinweis, der sagt, was gesperrt ist und wo ein Administrator es aendert.
- Bildschirmzeit: pro Konto gezaehlt (HKCU\Software\Win95OS\Bildschirmzeit: Datum, Sekunden). Hinweis 5 Minuten vor Ablauf; bei Ablauf Hinweis, nach 10 Sekunden Abmeldung (Profil wird gesichert). Danach erneut angemeldet: gleicher Hinweis und Abmeldung am selben Tag.
- Webseiten: geprueft wird die Adresse der Seitennavigation (Adressleiste, Links, Formulare) und die Adresse nach Weiterleitungen. Bilder/Skripte anderer Rechner auf einer erlaubten Seite werden weiter geladen. Lokale Seiten und `player:`-Adressen sind nicht betroffen.
- Die Spalte "Benutzer" im Editor gilt nur fuer das Konto des Administrators selbst. Fuer einzelne Standardkonten ist die Spalte "Konto" gedacht, fuer alle zusammen die Spalte "Computer".

## Getestet (QEMU)
- gpedit.elf: 11 Richtlinien-Zeilen, 4 Listen-Reiter, Hinzufuegen-Dialog, Zahleneingabe, englische Texte.
- Webseiten: NurErlaubteWebseiten + Eintrag example.com; Adresse http://example.org zeigt den Hinweis.
- Testbuild (jedes Konto als Standardkonto behandelt, danach entfernt): vereinfachtes Startmenue, Programmliste (Paint abgelehnt, Editor startet), Bildschirmzeit 1 Minute (5-Minuten-Hinweis, Ablauf-Hinweis, Abmeldung).
- Echter Build mit Admin: Startmenue bleibt vollstaendig trotz gesetzter Standardkonto-Richtlinien.

- Regeln pro Konto (Testbuild, der sich als Konto "Anna" ausgab, danach entfernt): Regel fuer "Bert" wirkt bei Anna nicht (Startmenue voll), Regel fuer "Anna" wirkt (Startmenue vereinfacht); Kontowahl, dritte Spalte und Kopfzeile im Editor.

- Kontoauswahl: echter Build zeigt das vorhandene Konto aus SYSTEM.DAT; Testbuild mit drei Scheinkonten (danach entfernt): Anklicken uebernimmt den Namen, Kontonamen werden nicht uebersetzt.

## Nicht getestet
- Echtes Standardkonto (Anmeldung als Standardkonto), Zaehler ueber Neustart/Tageswechsel.
- Laden einer erlaubten echten Seite, GesperrteWebseiten, Weiterleitung auf gesperrten Rechner, Spalte "Benutzer".
- ELF-Programme und Desktop-Verknuepfungen unter der Programmliste (laufen ueber denselben Pruefpunkt wie die Sperrliste, aber nicht einzeln geprueft).

## Bekannte Grenzen
- Dateien per Explorer-Doppelklick oeffnen (z.B. .TXT im Editor) wird von der Programmliste nicht erfasst.
- Der Bildschirmzeit-Zaehler liegt in HKCU\Software\Win95OS; ein Standardkonto koennte ihn mit dem Registrierungs-Editor aendern, solange KeinRegistryEditor nicht gesetzt ist.
- Ein getippter, unbekannter Kontoname wird mit Hinweis akzeptiert (Regeln greifen erst, wenn es das Konto gibt).
- Die Konto-Ebene mit echter Anmeldung (Kontonamen aus SYSTEM.DAT), Webseiten-Listen und Bildschirmzeit pro Konto sind nicht einzeln getestet.


## Weitere Richtlinien (Erweiterung)
| Bereich | Wert | Typ | Wirkung |
|---|---|---|---|
| System | KeineSpiele | DWORD | die mitgelieferten Spiele (.ELF: 2048, Ameisen, BlockDash, Breakout, Fahrzeug, Kommandant, Minesweeper, Schach, Snake, Solitaire, Sudoku, Tetris) starten nicht |
| System | KeineBenutzerverwaltung | DWORD | Benutzerverwaltung (programm_benutzer_open) gesperrt |
| System | KeineNetzwerkeinstellungen | DWORD | Netzwerk-Dialog gesperrt |
| System | KeineAnzeigeeinstellungen | DWORD | Anzeige-Dialog gesperrt |
| System | KeineSoftwareinstallation | DWORD | Software-Verwaltung und Update gesperrt |
| System | KeineSystemwerkzeuge | DWORD | Geraete-Manager, USB, ScanDisk, Defragmentierung, Sicherung, Wiederherstellung, Systempruefung gesperrt |
| System | KeineBildschirmfotos | DWORD | Druck-Taste / Win+S / Startmenue-Eintrag zeigen den Hinweis statt eines Fotos |
| System | NutzungBisUhr | DWORD 12..23 | ab dieser Stunde bis 6 Uhr gesperrt (nur Standard-/Gastkonten): Hinweis 5 Minuten vorher, dann Hinweis und Abmeldung nach 10 s; die genaueste Ebene gewinnt |
| Browser | KeineDownloads | DWORD | der Browser bietet keine Dateispeicherung an (Hinweis statt Speichern-Dialog) |

- Alle DWORD-Sperren (ausser NutzungBisUhr) gelten fuer alle Konten inkl. Administratoren; gpedit.elf bleibt immer frei. Alle drei Ebenen (Computer, Benutzer, Konto) wie bisher.
- gpedit.elf: 20 Richtlinien, Liste scrollt (Laufleiste rechts, Mausrad, Pfeiltasten); Kontoliste im Dialog 2 x 8 Zeilen = 16 Konten.
- Getestet (QEMU): Liste scrollt per Tasten und Laufleiste; KeineSpiele (Snake gesperrt, Meldung); KeineBildschirmfotos (Druck-Taste zeigt Hinweis); NutzungBisUhr mit Testbuild (jedes Konto als Standard): Hinweis + Abmeldung; englische Texte.
- Nicht getestet: KeineBenutzerverwaltung, -Netzwerk, -Anzeige, -Software, -Systemwerkzeuge (gleicher Mechanismus, nur uebersetzt/kompiliert), KeineDownloads (kein Download-Test), 5-Minuten-Vorwarnung der Nutzungszeit, Ebene Konto/Benutzer fuer die neuen Werte, Wiederanmeldung in der Sperrzeit mit echtem Anmeldebildschirm.

## Richtlinien in der Registry sichtbar
- Beim Laden der Registry legt kernel/registry.c (richtlinien_vorbelegen) HKLM\SOFTWARE\Policies\Win95OS\System und \Browser an und setzt jede fehlende DWORD-Richtlinie auf 0 (HKCU entsprechend beim Anmelden). Vorhandene Werte bleiben. Listen (REG_MULTI_SZ) und Konto-Zweige entstehen weiter erst beim Setzen. Gespeichert wird beim naechsten Speichern der Hive.
- gpedit.elf: "ausschalten" schreibt jetzt 0 (Computer/Benutzer) statt den Wert zu loeschen; bei "Konto" wird er geloescht. Wer die Werte im Registrierungs-Editor loescht, bekommt sie erst nach dem naechsten Start wieder.
- Getestet: Registrierungs-Editor zeigt Policies\Win95OS\Browser mit beiden Werten (0). Nicht getestet: HKCU-Zweig, gpedit-Ausschalten mit Wert 0, Speichern ueber Neustart.
