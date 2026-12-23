/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * minesweeper.c — Win95OS Minesweeper (Phase 7, Schritt 8)
 *
 * Eigenstaendiges ELF-Userspace-Programm, keine Kernel-Aenderung fuer
 * das Spiel selbst — siehe Architekturentscheidung Phase 7: dauerhafte
 * Programme bleiben im Kernel, Spiele werden ELF/C:\Programme.
 *
 * Siehe PHASE7_PLAN-1.md Abschnitt 5 fuer die Spielregeln. Vor diesem
 * Programm wurden drei kleine Kernel-/w95lib-Erweiterungen noetig
 * (Ruecksprache mit dem Nutzer):
 *   - win_capture_rightclick() — Rechtsklick als eigenes Event, sonst
 *     haette jeder Rechtsklick zusaetzlich das System-Kontextmenue
 *     geoeffnet (Flaggen setzen braucht Rechtsklick, Kernspielmechanik)
 *   - sys_get_ticks() — fuer Sekundenanzeige, Doppelklick-Erkennung
 *     und Zufalls-Startwert (der Plan schlaegt RTC-Sekunden vor, die
 *     sind aus Userspace nicht erreichbar — Ticks sind der naechst-
 *     beste, gleichwertige Ersatz)
 *   - file_create() — zum Anlegen von MINES.DAT beim allerersten Sieg
 *
 * Bewusste Vereinfachungen (ehrlich dokumentiert, keine uebersehenen
 * Luecken):
 *   - Kein echtes Datei-Menue ("Spiel"/"Hilfe" mit Aufklappmenue wie
 *     im Plan skizziert) — es gibt (noch) keinen Syscall, der einem
 *     Userspace-Fenster eine Menueleiste gibt. Stattdessen eine feste
 *     Knopfreihe oben (Neu/Anfaenger/Fortgeschritten/Profi/Bestenliste).
 *   - Fenstergroesse ist fest auf "Profi" (30x16, das groesste Feld)
 *     ausgelegt — es gibt keinen Syscall, um das eigene Fenster zur
 *     Laufzeit in der Groesse zu aendern. Kleinere Schwierigkeiten
 *     zeichnen ihr kleineres Feld einfach oben links, der Rest bleibt
 *     grauer Hintergrund.
 *   - Der Smiley zeigt nur drei Zustaende (normal/verloren/gewonnen),
 *     nicht vier — der "gespannte" Zustand (Maustaste haengt noch
 *     ueber einem Feld) braucht Wissen darueber, ob die Maustaste
 *     GERADE gehalten wird; EVT_CLICK ist aber ein reines Druck-
 *     Ereignis ohne Loslass-Gegenstueck fuer Userspace-Programme.
 *   - "Benutzerdefiniert" (freie Groesse/Minenzahl) ist nicht gebaut
 *     — braeuchte einen eigenen Zahlen-Eingabedialog, hier nicht mit
 *     drin.
 *
 * Kompilieren: automatisch durchs Makefile (jede Datei in userprog/).
 */

#include "w95lib.h"
#include "spielton.h"

/* ─── Konstanten ─── */

#define ZELLE 16

/* font.h nicht eingebunden (nur w95lib.h) — eigener Name statt
 * FONT_WIDTH, um keine versteckte Abhaengigkeit vorzutaeuschen.
 * Muss zum tatsaechlichen Zeichensatz passen (font.h: 8x16). */
#define TEXT_ZEICHEN_BREITE 8

#define GRID_MAX_BREITE 30
#define GRID_MAX_HOEHE  16
#define GRID_MAX_ZELLEN (GRID_MAX_BREITE * GRID_MAX_HOEHE)

#define GRID_X 10
#define BTN_Y 6
#define BTN_H 24
#define STATUS_Y (BTN_Y + BTN_H + 10)
#define STATUS_H 32
#define GRID_Y (STATUS_Y + STATUS_H + 8)

#define KLIENT_BREITE 500
#define KLIENT_HOEHE  (GRID_Y + GRID_MAX_HOEHE * ZELLE + 10)

