/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * bootgui.h - grafische Oberflaeche des Bootmanagers (GUI-Modus)
 *
 * Wird von bootmgr.c eingebunden (eine Uebersetzungseinheit, dieselben
 * static-Helfer). Der Textmodus bleibt der Standard; die GUI ist eine
 * zweite, gleichwertige Ansicht auf dieselben Funktionen:
 *
 *   - Menue: eigenes Fenster im Win95-Stil mit Eintragsliste und Knoepfen
 *     fuer JEDE Taste des Textmenues, echter Mauszeiger.
 *   - Alles andere (Erweiterter Start, Wiederherstellung, Eingabe-
 *     aufforderung, Hexeditor, Bootorder, Eintraege verwalten, Systeminfo,
 *     Speichertest, ...) laeuft UNVERAENDERT in einem Konsolenfenster:
 *     waehrend es offen ist, zeigt ST->ConOut auf eine eigene Text-
 *     konsole, die in das Fenster zeichnet. Print() & Co. merken nichts.
 *     Die drei Fensterknoepfe sind wie bei Systemfenstern ausgegraut.
 *   - Gezeichnet wird in einen Puffer im RAM und per GOP->Blt() auf den
 *     Bildschirm gebracht (laeuft auf jedem GOP-Pixelformat), in der
 *     aktuellen Aufloesung. Ohne GOP oder wenn Blt() scheitert: ehrliche
 *     Meldung, Textmodus bleibt.
 *
 * Mausbedienung im Konsolenfenster (ehrlich): Mausrad = hoch/runter,
 * Rechtsklick = Esc; in Menues (klick_enter) zusaetzlich Linksklick =
 * Enter. In der Eingabeaufforderung und den Werkzeugen darin loest ein
 * Klick nichts aus - dort bedient die Tastatur.
 */

#include "../kernel/font.c"

typedef EFI_GRAPHICS_OUTPUT_BLT_PIXEL GPix;

#define GC_TEAL    0x008080u
#define GC_GRAU    0xC0C0C0u
#define GC_HELL    0xDFDFDFu
#define GC_WEISS   0xFFFFFFu
#define GC_DGRAU   0x808080u
#define GC_SCHWARZ 0x000000u
#define GC_BLAU    0x000080u

/* Zustand ---------------------------------------------------------------- */
static int      gui_aktiv = 0;            /* GUI ist gerade der Bildschirm */
static int      gui_klick_enter = 0;      /* Linksklick = Enter (nur Menues) */
static int      gui_beliebige_taste = 0;  /* warte_taste(): Klick zaehlt als Taste */
static int      gui_fehler_gemeldet = 0;
static EFI_GRAPHICS_OUTPUT_PROTOCOL* gui_gop = NULL;
static UINT32   gui_w = 0, gui_h = 0;
static GPix*    gui_szene = NULL;         /* Bild ohne Mauszeiger */
static GPix*    gui_zeig  = NULL;         /* Bild, wie es angezeigt wird (mit Zeiger) */
static INT64    gui_fx = 0, gui_fy = 0;   /* Zeigerposition, 1/1024 Pixel */
static int      gui_zx = 0, gui_zy = 0;   /* Zeigerposition in Pixeln */
static int      gui_zeiger_sichtbar = 0;
static INT64    gui_bewegt = 0;           /* Summe der Zeigerbewegung (zum Abbrechen des Countdowns) */
static int      gui_standard = 0;         /* gespeicherter Standardmodus: 1 = GUI */
static EFI_INPUT_KEY gui_vorab_taste;     /* beim Start schon gedrueckte Taste */
static int      gui_vorab_da = 0;

static EFI_SIMPLE_TEXT_OUT_PROTOCOL* gui_orig_conout = NULL;
static BOOLEAN  gui_text_cursor_war = FALSE;   /* Textcursor der Firmware vor dem GUI-Start */

/* Wer T GEHALTEN hat (Notausgang in den Textmodus), erzeugt Wiederholungen: solange T-Tasten
 * nachkommen (max. 10 s), werden sie verworfen - sonst wuerden sie im Textmenue den Timeout
 * umschalten (und speichern). Endet, wenn 600 ms lang keine mehr kommt. Eine andere Taste
 * wird nicht verschluckt, sondern als Vorab-Taste aufgehoben. */
static void gui_t_verwerfen(void) {
    int ruhe = 0;
    for (int w = 0; w < 200 && ruhe < 12; w++) {
        int da = 0, fremd = 0;
        while (!EFI_ERROR(uefi_call_wrapper(BS->CheckEvent, 1, ST->ConIn->WaitForKey))) {
            EFI_INPUT_KEY wk;
            if (EFI_ERROR(uefi_call_wrapper(ST->ConIn->ReadKeyStroke, 2, ST->ConIn, &wk))) break;
            if (wk.UnicodeChar != L'T' && wk.UnicodeChar != L't') { gui_vorab_taste = wk; gui_vorab_da = 1; fremd = 1; break; }
            da = 1;
        }
        if (fremd) break;
        ruhe = da ? 0 : ruhe + 1;
        uefi_call_wrapper(BS->Stall, 1, 50000);
    }
}

/* Primitive -------------------------------------------------------------- */
static inline GPix gp(UINT32 c) { GPix p; p.Blue = c & 0xFF; p.Green = (c >> 8) & 0xFF; p.Red = (c >> 16) & 0xFF; p.Reserved = 0; return p; }

static void g_rect(int x, int y, int w, int h, UINT32 c) {
    if (!gui_szene) return;
    int x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > (int)gui_w) x1 = (int)gui_w;
    if (y1 > (int)gui_h) y1 = (int)gui_h;
    if (x1 <= x || y1 <= y) return;
    GPix p = gp(c);
    for (int j = y; j < y1; j++) {
        GPix* z = gui_szene + (UINTN)j * gui_w + x;
        for (int i = x; i < x1; i++) *z++ = p;
    }
}

static void g_glyph(int x, int y, CHAR16 ch, UINT32 fg) {
    const UINT8* g = font_get_glyph(ch > 126 || ch < 32 ? '?' : (char)ch);
    GPix p = gp(fg);
    for (int j = 0; j < FONT_HEIGHT; j++) {
        int yy = y + j;
        if (yy < 0 || yy >= (int)gui_h) continue;
        UINT8 row = g[j];
        for (int i = 0; i < FONT_WIDTH; i++) {
            int xx = x + i;
            if (xx < 0 || xx >= (int)gui_w) continue;
            if (row & (0x80 >> i)) gui_szene[(UINTN)yy * gui_w + xx] = p;
        }
    }
}

static void g_text(int x, int y, const CHAR16* s, UINT32 fg) {
    for (; *s; s++, x += FONT_WIDTH) g_glyph(x, y, *s, fg);
}

static int g_textbreite(const CHAR16* s) { int n = 0; while (s[n]) n++; return n * FONT_WIDTH; }

static void g_bevel(int x, int y, int w, int h, int erhaben) {
    UINT32 aTL = erhaben ? GC_WEISS : GC_DGRAU, aBR = erhaben ? GC_SCHWARZ : GC_WEISS;
    UINT32 iTL = erhaben ? GC_HELL : GC_SCHWARZ, iBR = erhaben ? GC_DGRAU : GC_HELL;
    g_rect(x, y, w, 1, aTL);           g_rect(x, y, 1, h, aTL);
    g_rect(x, y + h - 1, w, 1, aBR);   g_rect(x + w - 1, y, 1, h, aBR);
    g_rect(x + 1, y + 1, w - 2, 1, iTL);          g_rect(x + 1, y + 1, 1, h - 2, iTL);
    g_rect(x + 1, y + h - 2, w - 2, 1, iBR);      g_rect(x + w - 2, y + 1, 1, h - 2, iBR);
}

/* Anzeige ---------------------------------------------------------------- */
static const char* const gui_pfeil[19] = {
    "X           ", "XX          ", "X.X         ", "X..X        ", "X...X       ",
    "X....X      ", "X.....X     ", "X......X    ", "X.......X   ", "X........X  ",
    "X.....XXXXX ", "X..X..X     ", "X.X X..X    ", "XX  X..X    ", "X    X..X   ",
    "     X..X   ", "      X..X  ", "      X..X  ", "       XX   ",
};
#define PFEIL_B 12
#define PFEIL_H 19

static int gui_blt_fehler = 0;
static EFI_EVENT gui_poll_timer = NULL;   /* 20-ms-Takt: Zeiger auch dann abfragen, wenn die Firmware keine Ereignisse meldet */

