/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SYSCALL_GUI_H
#define SYSCALL_GUI_H

#include <stdint.h>

/*
 * GUI-Syscalls — Erweiterte System-Aufrufe für Fenster-Operationen
 *
 * Programme im User-Space nutzen diese um mit dem
 * Window Manager zu kommunizieren.
 *
 * Alle GUI-Syscalls beginnen ab Nummer 100.
 */

/* Fenster */
#define SYS_WIN_CREATE    100  /* win_create(title, x, y, w, h) → win_id */
#define SYS_WIN_DESTROY   101  /* win_destroy(win_id) */
#define SYS_WIN_SET_TITLE 102  /* win_set_title(win_id, title) */
#define SYS_WIN_CAPTURE_RKLICK 103  /* win_capture_rightclick(win_id) — siehe unten */
#define SYS_WIN_NATIV     104  /* win_nativ(win_id) — Programm verwaltet seine Groesse selbst (keine Skalierung) */
#define SYS_WIN_ZEIGER    106  /* win_zeiger(win_id, form) — Zeigerform (enum cursor_form) fuer die Maus ueber diesem Fenster */
#define SYS_WIN_GROESSE   105  /* win_groesse(win_id) -> Breite<<32 | Hoehe der Zeichenflaeche */

/* Zeichnen (im Client-Bereich des Fensters) */
#define SYS_GFX_FILL_RECT 110  /* gfx_fill_rect(win_id, x, y, w, h, color) */
#define SYS_GFX_DRAW_TEXT 111  /* gfx_draw_text(win_id, x, y, text, color) */
#define SYS_GFX_DRAW_RECT 112  /* gfx_draw_rect(win_id, x, y, w, h, color) */
#define SYS_GFX_PUT_PIXEL 113  /* gfx_put_pixel(win_id, x, y, color) */
#define SYS_GFX_DRAW_LINE 114  /* gfx_draw_line(win_id, x1, y1, x2, y2, color) */
#define SYS_GFX_DRAW_BEVEL 115 /* gfx_draw_bevel(win_id, x, y, w, h, raised) */
#define SYS_GFX_BATCH     116  /* gfx_batch(win_id, puffer, laenge) — viele Zeichenbefehle auf einmal */