enum schwierigkeit { SCHW_ANFAENGER = 0, SCHW_FORTGESCHRITTEN, SCHW_PROFI, SCHW_ANZAHL };

struct schwierigkeit_info { int breite, hoehe, minen; const char* name; };

static const struct schwierigkeit_info SCHWIERIGKEITEN[SCHW_ANZAHL] = {
    { 9,  9,  10, "Anfaenger" },
    { 16, 16, 40, "Fortgeschritten" },
    { 30, 16, 99, "Profi" },
};

enum spielzustand { SPIEL_BEREIT = 0, SPIEL_LAEUFT, SPIEL_VERLOREN, SPIEL_GEWONNEN };

/* ─── Spielfeld-Zustand ─── */

static int8_t mine[GRID_MAX_ZELLEN];
static int8_t zahl[GRID_MAX_ZELLEN];        /* Minen ringsum, 0-8 */
static int8_t aufgedeckt[GRID_MAX_ZELLEN];
static int8_t markierung[GRID_MAX_ZELLEN];  /* 0=nichts, 1=Flagge, 2=Fragezeichen */

static int breite, hoehe, minen_anzahl;
static int aktuelle_schwierigkeit = SCHW_ANFAENGER;
static enum spielzustand zustand = SPIEL_BEREIT;
static int feld_erzeugt = 0;
static int aufgedeckt_anzahl = 0;
static int flaggen_anzahl = 0;

static uint64_t start_ticks = 0;
static uint64_t anzeige_sekunden = 0;

static int win_id = -1;

/* Fuer Doppelklick-Erkennung (Umgebung oeffnen) — dasselbe Muster
 * wie Vieleck in Paint: letzte Zelle + Zeitstempel gegen ein festes
 * Zeitfenster. 40 Ticks = 400 ms bei 100 Hz. */
#define DOPPELKLICK_TICKS 40
static int letzter_klick_x = -1, letzter_klick_y = -1;
static uint64_t letzter_klick_tick = 0;

/* Flood-Fill-Stapel fuers Aufdecken leerer Bereiche — statisch, die
 * maximale Zellenzahl (480 bei Profi) ist klein genug, um sie fest
 * zu reservieren statt dynamisch zu allokieren. */
static int stapel_x[GRID_MAX_ZELLEN];
static int stapel_y[GRID_MAX_ZELLEN];

/* ─── Zufallszahlen — dieselbe LCG wie im Plan fuer Solitaire
 * vorgeschlagen (Abschnitt 6), hier fuer die Minenverteilung
 * wiederverwendet. Startwert: sys_get_ticks() statt RTC-Sekunden
 * (aus Userspace nicht erreichbar, siehe Kommentar am Dateianfang). */
static uint32_t rnd_state;

static void rnd_init(uint32_t seed) { rnd_state = seed | 1; }

static uint32_t rnd_next(void) {
    rnd_state = rnd_state * 1103515245 + 12345;
    return (rnd_state >> 16) & 0x7FFF;
}

/* ─── Bestenliste (MINES.DAT) ───
 *
 * Eigenes, kleines Format: 4-Byte-Kennung, dann drei Eintraege
 * (einer je Schwierigkeitsgrad) mit je 4 Byte Sekunden + 32 Byte
 * Name. 0xFFFFFFFF Sekunden = noch kein Rekord.
 */
#define MINES_PFAD "C:\\WIN95OS\\MINES.DAT"
#define MINES_MAGIC "MSC1"
#define MINES_NAME_LEN 32
#define MINES_KEIN_REKORD 0xFFFFFFFFu

static uint32_t rekord_sekunden[SCHW_ANZAHL];
static char rekord_name[SCHW_ANZAHL][MINES_NAME_LEN];

static void bestenliste_standard(void) {
    for (int i = 0; i < SCHW_ANZAHL; i++) {
        rekord_sekunden[i] = MINES_KEIN_REKORD;
        rekord_name[i][0] = '-';
        rekord_name[i][1] = 0;
    }
}