/* Bildschirmschoner "Sternenfeld": nach 10 Minuten ohne Taste und Zeiger im Hauptmenue. Solange er
 * laeuft, wird die Szene nicht auf den Bildschirm gebracht; beim Aufwachen erscheint sie unveraendert. */
#ifndef BOOTGUI_SCHONER_SEK
#define BOOTGUI_SCHONER_SEK 600
#endif
static int gui_schoner = 0;

/* Rechteck aus der Szene (plus Zeiger) auf den Bildschirm bringen. */
static void g_zeigen(int x, int y, int w, int h) {
    if (!gui_aktiv || !gui_szene || !gui_zeig || gui_schoner) return;
    int x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > (int)gui_w) x1 = (int)gui_w;
    if (y1 > (int)gui_h) y1 = (int)gui_h;
    if (x1 <= x || y1 <= y) return;
    for (int j = y; j < y1; j++)
        CopyMem(gui_zeig + (UINTN)j * gui_w + x, gui_szene + (UINTN)j * gui_w + x, (UINTN)(x1 - x) * sizeof(GPix));
    if (gui_zeiger_sichtbar) {
        for (int j = 0; j < PFEIL_H; j++) {
            int yy = gui_zy + j;
            if (yy < y || yy >= y1) continue;
            for (int i = 0; i < PFEIL_B; i++) {
                int xx = gui_zx + i;
                if (xx < x || xx >= x1) continue;
                char c = gui_pfeil[j][i];
                if (c == 'X') gui_zeig[(UINTN)yy * gui_w + xx] = gp(GC_SCHWARZ);
                else if (c == '.') gui_zeig[(UINTN)yy * gui_w + xx] = gp(GC_WEISS);
            }
        }
    }
    EFI_STATUS st = uefi_call_wrapper(gui_gop->Blt, 10, gui_gop, gui_zeig, EfiBltBufferToVideo,
                                      (UINTN)x, (UINTN)y, (UINTN)x, (UINTN)y,
                                      (UINTN)(x1 - x), (UINTN)(y1 - y), (UINTN)gui_w * sizeof(GPix));
    if (EFI_ERROR(st)) gui_blt_fehler = 1;
}

static void g_alles_zeigen(void) { g_zeigen(0, 0, (int)gui_w, (int)gui_h); }