#define SYS_GFX_ALPHA_RECT 118 /* gfx_alpha_rect(win_id, x, y, w, h, 0xAARRGGBB) — halbtransparent ueber den Fensterinhalt (nur im Batch) */
#define SYS_GFX_BLIT      117  /* gfx_blit(win_id, x|y, w|h, pixel) — Rohbild 0x00RRGGBB ins Fenster */
#define SYS_AUF_INFO      160  /* aufnahme_info(buf, max) -> Laenge des Quellnamens ("Mikrofon"/"Line-In"), 0 = keine Aufnahme moeglich */
#define SYS_AUF_OEFFNEN   161  /* aufnahme_oeffnen(rate, kanaele) -> 0 ok, <0 Fehler (16 Bit) */
#define SYS_AUF_LESEN     162  /* aufnahme_lesen(buf, max) -> Bytes (nie blockierend, 0 = noch nichts), <0 Fehler */
#define SYS_AUF_SCHLIESSEN 163 /* aufnahme_schliessen() */
#define SYS_KAM_INFO      164  /* kamera_info(buf, max) -> Laenge des Kameranamens, 0 = keine Kamera */
#define SYS_KAM_MODUS     165  /* kamera_modus(index, struct kam_modus*) -> 0 ok, -1 = kein solcher Modus */
#define SYS_KAM_OEFFNEN   166  /* kamera_oeffnen(modus, fps) -> 0 ok, <0 Fehler */
#define SYS_KAM_BILD      167  /* kamera_bild(buf, max, meta[5]) -> Bytes (0 = nichts Neues), <0 Fehler */
#define SYS_KAM_SCHLIESSEN 168 /* kamera_schliessen() */
#define SYS_KAM_TON_INFO  170  /* kamera_ton_info() -> 1 = Kamera hat ein Mikrofon */
#define SYS_KAM_TON_OEFFNEN 171 /* kamera_ton_oeffnen(rate, kanaele) -> 0 ok, <0 Fehler (-2 belegt) */
#define SYS_KAM_TON_LESEN 172  /* kamera_ton_lesen(buf, max) -> Bytes (16 Bit), 0 = nichts, <0 Fehler */
#define SYS_KAM_TON_SCHLIESSEN 173 /* kamera_ton_schliessen() */
#define SYS_NETZ_VERBINDEN 174 /* netz_verbinden_start(ip|0, port, pin32|0, name|0) -> 0 gestartet, -4 belegt, -1 Fehler */
#define SYS_NETZ_STATUS    183 /* netz_verbinden_status(fp_aus32, abbrechen) -> -9 laeuft, sonst Handle / -1 / -2 Fingerabdruck / -3 keine Adresse / -5 Name */
#define SYS_NETZ_SENDEN    175 /* netz_senden(h, buf, len) -> gesendete Bytes, <0 Fehler */
#define SYS_NETZ_LESEN     176 /* netz_lesen(h, buf, max) -> Bytes, 0 = nichts, -2 Ende, -1 Fehler */
#define SYS_NETZ_SCHLIESSEN 177 /* netz_schliessen(h) */
#define SYS_NETZ_VERBINDEN_PRUEF 190 /* netz_verbinden_pruef_start(port, host) -> wie SYS_NETZ_VERBINDEN, aber mit Zertifikatskette und Hostname gegen die eingebetteten Wurzeln geprueft; Ergebnis ueber SYS_NETZ_STATUS */
#define SYS_OAUTH_START   195 /* oauth_start(url, anfang) -> Browser oeffnet url; Weiterleitung zu anfang* wird abgefangen */
#define SYS_OAUTH_ERGEBNIS 196 /* oauth_ergebnis(buf, max) -> -1 wartet, -2 nichts aktiv, sonst Laenge der abgefangenen Adresse */
#define SYS_KONTEN 211 /* konto_name(index, buf, max) -> Kontoart (0 Administrator, 1 Benutzer, 2 Gast) und Name in buf; -1 = kein Konto mit diesem Index. Nur Namen, keine Kennwoerter */
#define SYS_DESKTOP_VERKN 226 /* desktop_verknuepfung(pfad, name) -> 0 ok, -1 Fehler: legt eine Desktop-Verknuepfung auf ein Programm unter \\PROGRAMME(Ix64) an (nur dort) */
/* Tonkanaele je Programm (kernel/tonkanal.c, Dez 2026). Handles > 0; Fehler < 0 (siehe tonkanal.h). Ein Kanal gehoert dem
 * Programm, das ihn geoeffnet hat, und wird beim Programmende (auch Absturz) freigegeben. Hoechstens 4 je Programm. */
