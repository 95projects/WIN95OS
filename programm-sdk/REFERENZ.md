# Win95OS Program SDK – reference / Win95OS Programm-SDK – Referenz

Generated automatically from the headers (`make referenz`), do not edit by hand. The headers themselves always count: `userlib/w95lib.h`, `userlib/leiste.h`, `userlib/dateidialog.h`, `kernel/widgets.h`. Function names and comments are German, like the whole system; they are shown as they are in the headers.

Automatisch aus den Headern erzeugt (`make referenz`), nicht von Hand bearbeiten. Massgeblich sind immer die Header selbst: `userlib/w95lib.h`, `userlib/leiste.h`, `userlib/dateidialog.h`, `kernel/widgets.h`. Funktionsnamen und Kommentare sind deutsch wie das ganze System; sie stehen hier so, wie sie in den Headern stehen.

Contents / Inhalt: [w95lib.h](#w95libh) · [leiste.h](#leisteh-toolbar--werkzeugleiste) · [dateidialog.h](#dateidialogh-open-and-save--oeffnen-und-speichern) · [widgets.h](#widgetsh-controls--bedienelemente)

# w95lib.h

System calls and basic functions. Every program includes `w95lib.h`.

Systemaufrufe und Grundfunktionen. Jedes Programm bindet `w95lib.h` ein.

## Allgemein

```c
/*
 * w95lib.h — Win95OS User-Space Bibliothek
 *
 * Diese Datei wird von User-Programmen eingebunden.
 * Sie stellt alle Funktionen bereit die ein Programm braucht:
 *
 *   - Fenster erstellen und verwalten
 *   - Text und Grafik zeichnen
 *   - Dateien lesen und schreiben
 *   - Events empfangen (Tastatur, Maus, Fenster)
 *   - Speicher allokieren
 *   - Prozess beenden
 *
 * Kompilieren:
 *   gcc -ffreestanding -nostdlib -static -I../userlib -o programm.elf programm.c ../userlib/w95lib.c
 */

/* <stdint.h>/<stddef.h> statt handgeschriebener Typedefs — beide
 * sind laut C-Standard auch in "freestanding"-Umgebungen ohne
 * libc garantiert verfuegbar (GCC bringt eigene Versionen mit,
 * siehe stdint-gcc.h). Der Wechsel war noetig, seit widgets.c/
 * font.c (die "echtes" <stdint.h> einbinden) auch in Userspace-
 * Programme mitkompiliert werden: zwei widersprechende Definitionen
 * von z.B. uint64_t (einmal "unsigned long long", einmal ueber
 * <stdint.h> "unsigned long" — auf x86-64 beides 64 Bit, aber im
 * Typsystem unterschiedliche, nicht kompatible Typen) liess der
 * Compiler zu Recht nicht durch. */
#include <stdint.h>
#include <stddef.h>

#ifndef NULL   /* <stddef.h> definiert es schon gleich */
#define NULL ((void*)0)
#endif
```

## System

Functions / Funktionen: `sys_exit`, `sys_getpid`, `sys_yield`, `sys_sleep`, `sys_get_ticks`, `mouse_left_held`, `datum_zeit`, `modifiers`, `gummi_druecken`, `gummi_bewegen`, `gummi_zeichnen`, `start_arg`, `eigener_pfad`, `temp_ordner`, `temp_datei`, `datei_mit_programm_oeffnen`, `desktop_verknuepfung`, `programm_ordner`, `programm_datenordner`, `dir_open`, `dir_read`, `dir_close`, `file_stat`

```c
/* Programm beenden */
void sys_exit(void);

/* Prozess-ID holen */
int sys_getpid(void);

/* CPU abgeben (kooperatives Multitasking) */
void sys_yield(void);

/* Warten (Millisekunden) */
void sys_sleep(uint64_t ms);

/* PIT-Ticks seit Boot (100 Hz, siehe timer.c) — fuer Zeitmessung
 * (Doppelklick-Erkennung, Spiel-Timer) und als Zufalls-Startwert
 * geeignet, wenn keine RTC-Sekunden gebraucht werden. */
uint64_t sys_get_ticks(void);

/* Wird die linke Maustaste GERADE gehalten? Reiner Lesezugriff
 * (analog zu mouse_button_held() im Kernel). Zusammen mit EVT_MOVE
 * (siehe oben) ergibt das "Ziehen": bei jeder Mausbewegung pruefen,
 * ob noch gehalten wird — wenn ja, weiter ziehen, wenn nein, ablegen/
 * abbrechen. */
int mouse_left_held(void);

/* Aktuelles Datum und Uhrzeit (Systemuhr/RTC); jeder Zeiger darf 0 sein. */
void datum_zeit(int* jahr, int* monat, int* tag, int* std, int* min, int* sek);

/* Modifier: Bit0 = Strg, Bit1 = Shift (gerade gehalten). */
#define MOD_STRG  1
#define MOD_SHIFT 2
int modifiers(void);

/* ── Auswahlrechteck ("Gummiband") ──
 * Wie in Windows: Taste auf freier Flaeche druecken, ziehen, alles was das Rechteck beruehrt wird markiert. Reine Bibliothek
 * (nutzt nur EVT_CLICK/EVT_MOVE, mouse_left_held() und modifiers()), kein eigener Systemaufruf. Geometrie: kernel/auswahlrahmen.h
 * (derselbe Code wie im Explorer und auf dem Desktop): ar_rechteck(), ar_trifft() usw.
 *
 * Ablauf in einem Programm:
 *   EVT_CLICK auf freier Flaeche:  gummi_druecken(&g, x, y)      (merkt auch, ob Strg gehalten wird: g.strg)
 *   EVT_MOVE:                      r = gummi_bewegen(&g, x, y);
 *                                    r == 1  -> Rechteck aktiv: Eintraege neu markieren (mit ar_trifft(&g, ex, ey, ew, eh);
 *                                               ist g.strg gesetzt, bleibt die vorherige Markierung bestehen), neu zeichnen
 *                                    r == -1 -> Taste wurde losgelassen, Rechteck ist beendet: neu zeichnen
 *   beim Zeichnen:                 if (g.aktiv) gummi_zeichnen(win, &g, cx, cy, cw, ch);   (cx..ch: Zeichenbereich der Liste, beschneidet)
 * Ein einfacher Klick ohne Ziehen bleibt ein Klick (das Rechteck beginnt erst nach AR_SCHWELLE Pixeln Bewegung). Ein Programm
 * ohne Maus-Bedienung bleibt wie bisher bedienbar: das Rechteck ist nur ein zusaetzlicher Weg, die Tastatur-Markierung
 * (z.B. Strg+A) bleibt. */
#include "auswahlrahmen.h"
void gummi_druecken(struct auswahlrahmen* g, int x, int y);
int  gummi_bewegen(struct auswahlrahmen* g, int x, int y);
void gummi_zeichnen(int win_id, const struct auswahlrahmen* g, int cx, int cy, int cw, int ch);

/* Startargument: z.B. voller Pfad der Datei, die per Doppelklick im Explorer geoeffnet
 * wurde ("C:\\DATEN\\BILD.BMP"). Liefert die Laenge, leer (0) beim normalen Start. */
int start_arg(char* buf, int max);
/* Pfad der eigenen Programmdatei (z.B. "/Programme/X.ELF"); Laenge oder -1 */
int eigener_pfad(char* buf, int max);

/* TEMP-Ordner fuer Zwischendateien (wie Windows %TEMP%), ohne '\\' am Ende:
 *   "C:\\TEMP"                      Programme fuer alle (alles ausserhalb von C:\\BENUTZER)
 *   "C:\\BENUTZER\\<Name>\\TEMP(B)"  Programme eines Benutzers (Programme(Be), I_Bx64 ...)
 * Der Ordner wird bei Bedarf angelegt; ein installiertes Programm darf ihn auch ohne das Recht "Dateien" benutzen.
 * Geleert wird er nur auf Wunsch (ScanDisk > TEMP leeren...), aufraeumen bleibt also Sache des Programms.
 * Rueckgabe: Laenge, <= 0 Fehler. */
int temp_ordner(char* buf, int max);
/* Neue, leere Zwischendatei im TEMP-Ordner anlegen, wie GetTempFileName: "<TEMP>\\~W95xxxx.<endung>"
 * (endung 0 = "TMP"). Rueckgabe: Laenge des Pfads in buf, -1 Fehler. Nach Gebrauch mit file_delete entfernen. */
int temp_datei(char* buf, int max, const char* endung);
/* Datei (oder Ordner) oeffnen wie ein Doppelklick im Explorer: mit dem zugeordneten Programm (explorer_datei_oeffnen).
 * Geoeffnet wird kurz danach vom System. Rueckgabe: 0 vorgemerkt, -1 gibt es nicht, -2 keine Berechtigung
 * (Programmrechte: nur was das Programm selbst lesen darf), -3 gerade zu viele Auftraege. */
int datei_mit_programm_oeffnen(const char* pfad);
int desktop_verknuepfung(const char* pfad, const char* name);  /* nur Programme unter C:\PROGRAMME(Ix64) */

/* Installierte Programme (Pakete, siehe kernel/paket.h): Ordner des Programms, z. B. "C:\\PROGRAMME(Ix64)\\Fahrzeug",
 * und sein eigener Datenordner "C:\\DATEN\\Fahrzeug" (wird bei Bedarf angelegt). Rueckgabe: Laenge, 0 = das Programm ist
 * portabel (liegt nicht in einem Paketordner) bzw. Fehler. Der Datenordner ist eine Konvention, kein Schutz: das System
 * hindert ein Programm nicht daran, anderswo zu schreiben. */
int programm_ordner(char* buf, int max);
int programm_datenordner(char* buf, int max);

/* Ordner lesen. dir_open liefert Handle (>=0) oder <0. dir_read: 0 = Eintrag
 * geliefert, sonst Ende. Maximal 8 gleichzeitig offene Handles. */
struct dir_eintrag {
    char     name[256];
    uint32_t groesse;
    uint8_t  attribute;      /* 0x10 = Ordner */
    uint16_t datum, zeit;
};
int  dir_open(const char* pfad);
int  dir_read(int handle, struct dir_eintrag* e);
void dir_close(int handle);
int  file_stat(const char* pfad, struct dir_eintrag* e);
```

## Konsole (stdout)

Functions / Funktionen: `print`, `putchar`, `print_int`

```c
/* Text auf stdout schreiben */
void print(const char* text);

/* Zeichen auf stdout schreiben */
void putchar(char c);

/* Zahl als Text ausgeben */
void print_int(int value);
```

## Dateien

Functions / Funktionen: `file_open`, `file_close`, `file_read`, `file_write`, `file_seek`, `file_seek64`, `file_groesse64`, `dir_create`, `file_create`, `file_delete`

```c
int  file_open(const char* path);
void file_close(int fd);
int  file_read(int fd, void* buf, size_t count);
int  file_write(int fd, const void* buf, size_t count);
int  file_seek(int fd, int32_t offset, int whence);
/* Nov 2026: 64-Bit-Positionen (exFAT: Dateien ueber 4 GB). Rueckgabe: neue Position, -1 = Fehler.
 * Hinter das Dateiende ist erlaubt; Schreiben dort fuellt die Luecke mit Nullen. */
int64_t file_seek64(int fd, int64_t offset, int whence);
int64_t file_groesse64(int fd);   /* Dateigroesse (die Position bleibt), -1 = Fehler */
int  dir_create(const char* path);

/* Neue Datei anlegen — file_open() setzt eine bereits existierende
 * Datei voraus (wie ein "open" ohne O_CREAT). Erst mit file_create()
 * lassen sich neue Dateien aus einem Userspace-Programm heraus
 * erzeugen (z.B. Highscore-Dateien). Ueberschreibt NICHT automatisch
 * eine vorhandene Datei — das Aufrufer-Programm sollte selbst pruefen
 * bzw. eine bestehende Datei ggf. vorher loeschen wollen (kein
 * file_delete() bisher vorhanden — nicht gebraucht fuer Minesweeper).
 * Rueckgabe: 0 bei Erfolg. */
int  file_create(const char* path);

/* Datei (oder leeres Verzeichnis) loeschen. 0 = Erfolg. Noetig zum "Ueberschreiben":
 * schreiben ersetzt nicht, es ueberschreibt nur ab Position 0. */
int  file_delete(const char* path);
```

## Fenster

Functions / Funktionen: `win_create`, `win_destroy`, `win_set_title`, `win_capture_rightclick`, `win_nativ`, `win_groesse`

```c
/* Fenster erstellen — gibt Fenster-ID zurück */
int win_create(const char* title, int x, int y, int w, int h);

/* Fenster schließen */
void win_destroy(int win_id);

/* Fenstertitel ändern */
void win_set_title(int win_id, const char* title);

/* Ab jetzt Rechtsklicks in diesem Fenster als EVT_RKLICK bekommen
 * (siehe unten) — UND das automatische System-Kontextmenue
 * (Minimieren/Schliessen) fuer Rechtsklicks in diesem Fenster
 * abschalten. Ohne diesen Aufruf bleibt alles wie bisher: Rechtsklick
 * oeffnet das System-Kontextmenue, das Programm bekommt nichts davon
 * mit. Gedacht fuer Spiele/Programme, die Rechtsklick als eigene
 * Eingabe brauchen (z.B. Minesweeper: Flagge setzen). */
void win_capture_rightclick(int win_id);

/* Fenstergroesse: Normalerweise zeichnet ein Programm in eine feste Leinwand
 * (Groesse beim ersten Zeichnen) und der Fenstermanager skaliert sie auf das
 * Fenster (Seitenverhaeltnis bleibt, Mausklicks werden zurueckgerechnet) -
 * das Programm merkt davon nichts.
 * Wer sein Layout selbst an die Fenstergroesse anpassen will, ruft einmal
 * win_nativ(): dann gibt es keine Skalierung mehr, die Zeichenflaeche ist so gross
 * wie das Fenster (win_groesse() liefert sie), und bei jeder Groessenaenderung
 * kommt EVT_REDRAW. */
void win_nativ(int win_id);
/* Zeichenflaeche des Fensters in Pixeln; Rueckgabe 0 = unbekannt. */
int  win_groesse(int win_id, int* w, int* h);
```

## Grafik (im Fenster zeichnen)

Functions / Funktionen: `gfx_flush`, `zeiger_bereich`, `gfx_blit`, `sys_alloc`, `gfx_fill_rect`, `gfx_alpha_rect`, `gfx_draw_text`, `gfx_put_pixel`, `gfx_draw_bevel`, `gfx_draw_rect`, `gfx_draw_line`

```c
/*
 * Farb-Konstanten — Format 0x00RRGGBB
 *
 * Seit Phase 5.9b sortiert der Kernel die Bytes selbst auf das
 * Format der Grafikkarte um (UEFI GOP legt sie meist als BGRA ab).
 * Hier also ganz normal RGB schreiben — so wie man Farben liest.
 *
 * Vorher standen hier BGRA-Werte; Rot und Blau waren dadurch
 * vertauscht. Wer aeltere Programme hat: neu uebersetzen.
 */
#define COLOR_BLACK       0x00000000
#define COLOR_WHITE       0x00FFFFFF
#define COLOR_RED         0x00FF0000
#define COLOR_GREEN       0x0000FF00
#define COLOR_BLUE        0x000000FF
#define COLOR_YELLOW      0x00FFFF00
#define COLOR_GREY        0x00C0C0C0
#define COLOR_LIGHT_GREY  0x00C0C0C0   /* wie im Kernel benannt */
#define COLOR_DARK_GREY   0x00808080
#define COLOR_NAVY        0x00000080   /* Win95 Titelleiste */
#define COLOR_TEAL        0x00008080   /* Win95 Desktop */

/* Eigene Farbe bauen: rgb(255, 128, 0) = Orange */
#define rgb(r, g, b)  ((uint32_t)(((r) << 16) | ((g) << 8) | (b)))

/* Zeichenbefehle werden gesammelt und gemeinsam abgeschickt (schneller).
 * Das passiert automatisch vor evt_poll/evt_wait/sys_sleep/sys_yield/
 * win_destroy/sys_exit; gfx_flush() erzwingt es sofort. */
void gfx_flush(void);
/* Zeigerform fuer einen Bereich dieses Fensters (beim Zeichnen aufrufen; spaeter gemeldete Bereiche haben Vorrang) */
#define ZG_PFEIL 0
#define ZG_HILFE 5
#define ZG_ARBEIT 6
#define ZG_WARTEN 7
#define ZG_FADENKREUZ 8
#define ZG_TEXT 9
#define ZG_VERBOTEN 10
#define ZG_VERSCHIEBEN 11
#define ZG_HAND 13
void zeiger_bereich(int x, int y, int w, int h, int form);

/* Fertiges Bild (w*h Pixel, 0x00RRGGBB, zeilenweise) bei (x,y) ins Fenster. */
void gfx_blit(int win_id, int x, int y, int w, int h, const uint32_t* pixel);

/* Grosser, genullter Speicher (4-KB-Seiten, bis 96 MB je Programm, frei
 * beim Beenden). Liefert 0 bei Fehler. */
void* sys_alloc(uint64_t seiten);

/* Rechteck füllen */
void gfx_fill_rect(int win_id, int x, int y, int w, int h, uint32_t color);

/* Halbtransparentes Rechteck: argb = 0xAARRGGBB (AA 255 = deckend) wird ueber den vorhandenen Fensterinhalt gelegt */
void gfx_alpha_rect(int win_id, int x, int y, int w, int h, uint32_t argb);

/* Text zeichnen */
void gfx_draw_text(int win_id, int x, int y, const char* text, uint32_t color);

/* Einzelnen Pixel setzen */
void gfx_put_pixel(int win_id, int x, int y, uint32_t color);

/* 3D-Rahmen zeichnen (raised=1 erhaben, raised=0 eingedrückt) */
void gfx_draw_bevel(int win_id, int x, int y, int w, int h, int raised);

/* Rechteck-Umriss (nicht gefüllt) */
void gfx_draw_rect(int win_id, int x, int y, int w, int h, uint32_t color);

/* Linie: waagerecht, senkrecht oder diagonal. */
void gfx_draw_line(int win_id, int x1, int y1, int x2, int y2, uint32_t color);
```

## Events

Functions / Funktionen: `zwischenablage_text_setzen`, `zwischenablage_text_lesen`, `druck_beginnen`, `druck_seite`, `druck_original`, `druck_oeffnen`, `druck_bild`, `evt_poll`, `evt_wait`

```c
/* Event-Typen */
#define EVT_NONE      0
#define EVT_KEY       1    /* param1 = Zeichen, param2 = Modifier beim Druck (MOD_STRG|MOD_SHIFT) */
#define EVT_CLICK     2    /* param1 = x, param2 = y */
#define EVT_CLOSE     3    /* Fenster soll geschlossen werden */
#define EVT_FOCUS     4
#define EVT_UNFOCUS   5
#define EVT_REDRAW    6    /* Fenster muss neu gezeichnet werden */
#define EVT_RKLICK    7    /* param1 = x, param2 = y — nur nach
                            * win_capture_rightclick(), siehe oben */
#define EVT_MOVE      8    /* param1 = x, param2 = y — reine Mausbewegung,
                            * kein Opt-in noetig. Fuer "wird die Maustaste
                            * noch gehalten" siehe mouse_left_held(). */
#define EVT_SEITE     10   /* Maus-Seitentaste: param1 = -1 (Zurueck) oder +1 (Vor) */
#define EVT_SCROLL    9    /* Mausrad ueber dem Fenster: param1 = Rasten (POSITIV = nach unten,
                            * negativ = nach oben), param2 = Modifier (MOD_STRG|MOD_SHIFT).
                            * Wer es nicht braucht, ignoriert es einfach. */

/* Systemweite Zwischenablage (Text), dieselbe wie im Kernel (Editor, WordPad, Browser, Textfelder ...).
 * lesen: Laenge (0 = kein Text in der Ablage); der Text wird auf max-1 Bytes gekuerzt und mit 0 abgeschlossen. */
void zwischenablage_text_setzen(const char* text);
int  zwischenablage_text_lesen(char* buf, int max);
/* Drucken: Seiten (Bild w x zeilen, 0x00RRGGBB) an den Druckdialog des Systems abgeben. druck_bild: ein Bild, ganz in einem Aufruf. */
int  druck_beginnen(const char* titel, int w, int h, int seiten_max);
int  druck_seite(const uint32_t* px, int zeilen);
int  druck_original(const void* daten, uint32_t n);   /* PDF-Datei als Original zum Auftrag (vor druck_oeffnen) */
int  druck_oeffnen(void);
int  druck_bild(const char* titel, const uint32_t* px, int w, int h);

/* Pfeiltasten: kommen als EVT_KEY mit diesen Codes (param1) */
#define KEY_HOCH    0x1C
#define KEY_RUNTER  0x1D
#define KEY_LINKS   0x1E
#define KEY_RECHTS  0x1F
#define KEY_POS1    0x01
#define KEY_ENDE    0x02
#define KEY_EINFG   0x03
#define KEY_ENTF    0x7F
/* Funktionstasten: KEY_F1 + n (F1..F12 = 0x0E..0x19). Zeichen 128-255 = Latin-1 (0x80 = Euro). */
#define KEY_F1      0x0E
#define KEY_F12     0x19

struct event {
    uint32_t type;
    uint32_t window_id;
    int32_t  param1;
    int32_t  param2;
};

/* Event abfragen (nicht-blockierend, gibt 0 zurück wenn kein Event) */
int evt_poll(struct event* evt);

/* Auf Event warten (blockiert bis ein Event kommt) */
int evt_wait(struct event* evt);
```

## String-Hilfsfunktionen

Functions / Funktionen: `w95_strlen`, `w95_strcpy`, `w95_strcmp`, `w95_memset`, `w95_memcpy`, `aufnahme_info`, `aufnahme_oeffnen`, `aufnahme_lesen`, `aufnahme_schliessen`, `kamera_info`, `kamera_modus`, `kamera_oeffnen`, `kamera_bild`, `kamera_schliessen`, `kamera_ton_info`, `kamera_ton_oeffnen`, `kamera_ton_lesen`, `kamera_ton_schliessen`, `netz_verbinden_start`, `netz_verbinden_status`, `netz_verbinden_pruef_start`, `netz_fehler`, `oauth_start`, `oauth_ergebnis`, `oauth_ende`, `virt_info`, `virt_test`, `hv_aufruf`, `netz_klartext_start`, `netz_hochstufen_start`, `netz_senden`, `netz_lesen`, `netz_schliessen`, `netz_aufloesen`, `ton_aus_info`, `ton_aus_oeffnen`, `ton_aus_schreiben`, `ton_aus_latenz_ms`, `ton_aus_schliessen`, `ton_kanal_oeffnen`, `ton_kanal_schreiben`, `ton_kanal_frei`, `ton_datei_abspielen`, `ton_puffer_abspielen`, `ton_kanal_lautstaerke`, `ton_kanal_pause`, `ton_kanal_laeuft`, `ton_kanal_schliessen`, `ton_fehlertext`, `reg_key_erstellen`, `reg_key_loeschen`, `reg_key_umbenennen`, `reg_key_info`, `reg_key_enum`, `reg_wert_enum`, `konto_name`, `reg_wert_lesen`, `reg_wert_setzen`, `reg_wert_loeschen`, `reg_wert_umbenennen`, `reg_stapel`, `reg_key_virtuell`, `reg_dword_lesen`, `reg_sz_lesen`

```c
size_t w95_strlen(const char* str);
void   w95_strcpy(char* dest, const char* src);
int    w95_strcmp(const char* a, const char* b);
void*  w95_memset(void* dest, int val, size_t count);
void*  w95_memcpy(void* dest, const void* src, size_t count);

/* Aufnahme: aufnahme_info() liefert die Laenge des Quellnamens ("Mikrofon"/"Line-In"), 0 = keine Aufnahme moeglich.
 * aufnahme_oeffnen(rate, kanaele): 16 Bit, 0 = ok. aufnahme_lesen() blockiert nie (0 = noch nichts da). */
int  aufnahme_info(char* name, int max);
int  aufnahme_oeffnen(uint32_t rate, int kanaele);
int  aufnahme_lesen(void* buf, int max);
void aufnahme_schliessen(void);

/* Kamera (UVC): kamera_info() liefert die Laenge des Namens, 0 = keine Kamera. kamera_modus(i, &m) liest Modus i
 * (Aufloesung, Format 1 = MJPEG / 2 = YUY2, Bildraten), -1 = zu Ende. kamera_oeffnen(modus, fps): 0 = ok.
 * kamera_bild(buf, max, meta): meta[0] = zuletzt gesehene Nummer (Eingabe); liefert Bytes (0 = nichts Neues),
 * danach meta = {Nummer, Format, Breite, Hoehe, Bytes}. Blockiert nie. */
struct kam_modus { uint32_t w, h, format, n_fps, fps[6]; };
int  kamera_info(char* name, int max);
int  kamera_modus(int index, struct kam_modus* m);
int  kamera_oeffnen(int modus, int fps);
int  kamera_bild(void* buf, int max, uint32_t* meta);
void kamera_schliessen(void);
int  kamera_ton_info(void);                          /* 1 = Kamera hat ein Mikrofon */
int  kamera_ton_oeffnen(int rate, int kanaele);      /* 16 Bit; 0 ok, -2 belegt */
int  kamera_ton_lesen(void* buf, int max);           /* Bytes, 0 = nichts */
void kamera_ton_schliessen(void);
/* Verschluesselte Verbindung zu einer Gegenstelle mit eigenem Zertifikat, Aufbau im Hintergrund (das System laeuft weiter).
 * netz_verbinden_start(ip, port, pin, name): ip = IPv4 (Byte 0 = erstes Oktett) oder 0 + name aufloesen; pin = 32 Byte
 * SHA-256-Fingerabdruck oder NULL (nur messen). 0 = gestartet, -4 = Netz gerade belegt, -1 = Fehler.
 * netz_verbinden_status(fp_aus, abbrechen): -9 = laeuft noch, sonst Ergebnis: Handle >= 0, -1 Fehler, -2 Fingerabdruck weicht ab,
 * -3 keine Netzwerk-Adresse, -5 Name nicht aufloesbar; fp_aus bekommt den Fingerabdruck. Lesen wartet nie. */
int  netz_verbinden_start(uint32_t ip, int port, const uint8_t* pin, const char* name);
int  netz_verbinden_status(uint8_t* fp_aus, int abbrechen);
/* Wie netz_verbinden_start, aber mit Pruefung der Zertifikatskette und des Hostnamens gegen die eingebetteten Wurzeln
 * (normales HTTPS-Verhalten). Das Ergebnis kommt ueber netz_verbinden_status(). netz_fehler() nennt danach den Grund:
 * Bits 0-7 = Art (0 keiner, 1 TCP, 2 Zertifikat, 3 Handshake, 4 keine Antwort, 5 Speicher, 6 kein Platz),
 * Bits 8-.. = Zertifikats-Flags (1 abgelaufen, 4 Name passt nicht, 8 Aussteller nicht bekannt, 0x200 noch nicht gueltig). */
int  netz_verbinden_pruef_start(int port, const char* host);
int  netz_fehler(void);
int  oauth_start(const char* url, const char* anfang);   /* Browser oeffnet url; Weiterleitung zu anfang* wird abgefangen */
int  oauth_ergebnis(char* buf, int max);                 /* -1 wartet, -2 nichts aktiv, sonst Laenge */
void oauth_ende(void);
/* Hardware-Virtualisierung (nur Abfrage, schaltet nichts ein); gleiche Felder wie kernel/virt.h */
struct virt_info {
    uint32_t hersteller, status, flags, unter_hypervisor;
    uint32_t cpu_eax1, svm_rev, svm_asids, vmx_rev, rsv;
    uint64_t vmx_basic, ept_cap;
    char     name[52];
};
int virt_info(struct virt_info* v);
/* Gast-Test mit AMD-V (Stufe 1); gleiche Felder wie struct svm_bericht in kernel/svm.h */
struct virt_test_bericht {
    int32_t  ergebnis;                 /* 0 bestanden, 1 nicht moeglich, 2 Fehler/Abweichung */
    uint32_t exits;
    uint32_t exit_code[16], exit_info1[16];
    uint32_t port, port_wert, cpuid_ebx, cpuid_edx, cpuid_ecx, gast_speicher;
    uint64_t gast_rax, letzte_rip, letzte_info2;
    char     text[640];
};
int virt_test(struct virt_test_bericht* b);
/* Hardware-Virtualisierung Stufe 2: gleiche Strukturen wie kernel/hv.h */
#define HV_BEFEHL_ERZEUGEN 1
#define HV_BEFEHL_LAUFEN   2
#define HV_BEFEHL_ENDEN    3
#define HV_BEFEHL_PRUEFEN  4
#define HV_BEFEHL_SELBSTTEST 5
#define HV_G_EMULIEREN   1
#define HV_G_HLT         2
#define HV_G_ZEIT        3
#define HV_G_IRQFENSTER  4
#define HV_G_SHUTDOWN    5
#define HV_G_FEHLER      6
#define HV_LOECHER_MAX 8
struct hv_loch { uint64_t von, bis; };
struct hv_erzeugen { uint64_t ram_adresse, ram_groesse; uint32_t anzahl_loecher, rsv; struct hv_loch loecher[HV_LOECHER_MAX]; };
struct hv_seg { uint16_t sel, attr; uint32_t limit; uint64_t base; };
struct hv_zustand {
    uint64_t r[16]; uint64_t rip, rflags;
    struct hv_seg es, cs, ss, ds, fs, gs, ldtr, tr, gdtr, idtr;
    uint64_t cr0, cr2, cr3, cr4, efer, dr6, dr7, gpat;
    uint64_t star, lstar, cstar, sfmask, kgsbase, sysenter_cs, sysenter_esp, sysenter_eip;
    uint32_t cpl, int_shadow, inj, inj_fehlercode, irq_fenster, rsv1, grund, rsv2;
    uint64_t exit_code, info1, info2, laeufe;
};
int hv_aufruf(int befehl, void* arg2, uint64_t arg3);   /* Rueckgabe: >= 0 ok bzw. Grund (HV_G_*), negativ = Fehler */
/* status: 0 nicht unterstuetzt, 1 vom BIOS abgeschaltet, 2 verfuegbar, 3 schon belegt; hersteller: 1 Intel, 2 AMD */
#define VIRT_F_GESCHACHTELT_SEITEN 0x01
#define VIRT_F_UNRESTRICTED        0x02
#define VIRT_F_VPID_ASID           0x04
#define VIRT_F_EPT_2M              0x08
#define VIRT_F_EPT_1G              0x10
#define VIRT_F_NRIPS               0x20
#define VIRT_F_SPERRE_OFFEN        0x40
#define VIRT_F_VMCS_SCHATTEN       0x80
/* STARTTLS: netz_klartext_start(ip, port, name) baut nur TCP auf (Ergebnis wie bei netz_verbinden_status(): Handle). Mit netz_senden/netz_lesen
 * wird im Klartext gesprochen (nicht blockierend). netz_hochstufen_start(h, pruef, pin, name) startet dann TLS auf derselben Verbindung;
 * pruef = 1: Kette und Hostname (name Pflicht), 0: Fingerabdruck (pin 32 Byte oder NULL = nur messen, fp kommt aus netz_verbinden_status()).
 * Ergebnis ueber netz_verbinden_status(): Handle (gleich), -1 Fehler, -2 Fingerabdruck weicht ab; bei Fehler ist die Verbindung geschlossen. */
int  netz_klartext_start(uint32_t ip, int port, const char* name);
int  netz_hochstufen_start(int h, int pruef, const uint8_t* pin, const char* name);
int  netz_senden(int h, const void* buf, int len);
int  netz_lesen(int h, void* buf, int max);       /* Bytes, 0 = nichts, -2 Ende, -1 Fehler */
void netz_schliessen(int h);
uint32_t netz_aufloesen(const char* name);        /* 0 = nicht gefunden */
int  ton_aus_info(void);
int  ton_aus_oeffnen(int rate, int kanaele);      /* 16 Bit */
int  ton_aus_schreiben(const void* buf, int bytes);   /* wartet, bis der Ton uebernommen ist */
int  ton_aus_latenz_ms(void);                    /* geschaetzte Verzoegerung Schreiben -> Hoeren (ms), 0 = nicht offen */
void ton_aus_schliessen(void);

/* ── Tonkanaele (Dez 2026) ──
 * Jedes Programm hat bis zu 4 eigene Kanaele, die das System mischt (mehrere Programme klingen gleichzeitig).
 * Ein Kanal gehoert dem Programm; beim Beenden (auch Absturz) wird er freigegeben.
 * Rueckgabe der Oeffnen-/Abspielaufrufe: Handle > 0, sonst einer der TON_E_-Werte (Text: ton_fehlertext).
 * Die ton_aus_*-Aufrufe oben gibt es weiter; sie benutzen einen dieser Kanaele. */
#define TON_E_KEINE_HW   -1     /* keine Tonhardware oder ungueltige Angaben */
#define TON_E_BELEGT     -2     /* alle Kanaele des Programms (4) oder des Systems belegt */
#define TON_E_SPEICHER   -3
#define TON_E_DATEI      -4     /* Datei fehlt, darf nicht gelesen werden (Recht Dateien) oder ist nicht abspielbar */
#define TON_E_HANDLE     -5
#define TON_SCHLEIFE     1      /* flags: endlos wiederholen, bis ton_kanal_schliessen */
/* Eigener PCM-Strom: 16 Bit, 1 oder 2 Kanaele, 4000-96000 Hz. schreiben wartet, bis alles uebernommen ist;
 * ton_kanal_frei sagt, wie viele Bytes ohne Warten passen (fuer Programme, die nie haengen duerfen). */
int  ton_kanal_oeffnen(int rate, int kanaele);
int  ton_kanal_schreiben(int h, const void* buf, int bytes);
int  ton_kanal_frei(int h);
/* Datei abspielen (WAV 8/16/24 Bit, MP3, FLAC, OGG/Opus, M4A/AAC): kehrt sofort zurueck, Laden und Abspielen im Hintergrund.
 * Laengere Stuecke als etwa 4 Minuten (Stereo, 48 kHz) werden nach dieser Zeit abgeschnitten. */
int  ton_datei_abspielen(const char* pfad, int lautstaerke, int flags);
/* Fertigen Klang abspielen (16 Bit, verschraenkt); der Puffer wird kopiert und darf danach geaendert werden. */
int  ton_puffer_abspielen(const void* pcm, int bytes, int rate, int kanaele, int lautstaerke, int flags);
int  ton_kanal_lautstaerke(int h, int lautstaerke);     /* 0-100, nur dieser Kanal */
int  ton_kanal_pause(int h, int an);                    /* Datei/Puffer anhalten (1) oder weiter (0) */
int  ton_kanal_laeuft(int h);                           /* 1 laeuft oder laedt, 0 fertig, TON_E_DATEI = nicht abspielbar */
int  ton_kanal_schliessen(int h, int sofort);           /* sofort=0: den Rest noch ausklingen lassen */
int  ton_fehlertext(char* buf, int max);                /* letzter Ton-Fehler dieses Programms, "" = keiner */


/* ── Registrierung (siehe kernel/registry.h) ── */
#define REG_NONE 0
#define REG_SZ 1
#define REG_EXPAND_SZ 2
#define REG_BINARY 3
#define REG_DWORD 4
#define REG_MULTI_SZ 7
#define REG_QWORD 11
#define REG_OK 0
#define REG_E_NICHT_GEFUNDEN (-1)
#define REG_E_ZUGRIFF (-2)
#define REG_E_UNGUELTIG (-3)
#define REG_E_VOLL (-4)
#define REG_E_VORHANDEN (-5)
#define REG_E_GESCHUETZT (-6)
#define REG_E_KLEIN (-7)
#define REG_E_SPEICHERN (-8)
#define REG_E_NICHT_LEER (-9)
#define REG_MAX_NAME 255
#define REG_MAX_DATEN 65536u
/* Pfade mit Backslash: "HKLM\\SOFTWARE\\Firma\\Programm" oder "HKCU\\Software\\..."; Rueckgabe REG_OK oder REG_E_* */
int reg_key_erstellen(const char* pfad);
int reg_key_loeschen(const char* pfad, int rekursiv);
int reg_key_umbenennen(const char* pfad, const char* neuer_name);
int reg_key_info(const char* pfad, uint32_t* anz_keys, uint32_t* anz_werte);
int reg_key_enum(const char* pfad, uint32_t index, char* name, uint32_t max);       /* pfad "" = die beiden Wurzeln */
int reg_wert_enum(const char* pfad, uint32_t index, char* name, uint32_t name_max, uint32_t* typ, void* daten, uint32_t daten_max, uint32_t* laenge);
/* Kontoname Nr. index (0, 1, ...) in name (max <= 64 Byte); Rueckgabe: Kontoart (0 Administrator, 1 Benutzer, 2 Gast) oder -1 am Ende der Liste */
int konto_name(int index, char* name, int max);
int reg_wert_lesen(const char* pfad, const char* name, uint32_t* typ, void* daten, uint32_t daten_max, uint32_t* laenge);
int reg_wert_setzen(const char* pfad, const char* name, uint32_t typ, const void* daten, uint32_t laenge);
int reg_wert_loeschen(const char* pfad, const char* name);
int reg_wert_umbenennen(const char* pfad, const char* alt, const char* neu);
int reg_stapel(int an);                       /* 1 = Datei erst am Ende schreiben, 0 = beenden und speichern */
int reg_key_virtuell(const char* pfad);       /* 1 = gespiegelte Einstellungsdatei */
int reg_dword_lesen(const char* pfad, const char* name, uint32_t standard);
int reg_sz_lesen(const char* pfad, const char* name, char* out, int max);   /* 0 = ok */
```

# leiste.h (toolbar / Werkzeugleiste)

Every key of a program is also a button (see `UI_KONVENTION.md` in the source tree).

Jede Taste eines Programms gibt es auch als Knopf (siehe `UI_KONVENTION.md` im Quellbaum).

## Werkzeugleiste

Functions / Funktionen: `lk_len`, `lk_breite`, `lk_layout`, `leiste_hoehe`, `leiste_zeichnen`, `leiste_klick`

```c
/*
 * leiste.h — gemeinsame Werkzeugleiste fuer Win95OS-Programme.
 *
 * Jede Taste, die ein Programm kennt, gibt es auch als Knopf: ein Knopf ist
 * nichts anderes als "dieses Zeichen mit diesen Modifikatoren". Er ruft also
 * dieselbe taste()-Funktion auf wie die Tastatur -> beides verhaelt sich
 * garantiert gleich. Gezeichnet wird mit den vorhandenen Widgets (wg_knopf).
 *
 * Benutzung:
 *   static const lk_t K[] = { {"Oeffnen",'o',MOD_STRG,0,0}, LK_TRENNER, {"Info",'i',0,info_an,0} };
 *   leiste_zeichnen(win, K, LK_N(K), KLIENT_B);     // beim Zeichnen
 *   if (leiste_klick(K, LK_N(K), KLIENT_B, x, y, &c, &m)) taste(c, m);   // beim Klick
 *
 * an    : optional, liefert 1 wenn der Knopf "eingerastet" dargestellt werden soll
 * aktiv : optional, liefert 0 wenn der Knopf gerade nichts bewirkt (ausgegraut, kein Klick)
 * Zeilenumbruch automatisch; Hoehe einer Zeile = LK_ZEILE. Leistenhoehe = leiste_hoehe().
 */
#ifndef LEISTE_H
#define LEISTE_H

#include "w95lib.h"
#include "widgets.h"
#include "framebuffer_user.h"

typedef struct {
    const char* text;      /* 0 = Trenner */
    int taste;
    int mod;
    int (*an)(void);
    int (*aktiv)(void);
} lk_t;

#define LK_TRENNER { 0, 0, 0, 0, 0 }
#define LK_N(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define LK_RAND   4          /* Abstand zum Fensterrand */
#define LK_LUECKE 2          /* zwischen Knoepfen */
#define LK_TRENN  8          /* Breite eines Trenners */
#define LK_PAD    8          /* Innenabstand je Knopf (Text + PAD) */
#define LK_ZEILE  (WG_KNOPF_H + 2)
#define LK_H(zeilen) (LK_RAND - 1 + (zeilen) * LK_ZEILE + 2)   /* Leistenhoehe in Pixeln */

static inline int lk_len(const char* s) { int n = 0; while (s[n]) n++; return n; }
static inline int lk_breite(const lk_t* k) { return lk_len(k->text) * 8 + LK_PAD; }

/* Position des i-ten Knopfes (Trenner: nur x-Vorschub). Rueckgabe: Zeilenanzahl */
static inline int lk_layout(const lk_t* k, int n, int breite, int* xs, int* ys) {
    int x = LK_RAND, zeile = 0;
    for (int i = 0; i < n; i++) {
        if (!k[i].text) {
            x += LK_TRENN - LK_LUECKE;
            xs[i] = x; ys[i] = zeile;
            continue;
        }
        int w = lk_breite(&k[i]);
        if (x + w > breite - LK_RAND && x > LK_RAND) { x = LK_RAND; zeile++; }
        xs[i] = x; ys[i] = zeile;
        x += w + LK_LUECKE;
    }
    return zeile + 1;
}

static inline int leiste_hoehe(const lk_t* k, int n, int breite) {
    int xs[96], ys[96];
    if (n > 96) n = 96;
    return LK_H(lk_layout(k, n, breite, xs, ys));
}

static inline void leiste_zeichnen(int win, const lk_t* k, int n, int breite) {
    int xs[96], ys[96];
    if (n > 96) n = 96;
    int z = lk_layout(k, n, breite, xs, ys);
    int h = LK_H(z);
    wg_fenster_setzen(win);
    gfx_fill_rect(win, 0, 0, breite, h, COLOR_GREY);
    for (int i = 0; i < n; i++) {
        if (!k[i].text) continue;
        int akt = k[i].aktiv ? k[i].aktiv() : 1;
        int an = k[i].an ? k[i].an() : 0;
        wg_knopf(xs[i], LK_RAND - 1 + ys[i] * LK_ZEILE, (uint32_t)lk_breite(&k[i]), WG_KNOPF_H, k[i].text, an, akt);
    }
    gfx_draw_line(win, 0, h - 1, breite - 1, h - 1, COLOR_DARK_GREY);
}

/* 1 = ein (aktiver) Knopf wurde getroffen; *c / *m bekommen die zugehoerige Taste */
static inline int leiste_klick(const lk_t* k, int n, int breite, int mx, int my, int* c, int* m) {
    int xs[96], ys[96];
    if (n > 96) n = 96;
    lk_layout(k, n, breite, xs, ys);
    for (int i = 0; i < n; i++) {
        if (!k[i].text) continue;
        if (wg_knopf_getroffen(xs[i], LK_RAND - 1 + ys[i] * LK_ZEILE, (uint32_t)lk_breite(&k[i]), WG_KNOPF_H, mx, my)) {
            if (k[i].aktiv && !k[i].aktiv()) return 0;
            *c = k[i].taste; *m = k[i].mod;
            return 1;
        }
    }
    return 0;
}

#endif
```

# dateidialog.h (open and save / Oeffnen und Speichern)

Only the part for using it; the rest of the file is the implementation.

Nur der Teil zum Benutzen; der Rest der Datei ist die Umsetzung.

```c
/*
 * dateidialog.h — gemeinsamer Oeffnen-/Speichern-Dialog fuer Win95OS-Programme.
 *
 * Header-only. Der Dialog laeuft im Fenster des Programms: er faellt in seine
 * eigene Ereignisschleife, zeichnet die ganze Zeichenflaeche (bw x bh) und gibt
 * danach zurueck. Das Programm muss anschliessend selbst neu zeichnen.
 *
 *   int datei_dialog(win, bw, bh, speichern, titel, ext, pfad)
 *     speichern : 0 = Oeffnen (Datei muss existieren), 1 = Speichern
 *     ext       : Dateiendung als Filter ("BMP", mehrere mit ';': "BMP;PNG"), oder 0/"" fuer alle Dateien.
 *                 Beim Speichern wird sie angehaengt, falls kein Punkt im Namen ist.
 *     pfad      : Ein/Aus, mind. 260 Byte. Ein: Startordner ("C:\WIN95OS") oder
 *                 voller Pfad einer Datei (dann Ordner + Name vorbelegt).
 *                 Aus: voller Pfad der gewaehlten Datei.
 *   Rueckgabe: 1 = gewaehlt, 0 = abgebrochen, -1 = Fenster wurde geschlossen
 *              (Programm soll sich beenden).
 *
 * Bedienung: Pfeile hoch/runter, Bild hoch/runter, Pos1/Ende waehlen; Enter oeffnet
 * Ordner bzw. bestaetigt; Tippen aendert den Dateinamen; Esc bricht ab; Doppelklick.
 * Ordner "..": eine Ebene hoch. Beim Speichern ueber eine vorhandene Datei: zweites
 * Enter bestaetigt das Ueberschreiben.
 */
static int datei_dialog(int win, int bw, int bh, int speichern, const char* titel, const char* ext, char* pfad);
```

# widgets.h (controls / Bedienelemente)

Buttons, text fields, lists, check boxes ... the same controls as in the system. In programs, call `wg_fenster_setzen(win)` once before drawing.

Knoepfe, Textfelder, Listen, Haekchen ... dieselben Elemente wie im System. In Programmen vor dem Zeichnen einmal `wg_fenster_setzen(win)` aufrufen.

## Bedienelemente

Functions / Funktionen: `wg_knopf`, `wg_maus_zustand`, `wg_reg_leeren`, `wg_reg_bereich_leeren`, `wg_reg_fenster`, `wg_reg_schnappschuss`, `wg_reg_zurueckspielen`, `wg_fenster_versetzen`, `wg_zeiger_bereich`, `wg_zeiger_rahmen_ende`, `wg_zeiger_form`, `wg_reg_treffer`, `wg_reg_gedrueckt_gezeichnet`, `wg_reg_gezeichnet_zuruecksetzen`, `wg_knopf_getroffen`, `wg_haekchen`, `wg_haekchen_getroffen`, `wg_punkt`, `wg_punkt_getroffen`, `wg_textfeld_init`, `wg_textfeld_zeichnen`, `wg_textfeld_getroffen`, `wg_textfeld_taste`, `wg_textfeld_markieren`, `wg_textfeld_markierung`, `wg_textfeld_alles`, `wg_textfeld_maus`, `wg_textfeld_fenster_vergessen`, `wg_maus_flaeche`, `wg_hook_mods`, `wg_hook_ticks`, `wg_hook_zw_setzen`, `wg_hook_zw_lesen`, `wg_liste_init`, `wg_liste_zeichnen`, `wg_liste_klick`, `wg_liste_rollen`, `wg_liste_fenster_vergessen`, `wg_liste_rad`, `wg_rollbalken_zeichnen`, `wg_rollbalken_klick`, `wg_rollbalken_ziehen`, `wg_rollbalken_h_zeichnen`, `wg_rollbalken_h_klick`, `wg_rollbalken_h_ziehen`, `wg_gruppe`, `wg_text`

```c
#ifndef WIDGETS_H
#define WIDGETS_H

#include <stdint.h>

/*
 * Dialogelemente im Win95-Stil
 *
 * Bisher hat jedes Programm seine Knöpfe und Auswahlfelder selbst
 * gezeichnet und die Klicks selbst ausgewertet. Bei drei Programmen
 * geht das noch; ab der Systemsteuerung mit ihren neun Applets
 * wäre es Verschwendung.
 *
 * Diese Bausteine übernehmen beides: Zeichnen und Treffer prüfen.
 * Die Programme behalten ihren Zustand selbst — die Bausteine
 * merken sich nichts, außer dem Textfeld, das einen Puffer braucht.
 *
 * Alle Koordinaten sind relativ zum Zeichenursprung des Fensters,
 * so wie ihn der Paint-Callback bekommt.
 */

/* ─── Farben (0x00RRGGBB) ─── */
#define WG_HINTERGRUND   0x00C0C0C0
#define WG_TEXT          0x00000000
#define WG_TEXT_GRAU     0x00808080
#define WG_FELD          0x00FFFFFF
#define WG_AUSWAHL       0x00000080
#define WG_AUSWAHL_TEXT  0x00FFFFFF

/* ─── Maße ─── */
#define WG_ZEILE_H       16     /* Höhe einer Listenzeile */
#define WG_KNOPF_H       24
#define WG_FELD_H        20
#define WG_KAESTCHEN     13     /* Kantenlänge von Häkchen/Punkt */

/* ═══ Knopf ═══ */
void wg_knopf(int32_t x, int32_t y, uint32_t w, uint32_t h,
              const char* text, int gedrueckt, int aktiv);

/* Dreistufige Rueckmeldung (Win95): normal / Zeiger darueber (grauer Rahmen) /
 * gedrueckt (versenkt). Der Zustand kommt vom Fenstersystem (nur im Kernel;
 * in Userspace-Programmen bleibt alles beim Alten). */
void wg_maus_zustand(int32_t mx, int32_t my, int links_unten, int32_t start_x, int32_t start_y, int start_gueltig);
void wg_reg_leeren(void);
void wg_reg_bereich_leeren(int32_t x, int32_t y, int32_t w, int32_t h);
void wg_reg_fenster(int id);
/* Fenster-Zwischenpuffer (wm.c): wird ein Fensterinhalt nicht neu gezeichnet, sondern aus dem Puffer kopiert,
 * fehlen die beim Zeichnen gemachten Anmeldungen (Knoepfe, Zeigerformen) bzw. stehen nach einem Verschieben an
 * der alten Stelle. Schnappschuss nach dem Zeichnen (relativ zu ox/oy), Zurueckspielen beim Kopieren. */
#define WG_SCHNAPP_KN 64
#define WG_SCHNAPP_ZB 32
struct wg_reg_schnapp {
    int n_kn, n_zb;
    struct { int32_t x, y, w, h; } kn[WG_SCHNAPP_KN];
    struct { int32_t x, y, w, h; int form; } zb[WG_SCHNAPP_ZB];
    int voll;   /* 1 = mehr Anmeldungen als Platz: Puffer dieses Fensters nicht benutzen */
};
void wg_reg_schnappschuss(int fenster, int32_t ox, int32_t oy, struct wg_reg_schnapp* s);
void wg_reg_zurueckspielen(int fenster, int32_t ox, int32_t oy, const struct wg_reg_schnapp* s);
/* Dauerhafte Anmeldungen (Listen-Mausrad, Mausfelder, Textfelder) eines Fensters um dx/dy verschieben. */
void wg_fenster_versetzen(int fenster, int32_t dx, int32_t dy);
void wg_zeiger_bereich(int32_t x, int32_t y, int32_t w, int32_t h, int form);   /* Form = enum cursor_form */
void wg_zeiger_rahmen_ende(void);   /* nur Benutzerraum (w95lib) */
int  wg_zeiger_form(int32_t mx, int32_t my, int fenster_id);                  /* -1 = keine */
int  wg_reg_treffer(int32_t mx, int32_t my, int fenster_id, int32_t* x, int32_t* y, int32_t* w, int32_t* h);
int  wg_reg_gedrueckt_gezeichnet(void);   /* 1 = der gedrueckte Zustand wurde seit dem letzten Druecken gezeichnet */
void wg_reg_gezeichnet_zuruecksetzen(void);

/* Trifft ein Klick den Knopf? */
int  wg_knopf_getroffen(int32_t x, int32_t y, uint32_t w, uint32_t h,
                        int32_t mx, int32_t my);

/* ═══ Häkchenfeld ═══ */
void wg_haekchen(int32_t x, int32_t y, const char* text,
                 int gesetzt, int aktiv);
int  wg_haekchen_getroffen(int32_t x, int32_t y, const char* text,
                           int32_t mx, int32_t my);

/* ═══ Auswahlpunkt (nur einer je Gruppe) ═══ */
void wg_punkt(int32_t x, int32_t y, const char* text,
              int gesetzt, int aktiv);
int  wg_punkt_getroffen(int32_t x, int32_t y, const char* text,
                        int32_t mx, int32_t my);

/* ═══ Textfeld ═══
 *
 * Der Zustand gehört dem Programm. Das Feld zeichnet nur und
 * verarbeitet Tastendrücke.
 */
struct wg_textfeld {
    char     text[128];
    uint32_t laenge;
    uint32_t cursor;        /* Schreibmarke */
    int      aktiv;         /* hat die Eingabe? */
    int      maskiert;      /* 1 = Zeichen als '*' zeichnen (Kennwortfelder) */
    /* Markierung (dunkelblau). Gilt nur, solange cursor/laenge so stehen wie beim letzten Setzen; aendert ein Programm Text oder
     * Schreibmarke direkt, verfaellt sie von selbst. Nicht von Hand setzen: wg_textfeld_markieren(). */
    uint32_t anker;         /* anderes Ende der Markierung */
    uint32_t sel_cursor;    /* Schreibmarke beim Setzen */
    uint32_t sel_laenge;    /* Textlaenge beim Setzen */
};

void wg_textfeld_init(struct wg_textfeld* f, const char* vorgabe);
void wg_textfeld_zeichnen(struct wg_textfeld* f, int32_t x, int32_t y,
                          uint32_t w);
int  wg_textfeld_getroffen(int32_t x, int32_t y, uint32_t w,
                           int32_t mx, int32_t my);

/* Tastendruck verarbeiten. Rückgabe: 1 = Eingabe verändert,
 * 2 = Eingabetaste gedrückt, 0 = nichts passiert.
 * Wie in Windows 95: Pfeile (mit Strg wortweise), Pos1/Ende, Entf, Rücktaste, Umschalt = markieren,
 * Strg+A alles, Strg+C kopieren, Strg+X ausschneiden, Strg+V einfügen (systemweite Zwischenablage; Kennwortfelder kopieren nie).
 * Eingaben ersetzen die Markierung. Rückgabe 1 auch, wenn sich nur Schreibmarke/Markierung bewegt hat (neu zeichnen). */
int  wg_textfeld_taste(struct wg_textfeld* f, char c);
/* Markierung setzen (anker .. cursor) bzw. lesen (1 = es ist etwas markiert) bzw. alles markieren */
void wg_textfeld_markieren(struct wg_textfeld* f, uint32_t anker, uint32_t cursor);
int  wg_textfeld_markierung(const struct wg_textfeld* f, uint32_t* von, uint32_t* bis);
void wg_textfeld_alles(struct wg_textfeld* f);
/* Maus: Druck setzt die Schreibmarke (Doppelklick = Wort), Ziehen markiert. fenster = Nummer wie bei wg_reg_fenster,
 * mx/my = Koordinaten wie beim Zeichnen. art 0 = Druck, 1 = Bewegung bei gedrueckter Taste, 2 = Loslassen. 1 = ein Textfeld war betroffen. */
int  wg_textfeld_maus(int fenster, int32_t mx, int32_t my, int art);
void wg_textfeld_fenster_vergessen(int fenster);
/* Eigene Eingabeflaeche (z.B. Editor-Textbereich): beim Zeichnen anmelden. Druck, Ziehen und Loslassen in der Flaeche rufen cb(ctx, art, mx, my)
 * (art 0 Druck, 1 Ziehen, 2 Loslassen; Koordinaten wie beim Zeichnen). Gilt fuer das Fenster aus wg_reg_fenster. */
void wg_maus_flaeche(int32_t x, int32_t y, int32_t w, int32_t h, void (*cb)(int ctx, int art, int32_t mx, int32_t my), int ctx);
/* Anbindung an System (Kernel: clipboard.c/keyboard; Benutzerraum: w95lib). Ohne Anbindung: keine Zwischenablage, keine Umschalt-/Strg-Tasten. */
int  wg_hook_mods(void);                          /* Bit0 Strg, Bit1 Umschalt */
uint64_t wg_hook_ticks(void);                     /* 100 Hz */
void wg_hook_zw_setzen(const char* text);
const char* wg_hook_zw_lesen(void);               /* NULL = kein Text in der Ablage */

/* ═══ Liste ═══
 *
 * Zeigt Einträge untereinander, einer kann ausgewählt sein.
 * Bei mehr Einträgen als Platz wird gescrollt.
 */
struct wg_liste {
    const char** eintraege;
    int          anzahl;
    int          ausgewaehlt;    /* -1 = keiner */
    int          erster;         /* oberster sichtbarer Eintrag */
    int          sichtbar;       /* wie viele passen hinein */
    int          sel_gesehen;    /* Auswahl, fuer die zuletzt "sichtbar halten" lief (damit Rad-Scrollen nicht zurueckspringt) */
};

void wg_liste_init(struct wg_liste* l, const char** eintraege, int anzahl);
/* Fuellfarbe von Listen, Textfeldern und Haekchen/Punkten (Vorgabe WG_FELD = weiss). Fenster mit komplett grauem Hintergrund setzen WG_HINTERGRUND
 * waehrend des Zeichnens und stellen WG_FELD danach wieder her. */
extern uint32_t wg_feld_farbe;
void wg_liste_zeichnen(struct wg_liste* l, int32_t x, int32_t y,
                       uint32_t w, uint32_t h);

/* Klick verarbeiten. Rückgabe: Index des getroffenen Eintrags,
 * oder -1 wenn daneben. */
int  wg_liste_klick(struct wg_liste* l, int32_t x, int32_t y,
                    uint32_t w, uint32_t h, int32_t mx, int32_t my);

/* Um n Zeilen rollen (negativ = nach oben) */
void wg_liste_rollen(struct wg_liste* l, int n);

/* Mausrad fuer Listen: alle von wg_liste_zeichnen() gezeichneten Listen
 * merken sich Fenster + Bildschirmrechteck. wm_handle_wheel() ruft
 * wg_liste_rad() auf, bevor es dem Fenster ein WM_EVENT_SCROLL schickt —
 * Rueckgabe 1 = eine Liste unter dem Zeiger hat gescrollt (3 Zeilen je
 * Raste, positiv = nach unten). wg_zeichen_fenster setzt der
 * Fenstermanager vor jedem on_paint(); wg_liste_fenster_vergessen()
 * raeumt vor dem Neuzeichnen die alten Eintraege dieses Fensters ab. */
extern int wg_zeichen_fenster;
void wg_liste_fenster_vergessen(int win);
int  wg_liste_rad(int win, int32_t mx, int32_t my, int rasten);

/* ═══ Vertikale Bildlaufleiste (Pfeile oben/unten, Spur, ziehbarer Schieber) ═══
 * Einheiten frei waehlbar (Zeilen, Pixel): gesamt = Gesamtumfang,
 * sichtbar = was gleichzeitig passt, pos = erstes sichtbares (0..gesamt-sichtbar). */
#define WG_ROLLBALKEN_B 16
void wg_rollbalken_zeichnen(int32_t x, int32_t y, uint32_t h, int gesamt, int sichtbar, int pos);
/* Klick: Rueckgabe 1 = die Leiste wurde getroffen, *pos ist angepasst (Pfeil = +-schritt,
 * Spur = +-sichtbar). Wurde der Schieber gegriffen, steht in *zieh_versatz der Abstand
 * Griffpunkt-Schieberoberkante (sonst -1) — fuer wg_rollbalken_ziehen(). */
int  wg_rollbalken_klick(int32_t x, int32_t y, uint32_t h, int gesamt, int sichtbar, int schritt,
                         int* pos, int* zieh_versatz, int32_t mx, int32_t my);
/* Waehrend des Ziehens: neue pos aus der Mausposition my. */
int  wg_rollbalken_ziehen(int32_t y, uint32_t h, int gesamt, int sichtbar, int zieh_versatz, int32_t my);
/* Waagerechte Leiste (Hoehe WG_ROLLBALKEN_B), gleiche Bedeutung der Parameter mit x/w/mx statt y/h/my */
void wg_rollbalken_h_zeichnen(int32_t x, int32_t y, uint32_t w, int gesamt, int sichtbar, int pos);
int  wg_rollbalken_h_klick(int32_t x, int32_t y, uint32_t w, int gesamt, int sichtbar, int schritt,
                           int* pos, int* zieh_versatz, int32_t mx, int32_t my);
int  wg_rollbalken_h_ziehen(int32_t x, uint32_t w, int gesamt, int sichtbar, int zieh_versatz, int32_t mx);

/* ═══ Rahmen mit Beschriftung ═══ */
void wg_gruppe(int32_t x, int32_t y, uint32_t w, uint32_t h,
               const char* titel);

/* ═══ Beschriftung ═══ */
void wg_text(int32_t x, int32_t y, const char* text, int grau);

#endif /* WIDGETS_H */
```

