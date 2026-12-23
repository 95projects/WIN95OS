/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PROGRAMME_H
#define PROGRAMME_H

/*
 * Eingebaute Win95OS-Programme
 *
 * Jedes Programm registriert sich beim Window Manager mit
 * Paint- und Event-Callbacks.
 */

/* Notepad — einfacher Texteditor */
void programm_notepad_open(void);

/* Fenster oeffnen (falls noetig) UND direkt eine bestimmte .TXT-Datei
 * laden — fuer Doppelklick im Explorer. Respektiert die Ungespeichert-
 * Abfrage, falls Notepad schon mit Aenderungen offen ist. */
void programm_notepad_open_pfad(const char* pfad);

/* About — Systeminformations-Dialog */
void programm_about_open(void);

/* Echtes Hilfe-Fenster (Tastenkuerzel, Maus-Bedienung, Papierkorb,
 * Verweis auf 'help' in der Eingabeaufforderung) — bisher zeigte das
 * Startmenue-"Hilfe" nur den About-Dialog als Platzhalter. */
void programm_hilfe_open(void);

/* Rechner — einfacher Taschenrechner */
void programm_calc_open(void);

/* Eingabeaufforderung (CMD) */
void programm_shell_open(void);

/* Datei-Explorer */
void programm_explorer_open(void);

/* Dateisuche — ersetzt den frueheren "gibt es noch nicht"-Hinweis im
 * Startmenue (Suchen-Eintrag), siehe dateisuche.h. */
void programm_dateisuche_open(void);

/* "Dokumente" — oeffnet C:\BENUTZER\<angemeldeter Name>\EIGENE\.
 * Zeigt einen Hinweis statt eines Fensters, falls niemand
 * angemeldet ist. */
void programm_dokumente_open(void);

/* Task-Manager */
void programm_taskmgr_open(void);

/* ELF-Programm laden und starten */
int programm_run_elf(const char* path);

/* Beenden-Dialog (Herunterfahren / Neustart) */
void programm_shutdown_open(void);
/* Sofort herunterfahren (Profil sichern, Klang, Ausschalten) -- ohne Rueckfrage. */
void programm_herunterfahren_jetzt(void);
void programm_standby_jetzt(void);   /* Ruhezustand (S3); Hinweis bei Fehlschlag */

/* Kleines Hinweisfenster mit OK-Knopf.
 * Fuer Funktionen, die es noch nicht gibt — nie still nichts tun. */
void programm_hinweis_open(const char* titel, const char* z1,
                           const char* z2, const char* z3);

/* Auswahlfenster mit allen mitgelieferten Programmen */
void programm_programme_open(void);

/* Ausfuehren-Dialog mit Eingabefeld */
void programm_ausfuehren_open(void);

/* Programm suchen und starten — erst im Wurzelverzeichnis,
 * dann in \Programme. Rueckgabe: Task-Nummer oder ELF_ERR_*. */
int programm_run_elf_suchen(const char* name);

/* Geraete-Manager: zeigt Prozessor, Umgebung und Geraete */
void programm_geraete_open(void);
void programm_systempruefung_open(void);
void programm_update_open(void);
void programm_updatecfg_open(void);
void programm_usbcfg_open(void);
void programm_netzlaufwerke_open(void);   /* Systemsteuerung > Netzlaufwerke (SMB/Win95OS verbinden), netzlw_ui.c */
void programm_dateifreigabe_open(void);    /* Systemsteuerung > Dateifreigabe (Ordner im Netz freigeben), dateifreigabe_ui.c */
void programm_freigabe_open(void);     /* Systemsteuerung > Bildschirmfreigabe (VNC-Server), freigabe_ui.c */
void freigabe_ui_tick(void);
void dateifreigabe_ui_tick(void);   /* Hintergrundbetrieb + Selbststart der Ordnerfreigabe, dateifreigabe_ui.c */
void programm_wlan_open(void);        /* Systemsteuerung > WLAN, wlan_ui.c */
void wlan_ui_tick(void);
void programm_bluetooth_open(void);   /* Systemsteuerung > Bluetooth, bluetooth_ui.c */
void programm_mobilfunk_open(void);     /* Systemsteuerung > Mobilfunk, mobilfunk_ui.c */
void programm_wiederherstellung_open(void);
void programm_netzwerk_open(void);
void programm_akku_open(void);
void programm_energie_open(void);
void programm_sicherung_open(void);
void programm_ressourcenmonitor_open(void);
void programm_ressourcenmonitor_tick(void);
void programm_scandisk_tick(void);
void programm_netzwerk_tick(void);
void programm_defrag_tick(void);
void programm_scandisk_open(void);
void programm_virenscan_open(void);
void programm_virenscan_pfad_pruefen(const char* pfad);   /* Datei oder Ordner, aus dem Explorer */
void programm_virenscan_tick(void);
void programm_formatieren_open(char laufwerk);   /* Formatieren-Dialog (Kontextmenue eines Laufwerks), festplatten.c */
void programm_ohne_anmeldung(const char* konto);        /* Sitzung + Profil, wenn keine Anmeldung noetig ist */
void programm_festplatten_open(void);   /* Festplattenverwaltung (grafisches diskpart), festplatten.c */
void programm_defrag_open(void);
void programm_browser_open(void);
void programm_browser_open_pfad(const char* pfad);