#define SYS_TON_KANAL_OEFFNEN    227 /* ton_kanal_oeffnen(rate, kanaele) -> Handle: eigener PCM-Strom, 16 Bit */
#define SYS_TON_KANAL_SCHREIBEN  228 /* ton_kanal_schreiben(h, buf, bytes) -> 0: wartet, bis alles uebernommen ist */
#define SYS_TON_KANAL_FREI       229 /* ton_kanal_frei(h) -> Bytes, die ohne Warten passen */
#define SYS_TON_KANAL_LAUT       230 /* ton_kanal_lautstaerke(h, 0..100) -> 0 */
#define SYS_TON_KANAL_SCHLIESSEN 231 /* ton_kanal_schliessen(h, sofort) -> 0: sofort=0 laesst den Rest ausklingen */
#define SYS_TON_KANAL_LAEUFT     232 /* ton_kanal_laeuft(h) -> 1 laeuft/laedt, 0 fertig, <0 Fehler */
#define SYS_TON_DATEI            233 /* ton_datei_abspielen(pfad, lautstaerke, flags) -> Handle: WAV/MP3/FLAC/OGG/M4A im Hintergrund */
#define SYS_TON_PUFFER           234 /* ton_puffer_abspielen(pcm, bytes, rate|kanaele<<24, lautstaerke, flags) -> Handle */
#define SYS_TON_KANAL_PAUSE      235 /* ton_kanal_pause(h, an) -> 0 (Datei/Puffer) */
#define SYS_TON_FEHLERTEXT       236 /* ton_fehlertext(buf, max) -> Laenge: letzter Ton-Fehler dieses Programms */
#define SYS_REG 210 /* reg(op, struct reg_aufruf*) -> REG_OK oder REG_E_*, siehe registry.h */
#define SYS_HV 200 /* hv(befehl, arg2, arg3): Hardware-Virtualisierung Stufe 2, siehe hv.h */
#define SYS_VIRT_TEST 199 /* virt_test(struct svm_bericht* out) -> 0: kurzer Gast-Test mit AMD-V (Stufe 1), Bericht in out */
#define SYS_VIRT_INFO 198 /* virt_info(struct virt_info* out) -> 0 ok: Faehigkeiten der Hardware-Virtualisierung (nur Abfrage) */
#define SYS_OAUTH_ENDE    197 /* oauth_ende() */
#define SYS_NETZ_FEHLER    191 /* netz_fehler() -> Grund des letzten fehlgeschlagenen Verbindens: art | (zert_flags << 8) */
#define SYS_NETZ_KLARTEXT  192 /* netz_klartext_start(ip|0, port, name|0) -> wie SYS_NETZ_VERBINDEN, aber nur TCP (STARTTLS-Vorlauf); Ergebnis (Handle) ueber SYS_NETZ_STATUS */
#define SYS_TON_AUS_LATENZ 194 /* ton_aus_latenz_ms() -> geschaetzte Verzoegerung zwischen Schreiben und Hoeren in ms (Ringpuffer-Fuellstand), 0 = nicht offen */
#define SYS_NETZ_HOCHSTUFEN 193 /* netz_hochstufen_start(h, pruef, pin32|0, name) -> TLS auf vorhandener Verbindung; Ergebnis (Handle) ueber SYS_NETZ_STATUS */
#define SYS_NETZ_AUFLOESEN 178 /* netz_aufloesen(name) -> IPv4 (Byte 0 = niedrigstes Byte), 0 = nicht gefunden */
#define SYS_TON_AUS_OEFFNEN 179 /* ton_aus_oeffnen(rate, kanaele) -> 0 ok, <0 Fehler */
#define SYS_TON_AUS_SCHREIBEN 180 /* ton_aus_schreiben(buf, bytes) -> 0 ok, <0 Fehler */
#define SYS_TON_AUS_SCHLIESSEN 181 /* ton_aus_schliessen() */
#define SYS_TON_AUS_INFO   182 /* ton_aus_info() -> 1 = Tonausgabe vorhanden */
#define SYS_TR            169  /* sprache_tr(text, out, max) -> Laenge der Uebersetzung, 0 = keine (Text bleibt), <0 Fehler. Fuer die Widgets in Benutzerprogrammen */
#define SYS_ALLOC         150  /* alloc(seiten) → Adresse genullter Seiten oder 0 (frei beim Beenden) */

/* Ein Eintrag im Batch-Puffer: Kopf, danach (nur bei DRAW_TEXT) textlen Bytes,
 * auf 4 aufgerundet. op = SYS_GFX_*; Bedeutung von a..d wie in gfx_op(). */
struct gfx_rec {
    uint32_t op;
    int32_t  a, b, c, d;
    uint32_t farbe;
    uint32_t textlen;
    uint32_t reserviert;
};

/* Events */
#define SYS_EVT_POLL      120  /* evt_poll(event_buf) → 0=kein Event, 1=Event */
#define SYS_EVT_WAIT      121  /* evt_wait(event_buf) → blockiert bis Event */

/* Zeit */
#define SYS_GET_TICKS     130  /* get_ticks() → PIT-Ticks seit Boot (100 Hz) */

#define SYS_DATEI_OEFFNEN 202  /* datei_oeffnen(pfad) -> 0 vorgemerkt, -1 fehlt, -2 keine Berechtigung, -3 belegt: wie ein Doppelklick im Explorer (Zuordnung) */
#define SYS_TEMP_PFAD     201  /* temp_ordner(buf, max) -> Laenge; C:\\TEMP bzw. C:\\BENUTZER\\<Name>\\TEMP(B), je nach Ort der Programmdatei (tempordner.h) */
#define SYS_EIGENER_PFAD  144  /* eigener_pfad(buf, max) -> Laenge; Pfad der gestarteten Programmdatei */
#define SYS_DATUM         143  /* datum_zeit() -> Jahr<<40 | Monat<<32 | Tag<<24 | Stunde<<16 | Minute<<8 | Sekunde (RTC) */

