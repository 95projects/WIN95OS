/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "cursor.h"
#include "desktop.h"
#include "pe_icon.h"
#include "sprache.h"
#include "framebuffer.h"
#include "monitore.h"
#include "font.h"
#include "string.h"
#include "programme.h"
#include "explorer.h"
#include "shell.h"
#include "vfs.h"
#include "elf.h"
#include "keyboard.h"
#include "auswahlrahmen.h"
#include "mouse.h"

/*
 * Desktop-Icons — Win95-Stil
 *
 * Jedes Icon: 32x32 Pixel Bild + Text darunter
 * Anordnung: Spalte am linken Rand, 75px Abstand
 */

#define ICON_SIZE   32
#define ICON_SPACING 75
#define ICON_X      20
#define ICON_TEXT_W  64
#define ICON_FIRST_Y 15

struct desktop_icon {
    const char* name;
    int32_t x, y;
    int selected;
    void (*on_open)(void);

    /* Fuer benutzerdefinierte Verknuepfungen (Phase: Desktop-
     * Verknuepfungen, siehe desktop_verknuepfung_hinzufuegen()):
     * on_open ist dann 0. Zwei Faelle, unterschieden durch ist_elf:
     *   0 -> programm_name ist ein NAME aus der eingebauten Liste
     *        (programme.h), gestartet ueber programme_starten_nach_name()
     *   1 -> programm_name ist ein VOLLER VFS-PFAD zu einer .ELF-Datei
     *        (z.B. "C:\Programme\SPIEL.ELF"), gestartet ueber
     *        elf_load_and_run() — deshalb die Feldgroesse 260, nicht
     *        nur fuer kurze Namen
     * ist_fest schuetzt die vier eingebauten Icons vor dem Loeschen
     * (Arbeitsplatz, Dokumente, Papierkorb, CMD sollen nicht
     * versehentlich verschwinden koennen, genau wie im echten
     * Windows 95). */
    char programm_name[260];
    int ist_elf;
    int ist_fest;
    char anzeige_name[32];   /* Beschriftung unter dem Icon — bei ist_elf
                              * NICHT derselbe Text wie programm_name (das
                              * waere dann der volle Pfad, unpassend als
                              * Beschriftung), deshalb ein eigenes Feld
                              * statt name auf programm_name zeigen zu lassen. */
};

#define MAX_ICONS 24

static struct desktop_icon icons[MAX_ICONS];
static int icon_count = 0;
static int selected_icon = -1;

/* Zeitstempel für Doppelklick-Erkennung */
static uint64_t last_click_tick = 0;
static int last_click_icon = -1;

/* Icon-Ziehen (Phase 6, Nachtrag zu Schritt 9 — ohne das war die
 * Positions-Persistenz in DESKTOP.DAT witzlos: es gab nie eine
 * Moeglichkeit, die Position ueberhaupt zu AENDERN). */
static int icon_wird_gezogen = -1;
static int32_t icon_drag_offset_x = 0;
static int32_t icon_drag_offset_y = 0;

/* Mehrfachauswahl: Strg-Klick schaltet um, ein Auswahlrechteck (siehe auswahlrahmen.h) markiert alles, was es beruehrt.
 * Gezogen wird die ganze Markierung gemeinsam: Startlage jedes Symbols und Mausposition beim Druecken werden gemerkt. */
static struct auswahlrahmen desk_ar;
static uint8_t desk_basis[MAX_ICONS];          /* Markierung vor dem Rechteck (bleibt mit Strg bestehen) */
static int32_t grp_x[MAX_ICONS], grp_y[MAX_ICONS];
static int32_t grp_maus_x, grp_maus_y;
static int desk_zusammenklappen = -1;          /* Klick auf ein markiertes Symbol ohne Ziehen: Markierung wird auf dieses eines */
static void desk_auswahl_leeren(void) { for (int i = 0; i < icon_count; i++) icons[i].selected = 0; selected_icon = -1; }

/* Muss zu wm.c's TASKBAR_H passen (dort privates #define, hier
 * nicht sichtbar) — Icons sollen nicht unter die Taskleiste
 * gezogen werden koennen. */