/* Oeffentliche Programmliste — fuer Desktop-Verknuepfungen
 * (desktop.c). Siehe dort und den Kommentar bei
 * programme_starten_nach_name() in programme.c. */
int programme_anzahl(void);
const char* programme_name(int index);
void programme_starten_nach_name(const char* name);
void programm_verknuepfung_dialog_open(void);
void programm_schnellstart_dialog_open(void);   /* Auswahl fuer die Schnellstartleiste (Rechtsklick auf die Taskleiste) */

/* System-Applet: reine Anzeige (Speicher, Anzeige, Dateisystem, Laufzeit) */
void programm_system_open(void);

/* Info-Applet: Version, Phasenstand, was enthalten ist */
void programm_info_open(void);

/* Systemsteuerung: Icon-Raster, von dem aus alle Applets erreichbar
 * sind. Applets, die es noch nicht gibt, zeigen einen Hinweis statt
 * still nichts zu tun (siehe programm_hinweis_open). */
void programm_systemsteuerung_open(void);
/* C:\BENUTZER\<Name>\Programme(Be) des angemeldeten Benutzers (portable Programme nur fuer ihn). 1 = out gefuellt, 0 = kein Benutzer. */
int  programm_portable_benutzerordner(char* out, int max);

/* Ersteinrichtung: laeuft, wenn noch keine SYSTEM.DAT existiert.
 * Modal — blockiert andere Fenster/Desktop-Icons, bis ein erstes
 * Konto entstanden ist (siehe wm_modal_setzen). */
void programm_ersteinrichtung_open(void);

/* Login: laeuft, wenn SYSTEM.DAT existiert und Anmeldung
 * erforderlich ist. Ebenfalls modal. */
void programm_login_open(void);

/* Startauswahl (Phase 9): laeuft statt der Ersteinrichtung, wenn
 * noch keine SYSTEM.DAT existiert UND die Marker-Datei
 * C:\WIN95OS\LIVEMEDIUM.DAT vorhanden ist — d.h. es handelt sich um
 * das Live-Medium selbst, nicht um eine frisch installierte Platte
 * (die hat beides ebenfalls noch nicht, aber eben auch kein
 * LIVEMEDIUM.DAT — siehe PHASE9_STATUS.md). Bietet die Wahl zwischen
 * "Installieren" (oeffnet
 * setup_assistent_open(), siehe setup.h) und "Live-System
 * ausprobieren" (faellt zurueck auf programm_ersteinrichtung_open()).
 * Ebenfalls modal. */
void programm_startauswahl_open(void);

/* Normaler Ablauf nach Startauswahl/Installer auf einem Live-Medium
 * (Ersteinrichtung bzw. Login, je nachdem was schon auf dem Medium liegt). */
void programm_live_weiter(void);

/* Sicherheit: sechs Warnstufen-Haekchen. Stufe 5/6 verlangen beim
 * Abschalten eine Tippbestaetigung. */
void programm_sicherheit_open(void);