static void bestenliste_laden(void) {
    bestenliste_standard();

    int fd = file_open(MINES_PFAD);
    if (fd < 0) return;   /* Datei gibt es noch nicht — Standardwerte bleiben */

    char kennung[4];
    if (file_read(fd, kennung, 4) != 4 ||
        kennung[0] != 'M' || kennung[1] != 'S' || kennung[2] != 'C' || kennung[3] != '1') {
        file_close(fd);
        return;
    }

    for (int i = 0; i < SCHW_ANZAHL; i++) {
        uint32_t sek;
        char name[MINES_NAME_LEN];
        if (file_read(fd, &sek, 4) != 4) break;
        if (file_read(fd, name, MINES_NAME_LEN) != MINES_NAME_LEN) break;
        name[MINES_NAME_LEN - 1] = 0;
        rekord_sekunden[i] = sek;
        w95_strcpy(rekord_name[i], name);
    }
    file_close(fd);
}

static void bestenliste_speichern(void) {
    int probe = file_open(MINES_PFAD);
    if (probe < 0) {
        dir_create("C:\\WIN95OS");   /* Ordner evtl. schon da — Fehler egal */
        if (file_create(MINES_PFAD) != 0) return;
    } else {
        file_close(probe);
    }

    int fd = file_open(MINES_PFAD);
    if (fd < 0) return;

    file_write(fd, MINES_MAGIC, 4);
    for (int i = 0; i < SCHW_ANZAHL; i++) {
        char name[MINES_NAME_LEN];
        w95_memset(name, 0, MINES_NAME_LEN);
        w95_strcpy(name, rekord_name[i]);
        file_write(fd, &rekord_sekunden[i], 4);
        file_write(fd, name, MINES_NAME_LEN);
    }
    file_close(fd);
}

/* ─── Neuer-Rekord-Eingabe ─── */
#define NAME_MAX 16
static int neuer_rekord_aktiv = 0;
static char namen_puffer[NAME_MAX + 1];
static int namen_laenge = 0;

/* ─── Bestenliste-Anzeige (Ueberlagerung) ─── */
static int bestenliste_sichtbar = 0;

/* ─── Spiellogik ─── */

static void feld_erzeugen(int ausgenommen_x, int ausgenommen_y) {
    int n = breite * hoehe;
    for (int i = 0; i < n; i++) {
        mine[i] = 0; zahl[i] = 0; aufgedeckt[i] = 0; markierung[i] = 0;
    }

    int gesetzt = 0;
    int versuche = 0;
    while (gesetzt < minen_anzahl && versuche < 100000) {
        versuche++;
        int idx = (int)(rnd_next() % (uint32_t)n);
        int x = idx % breite, y = idx / breite;
        if (x == ausgenommen_x && y == ausgenommen_y) continue;
        if (mine[idx]) continue;
        mine[idx] = 1;
        gesetzt++;
    }

    for (int y = 0; y < hoehe; y++) {
        for (int x = 0; x < breite; x++) {
            int idx = y * breite + x;
            if (mine[idx]) continue;
            int c = 0;
            for (int dy = -1; dy <= 1; dy++) {
                for (int dx = -1; dx <= 1; dx++) {
                    if (dx == 0 && dy == 0) continue;
                    int nx = x + dx, ny = y + dy;
                    if (nx < 0 || nx >= breite || ny < 0 || ny >= hoehe) continue;
                    if (mine[ny * breite + nx]) c++;
                }
            }
            zahl[idx] = (int8_t)c;
        }
    }
    feld_erzeugt = 1;
}