/* Zeiger ----------------------------------------------------------------- */
static void gui_zeiger_setzen_fx(INT64 fx, INT64 fy) {
    if (fx < 0) fx = 0;
    if (fy < 0) fy = 0;
    if (fx > ((INT64)gui_w - 1) * 1024) fx = ((INT64)gui_w - 1) * 1024;
    if (fy > ((INT64)gui_h - 1) * 1024) fy = ((INT64)gui_h - 1) * 1024;
    INT64 dx = (fx - gui_fx) / 1024, dy = (fy - gui_fy) / 1024;
    gui_bewegt += (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
    gui_fx = fx; gui_fy = fy;
    int nx = (int)(fx >> 10), ny = (int)(fy >> 10);
    if (nx == gui_zx && ny == gui_zy) return;
    int ox = gui_zx, oy = gui_zy;
    gui_zeiger_sichtbar = 1;
    gui_zx = nx; gui_zy = ny;
    g_zeigen(ox, oy, PFEIL_B, PFEIL_H);
    g_zeigen(nx, ny, PFEIL_B, PFEIL_H);
}

/* Alle Zeiger abfragen: Position nachfuehren, Tasten-Flanken und Rad melden. */
static UINT8 gui_rl[MAUS_MAX], gui_rr[MAUS_MAX], gui_al[MAUS_MAX], gui_ar[MAUS_MAX];

static void gui_zeiger_poll(int* klick, int* rechts, int* rad) {
    INT64 fx = gui_fx, fy = gui_fy;
    for (UINTN i = 0; i < maus_rel_n; i++) {
        EFI_SIMPLE_POINTER_STATE st;
        UINT64 resx = (maus_rel[i]->Mode && maus_rel[i]->Mode->ResolutionX) ? maus_rel[i]->Mode->ResolutionX : 8;
        UINT64 resy = (maus_rel[i]->Mode && maus_rel[i]->Mode->ResolutionY) ? maus_rel[i]->Mode->ResolutionY : 8;
        while (!EFI_ERROR(uefi_call_wrapper(maus_rel[i]->GetState, 2, maus_rel[i], &st))) {
            
            /* 160 mm Mausweg = ganze Bildschirmbreite (1/1024-Pixel-Einheiten) */
            fx += (INT64)st.RelativeMovementX * (INT64)gui_w * 1024 / (160 * (INT64)resx);
            fy += (INT64)st.RelativeMovementY * (INT64)gui_w * 1024 / (160 * (INT64)resy);
            if (st.RelativeMovementZ > 0) (*rad)++;
            else if (st.RelativeMovementZ < 0) (*rad)--;
            if (st.LeftButton && !gui_rl[i]) *klick = 1;
            if (st.RightButton && !gui_rr[i]) *rechts = 1;
            gui_rl[i] = st.LeftButton ? 1 : 0;
            gui_rr[i] = st.RightButton ? 1 : 0;
        }
    }
    for (UINTN i = 0; i < maus_abs_n; i++) {
        EFI_ABSOLUTE_POINTER_STATE st;
        while (!EFI_ERROR(uefi_call_wrapper(maus_abs[i]->GetState, 2, maus_abs[i], &st))) {
            UINT64 mnx = maus_abs[i]->Mode ? maus_abs[i]->Mode->AbsoluteMinX : 0;
            UINT64 mxx = maus_abs[i]->Mode ? maus_abs[i]->Mode->AbsoluteMaxX : 0;
            UINT64 mny = maus_abs[i]->Mode ? maus_abs[i]->Mode->AbsoluteMinY : 0;
            UINT64 mxy = maus_abs[i]->Mode ? maus_abs[i]->Mode->AbsoluteMaxY : 0;
            if (mxx > mnx && mxy > mny && st.CurrentX >= mnx && st.CurrentY >= mny) {
                fx = (INT64)((st.CurrentX - mnx) * (UINT64)(gui_w - 1) * 1024 / (mxx - mnx));
                fy = (INT64)((st.CurrentY - mny) * (UINT64)(gui_h - 1) * 1024 / (mxy - mny));
            }
            UINT8 l = (st.ActiveButtons & EFI_ABSP_TouchActive) ? 1 : 0;
            UINT8 r = (st.ActiveButtons & EFI_ABS_AltActive) ? 1 : 0;
            if (l && !gui_al[i]) *klick = 1;
            if (r && !gui_ar[i]) *rechts = 1;
            gui_al[i] = l; gui_ar[i] = r;
        }
    }
    if ((*klick || *rechts) && !gui_zeiger_sichtbar) { gui_zeiger_sichtbar = 1; g_zeigen(gui_zx, gui_zy, PFEIL_B, PFEIL_H); }
    gui_zeiger_setzen_fx(fx, fy);
}

/* Sternenfeld: nur kleine Flaechen direkt fuellen (schwarz loeschen, weiss setzen) - so bleibt auch
 * bei grossen Aufloesungen die Menge, die die Firmware bewegen muss, klein. */
#define STERNE 96
static struct { int x, y, vx, vy; } stern[STERNE];
static UINT32 stern_zufall = 0x2545F491u;

static UINT32 zufall(void) { stern_zufall = stern_zufall * 1664525u + 1013904223u; return stern_zufall >> 8; }

static void schoner_flaeche(int x, int y, int w, int h, UINT32 c) {
    GPix p = gp(c);
    uefi_call_wrapper(gui_gop->Blt, 10, gui_gop, &p, EfiBltVideoFill, (UINTN)0, (UINTN)0,
                      (UINTN)x, (UINTN)y, (UINTN)w, (UINTN)h, (UINTN)0);
}

static void stern_neu(int i) {
    stern[i].x = (int)gui_w / 2; stern[i].y = (int)gui_h / 2;
    do { stern[i].vx = (int)(zufall() % 17) - 8; stern[i].vy = (int)(zufall() % 17) - 8; }
    while (!stern[i].vx && !stern[i].vy);
}

static void schoner_bild(void) {
    for (int i = 0; i < STERNE; i++) {
        if (stern[i].x >= 0 && stern[i].x < (int)gui_w - 1 && stern[i].y >= 0 && stern[i].y < (int)gui_h - 1)
            schoner_flaeche(stern[i].x, stern[i].y, 2, 2, GC_SCHWARZ);
        stern[i].x += stern[i].vx; stern[i].y += stern[i].vy;
        if (stern[i].x < 0 || stern[i].x >= (int)gui_w - 1 || stern[i].y < 0 || stern[i].y >= (int)gui_h - 1) stern_neu(i);
        schoner_flaeche(stern[i].x, stern[i].y, 2, 2, GC_WEISS);
    }
}

static void schoner_an(void) {
    gui_schoner = 1;
    schoner_flaeche(0, 0, (int)gui_w, (int)gui_h, GC_SCHWARZ);
    for (int i = 0; i < STERNE; i++) {
        stern_neu(i);
        int weit = (int)(zufall() % 60);   /* sofort ueber die Flaeche verteilt */
        stern[i].x += stern[i].vx * weit; stern[i].y += stern[i].vy * weit;
        if (stern[i].x < 0 || stern[i].x >= (int)gui_w - 1 || stern[i].y < 0 || stern[i].y >= (int)gui_h - 1) stern_neu(i);
    }
}

static void schoner_aus(void) { gui_schoner = 0; g_alles_zeigen(); }

static UINT32 gui_ruhe = 0;   /* 20-ms-Takte ohne Eingabe */

/* Taste/Zeiger/Zusatzereignis abwarten. Rueckgabe: 0 Taste, 1 Zusatzereignis (Timer),
 * 2 Zeiger hat etwas gemeldet (klick, rechts, rad gesetzt, evtl. alles 0). */
static int gui_warte(EFI_INPUT_KEY* k, EFI_EVENT extra, int* klick, int* rechts, int* rad) {
    *klick = *rechts = *rad = 0;
    if (gui_vorab_da) { gui_vorab_da = 0; *k = gui_vorab_taste; return 0; }
    EFI_EVENT ev[3 + 2 * MAUS_MAX];
    UINTN n = 0, extra_idx = (UINTN)-1, poll_idx = (UINTN)-1;
    ev[n++] = ST->ConIn->WaitForKey;
    if (extra) { extra_idx = n; ev[n++] = extra; }
    if (gui_poll_timer) { poll_idx = n; ev[n++] = gui_poll_timer; }
    for (UINTN i = 0; i < maus_rel_n; i++) ev[n++] = maus_rel[i]->WaitForInput;
    for (UINTN i = 0; i < maus_abs_n; i++) ev[n++] = maus_abs[i]->WaitForInput;
    for (;;) {
        UINTN idx;
        if (EFI_ERROR(uefi_call_wrapper(BS->WaitForEvent, 3, n, ev, &idx))) continue;
        if (idx == 0) {
            if (EFI_ERROR(uefi_call_wrapper(ST->ConIn->ReadKeyStroke, 2, ST->ConIn, k))) continue;
            gui_ruhe = 0;
            if (gui_schoner) { schoner_aus(); continue; }   /* die Taste weckt nur */
#ifdef BOOTGUI_TEST
            /* Nur Testaufbau (QEMU/OVMF hat keinen Maustreiber): F1..F4 Zeiger 40 px links/rechts/hoch/runter,
             * F5 Linksklick, F6 Rechtsklick, F7/F9 Mausrad hoch/runter. */
            if (k->ScanCode >= 0x0B && k->ScanCode <= 0x13 && k->ScanCode != 0x12) {
                INT64 fx = gui_fx, fy = gui_fy;
                switch (k->ScanCode) {
                case 0x0B: fx -= 40 * 1024; break;
                case 0x0C: fx += 40 * 1024; break;
                case 0x0D: fy -= 40 * 1024; break;
                case 0x0E: fy += 40 * 1024; break;
                case 0x0F: *klick = 1; break;
                case 0x10: *rechts = 1; break;
                case 0x11: *rad = -1; break;
                case 0x13: *rad = 1; break;
                }
                gui_zeiger_setzen_fx(fx, fy);
                return 2;
            }
#endif
            return 0;
        }
        if (idx == extra_idx) return 1;
        INT64 vorher = gui_bewegt;
        gui_zeiger_poll(klick, rechts, rad);
        int eingabe = *klick || *rechts || *rad || gui_bewegt > vorher;
        if (eingabe) {
            gui_ruhe = 0;
            if (gui_schoner) {                              /* Zeiger weckt nur: kein Klick, kein Rad */
                *klick = *rechts = *rad = 0;
                gui_bewegt = vorher;
                schoner_aus();
                continue;
            }
        } else if (idx == poll_idx) {
            gui_ruhe++;
            if (!gui_schoner && gui_ruhe >= BOOTGUI_SCHONER_SEK * 50u) schoner_an();
            else if (gui_schoner && !(gui_ruhe & 3)) schoner_bild();
        }
        return 2;
    }
}

/* Konsolenfenster -------------------------------------------------------- */
static const UINT32 gk_palette[16] = {
    0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
    0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF,
};

static int gk_offen = 0;
static int gk_x, gk_y, gk_cols, gk_rows;                    /* Textflaeche in Pixeln / Zellen */
static int gk_wx, gk_wy, gk_ww, gk_wh;                      /* ganzes Fenster */
static int gk_cx, gk_cy;
static int gk_pcx = -1, gk_pcy = -1;                        /* wo der Textcursor gerade gezeichnet ist */
static UINT8 gk_attr = 0x07;
static BOOLEAN gk_cvis = TRUE;
static CHAR8* gk_ch = NULL;
static UINT8* gk_at = NULL;
static int gk_d0, gk_d1;                                    /* geaenderte Zeilen */
static CHAR16 gk_titel[48];
static SIMPLE_TEXT_OUTPUT_MODE gk_mode;
static SIMPLE_TEXT_OUTPUT_INTERFACE gk_proto;

static void gk_mode_nachfuehren(void) {
    gk_mode.Attribute = gk_attr; gk_mode.CursorColumn = gk_cx; gk_mode.CursorRow = gk_cy;
    gk_mode.CursorVisible = gk_cvis;
}

static void gk_zelle(int c, int r) {
    int idx = r * gk_cols + c;
    UINT8 a = gk_at[idx];
    g_rect(gk_x + c * FONT_WIDTH, gk_y + r * FONT_HEIGHT, FONT_WIDTH, FONT_HEIGHT, gk_palette[(a >> 4) & 7]);
    CHAR8 ch = gk_ch[idx];
    if (ch > ' ') g_glyph(gk_x + c * FONT_WIDTH, gk_y + r * FONT_HEIGHT, (CHAR16)ch, gk_palette[a & 15]);
}

static void gk_dirty(int r) { if (r < gk_d0) gk_d0 = r; if (r > gk_d1) gk_d1 = r; }

static void gk_cursor_nachziehen(void) {
    if (gk_pcx >= 0) { gk_zelle(gk_pcx, gk_pcy); gk_dirty(gk_pcy); gk_pcx = -1; }
    if (gk_cvis && gk_cx < gk_cols && gk_cy < gk_rows) {
        UINT8 a = gk_at[gk_cy * gk_cols + gk_cx];
        g_rect(gk_x + gk_cx * FONT_WIDTH, gk_y + gk_cy * FONT_HEIGHT + FONT_HEIGHT - 3, FONT_WIDTH, 2, gk_palette[a & 15]);
        gk_pcx = gk_cx; gk_pcy = gk_cy; gk_dirty(gk_cy);
    }
}

static void gk_fertig(void) {
    gk_cursor_nachziehen();
    gk_mode_nachfuehren();
    if (gk_d1 >= gk_d0)
        g_zeigen(gk_x, gk_y + gk_d0 * FONT_HEIGHT, gk_cols * FONT_WIDTH, (gk_d1 - gk_d0 + 1) * FONT_HEIGHT);
    gk_d0 = gk_rows; gk_d1 = -1;
}

static void gk_scrollen(void) {
    gk_pcx = -1;                                           /* Cursorzeichen wandert mit, wird neu gesetzt */
    for (int r = 1; r < gk_rows; r++) {
        CopyMem(gk_ch + (r - 1) * gk_cols, gk_ch + r * gk_cols, (UINTN)gk_cols);
        CopyMem(gk_at + (r - 1) * gk_cols, gk_at + r * gk_cols, (UINTN)gk_cols);
    }
    for (int c = 0; c < gk_cols; c++) { gk_ch[(gk_rows - 1) * gk_cols + c] = ' '; gk_at[(gk_rows - 1) * gk_cols + c] = gk_attr; }
    for (int j = 0; j < (gk_rows - 1) * FONT_HEIGHT; j++)
        CopyMem(gui_szene + (UINTN)(gk_y + j) * gui_w + gk_x,
                gui_szene + (UINTN)(gk_y + j + FONT_HEIGHT) * gui_w + gk_x, (UINTN)gk_cols * FONT_WIDTH * sizeof(GPix));
    g_rect(gk_x, gk_y + (gk_rows - 1) * FONT_HEIGHT, gk_cols * FONT_WIDTH, FONT_HEIGHT, gk_palette[(gk_attr >> 4) & 7]);
    gk_d0 = 0; gk_d1 = gk_rows - 1;
}

static EFI_STATUS __attribute__((ms_abi)) gk_reset(SIMPLE_TEXT_OUTPUT_INTERFACE* This, BOOLEAN ext);
static EFI_STATUS __attribute__((ms_abi)) gk_ausgabe(SIMPLE_TEXT_OUTPUT_INTERFACE* This, CHAR16* s) {
    if (!gk_offen) return EFI_DEVICE_ERROR;
    for (; *s; s++) {
        CHAR16 ch = *s;
        if (ch == L'\r') { gk_cx = 0; continue; }
        if (ch == L'\n') { gk_cy++; if (gk_cy >= gk_rows) { gk_scrollen(); gk_cy = gk_rows - 1; } continue; }
        if (ch == L'\b') { if (gk_cx > 0) gk_cx--; continue; }
        if (ch == L'\t') { gk_cx = (gk_cx + 8) & ~7; if (gk_cx >= gk_cols) gk_cx = gk_cols - 1; continue; }
        if (ch < 32) continue;
        if (gk_cx >= gk_cols) {                            /* Zeilenumbruch */
            gk_cx = 0; gk_cy++;
            if (gk_cy >= gk_rows) { gk_scrollen(); gk_cy = gk_rows - 1; }
        }
        int idx = gk_cy * gk_cols + gk_cx;
        gk_ch[idx] = (ch > 126) ? '?' : (CHAR8)ch;
        gk_at[idx] = gk_attr;
        gk_zelle(gk_cx, gk_cy); gk_dirty(gk_cy);
        gk_cx++;
    }
    if (gk_cx >= gk_cols) { gk_cx = gk_cols - 1; }          /* Cursor am Zeilenende stehen lassen */
    gk_fertig();
    return EFI_SUCCESS;
}
static EFI_STATUS __attribute__((ms_abi)) gk_test(SIMPLE_TEXT_OUTPUT_INTERFACE* This, CHAR16* s) { return EFI_SUCCESS; }
static EFI_STATUS __attribute__((ms_abi)) gk_abfrage(SIMPLE_TEXT_OUTPUT_INTERFACE* This, UINTN m, UINTN* c, UINTN* r) {
    if (m != 0) return EFI_UNSUPPORTED;
    *c = (UINTN)gk_cols; *r = (UINTN)gk_rows;
    return EFI_SUCCESS;
}
static EFI_STATUS __attribute__((ms_abi)) gk_modus(SIMPLE_TEXT_OUTPUT_INTERFACE* This, UINTN m) { return m == 0 ? EFI_SUCCESS : EFI_UNSUPPORTED; }
static EFI_STATUS __attribute__((ms_abi)) gk_attribut(SIMPLE_TEXT_OUTPUT_INTERFACE* This, UINTN a) { gk_attr = (UINT8)(a & 0x7F); gk_mode_nachfuehren(); return EFI_SUCCESS; }
static EFI_STATUS __attribute__((ms_abi)) gk_loeschen(SIMPLE_TEXT_OUTPUT_INTERFACE* This) {
    if (!gk_offen) return EFI_DEVICE_ERROR;
    for (int i = 0; i < gk_cols * gk_rows; i++) { gk_ch[i] = ' '; gk_at[i] = gk_attr; }
    g_rect(gk_x, gk_y, gk_cols * FONT_WIDTH, gk_rows * FONT_HEIGHT, gk_palette[(gk_attr >> 4) & 7]);
    gk_cx = gk_cy = 0; gk_pcx = -1;
    gk_d0 = 0; gk_d1 = gk_rows - 1;
    gk_fertig();
    return EFI_SUCCESS;
}
static EFI_STATUS __attribute__((ms_abi)) gk_reset(SIMPLE_TEXT_OUTPUT_INTERFACE* This, BOOLEAN ext) { return gk_loeschen(This); }
static EFI_STATUS __attribute__((ms_abi)) gk_position(SIMPLE_TEXT_OUTPUT_INTERFACE* This, UINTN c, UINTN r) {
    if ((int)c >= gk_cols || (int)r >= gk_rows) return EFI_UNSUPPORTED;
    gk_cx = (int)c; gk_cy = (int)r;
    gk_fertig();
    return EFI_SUCCESS;
}
static EFI_STATUS __attribute__((ms_abi)) gk_cursor(SIMPLE_TEXT_OUTPUT_INTERFACE* This, BOOLEAN v) { gk_cvis = v; gk_fertig(); return EFI_SUCCESS; }

/* Fenster zeichnen ------------------------------------------------------- */
static void g_knopf_aus(int x, int y, int art) {   /* ausgegrauter Fensterknopf: 0 min, 1 max, 2 schliessen */
    g_rect(x, y, 16, 14, GC_GRAU);
    g_bevel(x, y, 16, 14, 1);
    for (int pass = 0; pass < 2; pass++) {
        UINT32 f = pass == 0 ? GC_WEISS : GC_DGRAU;
        int o = pass == 0 ? 1 : 0;
        if (art == 0) g_rect(x + 4 + o, y + 9 + o, 6, 2, f);
        else if (art == 1) { g_rect(x + 3 + o, y + 3 + o, 9, 2, f); g_rect(x + 3 + o, y + 3 + o, 1, 8, f);
                             g_rect(x + 11 + o, y + 3 + o, 1, 8, f); g_rect(x + 3 + o, y + 10 + o, 9, 1, f); }
        else for (int i = 0; i < 8; i++) { g_rect(x + 4 + i + o, y + 3 + i + o, 2, 1, f); g_rect(x + 11 - i + o, y + 3 + i + o, 2, 1, f); }
    }
}

static void g_fenster(int x, int y, int w, int h, const CHAR16* titel) {
    g_rect(x, y, w, h, GC_GRAU);
    g_bevel(x, y, w, h, 1);
    g_rect(x + 3, y + 3, w - 6, 18, GC_BLAU);
    g_text(x + 7, y + 4, titel, GC_WEISS);
    g_text(x + 8, y + 4, titel, GC_WEISS);                 /* fett */
    int bx = x + w - 3 - 2 - 16;
    g_knopf_aus(bx, y + 5, 2);
    bx -= 16 + 2;
    g_knopf_aus(bx, y + 5, 1);
    g_knopf_aus(bx - 16, y + 5, 0);
}

static void g_desktop(void) {
    g_rect(0, 0, (int)gui_w, (int)gui_h, GC_TEAL);
}

static void g_taskleiste(const CHAR16* mitte) {
    int y = (int)gui_h - 28;
    g_rect(0, y, (int)gui_w, 28, GC_GRAU);
    g_rect(0, y, (int)gui_w, 1, GC_HELL);
    g_rect(4, y + 4, 150, 22, GC_GRAU);
    g_bevel(4, y + 4, 150, 22, 1);
    g_text(10, y + 7, L"Win95OS Boot", GC_SCHWARZ);
    g_text(11, y + 7, L"Win95OS Boot", GC_SCHWARZ);
    int bw = 330;
    g_rect((int)gui_w - bw - 4, y + 4, bw, 22, GC_GRAU);
    g_bevel((int)gui_w - bw - 4, y + 4, bw, 22, 0);
    g_text((int)gui_w - bw + 4, y + 7, mitte, GC_SCHWARZ);
    EFI_TIME t;
    if (!EFI_ERROR(uefi_call_wrapper(RT->GetTime, 2, &t, NULL))) {
        CHAR16 z[8];
        SPrint(z, sizeof(z), L"%02d:%02d", (int)t.Hour, (int)t.Minute);
        g_text((int)gui_w - 8 * 5 - 12, y + 7, z, GC_SCHWARZ);
    }
}

static void gui_taskleiste_neu(void) {
    CHAR16 m[48];
    SPrint(m, sizeof(m), T(L"Standardmodus: %s"), gui_standard ? L"GUI" : L"Text");
    g_taskleiste(m);
    g_zeigen(0, (int)gui_h - 28, (int)gui_w, 28);
}

/* Grafikausgang bei JEDEM GUI-Start neu abfragen: Manche Firmware aendert beim Wechsel in die Textkonsole
 * (ClearScreen/Modus) die GOP-Aufloesung oder liefert eine neue Protokoll-Instanz - die beim ersten Start
 * gemerkten Werte (gui_gop, gui_w, gui_h, Puffergroesse) waeren dann veraltet und der zweite GUI-Start schluege fehl. */
static int gui_gop_pruefen(void) {
    EFI_GUID gg = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
    EFI_GRAPHICS_OUTPUT_PROTOCOL* gop = NULL;
    if (EFI_ERROR(uefi_call_wrapper(BS->LocateProtocol, 3, &gg, NULL, (void**)&gop)) || !gop || !gop->Mode || !gop->Mode->Info) {
        SPrint(bootmgr_status, sizeof(bootmgr_status), T(L"GUI nicht verfuegbar: kein Grafikausgang (GOP) - Textmodus."));
        return 0;
    }
    UINT32 w = gop->Mode->Info->HorizontalResolution, h = gop->Mode->Info->VerticalResolution;
    if (w < 640 || h < 400 || w > 8192 || h > 8192) {
        SPrint(bootmgr_status, sizeof(bootmgr_status), T(L"GUI nicht verfuegbar: Aufloesung %dx%d unpassend - Textmodus."), (int)w, (int)h);
        return 0;
    }
    if (!gui_szene || !gui_zeig || w != gui_w || h != gui_h) {
        UINTN bytes = (UINTN)w * h * sizeof(GPix);
        GPix* a = AllocatePool(bytes);
        GPix* b = AllocatePool(bytes);
        if (!a || !b) {
            if (a) FreePool(a);
            if (b) FreePool(b);
            SPrint(bootmgr_status, sizeof(bootmgr_status), T(L"GUI nicht verfuegbar: zu wenig Speicher - Textmodus."));
            return 0;
        }
        if (gui_szene) FreePool(gui_szene);
        if (gui_zeig) FreePool(gui_zeig);
        gui_w = w; gui_h = h; gui_szene = a; gui_zeig = b;
        gui_fx = (INT64)(w / 2) * 1024; gui_fy = (INT64)(h / 2) * 1024;
        gui_zx = (int)(gui_fx >> 10); gui_zy = (int)(gui_fy >> 10);
    }
    gui_gop = gop;
    return 1;
}

static int gui_start(void) {
    if (gui_aktiv) return 1;
    if (!gui_gop_pruefen()) return 0;
    maus_init();   /* USB-Maeuse erscheinen oft erst spaeter */
    gui_zeiger_sichtbar = 0;   /* erscheint erst, wenn ein Zeiger sich meldet (die Firmware nennt auch Sammel-Eintraege ohne echtes Geraet) */
    gui_blt_fehler = 0;
    gui_aktiv = 1;
    if (!gui_poll_timer && !EFI_ERROR(uefi_call_wrapper(BS->CreateEvent, 5, EVT_TIMER, TPL_CALLBACK, NULL, NULL, &gui_poll_timer)))
        uefi_call_wrapper(BS->SetTimer, 3, gui_poll_timer, TimerPeriodic, 200000ULL);   /* 20 ms */
    gui_text_cursor_war = ST->ConOut->Mode ? ST->ConOut->Mode->CursorVisible : FALSE;
    uefi_call_wrapper(ST->ConOut->EnableCursor, 2, ST->ConOut, FALSE);
    g_desktop();
    CHAR16 m[48];
    SPrint(m, sizeof(m), T(L"Standardmodus: %s"), gui_standard ? L"GUI" : L"Text");
    g_taskleiste(m);
    g_alles_zeigen();
    if (gui_blt_fehler) {
        /* Zweiter Versuch: aktuellen Grafikmodus neu setzen, Werte neu lesen, neu zeichnen. */
        gui_blt_fehler = 0;
        if (gui_gop && gui_gop->Mode) uefi_call_wrapper(gui_gop->SetMode, 2, gui_gop, gui_gop->Mode->Mode);
        if (gui_gop_pruefen()) {
            g_desktop();
            g_taskleiste(m);
            g_alles_zeigen();
        }
    }
    if (gui_blt_fehler) {
        gui_aktiv = 0;
        SPrint(bootmgr_status, sizeof(bootmgr_status), T(L"GUI nicht verfuegbar: Bildschirmausgabe (Blt) schlug fehl - Textmodus."));
        uefi_call_wrapper(ST->ConOut->ClearScreen, 1, ST->ConOut);
        return 0;
    }
    return 1;
}

static void gui_beenden(void);

/* Konsolenfenster oeffnen: Print() & Co. schreiben ab jetzt hinein. */
static void gui_konsole_start(const CHAR16* titel, int klick_enter) {
    if (!gui_aktiv || gk_offen) return;
    gk_cols = (int)(gui_w - 80) / FONT_WIDTH;  if (gk_cols > 120) gk_cols = 120;
    gk_rows = (int)(gui_h - 28 - 90) / FONT_HEIGHT; if (gk_rows > 45) gk_rows = 45;
    if (gk_cols < 40) gk_cols = 40;
    if (gk_rows < 12) gk_rows = 12;
    gk_ww = gk_cols * FONT_WIDTH + 12;
    gk_wh = gk_rows * FONT_HEIGHT + 24 + 8 + 24;
    gk_wx = ((int)gui_w - gk_ww) / 2;
    gk_wy = ((int)gui_h - 28 - gk_wh) / 2;
    if (gk_wy < 4) gk_wy = 4;
    gk_x = gk_wx + 6; gk_y = gk_wy + 26;
    gk_ch = AllocatePool((UINTN)gk_cols * gk_rows);
    gk_at = AllocatePool((UINTN)gk_cols * gk_rows);
    if (!gk_ch || !gk_at) { if (gk_ch) FreePool(gk_ch); if (gk_at) FreePool(gk_at); gk_ch = NULL; gk_at = NULL; return; }

    StrCpy(gk_titel, L"");
    UINTN i = 0; for (; titel[i] && i < 46; i++) gk_titel[i] = titel[i]; gk_titel[i] = 0;
    g_fenster(gk_wx, gk_wy, gk_ww, gk_wh, gk_titel);
    g_bevel(gk_x - 2, gk_y - 2, gk_cols * FONT_WIDTH + 4, gk_rows * FONT_HEIGHT + 4, 0);
    int sy = gk_y + gk_rows * FONT_HEIGHT + 6;
    g_rect(gk_x - 2, sy, gk_cols * FONT_WIDTH + 4, 18, GC_GRAU);
    g_bevel(gk_x - 2, sy, gk_cols * FONT_WIDTH + 4, 18, 0);
    g_text(gk_x + 4, sy + 1, klick_enter ? T(L"Maus: Rad = hoch/runter, Linksklick = Enter, Rechtsklick = Esc")
                                         : T(L"Maus: Rad = hoch/runter, Rechtsklick = Esc - Eingaben mit der Tastatur"), GC_SCHWARZ);
    gk_attr = 0x07; gk_cvis = TRUE; gk_cx = gk_cy = 0; gk_pcx = -1;
    gk_d0 = gk_rows; gk_d1 = -1;
    for (int q = 0; q < gk_cols * gk_rows; q++) { gk_ch[q] = ' '; gk_at[q] = 0x07; }
    g_rect(gk_x, gk_y, gk_cols * FONT_WIDTH, gk_rows * FONT_HEIGHT, gk_palette[0]);

    gk_mode.MaxMode = 1; gk_mode.Mode = 0;
    gk_proto.Reset = (EFI_TEXT_RESET)gk_reset;
    gk_proto.OutputString = (EFI_TEXT_OUTPUT_STRING)gk_ausgabe;
    gk_proto.TestString = (EFI_TEXT_TEST_STRING)gk_test;
    gk_proto.QueryMode = (EFI_TEXT_QUERY_MODE)gk_abfrage;
    gk_proto.SetMode = (EFI_TEXT_SET_MODE)gk_modus;
    gk_proto.SetAttribute = (EFI_TEXT_SET_ATTRIBUTE)gk_attribut;
    gk_proto.ClearScreen = (EFI_TEXT_CLEAR_SCREEN)gk_loeschen;
    gk_proto.SetCursorPosition = (EFI_TEXT_SET_CURSOR_POSITION)gk_position;
    gk_proto.EnableCursor = (EFI_TEXT_ENABLE_CURSOR)gk_cursor;
    gk_proto.Mode = &gk_mode;
    gk_mode_nachfuehren();

    gui_orig_conout = ST->ConOut;
    ST->ConOut = &gk_proto;
    gk_offen = 1;
    gui_klick_enter = klick_enter;
    g_zeigen(gk_wx, gk_wy, gk_ww, gk_wh);
    gk_cursor_nachziehen();
    gk_fertig();
}

static void gui_konsole_titel(const CHAR16* titel) {
    if (!gk_offen) return;
    UINTN i = 0; for (; titel[i] && i < 46; i++) gk_titel[i] = titel[i]; gk_titel[i] = 0;
    g_fenster(gk_wx, gk_wy, gk_ww, 24, gk_titel);          /* nur die Titelleiste neu */
    g_rect(gk_wx, gk_wy + 22, gk_ww, 2, GC_GRAU);
    g_zeigen(gk_wx, gk_wy, gk_ww, 24);
}

static void gui_konsole_ende(void) {
    if (!gk_offen) return;
    ST->ConOut = gui_orig_conout;
    gk_offen = 0;
    if (gk_ch) FreePool(gk_ch);
    if (gk_at) FreePool(gk_at);
    gk_ch = NULL; gk_at = NULL;
    gui_klick_enter = 0;
}

/* Fuer fremde Programme (StartImage): kurz die echte Firmware-Konsole zurueckgeben. */
static void gui_ausgabe_echt(int echt) {
    if (!gk_offen) return;
    if (echt) { ST->ConOut = gui_orig_conout; uefi_call_wrapper(ST->ConOut->ClearScreen, 1, ST->ConOut); }
    else { ST->ConOut = &gk_proto; g_alles_zeigen(); }
}

/* GUI verlassen: zurueck zur Firmware-Textkonsole. */
static void gui_beenden(void) {
    if (!gui_aktiv) return;
    gui_konsole_ende();
    gui_aktiv = 0;
    uefi_call_wrapper(ST->ConOut->EnableCursor, 2, ST->ConOut, gui_text_cursor_war);
    uefi_call_wrapper(ST->ConOut->ClearScreen, 1, ST->ConOut);
}

/* Standardmodus speichern ------------------------------------------------ */
#define PFAD_GUI_CFG L"\\EFI\\WIN95OS\\BOOTGUI.CFG"
#define GUI_VAR_NAME L"Win95OSBootMgrGui"

static void gui_standard_lesen(void) {
    void* d; UINTN n;
    if (datei_lesen_ganz(PFAD_GUI_CFG, &d, &n)) {
        gui_standard = (n >= 1 && ((CHAR8*)d)[0] == 'G') ? 1 : 0;
        FreePool(d);
        return;
    }
    CHAR8 v[4]; UINTN len = sizeof(v); UINT32 attr;
    if (!EFI_ERROR(uefi_call_wrapper(RT->GetVariable, 5, GUI_VAR_NAME, &bootmgr_var_guid, &attr, &len, v)) && len >= 1)
        gui_standard = (v[0] == 'G') ? 1 : 0;
}

static void gui_standard_schreiben(int gui) {
    gui_standard = gui ? 1 : 0;
    CHAR8 b = gui_standard ? 'G' : 'T';
    if (datei_schreiben_ganz(PFAD_GUI_CFG, &b, 1)) {
        SPrint(bootmgr_status, sizeof(bootmgr_status), T(L"Standardmodus: %s (BOOTGUI.CFG gespeichert)."), gui_standard ? L"GUI" : L"Text");
        return;
    }
    EFI_STATUS st = uefi_call_wrapper(RT->SetVariable, 5, GUI_VAR_NAME, &bootmgr_var_guid,
                                      EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS, 1, &b);
    if (!EFI_ERROR(st))
        SPrint(bootmgr_status, sizeof(bootmgr_status), T(L"Standardmodus: %s (im NVRAM gespeichert, Datei nicht schreibbar)."), gui_standard ? L"GUI" : L"Text");
    else
        SPrint(bootmgr_status, sizeof(bootmgr_status), T(L"NICHT gespeichert: Datei und NVRAM nicht schreibbar (gilt nur bis zum Neustart)."));
}

/* Hauptmenue (Fenster) ---------------------------------------------------- */
enum {
    GA_START, GA_ERW, GA_RETT, GA_SHELL, GA_STANDARD, GA_ZEIT, GA_VERWALTEN, GA_INFO,
    GA_SPEICHER, GA_MODUS, GA_TEXT, GA_SPRACHE, GA_ANZ
};
static const CHAR16* const ga_beschriftung[GA_ANZ] = {
    L"Starten (Enter)", L"Erweitert (E)", L"Wiederherst. (R)", L"Kommandozeile (C)",
    L"Als Standard (S)", L"", L"Eintraege (V)", L"Systeminfo (I)",
    L"Speichertest (M)", L"", L"Textmodus (T)", L"",
};

#define GM_LISTE_Z 22          /* Zeilenhoehe der Liste (Symbol 16x16) */
#define GM_INFO_H 20           /* Infozeile zum markierten Eintrag */
#define GM_BALKEN_H 18         /* Countdown-Balken */
#define GM_KNOPF_B 150
#define GM_KNOPF_H 26
#define GM_ZEILEN 3            /* Knopfreihen (4 Knoepfe je Reihe) */

struct gm_geo {
    int wx, wy, ww, wh;
    int lx, ly, lw, lh;        /* Liste */
    int kx, ky;                /* erster Knopf */
    int sy;                    /* Statuszeile */
    int iy, by;                /* Infozeile, Countdown-Balken (by = 0: kein Platz) */
    int sichtbar;
};

static void gm_geo_berechnen(struct gm_geo* g) {
    UINTN sicht = 0;
    for (UINTN i = 0; i < eintraege_anzahl; i++) if (!eintraege[i].versteckt) sicht++;
    if (sicht < 3) sicht = 3;
    g->sichtbar = (int)sicht;
    g->ww = 4 * GM_KNOPF_B + 3 * 8 + 28;
    if (g->ww > (int)gui_w - 8) g->ww = (int)gui_w - 8;
    g->lh = (int)sicht * GM_LISTE_Z + 4;
    g->wh = 24 + 10 + 20 + g->lh + GM_INFO_H + 14 + GM_ZEILEN * (GM_KNOPF_H + 6) + 10 + 24 + 8;
    int balken = g->wh + GM_BALKEN_H <= (int)gui_h - 32;
    if (balken) g->wh += GM_BALKEN_H;
    g->wx = ((int)gui_w - g->ww) / 2;
    g->wy = ((int)gui_h - 28 - g->wh) / 2;
    if (g->wy < 4) g->wy = 4;
    g->lx = g->wx + 14; g->ly = g->wy + 24 + 10 + 20; g->lw = g->ww - 28;
    g->iy = g->ly + g->lh + 4;
    g->by = balken ? g->iy + GM_INFO_H : 0;
    g->kx = g->wx + 14; g->ky = g->ly + g->lh + GM_INFO_H + (balken ? GM_BALKEN_H : 0) + 14;
    g->sy = g->ky + GM_ZEILEN * (GM_KNOPF_H + 6) + 10;
}

static void gm_knopf_rect(const struct gm_geo* g, int i, int* x, int* y) {
    int sp = (g->lw - 4 * GM_KNOPF_B) / 3;
    *x = g->kx + (i % 4) * (GM_KNOPF_B + (sp > 0 ? sp : 8));
    *y = g->ky + (i / 4) * (GM_KNOPF_H + 6);
}

/* Eigene 16x16-Bilder. Win95OS: das Zeichen des Start-Knopfs (wm.c, start_symbol_zeichnen). */
static void g_start_zeichen(int x, int y) {
    static const char* const ziffern[7] = {
        ".###..#####", "#...#.#....", "#...#.####.", ".####.....#", "....#.....#", "...#..#...#", ".##....###." };
    g_rect(x, y, 16, 16, GC_BLAU);
    for (int pass = 0; pass < 2; pass++)
        for (int r = 0; r < 7; r++)
            for (int c = 0; c < 11; c++)
                if (ziffern[r][c] == '#') g_rect(x + 2 + c + (pass ? 0 : 1), y + 4 + r + (pass ? 0 : 1), 1, 1, pass ? GC_WEISS : GC_DGRAU);
}

static void g_bild(int x, int y, const char* const* z) {
    for (int r = 0; r < 16; r++)
        for (int c = 0; z[r][c] && c < 16; c++) {
            char p = z[r][c];
            UINT32 f = p == 'X' ? GC_SCHWARZ : p == 'w' ? GC_WEISS : p == 'g' ? GC_GRAU : p == 'd' ? GC_DGRAU :
                       p == 'b' ? GC_BLAU : p == 'y' ? 0xFFFF00u : p == 'r' ? 0xC00000u : p == 'n' ? 0x008000u : 0xFFFFFFFFu;
            if (f != 0xFFFFFFFFu) g_rect(x + c, y + r, 1, 1, f);
        }
}

static const char* const bild_dreieck[16] = {   /* Zusatz unten rechts: abgesichert */
    "", "", "", "", "", "", "", "",
    "............X   ", "...........XyX  ", "..........XyyyX ", "..........XyXyX ",
    ".........XyyXyyX", ".........XyyyyyX", "........XyyyXyyy", "........XXXXXXXX" };
static const char* const bild_getrennt[16] = {  /* Zusatz unten rechts: offline */
    "", "", "", "", "", "", "", "",
    "........wwwwwwww", "........wrwwwwrw", "........wwrwwrww", "........wwwrrwww",
    "........wwwrrwww", "........wwrwwrww", "........wrwwwwrw", "........wwwwwwww" };
static const char* const bild_terminal[16] = {
    "", "XXXXXXXXXXXXXXXX", "XggggggggggggggX", "XXXXXXXXXXXXXXXX", "XXXXXXXXXXXXXXXX", "XXwXXXXXXXXXXXXX",
    "XXXwXXXXXXXXXXXX", "XXXXwXXXXXXXXXXX", "XXXwXXXXXXXXXXXX", "XXwXXXXXXXXXXXXX", "XXXXXXwwwwwXXXXX",
    "XXXXXXXXXXXXXXXX", "XXXXXXXXXXXXXXXX", "XXXXXXXXXXXXXXXX", "XXXXXXXXXXXXXXXX", "" };
static const char* const bild_rechner[16] = {   /* anderes System */
    "", ".XXXXXXXXXXXXXX.", ".XggggggggggggX.", ".XgXXXXXXXXXXgX.", ".XgXnnnnnnnnXgX.", ".XgXnnnnnnnnXgX.",
    ".XgXnnnnnnnnXgX.", ".XgXnnnnnnnnXgX.", ".XgXXXXXXXXXXgX.", ".XggggggggggggX.", ".XXXXXXXXXXXXXX.",
    "......XggX......", "....XXXXXXXX....", "....XggggggX....", "....XXXXXXXX....", "" };
static const char* const bild_liste[16] = {     /* Erweiterter Start */
    "", "XXXXXXXXXXXXXXXX", "XwwwwwwwwwwwwwwX", "XwbbwXXXXXXXXwwX", "XwbbwwwwwwwwwwwX", "XwwwwwwwwwwwwwwX",
    "XwbbwXXXXXXXXwwX", "XwbbwwwwwwwwwwwX", "XwwwwwwwwwwwwwwX", "XwbbwXXXXXXXXwwX", "XwbbwwwwwwwwwwwX",
    "XwwwwwwwwwwwwwwX", "XXXXXXXXXXXXXXXX", "", "", "" };
static const char* const bild_zurueck[16] = {   /* Wiederherstellung: Pfeil im Kreis */
    "", ".....bbbbbb.....", "...bbbbbbbbbb...", "..bbb......bbb..", ".bbb........bbb.", "bbbbbbb......bb.",
    ".bbbbb.......bb.", "..bbb........bb.", "...b.........bb.", ".............bb.", ".bb.........bbb.",
    "..bbb......bbb..", "...bbbbbbbbbb...", ".....bbbbbb.....", "", "" };

static const char* const bild_frage[16] = {     /* Unbekanntes System */
    "....XXXXXXX.....", "...XyyyyyyyX....", "..XyyyyyyyyyX...", "..XyyyXXXyyyX...",
    "..XyyyX.XyyyX...", "...XXX..XyyyX...", ".......XyyyX....", "......XyyyX.....",
    ".....XyyyX......", ".....XyyyX......", ".....XXXXX......", "................",
    ".....XXXXX......", ".....XyyyX......", ".....XyyyX......", ".....XXXXX......" };

static int gm_gleich(const CHAR16* t, const char* w) {
    while (*w && *t == (CHAR16)*w) { t++; w++; }
    return !*w && !*t;
}

static int gm_enthaelt(const CHAR16* t, const char* w) {
    for (; *t; t++) {
        int i = 0;
        while (w[i] && t[i] && ((t[i] | 32) == (CHAR16)(w[i] | 32))) i++;
        if (!w[i]) return 1;
    }
    return 0;
}

static void gm_symbol(int x, int y, const struct bootmgr_eintrag* e) {
    switch (e->typ) {
    case EINTRAG_WIN95OS_NORMAL: g_start_zeichen(x, y); break;
    case EINTRAG_WIN95OS_ABGESICHERT: g_start_zeichen(x, y); g_bild(x, y, bild_dreieck); break;
    case EINTRAG_WIN95OS_OFFLINE: g_start_zeichen(x, y); g_bild(x, y, bild_getrennt); break;
    case EINTRAG_ERWEITERT: g_bild(x, y, bild_liste); break;
    case EINTRAG_RETTUNG: g_bild(x, y, bild_zurueck); break;
    default:
        /* nach der urspruenglichen Bezeichnung, damit Umbenennen das Bild nicht aendert */
        if (gm_enthaelt(e->original, "linux") || gm_enthaelt(e->original, "grub") || gm_enthaelt(e->original, "ubuntu") ||
            gm_enthaelt(e->original, "debian") || gm_enthaelt(e->original, "fedora")) g_bild(x, y, bild_terminal);
        else if (gm_gleich(e->original, "Unbekanntes System")) g_bild(x, y, bild_frage);
        else g_bild(x, y, bild_rechner);
    }
}

static int gm_zeit_gesamt = 0;   /* Countdown beim Oeffnen: Laenge des vollen Balkens */

static void gm_zeichnen(const struct gm_geo* g, UINTN auswahl, int timeout_rest) {
    g_fenster(g->wx, g->wy, g->ww, g->wh, T(L"Win95OS Bootmanager"));
    g_text(g->wx + 14, g->wy + 24 + 10, T(L"Betriebssystem waehlen:"), GC_SCHWARZ);

    g_rect(g->lx, g->ly, g->lw, g->lh, GC_WEISS);
    g_bevel(g->lx, g->ly, g->lw, g->lh, 0);
    int zeile = 0;
    for (UINTN i = 0; i < eintraege_anzahl; i++) {
        if (eintraege[i].versteckt) continue;
        int y = g->ly + 2 + zeile * GM_LISTE_Z;
        int gew = (i == auswahl);
        if (gew) g_rect(g->lx + 28, y, g->lw - 30, GM_LISTE_Z, GC_BLAU);
        gm_symbol(g->lx + 8, y + 3, &eintraege[i]);
        CHAR16 t[120];
        SPrint(t, sizeof(t), L"%s%s", bm_t(eintraege[i].beschriftung), (i == bootmgr_standard_index) ? T(L"   (Standard)") : L"");
        g_text(g->lx + 32, y + 3, t, gew ? GC_WEISS : GC_SCHWARZ);
        zeile++;
    }

    {   /* Infozeile zum markierten Eintrag */
        CHAR16 z[160];
        gm_info_text(auswahl, z, sizeof(z));
        int max = g->lw / FONT_WIDTH;
        if (max < 159) z[max] = 0;
        g_rect(g->lx, g->iy, g->lw, GM_INFO_H, GC_GRAU);
        g_text(g->lx + 2, g->iy + 2, z, GC_SCHWARZ);
    }
    if (g->by) {   /* Countdown: Bloecke, die je Sekunde weniger werden */
        g_rect(g->lx, g->by, g->lw, GM_BALKEN_H, GC_GRAU);
        if (timeout_rest > 0 && gm_zeit_gesamt > 0) {
            g_bevel(g->lx, g->by + 1, g->lw, 16, 0);
            int voll = (g->lw - 6) / 10;
            int bloecke = (voll * timeout_rest + gm_zeit_gesamt - 1) / gm_zeit_gesamt;
            for (int b = 0; b < bloecke && b < voll; b++) g_rect(g->lx + 3 + b * 10, g->by + 4, 8, 10, GC_BLAU);
        }
    }

    for (int i = 0; i < GA_ANZ; i++) {
        int x, y; gm_knopf_rect(g, i, &x, &y);
        CHAR16 t[40];
        if (i == GA_ZEIT) {
            if (bootmgr_timeout_sekunden == 255) SPrint(t, sizeof(t), T(L"Zeit: aus (Z)"));
            else SPrint(t, sizeof(t), T(L"Zeit: %d s (Z)"), (int)bootmgr_timeout_sekunden);
        } else if (i == GA_MODUS) {
            SPrint(t, sizeof(t), T(L"Standard: %s (D)"), gui_standard ? L"GUI" : L"Text");
        } else if (i == GA_SPRACHE) {
            SPrint(t, sizeof(t), L"%s", bm_sprache_de ? L"Sprache: DE (L)" : L"Language: EN (L)");
        } else SPrint(t, sizeof(t), L"%s", bm_t(ga_beschriftung[i]));
        g_rect(x, y, GM_KNOPF_B, GM_KNOPF_H, GC_GRAU);
        g_bevel(x, y, GM_KNOPF_B, GM_KNOPF_H, 1);
        int tx = x + (GM_KNOPF_B - g_textbreite(t)) / 2;
        g_text(tx, y + 5, t, GC_SCHWARZ);
    }

    g_rect(g->lx, g->sy, g->lw, 24, GC_GRAU);
    g_bevel(g->lx, g->sy, g->lw, 24, 0);
    CHAR16 s[160];
    if (timeout_rest >= 0)
        SPrint(s, sizeof(s), T(L"Automatischer Start in %d s - Taste oder Mausklick bricht ab."), timeout_rest);
    else if (bootmgr_status[0])
        SPrint(s, sizeof(s), L"%s", bootmgr_status);
    else
        SPrint(s, sizeof(s), T(L"Pfeile/Klick: waehlen, Enter/zweiter Klick: starten. T = Textmodus."));
    s[(g->lw - 12) / FONT_WIDTH] = 0;
    g_text(g->lx + 6, g->sy + 4, s, GC_SCHWARZ);
}

/* Die Hauptschleife der GUI. Rueckgabe 1 = *auswahl starten, 0 = zurueck in den Textmodus. */
static int gui_menue_lauf(UINTN* auswahl, EFI_EVENT timer, int* timeout_rest) {
    if (!gui_start()) return 0;
    struct gm_geo g;
    int neu_zeichnen = 1;
    gui_bewegt = 0;
    gui_ruhe = 0;
    if (*timeout_rest > gm_zeit_gesamt) gm_zeit_gesamt = *timeout_rest;

    int zeichnen = 1;
    for (;;) {
        gm_geo_berechnen(&g);
        if (!zeichnen) { /* nur der Zeiger hat sich bewegt: nichts neu zeichnen */ }
        else if (neu_zeichnen) {
            g_desktop();
            gui_taskleiste_neu();
            gm_zeichnen(&g, *auswahl, *timeout_rest);
            g_alles_zeigen();
            neu_zeichnen = 0;
        } else {
            gm_zeichnen(&g, *auswahl, *timeout_rest);
            g_zeigen(g.wx, g.wy, g.ww, g.wh);
        }

        EFI_INPUT_KEY k; int klick, rechts, rad;
        int was = gui_warte(&k, timer, &klick, &rechts, &rad);
        int aktion = -1;
        zeichnen = 1;

        if (was == 1) {                                    /* Timer-Tick: Countdown und Uhr */
            if (*timeout_rest > 0) {
                (*timeout_rest)--;
                if (*timeout_rest == 0) { gui_beenden(); return 1; }
            }
            gui_taskleiste_neu();
            if (*timeout_rest >= 0) { gm_zeichnen(&g, *auswahl, *timeout_rest); g_zeigen(g.wx, g.wy, g.ww, g.wh); }
            continue;
        }

        if (was == 0) {
            if (*timeout_rest >= 0) { uefi_call_wrapper(BS->SetTimer, 3, timer, TimerCancel, 0); *timeout_rest = -1; }
            if (k.ScanCode == SCAN_UP) *auswahl = sichtbar_weiter(*auswahl, -1);
            else if (k.ScanCode == SCAN_DOWN) *auswahl = sichtbar_weiter(*auswahl, 1);
            else if (k.ScanCode == 0x12) aktion = GA_ERW;                  /* F8 */
            else if (k.UnicodeChar == CHAR_CARRIAGE_RETURN) aktion = GA_START;
            else {
                CHAR16 c = k.UnicodeChar;
                if (c >= L'a' && c <= L'z') c = (CHAR16)(c - 32);
                switch (c) {
                case L'E': aktion = GA_ERW; break;
                case L'R': aktion = GA_RETT; break;
                case L'C': aktion = GA_SHELL; break;
                case L'S': aktion = GA_STANDARD; break;
                case L'Z': aktion = GA_ZEIT; break;
                case L'V': aktion = GA_VERWALTEN; break;
                case L'I': aktion = GA_INFO; break;
                case L'M': aktion = GA_SPEICHER; break;
                case L'D': aktion = GA_MODUS; break;
                case L'L': aktion = GA_SPRACHE; break;
                case L'T': aktion = GA_TEXT; break;
                default: break;
                }
            }
        } else {                                           /* Zeiger */
            if (!klick && !rechts && !rad && !(*timeout_rest >= 0 && gui_bewegt > 6)) { zeichnen = 0; continue; }
            if (*timeout_rest >= 0 && (klick || rechts || rad || gui_bewegt > 6)) {
                uefi_call_wrapper(BS->SetTimer, 3, timer, TimerCancel, 0);
                *timeout_rest = -1;
            }
            if (rad > 0) *auswahl = sichtbar_weiter(*auswahl, 1);
            else if (rad < 0) *auswahl = sichtbar_weiter(*auswahl, -1);
            if (klick) {
                /* Liste? */
                if (gui_zx >= g.lx && gui_zx < g.lx + g.lw && gui_zy >= g.ly + 2 && gui_zy < g.ly + 2 + g.sichtbar * GM_LISTE_Z) {
                    int z = (gui_zy - g.ly - 2) / GM_LISTE_Z, n = 0;
                    for (UINTN i = 0; i < eintraege_anzahl; i++) {
                        if (eintraege[i].versteckt) continue;
                        if (n == z) {
                            if (*auswahl == i) aktion = GA_START;      /* zweiter Klick startet */
                            else *auswahl = i;
                            break;
                        }
                        n++;
                    }
                }
                for (int i = 0; i < GA_ANZ; i++) {
                    int x, y; gm_knopf_rect(&g, i, &x, &y);
                    if (gui_zx >= x && gui_zx < x + GM_KNOPF_B && gui_zy >= y && gui_zy < y + GM_KNOPF_H) { aktion = i; break; }
                }
            }
        }
        if (aktion < 0) continue;

        bootmgr_status[0] = 0;
        switch (aktion) {
        case GA_START:
            if (eintraege[*auswahl].typ == EINTRAG_ERWEITERT) aktion = GA_ERW;
            else if (eintraege[*auswahl].typ == EINTRAG_RETTUNG) aktion = GA_RETT;
            else { gui_beenden(); return 1; }
            /* faellt in die Konsolenaktionen */
            /* fallthrough */
        case GA_ERW: case GA_RETT: case GA_SHELL: case GA_VERWALTEN: case GA_INFO: case GA_SPEICHER: {
            const CHAR16* titel = aktion == GA_ERW ? T(L"Erweiterter Start") : aktion == GA_RETT ? T(L"Wiederherstellung") : aktion == GA_SHELL ? T(L"Eingabeaufforderung") : aktion == GA_VERWALTEN ? T(L"Eintraege verwalten") :
                                  aktion == GA_INFO ? T(L"Systeminformationen") : T(L"Speichertest");
            int menue = (aktion == GA_ERW || aktion == GA_RETT || aktion == GA_VERWALTEN);
            gui_konsole_start(titel, menue);
            int boot = 0;
            if (!gk_offen) {                                   /* kein Speicher fuer das Fenster */
                SPrint(bootmgr_status, sizeof(bootmgr_status), T(L"Konsolenfenster nicht moeglich (Speicher) - bitte Textmodus (T) nutzen."));
            } else {
                if (aktion == GA_ERW) boot = erweiterter_start_menue();
                else if (aktion == GA_RETT) boot = rettungsmenue();
                else if (aktion == GA_SHELL) bootmgr_shell();
                else if (aktion == GA_VERWALTEN) { eintraege_verwalten(); if (eintraege[*auswahl].versteckt) *auswahl = sichtbar_weiter(*auswahl, 1); }
                else if (aktion == GA_INFO) systeminfo();
                else speichertest();
                gui_konsole_ende();
                gm_info_neu();            /* Sicherungen/Kernel koennen sich geaendert haben */
            }
            gui_ruhe = 0;
            if (boot) { *auswahl = normal_index(); gui_beenden(); return 1; }
            neu_zeichnen = 1;
            break; }
        case GA_STANDARD:
            if (!ist_untermenue(*auswahl))
                bootmgr_cfg_schreiben(bootmgr_timeout_sekunden, (CHAR8)*auswahl);
            break;
        case GA_ZEIT:
            bootmgr_cfg_schreiben(timeout_weiter(bootmgr_timeout_sekunden), (CHAR8)bootmgr_standard_index);
            break;
        case GA_SPRACHE:
            bm_sprache_umschalten();
            break;
        case GA_MODUS:
            gui_standard_schreiben(!gui_standard);
            gui_taskleiste_neu();
            break;
        case GA_TEXT:
            gui_beenden();
            if (was == 0) gui_t_verwerfen();                /* per Taste gewaehlt: gehaltenes T nicht ins Textmenue durchlassen */
            return 0;
        }
    }
}