#define DESKTOP_TASKBAR_H 28

/* Doppelklick-Fenster in PIT-Ticks (100 Hz, siehe timer.c) —
 * Phase 6, Schritt 15 macht das einstellbar. War frueher eine feste
 * Konstante (80 = 800ms). */
static int doppelklick_ticks = 80;

void desktop_doppelklick_zeit_setzen(int ticks) {
    if (ticks < 10)  ticks = 10;    /* 100ms Untergrenze — sonst kaum noch treffbar */
    if (ticks > 300) ticks = 300;   /* 3s Obergrenze */
    doppelklick_ticks = ticks;
}

int desktop_doppelklick_zeit_lesen(void) {
    return doppelklick_ticks;
}

/* ─── Mini-Icons (32x32 vereinfacht als farbige Blöcke + Details) ─── */

static void draw_computer_icon(int32_t x, int32_t y) {
    /* Monitor */
    fb_fill_rect(x + 4, y + 2, 24, 18, 0x00808080);    /* Gehäuse */
    fb_fill_rect(x + 6, y + 4, 20, 13, 0x00000080);     /* Bildschirm (blau) */
    fb_draw_rect(x + 4, y + 2, 24, 18, 0x00404040);     /* Rand */
    /* Fuß */
    fb_fill_rect(x + 12, y + 20, 8, 3, 0x00808080);
    fb_fill_rect(x + 8, y + 23, 16, 2, 0x00808080);
    /* Desktop auf dem Bildschirm */
    fb_fill_rect(x + 7, y + 5, 18, 11, 0x00008080);     /* Teal */
    fb_draw_hline(x + 7, y + 14, 18, 0x00C0C0C0);       /* Mini-Taskbar */
}

static void draw_recycle_icon(int32_t x, int32_t y) {
    /* Mülleimer */
    fb_fill_rect(x + 8, y + 6, 16, 20, 0x00C0C0C0);     /* Körper */
    fb_draw_rect(x + 8, y + 6, 16, 20, 0x00404040);
    /* Deckel */
    fb_fill_rect(x + 6, y + 3, 20, 4, 0x00808080);
    fb_draw_rect(x + 6, y + 3, 20, 4, 0x00404040);
    fb_fill_rect(x + 13, y + 1, 6, 3, 0x00808080);
    /* Streifen */
    fb_draw_vline(x + 12, y + 8, 16, 0x00404040);
    fb_draw_vline(x + 16, y + 8, 16, 0x00404040);
    fb_draw_vline(x + 20, y + 8, 16, 0x00404040);
}

static void draw_folder_icon_big(int32_t x, int32_t y) {
    /* Ordner (groß) */
    fb_fill_rect(x + 2, y + 6, 10, 4, 0x0000CCFF);      /* Tab */
    fb_fill_rect(x + 2, y + 8, 28, 18, 0x0000DDFF);      /* Körper */
    fb_draw_rect(x + 2, y + 8, 28, 18, 0x00008080);       /* Rand */
    fb_draw_hline(x + 2, y + 6, 10, 0x00008080);
    fb_draw_vline(x + 2, y + 6, 2, 0x00008080);
    fb_draw_vline(x + 11, y + 6, 2, 0x00008080);
}

static void draw_cmd_icon(int32_t x, int32_t y) {
    /* Schwarzes Fenster */
    fb_fill_rect(x + 3, y + 3, 26, 22, 0x00000000);
    fb_draw_rect(x + 3, y + 3, 26, 22, 0x00C0C0C0);
    /* Titelleiste */
    fb_fill_rect(x + 4, y + 4, 24, 3, 0x00808080);
    /* Prompt "C:\>" */
    fb_put_pixel(x + 6, y + 10, 0x00C0C0C0);
    fb_put_pixel(x + 8, y + 10, 0x00C0C0C0);
    fb_put_pixel(x + 10, y + 10, 0x00C0C0C0);
    fb_draw_hline(x + 6, y + 12, 8, 0x00C0C0C0);
    /* Blinkender Cursor */
    fb_fill_rect(x + 16, y + 10, 2, 4, 0x00C0C0C0);
}