static void zelle_aufdecken_flut(int start_x, int start_y) {
    int sp = 0;
    stapel_x[sp] = start_x; stapel_y[sp] = start_y; sp++;

    while (sp > 0) {
        sp--;
        int cx = stapel_x[sp], cy = stapel_y[sp];
        if (cx < 0 || cx >= breite || cy < 0 || cy >= hoehe) continue;

        int idx = cy * breite + cx;
        if (aufgedeckt[idx]) continue;
        if (markierung[idx] == 1) continue;   /* geflaggte Zellen bleiben zu */

        aufgedeckt[idx] = 1;
        aufgedeckt_anzahl++;

        if (zahl[idx] == 0 && !mine[idx]) {
            for (int dy = -1; dy <= 1; dy++) {
                for (int dx = -1; dx <= 1; dx++) {
                    if (dx == 0 && dy == 0) continue;
                    int nx = cx + dx, ny = cy + dy;
                    if (nx < 0 || nx >= breite || ny < 0 || ny >= hoehe) continue;
                    int nidx = ny * breite + nx;
                    if (!aufgedeckt[nidx] && markierung[nidx] != 1 && sp < GRID_MAX_ZELLEN) {
                        stapel_x[sp] = nx; stapel_y[sp] = ny; sp++;
                    }
                }
            }
        }
    }
}

static void alle_minen_aufdecken(void) {
    for (int i = 0; i < breite * hoehe; i++) {
        if (mine[i]) aufgedeckt[i] = 1;
    }
}

static void bestenliste_pruefen(void) {
    uint64_t vergangen = (sys_get_ticks() - start_ticks) / 100;   /* Ticks -> Sekunden */
    if (vergangen < (uint64_t)rekord_sekunden[aktuelle_schwierigkeit]) {
        neuer_rekord_aktiv = 1;
        namen_laenge = 0;
        namen_puffer[0] = 0;
        rekord_sekunden[aktuelle_schwierigkeit] = (uint32_t)vergangen;
        /* Name wird erst beim Bestaetigen (Enter) uebernommen — bis
         * dahin steht der alte Name noch drin, wird aber gleich
         * ueberschrieben, sobald der Spieler etwas eintippt. */
    }
}

static void sieg_pruefen(void) {
    if (aufgedeckt_anzahl == breite * hoehe - minen_anzahl) {
        zustand = SPIEL_GEWONNEN;
        st_spielen(ST_GEWONNEN);
        bestenliste_pruefen();
    }
}

static void zelle_klick(int x, int y) {
    if (zustand == SPIEL_VERLOREN || zustand == SPIEL_GEWONNEN) return;
    if (x < 0 || x >= breite || y < 0 || y >= hoehe) return;

    int idx = y * breite + x;
    if (markierung[idx] == 1) return;   /* geflaggt: kein Aufdecken per Linksklick */

    if (!feld_erzeugt) {
        feld_erzeugen(x, y);
        start_ticks = sys_get_ticks();
        zustand = SPIEL_LAEUFT;
    }

    if (aufgedeckt[idx]) return;

    if (mine[idx]) {
        aufgedeckt[idx] = 1;
        zustand = SPIEL_VERLOREN;
        alle_minen_aufdecken();
        st_spielen(ST_EXPLOSION);
        return;
    }

    zelle_aufdecken_flut(x, y);
    if (zustand == SPIEL_LAEUFT) st_spielen(ST_KLICK);
    sieg_pruefen();
}

static void zelle_rechtsklick(int x, int y) {
    if (zustand == SPIEL_VERLOREN || zustand == SPIEL_GEWONNEN) return;
    if (x < 0 || x >= breite || y < 0 || y >= hoehe) return;

    int idx = y * breite + x;
    if (aufgedeckt[idx]) return;

    st_spielen(ST_KLICK);
    if (markierung[idx] == 0) { markierung[idx] = 1; flaggen_anzahl++; }
    else if (markierung[idx] == 1) { markierung[idx] = 2; flaggen_anzahl--; }
    else { markierung[idx] = 0; }
}

/* Doppelklick auf eine aufgedeckte Zahl: Umgebung oeffnen, wenn
 * genug Flaggen ringsum gesetzt sind (Plan Abschnitt 5). */
