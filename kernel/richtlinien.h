/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef RICHTLINIEN_H
#define RICHTLINIEN_H

/*
 * Win95OS - Gruppenrichtlinien (Durchsetzung)
 *
 * Richtlinien sind DWORD-Werte (1 = gilt) in der Registry:
 *   HKLM\SOFTWARE\Policies\Win95OS\System   - fuer alle Konten
 *   HKCU\Software\Policies\Win95OS\System   - nur fuer das angemeldete Konto (aendern darf nur ein Administrator)
 * Eine Richtlinie gilt, wenn sie an einer der beiden Stellen auf 1 steht. Dazu gibt es die Liste
 * "GesperrteProgramme" (REG_MULTI_SZ, je Zeile ein Programmname wie "PAINT.ELF") an denselben Stellen.
 * gpedit.elf selbst wird nie gesperrt - so bleibt immer ein Weg zurueck.
 */

#define RL_KEIN_CMD            "KeinCmd"
#define RL_KEIN_TASKMANAGER    "KeinTaskManager"
#define RL_KEIN_AUSFUEHREN     "KeinAusfuehren"
#define RL_KEINE_SYSTEMSTEUER  "KeineSystemsteuerung"
#define RL_KEINE_SUCHE         "KeineSuche"
#define RL_KEIN_REGEDIT        "KeinRegistryEditor"
#define RL_KEIN_BROWSER        "KeinBrowser"

/* Weitere Richtlinien (Bereich "System"): */
#define RL_NUR_ERLAUBTE_PROGRAMME "NurErlaubteProgramme"   /* DWORD: nur Programme aus der Liste "ErlaubteProgramme" starten (gilt fuer Standard-/Gastkonten) */
#define RL_EINFACHER_DESKTOP      "EinfacherDesktop"       /* DWORD: vereinfachtes Startmenue (Standard-/Gastkonten) */
#define RL_BILDSCHIRMZEIT         "Bildschirmzeit"         /* DWORD: Minuten pro Tag, 0 = unbegrenzt (Standard-/Gastkonten) */
/* Bereich "Browser" (HKLM\SOFTWARE\Policies\Win95OS\Browser und HKCU\Software\Policies\Win95OS\Browser): */
#define RL_NUR_ERLAUBTE_WEBSEITEN "NurErlaubteWebseiten"   /* DWORD: nur Adressen aus "ErlaubteWebseiten" laden */
/* Weitere System-Richtlinien (DWORD, 1 = gesperrt; gelten fuer alle Konten, auch Administratoren - gpedit.elf bleibt immer frei): */
#define RL_KEINE_BENUTZERVERW     "KeineBenutzerverwaltung"
#define RL_KEIN_NETZWERK          "KeineNetzwerkeinstellungen"
#define RL_KEINE_ANZEIGE          "KeineAnzeigeeinstellungen"
#define RL_KEINE_SOFTWARE         "KeineSoftwareinstallation"   /* Software-Verwaltung und Update */
#define RL_KEINE_SYSTEMWERKZEUGE  "KeineSystemwerkzeuge"        /* Geraete-Manager, USB, ScanDisk, Defrag, Sicherung, Wiederherstellung, Systempruefung */
#define RL_KEINE_BILDSCHIRMFOTOS  "KeineBildschirmfotos"        /* Druck-Taste, Win+S */
#define RL_KEINE_SPIELE           "KeineSpiele"                 /* die mitgelieferten Spiele (.ELF) */
#define RL_NUTZUNG_BIS_UHR        "NutzungBisUhr"               /* DWORD 1..23: ab dieser Stunde bis 6 Uhr ist die Nutzung gesperrt (Standard-/Gastkonten) */
/* Bereich "Browser": */
#define RL_KEINE_DOWNLOADS        "KeineDownloads"              /* Browser speichert keine Dateien */
/* Listen (REG_MULTI_SZ, je Zeile ein Rechnername wie "example.com"; gilt auch fuer Unterseiten wie www.example.com):
 *   System\GesperrteProgramme, System\ErlaubteProgramme, Browser\ErlaubteWebseiten, Browser\GesperrteWebseiten */

/* 1 = gesperrt (Richtlinie gesetzt) */
int richtlinie_gesetzt(const char* name);
/* 1 = erlaubt; sonst zeigt es den Hinweis "durch eine Richtlinie gesperrt" und liefert 0 */
int richtlinie_erlaubt(const char* name);
/* Browser-Richtlinie (Bereich "Browser") pruefen: 1 = erlaubt; sonst Hinweis und 0 */
int richtlinie_browser_erlaubt(const char* name);
/* 1 = dieses Programm (Name oder Pfad, z.B. "C:\\PROGRAMME\\PAINT.ELF") ist gesperrt */
int richtlinie_programm_gesperrt(const char* name_oder_pfad);
/* Eingebaute Programme (Startmenue/Desktop) ueber ihren Anzeigenamen, z.B. "Editor", "Paint": 1 = erlaubt; sonst Hinweis und 0 */
int richtlinie_programm_erlaubt(const char* anzeigename);
/* Webadresse (nur http/https): 1 = erlaubt; mit zeige_hinweis = 1 erscheint bei 0 ein Hinweisfenster */
int richtlinie_webseite_erlaubt(const char* url, int zeige_hinweis);
/* 1 = vereinfachtes Startmenue fuer dieses Konto */
int richtlinie_einfacher_desktop(void);
/* Bildschirmzeit zaehlen (aus der Hauptschleife aufrufen); warnt und meldet nach Ablauf ab */
void bildschirmzeit_tick(void);

#endif