/* Generisches Programm-Icon fuer benutzerdefinierte Verknuepfungen
 * (siehe desktop_verknuepfung_hinzufuegen()) — ein einfaches
 * Fenster-Sinnbild mit Titelleiste, aehnlich dem "generic.exe"-Icon
 * aus dem echten Windows 95, wenn ein Programm kein eigenes Icon
 * mitbringt. */
static void draw_generic_program_icon(int32_t x, int32_t y);
static void draw_programm_icon(int i, int32_t x, int32_t y) {
    if (icons[i].ist_elf && pe_icon_ist_exe(icons[i].programm_name)) {
        const uint32_t* px = pe_icon_32(icons[i].programm_name);
        if (px) { pe_icon_zeichnen(px, 32, x, y); return; }
    }
    draw_generic_program_icon(x, y);
}
static void draw_generic_program_icon(int32_t x, int32_t y) {
    fb_fill_rect(x + 3, y + 3, 26, 22, 0x00C0C0C0);
    fb_draw_bevel_raised(x + 3, y + 3, 26, 22);
    fb_fill_rect(x + 6, y + 8, 20, 3, 0x00000080);      /* Titelleiste, blau */
    fb_fill_rect(x + 6, y + 13, 20, 9, 0x00FFFFFF);     /* "Inhalt" */
    fb_draw_hline(x + 8, y + 16, 12, 0x00808080);
    fb_draw_hline(x + 8, y + 19, 8, 0x00808080);
}

/* Icon-Text zeichnen (zentriert unter dem Icon, mit Schatten) */
static void draw_icon_text(int32_t x, int32_t y, const char* text, int selected) {
    text = tr(text);
    int len = font_utf8_zellen(text, -1);
    int text_w = len * FONT_WIDTH;
    int tx = x + (ICON_SIZE - text_w) / 2;
    if (tx < 2) tx = 2;   /* uebersetzte Namen sind teils breiter als das Symbol */
    int ty = y + ICON_SIZE + 2;

    if (selected) {
        /* Selektiert: blauer Hintergrund, weißer Text */
        fb_fill_rect(tx - 1, ty, text_w + 2, FONT_HEIGHT, 0x00000080);
        font_text_fb(tx, ty, text, 0x00FFFFFF, -1, 0, -1);
    } else {
        /* Normal: weißer Text mit schwarzem Schatten */
        font_text_fb(tx, ty, text, 0x00FFFFFF, -1, 1, -1);
    }
}

/* Der Papierkorb: Explorer-Fenster auf C:\PAPIERKORB\. Der Ordner
 * wird beim ersten Aufruf angelegt, falls er noch nicht existiert
 * (genau wie profil_ordner_sicherstellen() das fuer "Dokumente"
 * macht, siehe programme.c:programm_dokumente_open). "Loeschen" legt
 * Dateien/Ordner von jetzt an grundsaetzlich HIER ab statt sie
 * sofort zu vernichten (explorer.c:EXK_LOESCHEN) — nur *innerhalb*
 * dieses Ordners loescht "Loeschen" wirklich endgueltig, das ist
 * das "Leeren" des Papierkorbs. Wiederherstellen, einzeln/alles und
 * endgueltig Loeschen/Leeren haben seit 03.10.2026 eigene Knoepfe und
 * Kontextmenue-Eintraege im Papierkorb-Fenster (explorer.c, siehe
 * PAPIERKORB_STATUS.md); der Ursprungspfad steht in
 * C:\WIN95OS\PAPIERKORB.DAT. Ausschneiden/Einfuegen geht weiter. */
static void papierkorb_oeffnen(void) {
    if (!vfs_exists("C:\\PAPIERKORB")) {
        vfs_mkdir("C:\\PAPIERKORB");
    }
    explorer_open_bei("C:\\PAPIERKORB\\");
}