static void zelle_chord(int x, int y) {
    if (zustand != SPIEL_LAEUFT) return;
    int idx = y * breite + x;
    if (!aufgedeckt[idx] || zahl[idx] == 0) return;

    int flaggen = 0;
    for (int dy = -1; dy <= 1; dy++) {
        for (int dx = -1; dx <= 1; dx++) {
            if (dx == 0 && dy == 0) continue;
            int nx = x + dx, ny = y + dy;
            if (nx < 0 || nx >= breite || ny < 0 || ny >= hoehe) continue;
            if (markierung[ny * breite + nx] == 1) flaggen++;
        }
    }
    if (flaggen != zahl[idx]) return;

    for (int dy = -1; dy <= 1; dy++) {
        for (int dx = -1; dx <= 1; dx++) {
            if (dx == 0 && dy == 0) continue;
            int nx = x + dx, ny = y + dy;
            if (nx < 0 || nx >= breite || ny < 0 || ny >= hoehe) continue;
            int nidx = ny * breite + nx;
            if (aufgedeckt[nidx] || markierung[nidx] == 1) continue;

            if (mine[nidx]) {
                aufgedeckt[nidx] = 1;
                zustand = SPIEL_VERLOREN;
                alle_minen_aufdecken();
                st_spielen(ST_EXPLOSION);
                return;
            }
            zelle_aufdecken_flut(nx, ny);
        }
    }
    sieg_pruefen();
}

static void schwierigkeit_waehlen(enum schwierigkeit s) {
    aktuelle_schwierigkeit = s;
    breite = SCHWIERIGKEITEN[s].breite;
    hoehe = SCHWIERIGKEITEN[s].hoehe;
    minen_anzahl = SCHWIERIGKEITEN[s].minen;

    zustand = SPIEL_BEREIT;
    feld_erzeugt = 0;
    aufgedeckt_anzahl = 0;
    flaggen_anzahl = 0;
    anzeige_sekunden = 0;
    neuer_rekord_aktiv = 0;
    bestenliste_sichtbar = 0;
    letzter_klick_x = -1; letzter_klick_y = -1;

    for (int i = 0; i < GRID_MAX_ZELLEN; i++) {
        mine[i] = 0; zahl[i] = 0; aufgedeckt[i] = 0; markierung[i] = 0;
    }

    rnd_init((uint32_t)sys_get_ticks());
}

static void neu(void) {
    schwierigkeit_waehlen((enum schwierigkeit)aktuelle_schwierigkeit);
}

/* ─── Zeichnen ─── */

static const uint32_t ZAHL_FARBEN[9] = {
    COLOR_BLACK,
    rgb(0, 0, 255), rgb(0, 128, 0), rgb(255, 0, 0), rgb(0, 0, 128),
    rgb(128, 0, 0), rgb(0, 128, 128), rgb(0, 0, 0), rgb(128, 128, 128),
};

/* Knopfreihe — Positionen fest, siehe Layout-Rechnung im
 * Kommentarblock am Dateianfang. */
struct knopf { int x, w; const char* text; };
#define KNOPF_ANZAHL 6
static const struct knopf KNOEPFE[KNOPF_ANZAHL] = {
    { 10,  50, "Neu" },
    { 64,  90, "Anfaenger" },
    { 158, 64, "Fortg." },
    { 226, 56, "Profi" },
    { 286, 100, "Bestenliste" },
    { 390, 80, ST_KNOPF_TEXT },          /* Ton an/aus fuer alle Spiele; eingedrueckt = an */
};

static void zahl_text(char* buf, uint32_t wert, int stellen) {
    for (int i = stellen - 1; i >= 0; i--) {
        buf[i] = (char)('0' + (wert % 10));
        wert /= 10;
    }
    buf[stellen] = 0;
}

static void knopfreihe_zeichnen(void) {
    for (int i = 0; i < KNOPF_ANZAHL; i++) {
        int bx = KNOEPFE[i].x, bw = KNOEPFE[i].w;
        gfx_fill_rect(win_id, bx, BTN_Y, bw, BTN_H, COLOR_GREY);
        gfx_draw_bevel(win_id, bx, BTN_Y, bw, BTN_H, (i == 5 && st_aktiv()) ? 0 : 1);

        int textbreite = w95_strlen(KNOEPFE[i].text) * TEXT_ZEICHEN_BREITE;
        int tx = bx + (bw - textbreite) / 2;
        if (tx < bx + 2) tx = bx + 2;
        gfx_draw_text(win_id, tx, BTN_Y + (BTN_H - 16) / 2, KNOEPFE[i].text, COLOR_BLACK);
    }
}

