# Gruppenrichtlinien (gpedit.elf)

Ablage: DWORD-Werte (1 = gilt) in der Registrierung
- `HKLM\SOFTWARE\Policies\Win95OS\System` (Spalte "Computer", alle Konten)
- `HKCU\Software\Policies\Win95OS\System` (Spalte "Benutzer", nur das angemeldete Konto)
- `GesperrteProgramme` (REG_MULTI_SZ, je Zeile z.B. `PAINT.ELF`) an denselben Stellen.

Richtlinien: KeinCmd, KeinTaskManager, KeinAusfuehren, KeineSystemsteuerung, KeineSuche, KeinRegistryEditor, KeinBrowser.

Durchsetzung: `kernel/richtlinien.c`. Startmenue-/Programm-Einstiege (shell_open*, taskmgr, Ausfuehren, Systemsteuerung, Dateisuche, Browser) fragen `richtlinie_erlaubt()`; `elf_load_and_run()` (einziger gemeinsamer Startpunkt) prueft `richtlinie_programm_gesperrt()` und liefert `ELF_ERR_RICHTLINIE`. gpedit.elf wird nie gesperrt.
Schreibschutz: `HKCU\Software\Policies` (und `HKCU\Software`) darf nur ein Administrator aendern (registry.c, `richtlinien_zweig`), sonst koennte ein Standardkonto seine Sperren selbst aufheben. Ohne Anmeldung gilt jeder als Administrator.

Getestet (QEMU, ohne Anmeldung): Editor oeffnet; Haken setzen/loeschen; Task-Manager gesperrt mit Hinweis; Persistenz von HKLM und HKCU ueber einen Neustart; Programmliste (HELLO.ELF) hinzufuegen, `run hello.elf` -> "Start fehlgeschlagen" (ELF_ERR_RICHTLINIE, siehe unten); englische Texte.
Nicht getestet: Standardkonto (Schreibschutz im echten Betrieb), die uebrigen Sperren einzeln (CMD, Ausfuehren, Suche, Browser, Registry-Editor), Entfernen aus der Liste, Gast-Konto.
Hinweis: Kein eigener Dateityp, deshalb kein Eintrag in der Explorer-Kette/"Bekannt:".