void desktop_init(void) {
    icon_count = 0;
    selected_icon = -1;

    /* Arbeitsplatz */
    icons[0].name = "Arbeitsplatz";
    icons[0].x = ICON_X;
    icons[0].y = ICON_FIRST_Y;
    icons[0].selected = 0;
    icons[0].on_open = programm_explorer_open;
    icons[0].ist_fest = 1;
    icon_count++;

    /* Eigene Dateien */
    icons[1].name = "Dokumente";
    icons[1].x = ICON_X;
    icons[1].y = ICON_FIRST_Y + ICON_SPACING;
    icons[1].selected = 0;
    icons[1].on_open = programm_dokumente_open;
    icons[1].ist_fest = 1;
    icon_count++;

    /* Papierkorb */
    icons[2].name = "Papierkorb";
    icons[2].x = ICON_X;
    icons[2].y = ICON_FIRST_Y + ICON_SPACING * 2;
    icons[2].selected = 0;
    icons[2].on_open = papierkorb_oeffnen;
    icons[2].ist_fest = 1;
    icon_count++;

    /* Eingabeaufforderung */
    icons[3].name = "CMD";
    icons[3].x = ICON_X;
    icons[3].y = ICON_FIRST_Y + ICON_SPACING * 3;
    icons[3].selected = 0;
    icons[3].on_open = programm_shell_open;
    icons[3].ist_fest = 1;
    icon_count++;
}

/* ═══════════════════════════════════════════
 * Icon-Positionen (Phase 6, Schritt 9 — Benutzerprofile)
 * ═══════════════════════════════════════════ */

int desktop_icon_anzahl(void) {
    return icon_count;
}

const char* desktop_icon_name(int index) {
    if (index < 0 || index >= icon_count) return 0;
    return icons[index].name;
}

void desktop_icon_position_lesen(int index, int32_t* x, int32_t* y) {
    if (index < 0 || index >= icon_count) { if (x) *x = 0; if (y) *y = 0; return; }
    if (x) *x = icons[index].x;
    if (y) *y = icons[index].y;
}

void desktop_icon_position_setzen(const char* name, int32_t x, int32_t y) {
    for (int i = 0; i < icon_count; i++) {
        if (strcmp(icons[i].name, name) == 0) {
            icons[i].x = x;
            icons[i].y = y;
            return;
        }
    }
    /* Name nicht gefunden — Icon existiert (mehr) nicht, absichtlich
     * kein Fehler. Ein aeltes Profil mit einem inzwischen entfernten
     * Icon soll nicht das Laden der uebrigen Positionen verhindern. */
}

/* ═══════════════════════════════════════════
 * Desktop-Verknuepfungen — beliebige Programme auf den Desktop legen
 * ═══════════════════════════════════════════ */

/* Erstellt eine neue Verknuepfung fuer ein Programm aus
 * programme_name()/programme_anzahl() (programme.c). Setzt sie an
 * die naechste freie Stelle in derselben einspaltigen Anordnung wie
 * die eingebauten Icons — kein Kachel-Layout mit mehreren Spalten in
 * dieser Fassung, siehe DESKTOP_STATUS.md. Gibt 1 bei Erfolg zurueck,
 * 0 wenn kein Platz mehr ist (MAX_ICONS erreicht) oder der Name leer
 * ist. */
int desktop_verknuepfung_hinzufuegen(const char* programm_name) {
    if (!programm_name || !programm_name[0]) return 0;
    if (icon_count >= MAX_ICONS) return 0;

    int i = icon_count;
    int p = 0;
    while (programm_name[p] && p < (int)sizeof(icons[i].anzeige_name) - 1) {
        icons[i].anzeige_name[p] = programm_name[p];
        p++;
    }
    icons[i].anzeige_name[p] = 0;
    icons[i].name = icons[i].anzeige_name;

    p = 0;
    while (programm_name[p] && p < (int)sizeof(icons[i].programm_name) - 1) {
        icons[i].programm_name[p] = programm_name[p];
        p++;
    }
    icons[i].programm_name[p] = 0;
    icons[i].ist_elf = 0;

    icons[i].x = ICON_X;
    icons[i].y = ICON_FIRST_Y + ICON_SPACING * i;
    icons[i].selected = 0;
    icons[i].on_open = 0;
    icons[i].ist_fest = 0;
    icon_count++;
    return 1;
}