static void status_zeichnen(void) {
    char text[8];

    /* Minenzaehler links */
    gfx_fill_rect(win_id, GRID_X, STATUS_Y, 50, STATUS_H, COLOR_BLACK);
    gfx_draw_bevel(win_id, GRID_X, STATUS_Y, 50, STATUS_H, 0);
    int uebrig = minen_anzahl - flaggen_anzahl;
    if (uebrig < 0) uebrig = 0;
    if (uebrig > 999) uebrig = 999;
    zahl_text(text, (uint32_t)uebrig, 3);
    gfx_draw_text(win_id, GRID_X + 12, STATUS_Y + 8, text, rgb(255, 0, 0));

    /* Sekunden rechts */
    int tx = KLIENT_BREITE - 10 - 50;
    gfx_fill_rect(win_id, tx, STATUS_Y, 50, STATUS_H, COLOR_BLACK);
    gfx_draw_bevel(win_id, tx, STATUS_Y, 50, STATUS_H, 0);
    uint64_t sek = anzeige_sekunden;
    if (sek > 999) sek = 999;
    zahl_text(text, (uint32_t)sek, 3);
    gfx_draw_text(win_id, tx + 12, STATUS_Y + 8, text, rgb(255, 0, 0));

    /* Smiley mittig */
    int sx = KLIENT_BREITE / 2 - 13;
    gfx_fill_rect(win_id, sx, STATUS_Y, 26, STATUS_H, COLOR_GREY);
    gfx_draw_bevel(win_id, sx, STATUS_Y, 26, STATUS_H, 1);
    const char* gesicht = ":)";
    if (zustand == SPIEL_VERLOREN) gesicht = "X(";
    else if (zustand == SPIEL_GEWONNEN) gesicht = "8)";
    gfx_draw_text(win_id, sx + 5, STATUS_Y + 8, gesicht, COLOR_BLACK);
}

static void zelle_zeichnen(int x, int y) {
    int px = GRID_X + x * ZELLE;
    int py = GRID_Y + y * ZELLE;
    int idx = y * breite + x;

    if (!aufgedeckt[idx]) {
        gfx_fill_rect(win_id, px, py, ZELLE - 1, ZELLE - 1, COLOR_GREY);
        gfx_draw_bevel(win_id, px, py, ZELLE - 1, ZELLE - 1, 1);
        if (markierung[idx] == 1) {
            gfx_draw_text(win_id, px + 4, py, "F", rgb(200, 0, 0));
        } else if (markierung[idx] == 2) {
            gfx_draw_text(win_id, px + 4, py, "?", COLOR_BLACK);
        }
        return;
    }

    if (mine[idx]) {
        gfx_fill_rect(win_id, px, py, ZELLE - 1, ZELLE - 1, rgb(255, 0, 0));
        gfx_draw_text(win_id, px + 4, py, "*", COLOR_BLACK);
        return;
    }

    gfx_fill_rect(win_id, px, py, ZELLE - 1, ZELLE - 1, COLOR_GREY);
    gfx_draw_bevel(win_id, px, py, ZELLE - 1, ZELLE - 1, 0);

    if (zahl[idx] > 0) {
        char t[2];
        t[0] = (char)('0' + zahl[idx]);
        t[1] = 0;
        gfx_draw_text(win_id, px + 4, py, t, ZAHL_FARBEN[zahl[idx]]);
    }
}

static void grid_zeichnen(void) {
    /* Bereich um das aktuelle (kleinere) Feld herum grau lassen —
     * siehe Kommentar am Dateianfang zur festen Fenstergroesse. */
    gfx_fill_rect(win_id, GRID_X, GRID_Y,
                 GRID_MAX_BREITE * ZELLE, GRID_MAX_HOEHE * ZELLE, COLOR_GREY);

    for (int y = 0; y < hoehe; y++) {
        for (int x = 0; x < breite; x++) {
            zelle_zeichnen(x, y);
        }
    }
}