/* Maus */
#define SYS_GET_ARG       142  /* start_arg(buf, max) -> Laenge; Startargument (z.B. Dateipfad) */
#define SYS_MODIFIERS     141  /* modifiers() -> Bit0 Strg, Bit1 Shift */
#define SYS_MOUSE_LEFT_HELD 140 /* mouse_left_held() → 1 waehrend die linke
                                 * Maustaste GERADE gehalten wird, sonst 0.
                                 * Reiner Lesezugriff (wie mouse_button_held()
                                 * im Kernel, siehe mouse.h) — noetig fuer
                                 * "Ziehen": bei EVT_MOVE lässt sich sonst
                                 * nicht unterscheiden, ob der Zeiger nur
                                 * vorbeistreift oder eine Karte gezogen
                                 * wird. */

/* Event-Typen (für User-Programme) */
#define EVT_NONE      0
#define EVT_KEY       1   /* Tastendruck: param1 = Zeichen */
#define EVT_CLICK     2   /* Mausklick: param1 = x, param2 = y */
#define EVT_CLOSE     3   /* Fenster schließen angefordert */
#define EVT_FOCUS     4   /* Fenster hat Focus bekommen */
#define EVT_UNFOCUS   5   /* Fenster hat Focus verloren */
#define EVT_REDRAW    6   /* Fenster muss neu gezeichnet werden */
#define EVT_RKLICK    7   /* Rechtsklick: param1 = x, param2 = y — NUR wenn
                           * das Fenster vorher win_capture_rightclick()
                           * aufgerufen hat, siehe SYS_WIN_CAPTURE_RKLICK. */
#define EVT_MOVE      8   /* param1 = x, param2 = y — reine Mausbewegung,
                           * unabhaengig davon ob eine Taste gehalten wird.
                           * Kein Opt-in noetig (anders als RKLICK): es gibt
                           * kein konkurrierendes Standardverhalten, das
                           * unterdrueckt werden muesste. Fuer "haelt der
                           * Nutzer noch die Maustaste" siehe SYS_MOUSE_
                           * LEFT_HELD / mouse_left_held() unten. */
#define EVT_SCROLL    9    /* Mausrad ueber dem Fenster: param1 = Rasten (POSITIV = nach unten,
                            * negativ = nach oben), param2 = Modifier (MOD_STRG|MOD_SHIFT).
                            * Wer es nicht braucht, ignoriert es einfach. */

#define EVT_SEITE     10   /* Maus-Seitentaste: param1 = -1 (Taste 4, Zurueck) oder +1 (Taste 5, Vor) */

/* Event-Struktur (wird vom Kernel gefüllt) */
struct user_event {
    uint32_t type;
    uint32_t window_id;
    int32_t  param1;
    int32_t  param2;
};

/* Von der Hauptschleife: liefert (und loescht) den Zeilenbereich, den
 * Benutzerprogramme seit dem letzten Aufruf beschrieben haben und der noch
 * praesentiert werden muss. 1 = es gibt etwas zu praesentieren. */
int gui_zeichnen_offen(uint32_t* y, uint32_t* h);
void gui_sekundentakt(void);   /* Hauptschleife, 1x pro Sekunde: REDRAW an Programmfenster */

#define SYS_ZW_SETZEN     220  /* zwischenablage_text_setzen(text, laenge) -> 0 */
#define SYS_ZW_LESEN      221  /* zwischenablage_text_lesen(buf, max) -> Laenge (0 = kein Text) */
#define SYS_DRUCK_BEGINNEN 222 /* druck_beginnen(titel, w, h, seiten_max) -> 0 */
#define SYS_DRUCK_SEITE    223 /* druck_seite(px, zeilen) -> 0: eine Seite (w Pixel breit) an den Druckauftrag haengen */
#define SYS_DRUCK_ORIGINAL 225 /* druck_original(daten, n) -> 0: PDF-Datei als Original zum laufenden Druckauftrag */
#define SYS_DRUCK_OEFFNEN  224 /* druck_oeffnen() -> 0: Druckdialog mit den abgegebenen Seiten */