/* Wie desktop_verknuepfung_hinzufuegen(), aber fuer eine .ELF-Datei:
 * pfad ist der volle VFS-Pfad (z.B. "C:\Programme\SPIEL.ELF"),
 * anzeige_name die Beschriftung unter dem Icon (typischerweise der
 * Dateiname ohne Endung — die Wahl bleibt beim Aufrufer, siehe
 * programm_verknuepfung_dialog_open() in programme.c). */
int desktop_verknuepfung_hinzufuegen_elf(const char* pfad, const char* anzeige_name) {
    if (!pfad || !pfad[0] || !anzeige_name || !anzeige_name[0]) return 0;
    if (icon_count >= MAX_ICONS) return 0;

    int i = icon_count;
    int p = 0;
    while (anzeige_name[p] && p < (int)sizeof(icons[i].anzeige_name) - 1) {
        icons[i].anzeige_name[p] = anzeige_name[p];
        p++;
    }
    icons[i].anzeige_name[p] = 0;
    icons[i].name = icons[i].anzeige_name;

    p = 0;
    while (pfad[p] && p < (int)sizeof(icons[i].programm_name) - 1) {
        icons[i].programm_name[p] = pfad[p];
        p++;
    }
    icons[i].programm_name[p] = 0;
    icons[i].ist_elf = 1;

    icons[i].x = ICON_X;
    icons[i].y = ICON_FIRST_Y + ICON_SPACING * i;
    icons[i].selected = 0;
    icons[i].on_open = 0;
    icons[i].ist_fest = 0;
    icon_count++;
    return 1;
}

/* Entfernt eine Verknuepfung — nur benutzerdefinierte (ist_fest==0),
 * die vier eingebauten Icons lassen sich nicht loeschen (genau wie
 * im echten Windows 95: Arbeitsplatz/Papierkorb sind Bestandteil des
 * Systems, keine geloeschten Verknuepfungen). Gibt 1 bei Erfolg
 * zurueck. */
int desktop_verknuepfung_entfernen(int index) {
    if (index < 0 || index >= icon_count) return 0;
    if (icons[index].ist_fest) return 0;

    for (int i = index; i < icon_count - 1; i++) {
        icons[i] = icons[i + 1];
        /* icons[i].name zeigt bei Verknuepfungen auf das EIGENE
         * programm_name-Feld (siehe desktop_verknuepfung_hinzufuegen())
         * — nach dem struct-Kopieren zeigt der Zeiger aber noch auf
         * die ALTE Speicherstelle (icons[i+1]s Feld), nicht auf die
         * jetzt eigene. Muss hier korrigiert werden, sonst zeigt die
         * Beschriftung nach dem Verschieben auf falschen/veralteten
         * Text. Feste Icons (on_open gesetzt) betrifft das nicht,
         * ihr name-Zeiger ist ein Literal, kein Selbstbezug. */
        if (!icons[i].on_open) icons[i].name = icons[i].anzeige_name;
    }
    icon_count--;
    return 1;
}

/* Welches Icon liegt an dieser Bildschirmposition, oder -1. Fuer
 * icon-spezifische Rechtsklick-Menues (siehe wm.c) — bislang gab es
 * dafuer keinen oeffentlichen Zugriff, nur den internen Treffer in
 * desktop_handle_click(). */
int desktop_icon_bei_position(int32_t x, int32_t y) {
    for (int i = 0; i < icon_count; i++) {
        int32_t ix = icons[i].x;
        int32_t iy = icons[i].y;
        if (x >= ix && x < ix + ICON_SIZE + 20 &&
            y >= iy && y < iy + ICON_SIZE + FONT_HEIGHT + 4) {
            return i;
        }
    }
    return -1;
}

int desktop_icon_ist_fest(int index) {
    if (index < 0 || index >= icon_count) return 1;   /* unbekannt -> sicherheitshalber "geschuetzt" */
    return icons[index].ist_fest;
}

int desktop_icon_ist_elf(int index) {
    if (index < 0 || index >= icon_count) return 0;
    return icons[index].ist_elf;
}