static void bestenliste_ueberlagerung_zeichnen(void) {
    int bx = 100, by = 100, bw = 300, bh = 180;
    gfx_fill_rect(win_id, bx, by, bw, bh, COLOR_GREY);
    gfx_draw_bevel(win_id, bx, by, bw, bh, 1);
    gfx_draw_text(win_id, bx + 10, by + 10, "Bestenliste", COLOR_BLACK);

    for (int i = 0; i < SCHW_ANZAHL; i++) {
        int ly = by + 40 + i * 30;
        gfx_draw_text(win_id, bx + 10, ly, SCHWIERIGKEITEN[i].name, COLOR_BLACK);

        char zeile[40];
        int p = 0;
        if (rekord_sekunden[i] == MINES_KEIN_REKORD) {
            const char* txt = "kein Rekord";
            while (txt[p]) { zeile[p] = txt[p]; p++; }
        } else {
            char sek_txt[8];
            zahl_text(sek_txt, rekord_sekunden[i], 3);
            int q = 0;
            while (sek_txt[q]) zeile[p++] = sek_txt[q++];
            zeile[p++] = 's'; zeile[p++] = ' '; zeile[p++] = '-'; zeile[p++] = ' ';
            q = 0;
            while (rekord_name[i][q] && p < 38) zeile[p++] = rekord_name[i][q++];
        }
        zeile[p] = 0;
        gfx_draw_text(win_id, bx + 10, ly + 16, zeile, rgb(0, 0, 128));
    }

    gfx_draw_text(win_id, bx + 10, by + bh - 20, "Klick zum Schliessen", COLOR_DARK_GREY);
}

static void neuer_rekord_ueberlagerung_zeichnen(void) {
    int bx = 100, by = 130, bw = 300, bh = 90;
    gfx_fill_rect(win_id, bx, by, bw, bh, COLOR_GREY);
    gfx_draw_bevel(win_id, bx, by, bw, bh, 1);
    gfx_draw_text(win_id, bx + 10, by + 10, "Neuer Rekord! Name eingeben:", COLOR_BLACK);

    gfx_fill_rect(win_id, bx + 10, by + 35, bw - 20, 20, COLOR_WHITE);
    gfx_draw_bevel(win_id, bx + 10, by + 35, bw - 20, 20, 0);
    gfx_draw_text(win_id, bx + 14, by + 38, namen_puffer, COLOR_BLACK);

    gfx_draw_text(win_id, bx + 10, by + bh - 20, "Enter bestaetigt", COLOR_DARK_GREY);
}

static void neu_zeichnen(void) {
    gfx_fill_rect(win_id, 0, 0, KLIENT_BREITE, KLIENT_HOEHE, COLOR_GREY);

    knopfreihe_zeichnen();
    status_zeichnen();
    grid_zeichnen();

    if (bestenliste_sichtbar) {
        bestenliste_ueberlagerung_zeichnen();
    } else if (neuer_rekord_aktiv) {
        neuer_rekord_ueberlagerung_zeichnen();
    }
}

/* ─── Ereignisse ─── */

static int knopf_getroffen(int mx, int my, int i) {
    return mx >= KNOEPFE[i].x && mx < KNOEPFE[i].x + KNOEPFE[i].w &&
           my >= BTN_Y && my < BTN_Y + BTN_H;
}

static void knopf_klick(int mx, int my) {
    for (int i = 0; i < KNOPF_ANZAHL; i++) {
        if (!knopf_getroffen(mx, my, i)) continue;
        switch (i) {
            case 0: neu(); break;
            case 5: st_umschalten(); break;
            case 1: schwierigkeit_waehlen(SCHW_ANFAENGER); break;
            case 2: schwierigkeit_waehlen(SCHW_FORTGESCHRITTEN); break;
            case 3: schwierigkeit_waehlen(SCHW_PROFI); break;
            case 4:
                bestenliste_sichtbar = !bestenliste_sichtbar;
                break;
        }
        return;
    }
}