#define SYS_MOBIL_STATUS   237 /* mobil_status(struct mobil_status*, groesse) -> 0 (Struktur: kernel/mobilfunk.h, userlib/w95lib.h) */
#define SYS_MOBIL_PIN      238 /* mobil_pin(pin, speichern) -> 0 abgeschickt, -1 ungueltig */
#define SYS_MOBIL_SMS_SEND 239 /* mobil_sms_senden(pdu_hex, tpdu_laenge) -> Kennung > 0, -1 Fehler (nur auf Knopfdruck des Benutzers aufrufen) */
#define SYS_MOBIL_SMS_ERG  240 /* mobil_sms_ergebnis(kennung, int* code) -> 0 laeuft, 1 gesendet, 2 Fehler */
#define SYS_MOBIL_SMS_HOL  241 /* mobil_sms_holen(buf, max, int* index) -> Laenge des Hex-Textes, 0 = keine */
#define SYS_MOBIL_SMS_LOE  242 /* mobil_sms_loeschen(index) -> 0 abgeschickt (erst nach sicherem Speichern aufrufen) */
#define SYS_MOBIL_ANRUF    243 /* mobil_anruf(aktion 0 waehlen / 1 annehmen / 2 auflegen, nummer) -> 0 abgeschickt, -1 Fehler */
#define SYS_MOBIL_PROFIL   245 /* mobil_profil(buf, max) -> 0: Profilordner des Benutzers "C:\BENUTZER\<Name>\" (mit Backslash am Ende) */
#define SYS_MOBIL_EINST    244 /* mobil_einstellen(art 1 APN / 2 Daten ein-aus, text, zahl) -> 0 ok */

/* Retro Watch (Dez 2026, kernel/uhr.c). Nur fuer nicht eingeschraenkte Programme. */
#define SYS_UHR_STATUS     246 /* uhr_status(struct uhr_status*, groesse) -> 0 */
#define SYS_UHR_AKTION     247 /* uhr_aktion(art 1 Zeit stellen / 2 Zeit lesen / 3 Wecker lesen / 4 Stoppuhr lesen / 5 verbinden / 6 trennen) -> 0 */
#define SYS_UHR_SENDEN     248 /* uhr_senden(art 1 Meldung (daten = Text, zahl = wichtig) / 2 Wecker (daten = Liste, zahl = Anzahl)) -> 0 */
#define SYS_UHR_DETAILS    249 /* uhr_details(zeile, buf, max) -> 1 Zeile da, 0 Ende */
#define SYS_KAMERA         251 /* kamera(op, arg1, arg2): zwei Kameras - 0 info(rolle, struct kam_info*), 1 waehlen(rolle), 2 vertauschen,
                               * 3 spiegeln(rolle, an), 4 standard(rolle), 5 ton_oeffnen(andere 0/1, rate) */
#define SYS_ANRUFTON       250 /* anrufton_status(struct anrufton_status*, groesse) */

/* Fensterleiste (Menues) eines .ELF-Programms: arg1 = Fenster, arg2 = struct w95_menue_eintrag[], arg3 = Anzahl */
#define SYS_WIN_MENU 252
#define SYS_WIN_ZUSTAND 253 /* win_zustand(win_id, 0 minimieren / 1 zeigen und nach vorne) -> 0; nur eigene Fenster */
#define SYS_SPIEL_EINGABE 255 /* spiel_eingabe(win_id, fangen, struct spiel_eingabe*) -> 0; nur eigene Fenster, ab v0.3.5 */
#define SYS_SPIELNETZ   256 /* spielnetz(op, a, b, c): kleiner TCP-Server fuer Spiele, siehe spielnetz.h; Paketrecht Netzwerk, ab v0.3.5 */
#define SYS_ZEIT_UTC    254 /* zeit_utc() -> UTC-Sekunden seit 1970 | (Zeitzonenversatz in Minuten + 1440) << 32 */

#endif /* SYSCALL_GUI_H */