/* Bei einer Verknuepfung (ist_fest==0): der Programmname (ist_elf==0)
 * oder volle VFS-Pfad (ist_elf==1) — genau der Wert, der wieder an
 * desktop_verknuepfung_hinzufuegen()/_elf() uebergeben werden muss,
 * um dieselbe Verknuepfung erneut anzulegen (siehe profil.c). Bei
 * einem festen Icon oder unbekanntem Index: 0. */
const char* desktop_icon_programm_pfad(int index) {
    if (index < 0 || index >= icon_count) return 0;
    if (icons[index].ist_fest) return 0;
    return icons[index].programm_name;
}

void desktop_draw(void) {
    for (int i = 0; i < icon_count; i++) {
        int32_t x = icons[i].x;
        int32_t y = icons[i].y;

        /* Icon zeichnen */
        switch (i) {
            case 0: draw_computer_icon(x, y); break;
            case 1: draw_folder_icon_big(x, y); break;
            case 2: draw_recycle_icon(x, y); break;
            case 3: draw_cmd_icon(x, y); break;
            default: draw_programm_icon(i, x, y); break;
        }

        /* Text */
        draw_icon_text(x, y, icons[i].name, icons[i].selected);
    }

    /* Auswahlrechteck wie in Windows 10/11: durchscheinendes Blau mit duennem Rand */
    /* Taste nicht mehr gehalten (Loslassen ging an einem anderen Weg vorbei, z.B. ueber einem Fenster oder bei
       zusammengefassten USB-Meldungen): das Rechteck endet hier, statt stehen zu bleiben */
    if ((desk_ar.aktiv || desk_ar.scharf) && !mouse_button_held(MOUSE_LEFT)) ar_loslassen(&desk_ar);
    if (desk_ar.aktiv) {
        int rx, ry, rw, rh;
        ar_rechteck(&desk_ar, &rx, &ry, &rw, &rh);
        fb_auswahl_rechteck(rx, ry, rw, rh, 0, 0, (int)fb_desk_width(), (int)fb_desk_height());
    }
}