static int smiley_getroffen(int mx, int my) {
    int sx = KLIENT_BREITE / 2 - 13;
    return mx >= sx && mx < sx + 26 && my >= STATUS_Y && my < STATUS_Y + STATUS_H;
}

static void namen_bestaetigen(void) {
    if (namen_laenge == 0) {
        w95_strcpy(namen_puffer, "Spieler");
    }
    w95_strcpy(rekord_name[aktuelle_schwierigkeit], namen_puffer);
    bestenliste_speichern();
    neuer_rekord_aktiv = 0;
}

static void klick_verarbeiten(int mx, int my) {
    if (bestenliste_sichtbar) {
        bestenliste_sichtbar = 0;
        return;
    }
    if (neuer_rekord_aktiv) {
        return;   /* waehrend der Namenseingabe keine Spielklicks */
    }

    if (my < BTN_Y + BTN_H + 4) {
        knopf_klick(mx, my);
        return;
    }
    if (smiley_getroffen(mx, my)) {
        neu();
        return;
    }

    int gx = (mx - GRID_X) / ZELLE;
    int gy = (my - GRID_Y) / ZELLE;
    if (gx < 0 || gx >= breite || gy < 0 || gy >= hoehe) return;

    uint64_t jetzt = sys_get_ticks();
    int doppelklick = (letzter_klick_x == gx && letzter_klick_y == gy &&
                       (jetzt - letzter_klick_tick) < DOPPELKLICK_TICKS);

    if (doppelklick) {
        zelle_chord(gx, gy);
        letzter_klick_x = -1; letzter_klick_y = -1;   /* nicht dreifach chorden */
    } else {
        zelle_klick(gx, gy);
        letzter_klick_x = gx; letzter_klick_y = gy; letzter_klick_tick = jetzt;
    }
}

static void rechtsklick_verarbeiten(int mx, int my) {
    if (bestenliste_sichtbar || neuer_rekord_aktiv) return;
    if (my < GRID_Y) return;

    int gx = (mx - GRID_X) / ZELLE;
    int gy = (my - GRID_Y) / ZELLE;
    zelle_rechtsklick(gx, gy);
}

static void taste_verarbeiten(int taste) {
    if (st_taste(taste)) return;
    char c = (char)taste;
    if (!neuer_rekord_aktiv) return;

    if (c == '\n') {
        namen_bestaetigen();
    } else if (c == '\b') {
        if (namen_laenge > 0) { namen_laenge--; namen_puffer[namen_laenge] = 0; }
    } else if (c >= 32 && c <= 126 && namen_laenge < NAME_MAX) {
        namen_puffer[namen_laenge++] = c;
        namen_puffer[namen_laenge] = 0;
    }
}

void _start(void) {
    win_id = win_create("Minesweeper", 120, 60, KLIENT_BREITE + 6, KLIENT_HOEHE + 24);
    if (win_id < 0) {
        sys_exit();
        return;
    }
    win_capture_rightclick(win_id);

    bestenliste_laden();
    schwierigkeit_waehlen(SCHW_ANFAENGER);
    neu_zeichnen();

    struct event evt;
    int laeuft = 1;

    while (laeuft) {
        evt_wait(&evt);

        switch (evt.type) {
            case EVT_CLOSE:
                laeuft = 0;
                break;

            case EVT_CLICK:
                klick_verarbeiten(evt.param1, evt.param2);
                if (zustand == SPIEL_LAEUFT) {
                    anzeige_sekunden = (sys_get_ticks() - start_ticks) / 100;
                }
                neu_zeichnen();
                break;

            case EVT_RKLICK:
                rechtsklick_verarbeiten(evt.param1, evt.param2);
                neu_zeichnen();
                break;

            case EVT_KEY:
                taste_verarbeiten(evt.param1);
                neu_zeichnen();
                break;

            case EVT_REDRAW:
                if (zustand == SPIEL_LAEUFT) {
                    anzeige_sekunden = (sys_get_ticks() - start_ticks) / 100;
                }
                neu_zeichnen();
                break;

            default:
                break;
        }
    }

    win_destroy(win_id);
    sys_exit();
}