/* Anzeige: Hintergrundfarbe, Aufloesung, Farbdarstellung
 * (BGRA/RGB-Umschalter). */
void programm_anzeige_open(void);

/* Maus: Geschwindigkeit, Doppelklickzeit, Haendigkeit. */
void programm_maus_open(void);

/* Tastatur: Wiederholrate/Verzoegerung (PS/2-Befehl 0xF3). Layout
 * (DE/US) verschoben auf nach Phase 8a. */
void programm_tastatur_open(void);

/* Datum/Uhrzeit: RTC lesen und stellen. */
void programm_datum_open(void);

/* Benutzer: Kontenliste, Hinzufuegen/Aendern/Loeschen (nur
 * Administrator), "Anmeldung erforderlich"-Schalter. Nicht-
 * Administratoren duerfen nur ihr eigenes Kennwort aendern. */
void programm_benutzer_open(void);

/* Software: eingebaute Systemprogramme + ELF-Programme aus
 * \Programme\ auflisten, starten, entfernen, Info anzeigen. */
void programm_software_open(void);

/* Warnstufen-Dialog (Phase 6, Runde 3, Schritt 13). Ruft callback(1)
 * sofort auf, wenn die Warnstufe abgeschaltet ist — kein Fenster.
 * Sonst zeigt es die passende Rueckfrage (Buttons/Haekchen je nach
 * stufe_index, 0-5 = Stufe 1-6) und ruft callback(1) bei Bestaetigung
 * bzw. callback(0) bei Abbruch. */
void warnung_pruefen(int stufe_index, const char* titel,
                     const char* zeile1, const char* zeile2, const char* zeile3,
                     void (*callback)(int bestaetigt));

/* Rechteanfrage (Plan Abschnitt 6.3). Ist der aktuell angemeldete
 * Benutzer schon Administrator, ruft es callback(1) sofort auf. Sonst
 * zeigt es Administrator-Auswahl + Kennwortfeld; callback(1) bei
 * richtigem Kennwort, callback(0) bei Abbruch/Schliessen. */
void rechteanfrage_pruefen(void (*callback)(int bestaetigt));

/* Kleiner Eingabedialog mit Textfeld.
 * Der eingegebene Text kommt ueber die Rueckrufadresse zurueck;
 * bei Abbruch wird sie gar nicht gerufen.
 * leer_erlaubt: 0 = leere Eingabe wird abgelehnt ("Bitte einen
 * Namen eingeben."), 1 = leere Eingabe wird durchgelassen (z.B.
 * optionales Kennwort, Tippbestaetigung). */
void programm_eingabe_open(const char* titel, const char* frage,
                           const char* vorgabe,
                           void (*fertig)(const char* text),
                           int leer_erlaubt);

/* Adressbuch — Kontaktliste (Name/Adresse/Telefon/E-Mail), pro
 * Benutzer unter C:\BENUTZER\<Name>\KONTAKTE.DAT (Phase 9.5). */
void programm_adressbuch_open(void);

/* Kalender — Monatsansicht mit Terminen, pro Benutzer unter
 * C:\BENUTZER\<Name>\TERMINE.DAT (Phase 9.5). */
void programm_kalender_open(void);

/* WordPad — Texteditor mit Fett/Kursiv/Schriftgroesse/Ausrichtung,
 * eigenes Dateiformat ("*.WPD", siehe programme.c) (Phase 9.5). */
void programm_wordpad_open(void);
void programm_wordpad_open_pfad(const char* pfad);

/* Drucker — Systemsteuerung-Applet fuer den Netzwerk-Druckertreiber
 * (IPP/AirPrint, siehe kernel/drucker_ipp.h), Konfiguration unter
 * C:\WIN95OS\DRUCKER.DAT (Phase 9.5). */
void programm_drucker_open(void);

/* Toene — Systemsteuerung-Applet fuer Ereignis->WAV-Zuordnung,
 * Lautstaerke und "Systemklaenge aktiviert" (Phase 10a, siehe
 * kernel/systemklaenge.h), Konfiguration unter C:\WIN95OS\TOENE.DAT. */
void programm_toene_open(void);

#endif /* PROGRAMME_H */