int desktop_handle_click(int32_t mx, int32_t my) {
    int strg = keyboard_ctrl_gehalten();
    desk_zusammenklappen = -1;
    ar_abbrechen(&desk_ar);

    /* Welches Icon getroffen? */
    for (int i = 0; i < icon_count; i++) {
        int32_t ix = icons[i].x;
        int32_t iy = icons[i].y;

        if (mx >= ix && mx < ix + ICON_SIZE + 20 &&
            my >= iy && my < iy + ICON_SIZE + FONT_HEIGHT + 4) {
            if (strg) {
                /* Strg: dieses Symbol zur Markierung hinzunehmen oder herausnehmen, nichts oeffnen */
                icons[i].selected = !icons[i].selected;
                selected_icon = icons[i].selected ? i : -1;
                last_click_icon = -1;
                icon_wird_gezogen = -1;
                if (icons[i].selected) {
                    icon_wird_gezogen = i;
                }
            } else {
                if (!icons[i].selected) { desk_auswahl_leeren(); icons[i].selected = 1; }
                else desk_zusammenklappen = i;   /* markierte Gruppe: bleibt fuer das Ziehen, bei blossem Klick wird es dieses eine */
                selected_icon = i;
                icon_wird_gezogen = i;
            }

            /* Ziehen vorbereiten: Startlage aller markierten Symbole und Mausposition merken. Bewegt wird erst in
             * desktop_handle_drag(), sobald sich die Maus bei gehaltener Taste wirklich bewegt. */
            if (icon_wird_gezogen >= 0) {
                for (int k = 0; k < icon_count; k++) { grp_x[k] = icons[k].x; grp_y[k] = icons[k].y; }
                grp_maus_x = mx; grp_maus_y = my;
                icon_drag_offset_x = mx - ix;
                icon_drag_offset_y = my - iy;
            }
            if (strg) return 1;

            /* Doppelklick? */
            extern uint64_t timer_get_ticks(void);
            uint64_t now = timer_get_ticks();

            /* Doppelklick-Fenster: 80 Ticks = 800 ms.
             * Die urspruenglichen 500 ms waren fuer viele zu knapp —
             * gerade in einer virtuellen Maschine, wo Mausklicks
             * verzoegert ankommen koennen. */
            if (last_click_icon == i && (now - last_click_tick) < (uint64_t)doppelklick_ticks) {
                /* Doppelklick! Programm öffnen — feste Icons ueber
                 * ihren eigenen Funktionszeiger, benutzerdefinierte
                 * Verknuepfungen entweder ueber den gemerkten
                 * Programmnamen ODER (bei ist_elf) einen VFS-Pfad zu
                 * einer .ELF-Datei (siehe struct desktop_icon,
                 * desktop_verknuepfung_hinzufuegen()). */
                desk_zusammenklappen = -1;
                if (icons[i].on_open) {
                    icons[i].on_open();
                } else if (icons[i].ist_elf && icons[i].programm_name[0]) {
                    int ergebnis = elf_load_and_run(icons[i].programm_name, icons[i].name);
                    /* Design-Regel 5 (siehe explorer.c): bei einem
                     * Fehlschlag sagen was passiert, nicht einfach
                     * nichts tun — trifft seit Bootmanager-Schritt 5
                     * regelmaessig zu (Abgesicherter/Offline-Modus). */
                    if (ergebnis < 0) {
                        if (ergebnis == ELF_ERR_ABGESICHERT) {
                            programm_hinweis_open(icons[i].name,
                                "Im Abgesicherten/Offline-Modus koennen",
                                "keine Benutzerprogramme gestartet werden.", "");
                        } else {
                            programm_hinweis_open(icons[i].name,
                                "Das Programm liess sich nicht starten.", elf_fehlertext(ergebnis), "");
                        }
                    }
                } else if (icons[i].programm_name[0]) {
                    programme_starten_nach_name(icons[i].programm_name);
                }
                last_click_icon = -1;
                last_click_tick = 0;
            } else {
                last_click_icon = i;
                last_click_tick = now;
            }

            return 1;
        }
    }

    /* Leere Flaeche: ohne Strg die Markierung aufheben, dann ein Auswahlrechteck beginnen (wird erst bei Bewegung sichtbar) */
    last_click_icon = -1;
    icon_wird_gezogen = -1;
    if (!strg) desk_auswahl_leeren();
    for (int k = 0; k < icon_count; k++) desk_basis[k] = (uint8_t)icons[k].selected;
    ar_druecken(&desk_ar, mx, my, strg);
    return 0;
}

int desktop_handle_dblclick(int32_t x, int32_t y) {
    /* Wird durch desktop_handle_click abgedeckt */
    return 0;
}

/* Beruehrt das Auswahlrechteck dieses Symbol? Gemessen an dem, was man sieht: Bild (32x32) oder Beschriftung. */
static int desk_ar_trifft_symbol(int i) {
    int x = icons[i].x, y = icons[i].y;
    if (ar_trifft(&desk_ar, x, y, ICON_SIZE, ICON_SIZE)) return 1;
    int text_w = (int)strlen(tr(icons[i].name)) * FONT_WIDTH;
    int tx = x + (ICON_SIZE - text_w) / 2;
    if (tx < 2) tx = 2;
    return ar_trifft(&desk_ar, tx - 1, y + ICON_SIZE + 2, text_w + 2, FONT_HEIGHT);
}

/* Obere Grenzen fuer Symbolpositionen: bei mehreren Bildschirmen der Bildschirm, auf dem der Punkt (px,py) liegt */
static void icon_grenzen(int32_t px, int32_t py, int32_t* max_x, int32_t* max_y) {
    int32_t r = (int32_t)fb_get_width(), u = (int32_t)fb_get_height();
    if (fb_mehrere_bildschirme()) {
        const struct monitor* m = monitor_hole(monitor_naechster(px, py));
        r = m->x + (int32_t)m->breite; u = m->y + (int32_t)m->hoehe;
    }
    *max_x = r - ICON_SIZE - 20;
    *max_y = u - DESKTOP_TASKBAR_H - ICON_SIZE - FONT_HEIGHT - 4;
}

void desktop_handle_drag(int32_t mx, int32_t my) {
    /* Auswahlrechteck aufziehen: alle Symbole markieren, die es beruehrt (mit Strg zusaetzlich zur bisherigen Markierung) */
    if (desk_ar.scharf || desk_ar.aktiv) {
        if (ar_bewegen(&desk_ar, mx, my)) {
            for (int i = 0; i < icon_count; i++) {
                int treffer = desk_ar_trifft_symbol(i);
                icons[i].selected = (treffer || (desk_ar.strg && desk_basis[i])) ? 1 : 0;
            }
            selected_icon = -1;
        }
        return;
    }
    if (icon_wird_gezogen < 0 || icon_wird_gezogen >= icon_count) return;

    int32_t dx = mx - grp_maus_x, dy = my - grp_maus_y;
    if (dx != 0 || dy != 0) { desk_zusammenklappen = -1; cursor_form_setzen(CURSOR_VERSCHIEBEN); }   /* es wurde gezogen, nicht nur geklickt */

    /* Nicht aus dem sichtbaren Bereich oder unter die Taskleiste ziehen: die Verschiebung so begrenzen, dass die ganze
     * Gruppe sichtbar bleibt (ein einzelnes Symbol verhaelt sich damit wie vorher). */
    int32_t max_x, max_y;
    icon_grenzen(mx, my, &max_x, &max_y);
    if (max_x < 0) max_x = 0;
    if (max_y < 0) max_y = 0;
    for (int i = 0; i < icon_count; i++) {
        if (!icons[i].selected) continue;
        if (grp_x[i] + dx < 0) dx = -grp_x[i];
        if (grp_y[i] + dy < 0) dy = -grp_y[i];
        if (grp_x[i] + dx > max_x) dx = max_x - grp_x[i];
        if (grp_y[i] + dy > max_y) dy = max_y - grp_y[i];
    }
    for (int i = 0; i < icon_count; i++) {
        if (!icons[i].selected) continue;
        icons[i].x = grp_x[i] + dx;
        icons[i].y = grp_y[i] + dy;
    }
}

/* Nach einer UI-Skalierungsaenderung: Symbole, die ausserhalb des (kleineren) sichtbaren Bereichs liegen, hineinschieben. */
void desktop_icons_einpassen(void) {
    int32_t max_x = (int32_t)fb_get_width() - ICON_SIZE - 20;
    int32_t max_y = (int32_t)fb_get_height() - DESKTOP_TASKBAR_H - ICON_SIZE - FONT_HEIGHT - 4;
    if (max_x < 0) max_x = 0;
    if (max_y < 0) max_y = 0;
    for (int i = 0; i < icon_count; i++) {
        if (icons[i].x > max_x) icons[i].x = max_x;
        if (icons[i].y > max_y) icons[i].y = max_y;
    }
}

void desktop_handle_release(void) {
    /* Blosser Klick auf ein Symbol der Gruppe (nicht gezogen): Markierung wird auf dieses eine */
    if (desk_zusammenklappen >= 0 && desk_zusammenklappen < icon_count) {
        int k = desk_zusammenklappen;
        desk_auswahl_leeren(); icons[k].selected = 1; selected_icon = k;
    }
    desk_zusammenklappen = -1;
    ar_loslassen(&desk_ar);
    icon_wird_gezogen = -1;
}

int desktop_wird_gezogen(void) {
    return icon_wird_gezogen >= 0 || desk_ar.scharf || desk_ar.aktiv;
}

int desktop_icon_ausgewaehlt(int index) {
    return index >= 0 && index < icon_count && icons[index].selected;
}

/* Alle markierten Verknuepfungen entfernen (feste Symbole bleiben). Liefert die Anzahl. */
int desktop_ausgewaehlte_entfernen(void) {
    int n = 0;
    for (int i = icon_count - 1; i >= 0; i--) {
        if (icons[i].selected && !icons[i].ist_fest && desktop_verknuepfung_entfernen(i)) n++;
    }
    selected_icon = -1; last_click_icon = -1; icon_wird_gezogen = -1;
    return n;
}

int desktop_auswahl_anzahl(void) {
    int n = 0;
    for (int i = 0; i < icon_count; i++) if (icons[i].selected) n++;
    return n;
}
