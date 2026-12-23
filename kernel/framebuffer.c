/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "framebuffer.h"
#include "string.h"
#include "heap.h"
#include "par.h"
#include "monitore.h"

/*
 * Doppelpufferung gegen Flimmern
 *
 * VORHER: jede einzelne Zeichenfunktion (fb_fill_rect, fb_draw_hline,
 * ...) schrieb SOFORT in den echten, sichtbaren GOP-Framebuffer. Bei
 * einem vollstaendigen Neuaufbau (wm_update() zeichnet Hintergrund,
 * dann jedes Fenster einzeln, dann jedes Widget einzeln, ...) sah man
 * dadurch jeden einzelnen Zwischenschritt auf dem Bildschirm — genau
 * das Flimmern.
 *
 * JETZT: alle Zeichenfunktionen schreiben in fb_back, einen
 * gleich grossen Speicherpuffer im RAM. Der eigentliche Bildschirm
 * (fb_base) wird nur noch an EINER Stelle angefasst: fb_present()
 * kopiert den kompletten fertigen Puffer in einem Rutsch dorthin —
 * aufgerufen erst, wenn ein komplettes Bild fertig ist (siehe
 * kernel.c, Hauptschleife), nicht nach jeder einzelnen Zeichenfunktion.
 *
 * fb_get_pixel()/fb_put_pixel_raw() (Mauszeiger-Sicherung) arbeiten
 * bewusst ebenfalls auf fb_back — sie sollen den zuletzt GEZEICHNETEN
 * (noch nicht zwingend angezeigten) Zustand lesen/schreiben, nicht
 * den alten, schon ueberholten Bildschirminhalt.
 *
 * Fallback, falls die Pufferallozierung fehlschlaegt (grosse
 * Einzelallokation, siehe paint.c fuer dieselbe Lehre): fb_back
 * bleibt dann 0, alle Funktionen zeichnen in diesem Fall direkt in
 * fb_base wie frueher — flimmert wieder, stuerzt aber nicht ab.
 */

static uint32_t* fb_base;   /* echter, sichtbarer Bildschirmspeicher */
static uint32_t* fb_back;   /* Zeichenpuffer im RAM — 0, falls Allozierung fehlschlug */
static uint32_t  fb_width;
static uint32_t  fb_height;
static uint32_t  fb_pitch;  /* In Bytes -- Zeilenabstand des ZEICHENPUFFERS (fb_back); bei 100 % gleich dem des Bildschirms */

/* UI-Skalierung (100-400 %): Gezeichnet wird in einer "logischen" Aufloesung (fb_width x fb_height = physisch / Skalierung),
 * beim Praesentieren wird jedes logische Pixel auf mehrere physische vergroessert (Nachbarwert, ohne Glaettung). Alle Fenster,
 * Programme und der Mauszeiger arbeiten unveraendert in logischen Koordinaten. Bei 100 % ist logisch == physisch und der
 * Weg ist genau der alte. */
static uint32_t  fb_pw, fb_ph;      /* physische Groesse des Bildschirms */
static uint32_t  fb_ppitch;         /* physischer Zeilenabstand in Bytes */
static uint32_t  fb_pct = 100;      /* aktuelle Skalierung in Prozent */
static uint32_t  fb_rot = 0;        /* Drehung im Uhrzeigersinn: 0, 1 = 90 Grad, 2 = 180, 3 = 270 */
static int       fb_direkt = 1;     /* 1 = 100 % und keine Drehung: Zeichenpuffer und Bildschirm sind gleich aufgebaut (alter Weg) */
static uint16_t* fb_sx = 0;         /* physische Spalte -> logische Spalte (nur bei fb_pct != 100) */
static uint16_t* fb_sy = 0;         /* physische Zeile  -> logische Zeile */
/* Zeilenpuffer fuer das Hochskalieren: einer fuer den seriellen Weg, je einer pro Kern fuer das parallele Praesentieren */
struct zpuf { uint32_t* p; uint32_t ly, a, b; };
#define FB_PAR_PUF 8
static struct zpuf fb_zp = { 0, 0xFFFFFFFFu, 0, 0 };
static struct zpuf fb_zp_par[FB_PAR_PUF];
static volatile int fb_zp_par_belegt[FB_PAR_PUF];
#define fb_zeilenpuf fb_zp.p
#define fb_zp_ly fb_zp.ly

/* Schattenbild: was zuletzt TATSAECHLICH an den Bildschirm geschickt
 * wurde (siehe fb_present()). VRAM selbst wird nie gelesen -- Lesen
 * von dort ist auf echter Hardware noch langsamer als Schreiben (der
 * memcpy-Versuch aus fb_base fror den Boot >1 Minute ein, siehe
 * fb_back_aktivieren()). fb_zeile_gueltig[y]==0: diese Zeile wurde
 * noch nie geschickt, ihr Bildschirminhalt ist unbekannt -> immer
 * komplett kopieren. 0, falls die Allozierung fehlschlug (dann Rueck-
 * fall auf "alles kopieren", nur eben ohne Diff). */
static uint32_t* fb_gezeigt = 0;
static uint8_t*  fb_zeile_gueltig = 0;

/* Mehrere Bildschirme (Dez 2026): fb_multi = 1, wenn der Zeichenpuffer ueber MEHRERE Framebuffer verteilt angezeigt wird. Dann ist
 * fb_width x fb_height der ganze erweiterte Desktop (Zeilenabstand fb_pitch = Breite * 4, Skalierung 100 %, keine Drehung) und
 * jeder Bildschirm hat sein eigenes Schattenbild. fb_get_width()/fb_get_height() liefern weiterhin die Groesse des HAUPTBILDSCHIRMS
 * (Taskleiste, Symbole, Vollbild verhalten sich damit wie bisher); der ganze Desktop steht in fb_desk_width()/fb_desk_height(). */
static int fb_multi = 0;
static struct { uint32_t* base; uint32_t* gezeigt; uint8_t* gueltig; } fb_mon[MAX_MONITORS];

/*
 * Farbformat des Framebuffers
 *
 * Alle COLOR_*-Konstanten sind als 0x00RRGGBB geschrieben — so, wie
 * man Farben liest. UEFI GOP legt die Bytes aber meist als BGRA ab:
 * niedrigstes Byte = Blau. Ohne Umsortierung wird aus Teal (R0 G128
 * B128) ein Olivgruen (R128 G128 B0) — genau der Fehler, den wir
 * hatten.
 *
 * fb_color() dreht deshalb R und B. Ueber fb_set_swap_rb() laesst
 * sich das zur Laufzeit umschalten, falls eine Hardware doch RGB
 * erwartet.
 */
/*
 * WICHTIG — hier lag ein Denkfehler in Phase 5.9b:
 *
 * UEFI GOP meldet meist BGR, also Byte0=Blau, Byte1=Gruen,
 * Byte2=Rot. Auf einem Little-Endian-System ergibt genau diese
 * Byte-Folge, als uint32 gelesen, den Wert 0x00RRGGBB.
 *
 * Bei BGR-Hardware sind die COLOR_*-Konstanten also DIREKT
 * richtig — es braucht gar keine Umsortierung. Nur bei echter
 * RGB-Hardware (Byte0=Rot) muessen R und B getauscht werden.
 *
 * Der Bootloader liest das Format aus GOP aus und meldet es.
 */
static int fb_swap_rb = 0;   /* 0 = BGR (Normalfall) */

void fb_set_swap_rb(int enabled) { fb_swap_rb = enabled; }
int  fb_get_swap_rb(void)        { return fb_swap_rb; }

/* 0x00RRGGBB -> Byte-Reihenfolge des Framebuffers */
static inline uint32_t fb_color(uint32_t rgb) {
    if (!fb_swap_rb) return rgb;
    return ((rgb & 0x00FF0000) >> 16)   /* R nach unten */
         |  (rgb & 0x0000FF00)          /* G bleibt */
         | ((rgb & 0x000000FF) << 16)   /* B nach oben */
         |  (rgb & 0xFF000000);         /* Alpha unveraendert */
}

/* An WELCHEN Puffer geht gerade gezeichnet wird — fb_back, falls
 * vorhanden, sonst der Notfall-Rueckfall auf den echten Bildschirm.
 * Eine einzige Stelle fuer diese Entscheidung, statt sie in jeder
 * einzelnen Zeichenfunktion zu wiederholen. */
static inline uint32_t* fb_ziel(void) {
    return fb_back ? fb_back : fb_base;
}

void fb_init(struct framebuffer_info* fb_info) {
    fb_base   = (uint32_t*)(uintptr_t)fb_info->base_addr;
    fb_width  = fb_info->width;
    fb_height = fb_info->height;
    fb_pitch  = fb_info->pitch;
    fb_pw = fb_width; fb_ph = fb_height; fb_ppitch = fb_pitch;

    /* fb_back wird HIER bewusst NICHT allokiert -- siehe
     * fb_back_aktivieren() weiter unten fuer den Grund (ECHTER
     * FEHLER, der bis jetzt jede Doppelpufferung wirkungslos machte). */
}

/* ECHTER FEHLER, gefunden ueber einen vom Nutzer gemeldeten Flimmer-
 * Effekt bei JEDEM Redraw (reproduzierte identisch in QEMU UND auf
 * echter Hardware -- das schloss von Anfang an eine reine VRAM-
 * Cache-/Timing-Ursache aus, siehe Chat-Verlauf): fb_init() lief in
 * kmain() als Boot-Schritt 1, WEIT VOR heap_init() (Boot-Schritt 7).
 * Der darin enthaltene kmalloc()-Aufruf fuer fb_back traf also immer
 * auf einen noch gar nicht existierenden Heap (heap_start ist bis zum
 * heap_init()-Aufruf ein Nullzeiger) und gab garantiert 0 zurueck --
 * fb_back blieb dadurch fuer die GESAMTE Sitzung NULL, die
 * Doppelpufferung war nie aktiv, jede Zeichenoperation ging ueber
 * fb_ziel()'s Rueckfall direkt auf den sichtbaren Bildschirm. Eine
 * FRUEHERE Vermutung (siehe Kommentar bei heap_init() in kernel.c,
 * "Display-Flimmern beheben") hatte das faelschlich auf einen zu
 * kleinen Heap zurueckgefuehrt und den Heap von 4 auf 16 MB
 * vergroessert -- das konnte nichts bewirken, weil zum fraglichen
 * Zeitpunkt UEBERHAUPT KEIN Heap existierte, unabhaengig von seiner
 * spaeteren Groesse.
 *
 * Fix: fb_back wird jetzt erst HIER allokiert, aufgerufen aus
 * kmain() direkt NACH heap_init() (siehe kernel.c).
 *
 * ZWEITER FEHLER, gefunden ueber einen vom User auf echter Hardware
 * fotografierten Bildschirm (starkes "TV-Rauschen" ueber fast den
 * gesamten Bildschirm, nur die letzten paar Boot-Log-Zeilen lesbar,
 * manche davon sogar scheinbar doppelt -- siehe Chat-Verlauf 27.09.):
 * kmalloc() liefert NICHT genullten, sondern beliebigen Alt-Heap-
 * Inhalt zurueck. fb_back startete also mit Zufallsmuell. Bis zu
 * diesem Zeitpunkt stand der komplette bisherige Bootverlauf schon
 * KORREKT auf dem sichtbaren Bildschirm (fb_base), direkt gezeichnet
 * -- aber der allererste fb_present()-Aufruf danach (siehe
 * console_print() in console.c) kopiert den KOMPLETTEN fb_back
 * ungefragt ueber fb_base drueber und loescht damit den bisherigen,
 * korrekten Bootverlauf durch den Muell, ausser an den paar Stellen,
 * an denen seither schon wieder neu hineingezeichnet wurde. In QEMU
 * unauffaellig, weil dort meist genug Heap-Vorbelegung zufaellig
 * "leer" (0) war -- auf echter Hardware mit echtem Alt-RAM-Inhalt
 * eben nicht.
 *
 * BEIDE naheliegenden Loesungsversuche fuer den ZWEITEN Fehler oben
 * (memcpy von fb_base bzw. memset auf 0) mussten am 27.09. zunaechst
 * wieder verworfen werden: memcpy von fb_base (MMIO/VRAM) fror den
 * Bootvorgang minutenlang ein, memset fuehrte reproduzierbar zu einem
 * SOFORTIGEN System-Reset. Ursache des Resets, per Diagnose-Prints
 * eingegrenzt (inzwischen wieder entfernt): der vom Bootloader
 * gebaute Seitentabellenbaum (boot/bootx64.c, alloc_page_table(),
 * UEFI-Typ EfiLoaderData) landete zufaellig GENAU in dem
 * Speicherbereich, den kernel.c blind als "Kernel-Ende + 2 MB" fuer
 * den 16-MB-Heap auswies -- CR3 zeigte in mehreren Testlaeufen auf
 * Adressen mitten in diesem Bereich. Der Heap wurde bis dahin nie
 * grossflaechig BESCHRIEBEN (kmalloc() legt nur kleine Header an),
 * das 3-MB-memset() war der erste Zugriff, der die noch aktiven
 * Seitentabellen selbst ueberschrieben hat -- Adressuebersetzung
 * bricht sofort zusammen, Reset statt sauberem Absturz.
 *
 * ECHTER Fix (kernel.c, siehe dortigen Kommentar bei der Heap-
 * Reservierung): der Heap wird jetzt per pmm_alloc_pages() aus der
 * PMM reserviert statt blind berechnet. Die PMM schliesst
 * EfiLoaderData (== die Seitentabellen) von vornherein von "frei"
 * aus -- ein Ueberlappen ist dadurch grundsaetzlich ausgeschlossen.
 * pmm_alloc_pages() nullt den zurueckgegebenen Speicher ausserdem
 * bereits selbst, weshalb der explizite memset() hier unten inzwischen
 * genaugenommen ueberfluessig waere (der komplette Heap ist beim
 * ersten kmalloc() schon genullt) -- er bleibt trotzdem stehen, als
 * explizite, vom lokalen Aufrufer aus lesbare Garantie, die nicht von
 * einem Implementierungsdetail der Heap-Reservierung abhaengt (z.B.
 * falls fb_back irgendwann NICHT mehr der allererste kmalloc()-Aufruf
 * ist und ein zuvor freigegebener, nicht mehr garantiert genullter
 * Block wiederverwendet wird). */
static int fb_multi_aufbauen(void);
void fb_back_aktivieren(void) {
    if (monitore_zahl() > 1 && fb_multi_aufbauen()) return;   /* erweiterter Desktop ueber mehrere Bildschirme */
    /* Puffergroesse richtet sich nach pitch (kann breiter sein als
     * width*4, falls die Hardware Zeilen auffuellt) mal height —
     * exakt so gross wie der echte Framebuffer. */
    fb_back = (uint32_t*)kmalloc((size_t)fb_pitch * fb_height);
    /* Kein Fehlschlag-Alarm noetig: fb_ziel() faengt fb_back==0 an
     * jeder Zeichenstelle sauber ab (siehe Dateikopf-Kommentar) --
     * sollte der 16-MB-Heap doch mal knapp werden, faellt das System
     * auf "kein Doppelpuffer" zurueck statt abzustuerzen, nur eben
     * wieder mit dem Flimmer-Symptom von oben. */
    if (fb_back) {
        memset(fb_back, 0, (size_t)fb_pitch * fb_height);
        fb_gezeigt = (uint32_t*)kmalloc((size_t)fb_pitch * fb_height);
        fb_zeile_gueltig = (uint8_t*)kmalloc(fb_height);
        if (fb_gezeigt && fb_zeile_gueltig) {
            memset(fb_zeile_gueltig, 0, fb_height);
        } else {
            fb_gezeigt = 0;        /* kein Diff moeglich -> volles Kopieren wie frueher */
            fb_zeile_gueltig = 0;
        }
    }
}

uint32_t fb_get_width(void)  { return fb_multi ? monitor_hole(0)->breite : fb_width; }
uint32_t fb_get_height(void) { return fb_multi ? monitor_hole(0)->hoehe  : fb_height; }
uint32_t fb_desk_width(void)  { return fb_width; }    /* ganzer erweiterter Desktop (bei einem Bildschirm == fb_get_width) */
uint32_t fb_desk_height(void) { return fb_height; }
int      fb_mehrere_bildschirme(void) { return fb_multi; }

/* Rohes Pixel lesen — so wie es zuletzt GEZEICHNET wurde (fb_back,
 * falls vorhanden), ohne Farbumsortierung. Zum Sichern und
 * Wiederherstellen gedacht (Mauszeiger), deshalb muss der Wert
 * unveraendert bleiben. */
/* Zeichenpuffer fuer die Bildschirmfreigabe (vncserver.c): nur lesen. Zeilenabstand in Bytes ueber *pitch. */
const uint32_t* fb_zeichenpuffer(uint32_t* pitch) {
    if (pitch) *pitch = fb_pitch;
    return fb_ziel();
}

static inline int fb_hart_aussen(uint32_t x, uint32_t y);
uint32_t fb_get_pixel(uint32_t x, uint32_t y) {
    if (x >= fb_width || y >= fb_height) return 0;
    if (fb_hart_aussen(x, y)) return 0;
    uint32_t* row = (uint32_t*)((uint8_t*)fb_ziel() + y * fb_pitch);
    return row[x];
}

/* Rohes Pixel schreiben — Gegenstueck zu fb_get_pixel, ebenfalls
 * ohne Farbumsortierung. */
void fb_put_pixel_raw(uint32_t x, uint32_t y, uint32_t raw) {
    if (x >= fb_width || y >= fb_height) return;
    if (fb_hart_aussen(x, y)) return;
    uint32_t* row = (uint32_t*)((uint8_t*)fb_ziel() + y * fb_pitch);
    row[x] = raw;
}
uint64_t fb_get_base(void)   { return (uint64_t)(uintptr_t)fb_base; }
uint32_t fb_get_pitch(void)  { return fb_ppitch; }   /* physischer Bildschirm (fb_wc.c) */
uint32_t fb_get_phys_width(void)  { return fb_pw; }
uint32_t fb_get_phys_height(void) { return fb_ph; }
uint32_t fb_skalierung_lesen(void) { return fb_pct; }
uint32_t fb_drehung_lesen(void) { return fb_rot; }

/* Groesste sinnvolle Skalierung: die logische Aufloesung soll mindestens 640x480 bleiben (kleiner passen die Fenster der
 * Programme nicht mehr auf den Bildschirm), hoechstens 400 %. Bei 90/270 Grad sind Breite und Hoehe vertauscht. */
static uint32_t fb_max_fuer(uint32_t rot) {
    if (fb_multi) return 100;   /* mit mehreren Bildschirmen: keine Skalierung (siehe MEHRSCHIRM_STATUS.md) */
    uint32_t fw = (rot & 1) ? fb_ph : fb_pw, fh = (rot & 1) ? fb_pw : fb_ph;
    uint32_t m = fw * 100 / 640, mh = fh * 100 / 480;
    if (mh < m) m = mh;
    if (m > 400) m = 400;
    if (m < 100) m = 100;
    return m;
}
uint32_t fb_skalierung_max(void) { return fb_max_fuer(fb_rot); }

/* Skalierung und Drehung umbauen. 0 = ok, -1 = nicht moeglich (Stufe zu gross fuer diesen Bildschirm, kein Doppelpuffer, kein
 * Speicher, oder es wird gerade in einen Fensterpuffer gezeichnet). Danach muessen Fenstermanager, Maus und Konsole die neue
 * logische Groesse uebernehmen (siehe skalierung.c).
 *
 * Gezeichnet wird immer aufrecht in einem "Rahmen" fw x fh (physisch, ggf. 90/270 Grad vertauscht) / Skalierung. Beim Anzeigen
 * wird der Rahmen gedreht und vergroessert auf den Bildschirm gebracht:
 *   Rahmenpunkt (u,v) -> Bildschirm: 0 Grad (u,v); 90 Grad (pw-1-v, u); 180 Grad (pw-1-u, ph-1-v); 270 Grad (v, ph-1-u).
 * fb_sx/fb_sy sind die zugehoerigen Nachschlagetabellen je Bildschirmspalte/-zeile (siehe zeile_praesentieren()). */
static int fb_umgeleitet_pruefen(void);
static int fb_umbauen(uint32_t pct, uint32_t rot) {
    if (fb_multi && (pct != 100 || rot != 0)) return -1;
    if (rot > 3 || pct < 100 || pct > fb_max_fuer(rot)) return -1;
    if (pct == fb_pct && rot == fb_rot) return 0;
    if (!fb_back || !fb_gezeigt || !fb_zeile_gueltig) return -1;
    if (fb_umgeleitet_pruefen()) return -1;

    uint32_t fw = (rot & 1) ? fb_ph : fb_pw, fh = (rot & 1) ? fb_pw : fb_ph;
    uint32_t lw = (fw * 100 + pct - 1) / pct, lh = (fh * 100 + pct - 1) / pct;
    int direkt = (pct == 100 && rot == 0);
    uint32_t lp = direkt ? fb_ppitch : lw * 4;
    if (!direkt) {
        if (!fb_sx) fb_sx = (uint16_t*)kmalloc((size_t)fb_pw * 2);
        if (!fb_sy) fb_sy = (uint16_t*)kmalloc((size_t)fb_ph * 2);
        if (!fb_zeilenpuf) fb_zeilenpuf = (uint32_t*)kmalloc((size_t)fb_pw * 4);
        if (!fb_sx || !fb_sy || !fb_zeilenpuf) return -1;
        for (int i = 0; i < FB_PAR_PUF; i++) if (!fb_zp_par[i].p) fb_zp_par[i].p = (uint32_t*)kmalloc((size_t)fb_pw * 4);   /* fehlt einer: seriell */
    }
    uint32_t* neu = (uint32_t*)kmalloc((size_t)lp * lh);
    if (!neu) return -1;
    memset(neu, 0, (size_t)lp * lh);
    if (!direkt) {
        for (uint32_t x = 0; x < fb_pw; x++) {
            uint32_t k = (rot == 0 || rot == 3) ? x : fb_pw - 1 - x;     /* 0/270: Spalte zaehlt vorwaerts, 90/180: rueckwaerts */
            fb_sx[x] = (uint16_t)(k * 100 / pct);
        }
        for (uint32_t y = 0; y < fb_ph; y++) {
            uint32_t k = (rot == 0 || rot == 1) ? y : fb_ph - 1 - y;     /* 0/90: Zeile vorwaerts, 180/270: rueckwaerts */
            fb_sy[y] = (uint16_t)(k * 100 / pct);
        }
    }
    uint32_t* alt = fb_back;
    fb_clip_aufheben();
    fb_back = neu; fb_width = lw; fb_height = lh; fb_pitch = lp; fb_pct = pct; fb_rot = rot; fb_direkt = direkt;
    fb_zp_ly = 0xFFFFFFFFu;
    for (int i = 0; i < FB_PAR_PUF; i++) fb_zp_par[i].ly = 0xFFFFFFFFu;
    fb_neu_zeichnen_erzwingen();
    kfree(alt);
    return 0;
}

int fb_skalierung_setzen(uint32_t pct) { return fb_umbauen(pct, fb_rot); }

/* Drehung setzen (0..3 = 0/90/180/270 Grad im Uhrzeigersinn). Passt die Skalierung bei Bedarf auf das Maximum der neuen
 * Ausrichtung an (z.B. 1024x768 hochkant erlaubt weniger als quer). */
int fb_drehung_setzen(uint32_t rot) {
    if (rot > 3) return -1;
    uint32_t pct = fb_pct, m = fb_max_fuer(rot);
    if (pct > m) pct = m;
    return fb_umbauen(pct, rot);
}

/* Absolute Beruehrungsposition eines Touchscreens (Bruchteil xv/xr, yv/yr seiner eigenen, panelfesten Achsen) in logische
 * Bildschirmkoordinaten umrechnen -- beruecksichtigt die Drehung. */
void fb_beruehrung_abbilden(int64_t xv, int64_t xr, int64_t yv, int64_t yr, int* lx, int* ly) {
    int64_t un, ud, vn, vd;
    switch (fb_rot) {
    case 1:  un = yv; ud = yr; vn = xr - xv; vd = xr; break;
    case 2:  un = xr - xv; ud = xr; vn = yr - yv; vd = yr; break;
    case 3:  un = yr - yv; ud = yr; vn = xv; vd = xr; break;
    default: un = xv; ud = xr; vn = yv; vd = yr; break;
    }
    *lx = (int)(un * (int64_t)(fb_width - 1) / ud);
    *ly = (int)(vn * (int64_t)(fb_height - 1) / vd);
}

/* Logisches Rechteck -> umschliessendes Rechteck auf dem Bildschirm (fuer Teil-Praesentieren). */
static void fb_log_zu_phys(uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                           uint32_t* px0, uint32_t* py0, uint32_t* px1, uint32_t* py1) {
    uint32_t u0 = x * fb_pct / 100, u1 = ((x + w) * fb_pct + 99) / 100;
    uint32_t v0 = y * fb_pct / 100, v1 = ((y + h) * fb_pct + 99) / 100;
    uint32_t a0, a1, b0, b1;
    switch (fb_rot) {
    case 1:  a0 = fb_pw > v1 ? fb_pw - v1 : 0; a1 = fb_pw > v0 ? fb_pw - v0 : 0; b0 = u0; b1 = u1; break;
    case 2:  a0 = fb_pw > u1 ? fb_pw - u1 : 0; a1 = fb_pw > u0 ? fb_pw - u0 : 0;
             b0 = fb_ph > v1 ? fb_ph - v1 : 0; b1 = fb_ph > v0 ? fb_ph - v0 : 0; break;
    case 3:  a0 = v0; a1 = v1; b0 = fb_ph > u1 ? fb_ph - u1 : 0; b1 = fb_ph > u0 ? fb_ph - u0 : 0; break;
    default: a0 = u0; a1 = u1; b0 = v0; b1 = v1; break;
    }
    if (a1 > fb_pw) a1 = fb_pw;
    if (b1 > fb_ph) b1 = fb_ph;
    *px0 = a0; *px1 = a1; *py0 = b0; *py1 = b1;
}

/* ── Schnittbereich (Clip) fuer teilweises Neuzeichnen ──
 *
 * Der Fenstermanager baut den Desktop bei jeder Aenderung komplett
 * neu auf — bei hohen Aufloesungen (Millionen Pixel) war das der Grund
 * fuer die traege Oberflaeche. Mit gesetztem Schnittbereich schreiben
 * ALLE fb_*-Zeichenfunktionen nur noch innerhalb dieses Rechtecks; der
 * Fenstermanager zeichnet dann zwar dieselben Elemente, aber nur der
 * geaenderte Ausschnitt kostet wirklich Pixelarbeit. Gilt nur fuer das
 * Bildschirmziel (nicht, solange auf einen Fensterpuffer umgeleitet
 * ist). fb_get_pixel/fb_put_pixel_raw (Mauszeiger) sind NICHT begrenzt. */
static int      fb_clip_an = 0;
static uint32_t fb_clip_x0, fb_clip_y0, fb_clip_x1, fb_clip_y1;   /* x1/y1 exklusiv */
/* Harte Grenze (Fensterpuffer, fb_ziel_bereich): gilt zusaetzlich zu jedem Schnittbereich, auch wenn ein
 * Programm beim Zeichnen seinen eigenen setzt oder aufhebt - ausserhalb liegt kein Pufferspeicher. */
static int      fb_hart_an = 0;
static uint32_t fb_hx0, fb_hy0, fb_hx1, fb_hy1;

void fb_clip_setzen(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    uint32_t x1 = x + w, y1 = y + h;
    if (x1 > fb_width)  x1 = fb_width;
    if (y1 > fb_height) y1 = fb_height;
    if (x > x1) x = x1;
    if (y > y1) y = y1;
    fb_clip_x0 = x; fb_clip_y0 = y; fb_clip_x1 = x1; fb_clip_y1 = y1;
    fb_clip_an = 1;
}
void fb_clip_aufheben(void) { fb_clip_an = 0; }

/* 1, wenn das Rechteck den aktuellen Schnittbereich beruehrt (oder gar keiner gesetzt ist). Damit kann der Fenstermanager beim
 * Teil-Neuzeichnen alle Fenster ueberspringen, die ausserhalb liegen -- bei grossen Bildschirmen (4K) der groesste Hebel. */
int fb_clip_trifft(int32_t x, int32_t y, uint32_t w, uint32_t h) {
    int64_t x1 = (int64_t)x + w, y1 = (int64_t)y + h;
    if (fb_hart_an && (x1 <= (int64_t)fb_hx0 || x >= (int64_t)fb_hx1 || y1 <= (int64_t)fb_hy0 || y >= (int64_t)fb_hy1)) return 0;
    if (!fb_clip_an) return 1;
    return !(x1 <= (int64_t)fb_clip_x0 || x >= (int64_t)fb_clip_x1 || y1 <= (int64_t)fb_clip_y0 || y >= (int64_t)fb_clip_y1);
}

/* Schnittbereich verengen (Schnittmenge mit einem schon gesetzten) und mit fb_clip_zurueck() wieder
 * herstellen. Ein Fenster-Inhalt, der gescrollt wird, zeichnet damit nur in seinen Client-Bereich. */
static int      fb_clip_sich_an;
static uint32_t fb_clip_sich_x0, fb_clip_sich_y0, fb_clip_sich_x1, fb_clip_sich_y1;
void fb_clip_schnitt(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    fb_clip_sich_an = fb_clip_an;
    fb_clip_sich_x0 = fb_clip_x0; fb_clip_sich_y0 = fb_clip_y0;
    fb_clip_sich_x1 = fb_clip_x1; fb_clip_sich_y1 = fb_clip_y1;
    uint32_t a0 = x, b0 = y, a1 = x + w, b1 = y + h;
    if (fb_clip_an) {
        if (a0 < fb_clip_x0) a0 = fb_clip_x0;
        if (b0 < fb_clip_y0) b0 = fb_clip_y0;
        if (a1 > fb_clip_x1) a1 = fb_clip_x1;
        if (b1 > fb_clip_y1) b1 = fb_clip_y1;
    }
    if (a1 > fb_width)  a1 = fb_width;
    if (b1 > fb_height) b1 = fb_height;
    if (a0 > a1) a0 = a1;
    if (b0 > b1) b0 = b1;
    fb_clip_x0 = a0; fb_clip_y0 = b0; fb_clip_x1 = a1; fb_clip_y1 = b1;
    fb_clip_an = 1;
}
void fb_clip_zurueck(void) {
    fb_clip_an = fb_clip_sich_an;
    fb_clip_x0 = fb_clip_sich_x0; fb_clip_y0 = fb_clip_sich_y0;
    fb_clip_x1 = fb_clip_sich_x1; fb_clip_y1 = fb_clip_sich_y1;
}

/* Wirksame Grenzen [x0,x1) x [y0,y1) fuer das aktuelle Ziel. */
static inline void fb_grenzen(uint32_t* x0, uint32_t* y0, uint32_t* x1, uint32_t* y1) {
    if (fb_clip_an) { *x0 = fb_clip_x0; *y0 = fb_clip_y0; *x1 = fb_clip_x1; *y1 = fb_clip_y1; }
    else            { *x0 = 0; *y0 = 0; *x1 = fb_width; *y1 = fb_height; }
    if (fb_hart_an) {
        if (*x0 < fb_hx0) *x0 = fb_hx0;
        if (*y0 < fb_hy0) *y0 = fb_hy0;
        if (*x1 > fb_hx1) *x1 = fb_hx1;
        if (*y1 > fb_hy1) *y1 = fb_hy1;
        if (*x1 < *x0) *x1 = *x0;
        if (*y1 < *y0) *y1 = *y0;
    }
}
static inline int fb_hart_aussen(uint32_t x, uint32_t y) {
    return fb_hart_an && (x < fb_hx0 || x >= fb_hx1 || y < fb_hy0 || y >= fb_hy1);
}

void fb_put_pixel(uint32_t x, uint32_t y, uint32_t color) {
    if (x >= fb_width || y >= fb_height) return;
    if (fb_hart_aussen(x, y)) return;
    if (fb_clip_an && (x < fb_clip_x0 || x >= fb_clip_x1 || y < fb_clip_y0 || y >= fb_clip_y1)) return;
    /* pitch ist in Bytes, aber wir indexieren uint32_t */
    uint32_t* row = (uint32_t*)((uint8_t*)fb_ziel() + y * fb_pitch);
    row[x] = fb_color(color);
}

/* n 32-Bit-Pixel auf einmal setzen (rep stosl: schnell auch fuer lange Zeilen). */
static inline void fill32(uint32_t* d, uint32_t v, size_t n) {
    __asm__ volatile("rep stosl" : "+D"(d), "+c"(n) : "a"(v) : "memory");
}

void fb_fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color) {
    if (x >= fb_width || y >= fb_height || w == 0 || h == 0) return;
    uint32_t cx0, cy0, cx1, cy1;
    fb_grenzen(&cx0, &cy0, &cx1, &cy1);
    uint32_t bis_x = (w > fb_width - x) ? fb_width : x + w;
    uint32_t bis_y = (h > fb_height - y) ? fb_height : y + h;
    if (x < cx0) x = cx0;
    if (y < cy0) y = cy0;
    if (bis_x > cx1) bis_x = cx1;
    if (bis_y > cy1) bis_y = cy1;
    if (bis_x <= x || bis_y <= y) return;
    uint32_t* ziel = fb_ziel();
    uint32_t c = fb_color(color);
    size_t n = bis_x - x;
    for (uint32_t row = y; row < bis_y; row++) {
        uint32_t* pixel = (uint32_t*)((uint8_t*)ziel + (size_t)row * fb_pitch);
        fill32(pixel + x, c, n);
    }
}

/* Halbtransparentes Rechteck: rgb ueber den vorhandenen Bildinhalt, alpha 0..255 (255 = deckend). Beachtet das Zeichenfenster. */
void fb_fill_rect_alpha(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t rgb, uint32_t alpha) {
    if (x >= fb_width || y >= fb_height || w == 0 || h == 0) return;
    if (alpha > 255) alpha = 255;
    uint32_t cx0, cy0, cx1, cy1;
    fb_grenzen(&cx0, &cy0, &cx1, &cy1);
    uint32_t bis_x = (w > fb_width - x) ? fb_width : x + w;
    uint32_t bis_y = (h > fb_height - y) ? fb_height : y + h;
    if (x < cx0) x = cx0;
    if (y < cy0) y = cy0;
    if (bis_x > cx1) bis_x = cx1;
    if (bis_y > cy1) bis_y = cy1;
    if (bis_x <= x || bis_y <= y) return;
    uint32_t* ziel = fb_ziel();
    uint32_t c = fb_color(rgb);                       /* gleiche Bytereihenfolge wie das Bild: Kanal fuer Kanal mischen */
    uint32_t c0 = c & 0xFF, c1 = (c >> 8) & 0xFF, c2 = (c >> 16) & 0xFF, ia = 255 - alpha;
    for (uint32_t row = y; row < bis_y; row++) {
        uint32_t* pixel = (uint32_t*)((uint8_t*)ziel + (size_t)row * fb_pitch);
        for (uint32_t col = x; col < bis_x; col++) {
            uint32_t d = pixel[col];
            uint32_t r0 = ((d & 0xFF) * ia + c0 * alpha + 127) / 255;
            uint32_t r1 = (((d >> 8) & 0xFF) * ia + c1 * alpha + 127) / 255;
            uint32_t r2 = (((d >> 16) & 0xFF) * ia + c2 * alpha + 127) / 255;
            pixel[col] = (d & 0xFF000000u) | r0 | (r1 << 8) | (r2 << 16);
        }
    }
}

/* Auswahlrechteck im Stil von Windows 10/11: durchscheinende Akzentfarbe mit 1 Pixel dickem, deckendem Rand. Das Rechteck
 * (x, y, w, h) wird an (cx, cy, cw, ch) abgeschnitten; liegt eine Kante ausserhalb, fehlt sie (wie bei Windows). */
#define AUSWAHL_AKZENT 0x000078D7u
void fb_auswahl_rechteck(int x, int y, int w, int h, int cx, int cy, int cw, int ch) {
    if (w <= 0 || h <= 0 || cw <= 0 || ch <= 0) return;
    int x0 = x < cx ? cx : x, y0 = y < cy ? cy : y;
    int x1 = x + w > cx + cw ? cx + cw : x + w, y1 = y + h > cy + ch ? cy + ch : y + h;
    if (x1 <= x0 || y1 <= y0) return;
    fb_fill_rect_alpha((uint32_t)x0, (uint32_t)y0, (uint32_t)(x1 - x0), (uint32_t)(y1 - y0), AUSWAHL_AKZENT, 64);
    if (y >= cy && y < cy + ch)               fb_fill_rect((uint32_t)x0, (uint32_t)y, (uint32_t)(x1 - x0), 1, AUSWAHL_AKZENT);
    if (y + h - 1 >= cy && y + h - 1 < cy + ch) fb_fill_rect((uint32_t)x0, (uint32_t)(y + h - 1), (uint32_t)(x1 - x0), 1, AUSWAHL_AKZENT);
    if (x >= cx && x < cx + cw)               fb_fill_rect((uint32_t)x, (uint32_t)y0, 1, (uint32_t)(y1 - y0), AUSWAHL_AKZENT);
    if (x + w - 1 >= cx && x + w - 1 < cx + cw) fb_fill_rect((uint32_t)(x + w - 1), (uint32_t)y0, 1, (uint32_t)(y1 - y0), AUSWAHL_AKZENT);
}

void fb_draw_hline(uint32_t x, uint32_t y, uint32_t w, uint32_t color) {
    if (y >= fb_height) return;
    if (x >= fb_width || w == 0) return;
    uint32_t cx0, cy0, cx1, cy1;
    fb_grenzen(&cx0, &cy0, &cx1, &cy1);
    if (y < cy0 || y >= cy1) return;
    uint32_t bis = (w > fb_width - x) ? fb_width : x + w;
    if (x < cx0) x = cx0;
    if (bis > cx1) bis = cx1;
    if (bis <= x) return;
    uint32_t* pixel = (uint32_t*)((uint8_t*)fb_ziel() + (size_t)y * fb_pitch);
    fill32(pixel + x, fb_color(color), bis - x);
}

void fb_draw_vline(uint32_t x, uint32_t y, uint32_t h, uint32_t color) {
    if (x >= fb_width) return;
    uint32_t cx0, cy0, cx1, cy1;
    fb_grenzen(&cx0, &cy0, &cx1, &cy1);
    if (x < cx0 || x >= cx1) return;
    if (y >= fb_height) return;
    uint32_t bis = (h > fb_height - y) ? fb_height : y + h;
    if (y < cy0) y = cy0;
    if (bis > cy1) bis = cy1;
    uint32_t* ziel = fb_ziel();
    uint32_t c = fb_color(color);
    for (uint32_t i = y; i < bis; i++) {
        uint32_t* pixel = (uint32_t*)((uint8_t*)ziel + (size_t)i * fb_pitch);
        pixel[x] = c;
    }
}

void fb_draw_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color) {
    fb_draw_hline(x, y, w, color);
    fb_draw_hline(x, y + h - 1, w, color);
    fb_draw_vline(x, y, h, color);
    fb_draw_vline(x + w - 1, y, h, color);
}

/* ── Zeichenziel umleiten (Fenster-Hintergrundpuffer fuer Programme) ──
 *
 * Programmfenster haben einen eigenen Pixelpuffer: die gfx-Syscalls
 * zeichnen dort hinein (nie direkt auf den Bildschirm), und der
 * Fenstermanager kopiert ihn beim Zusammensetzen des Desktops an die
 * richtige Stelle der Z-Reihenfolge. Dadurch gibt es kein Flimmern (der
 * Desktop wird nie "leer" angezeigt, bevor das Programm neu zeichnet) und
 * ein Programm kann nicht ueber Fenster malen, die vor ihm liegen. Alle
 * fb_*-Zeichenfunktionen funktionieren unveraendert, sie bekommen nur ein
 * anderes Ziel. Aufrufer muessen Interrupts aus und die Kernel-Sperre
 * halten, solange umgeleitet ist. */
static uint32_t* fb_umleit_back;
static uint32_t  fb_umleit_w, fb_umleit_h, fb_umleit_pitch;
static int       fb_umgeleitet = 0;
static int       fb_umleit_clip_an;
static int       fb_umleit_hart_an;

static int fb_umgeleitet_pruefen(void) { return fb_umgeleitet; }

int fb_ziel_umleiten(uint32_t* puffer, uint32_t w, uint32_t h) {
    if (fb_umgeleitet || !puffer) return 0;
    fb_umleit_back = fb_back; fb_umleit_w = fb_width;
    fb_umleit_h = fb_height;  fb_umleit_pitch = fb_pitch;
    fb_back = puffer; fb_width = w; fb_height = h; fb_pitch = w * 4;
    fb_umleit_clip_an = fb_clip_an; fb_clip_an = 0;   /* Fensterpuffer: nie begrenzen */
    fb_umleit_hart_an = fb_hart_an; fb_hart_an = 0;
    fb_umgeleitet = 1;
    return 1;
}

void fb_ziel_zuruecksetzen(void) {
    if (!fb_umgeleitet) return;
    fb_back = fb_umleit_back; fb_width = fb_umleit_w;
    fb_height = fb_umleit_h;  fb_pitch = fb_umleit_pitch;
    fb_clip_an = fb_umleit_clip_an;
    fb_hart_an = fb_umleit_hart_an;
    fb_umgeleitet = 0;
}

/* ── Zeichenziel: Fensterpuffer eines Kernel-Fensters (wm.c, Fenster-Zwischenpuffer) ──
 * Anders als fb_ziel_umleiten() bleiben die Koordinaten BILDSCHIRM-Koordinaten: der Puffer steht fuer das
 * Rechteck (x, y, w, h) des Bildschirms. Alle fb_*-Funktionen schreiben unveraendert, nur eben in den Puffer;
 * die harte Grenze verhindert jeden Zugriff ausserhalb. Gezeichnet wird nur in (rx, ry, rw, rh) (Schnittbereich,
 * vom Zeichnenden weiter verengbar). Nicht verschachtelbar. */
static int       fb_bereich_an = 0;
static uint32_t* fb_bereich_back;
static uint32_t  fb_bereich_pitch;
static int       fb_bereich_clip_an, fb_bereich_sich_an;
static uint32_t  fb_bereich_c[4], fb_bereich_s[4];

int fb_ziel_bereich(uint32_t* puffer, int32_t x, int32_t y, uint32_t w, uint32_t h,
                    int32_t rx, int32_t ry, uint32_t rw, uint32_t rh) {
    if (fb_bereich_an || fb_umgeleitet || !puffer || w == 0 || h == 0 || x < 0 || y < 0) return 0;
    if ((uint32_t)x + w > fb_width || (uint32_t)y + h > fb_height) return 0;
    fb_bereich_back = fb_back; fb_bereich_pitch = fb_pitch;
    fb_bereich_clip_an = fb_clip_an;
    fb_bereich_c[0] = fb_clip_x0; fb_bereich_c[1] = fb_clip_y0; fb_bereich_c[2] = fb_clip_x1; fb_bereich_c[3] = fb_clip_y1;
    fb_bereich_sich_an = fb_clip_sich_an;
    fb_bereich_s[0] = fb_clip_sich_x0; fb_bereich_s[1] = fb_clip_sich_y0; fb_bereich_s[2] = fb_clip_sich_x1; fb_bereich_s[3] = fb_clip_sich_y1;
    fb_pitch = w * 4;
    fb_back = (uint32_t*)((uint8_t*)puffer - (size_t)(uint32_t)y * fb_pitch - (size_t)(uint32_t)x * 4);
    fb_hx0 = (uint32_t)x; fb_hy0 = (uint32_t)y; fb_hx1 = (uint32_t)x + w; fb_hy1 = (uint32_t)y + h;
    fb_hart_an = 1;
    if (rx < 0) { rw = (int32_t)rw + rx > 0 ? (uint32_t)((int32_t)rw + rx) : 0; rx = 0; }
    if (ry < 0) { rh = (int32_t)rh + ry > 0 ? (uint32_t)((int32_t)rh + ry) : 0; ry = 0; }
    fb_clip_setzen((uint32_t)rx, (uint32_t)ry, rw, rh);
    fb_bereich_an = 1;
    return 1;
}

void fb_ziel_bereich_ende(void) {
    if (!fb_bereich_an) return;
    fb_back = fb_bereich_back; fb_pitch = fb_bereich_pitch;
    fb_hart_an = 0;
    fb_clip_an = fb_bereich_clip_an;
    fb_clip_x0 = fb_bereich_c[0]; fb_clip_y0 = fb_bereich_c[1]; fb_clip_x1 = fb_bereich_c[2]; fb_clip_y1 = fb_bereich_c[3];
    fb_clip_sich_an = fb_bereich_sich_an;
    fb_clip_sich_x0 = fb_bereich_s[0]; fb_clip_sich_y0 = fb_bereich_s[1]; fb_clip_sich_x1 = fb_bereich_s[2]; fb_clip_sich_y1 = fb_bereich_s[3];
    fb_bereich_an = 0;
}

/* Rohe Pixel (schon im Framebuffer-Format) an Position (x,y) des
 * aktuellen Zeichenziels kopieren, am Rand abgeschnitten. */
void fb_puffer_kopieren(int32_t x, int32_t y, const uint32_t* src,
                        uint32_t w, uint32_t h) {
    uint32_t* ziel = fb_ziel();
    uint32_t cx0, cy0, cx1, cy1;
    fb_grenzen(&cx0, &cy0, &cx1, &cy1);
    for (uint32_t r = 0; r < h; r++) {
        int32_t zy = y + (int32_t)r;
        if (zy < (int32_t)cy0 || zy >= (int32_t)cy1) continue;
        int32_t von = 0, bis = (int32_t)w;
        if (x < (int32_t)cx0) von = (int32_t)cx0 - x;
        if (x + bis > (int32_t)cx1) bis = (int32_t)cx1 - x;
        if (bis <= von) continue;
        uint32_t* d = (uint32_t*)((uint8_t*)ziel + (uint32_t)zy * fb_pitch);
        const uint32_t* s = src + (size_t)r * w;
        memcpy(d + x + von, s + von, (size_t)(bis - von) * 4);
    }
}

/* Wie fb_puffer_kopieren(), aber die Quelle ist 0x00RRGGBB (Benutzer-
 * programme kennen das Farbformat des Bildschirms nicht) — jedes Pixel
 * geht durch fb_color(). */
void fb_blit_rgb(int32_t x, int32_t y, const uint32_t* src,
                 uint32_t w, uint32_t h) {
    uint32_t* ziel = fb_ziel();
    uint32_t cx0, cy0, cx1, cy1;
    fb_grenzen(&cx0, &cy0, &cx1, &cy1);
    for (uint32_t r = 0; r < h; r++) {
        int32_t zy = y + (int32_t)r;
        if (zy < (int32_t)cy0 || zy >= (int32_t)cy1) continue;
        int32_t von = 0, bis = (int32_t)w;
        if (x < (int32_t)cx0) von = (int32_t)cx0 - x;
        if (x + bis > (int32_t)cx1) bis = (int32_t)cx1 - x;
        if (bis <= von) continue;
        uint32_t* d = (uint32_t*)((uint8_t*)ziel + (uint32_t)zy * fb_pitch);
        const uint32_t* s = src + (size_t)r * w;
        if (!fb_swap_rb) memcpy(d + x + von, s + von, (size_t)(bis - von) * 4);
        else             for (int32_t c = von; c < bis; c++) d[x + c] = fb_color(s[c]);
    }
}

void fb_clear(uint32_t color) {
    fb_fill_rect(0, 0, fb_width, fb_height, color);
}

/* Den fertig gezeichneten Puffer auf den echten Bildschirm bringen —
 * EIN einziger Rutsch statt vieler kleiner Schreibzugriffe waehrend
 * des Zeichnens. Das ist die eigentliche Flimmer-Behebung: der
 * Bildschirm zeigt immer entweder das komplette alte ODER das
 * komplette neue Bild, nie einen Zwischenzustand.
 *
 * Kein Fensterinhalts-Unterschied noetig (kein "Dirty-Rect"-Tracking
 * je Pixel) — memcpy() eines kompletten Framebuffers (typischerweise
 * ein paar MB) ist auf moderner Hardware im Bereich von Mikro- bis
 * niedrigen Millisekunden, schnell genug fuer diesen Zweck. Wird nur
 * aufgerufen, wenn kernel.c ohnehin schon entschieden hat, dass sich
 * etwas geaendert hat (wm_take_dirty()/Mausbewegung) — kein
 * staendiges Kopieren im Leerlauf. */
/* Schnelle Kopie in den (auf echter Hardware langsamen) Bildschirm-
 * speicher: 64-Bit-Stores statt memcpy()s Byte-fuer-Byte-Schleife.
 *
 * ECHTER BEFUND (Foto/Bericht vom 01.10.): Fenster ziehen dauerte auf
 * echter Hardware "mehrere Sekunden pro Schritt", obwohl die Mausbe-
 * wegung selbst (nur ein kleiner Streifen) fluessig war. Ursache:
 * string.c memcpy() schreibt BYTEWEISE; auf nicht schreibkombiniertem
 * VRAM ist jedes Byte eine eigene Bus-Transaktion (~1 us) -> eine
 * volle 3-MB-Kopie = ~3 s. Mit 8-Byte-Stores sind es 8x weniger
 * Transaktionen. */
static void vram_kopieren(void* dst, const void* src, size_t bytes) {
    /* "rep movsq": fortlaufende 8-Byte-Schreibzugriffe in Adressreihenfolge --
     * das ist, was Write-Combining zu 64-Byte-Buendeln zusammenfasst (siehe fb_wc.c);
     * auf nicht kombiniertem VRAM kostet es genauso viel wie die frueheren Einzel-Stores. */
    size_t q = bytes / 8;
    void* d = dst; const void* s = src;
    __asm__ volatile("rep movsq" : "+D"(d), "+S"(s), "+c"(q) : : "memory");
    if (bytes & 4) {
        *(volatile uint32_t*)d = *(const uint32_t*)s;
    }
}

/* Eine Bildschirmzeile praesentieren -- nur den Bereich zwischen dem
 * ersten und letzten GEAENDERTEN Pixel (Vergleich gegen das RAM-
 * Schattenbild, schnell). Dadurch kostet jede Aenderung nur
 * proportional zur tatsaechlich geaenderten Flaeche, egal woher sie
 * kommt (Fenster ziehen, Menue, Cursor) -- ohne dass der Fenster-
 * manager dafuer selbst Dirty-Rects fuehren muesste. */
static void zeile_praesentieren_mit(struct zpuf* zp, uint32_t y, size_t xa, size_t xb);
static void zeile_praesentieren(uint32_t y, size_t xa, size_t xb) { zeile_praesentieren_mit(&fb_zp, y, xa, xb); }
static void zeile_praesentieren_mit(struct zpuf* zp, uint32_t y, size_t xa, size_t xb) {
    size_t rowbytes = fb_direkt ? fb_ppitch : (size_t)fb_pw * 4;
    size_t off = (size_t)y * fb_ppitch;
    uint8_t* ziel = (uint8_t*)fb_base + off;
    const uint8_t* neu;
    int voll = !fb_gezeigt || !fb_zeile_gueltig[y];

    if (fb_direkt) {
        neu = (const uint8_t*)fb_back + off;
    } else {
        /* Zeile aus dem logischen Puffer hochskalieren (nur den gebrauchten Spaltenbereich) */
        size_t a = voll ? 0 : xa, b = (voll || xb == 0 || xb > fb_pw) ? fb_pw : xb;
        if (a >= b) return;
        if (!(fb_rot & 1)) {
            /* 0/180 Grad: eine Bildschirmzeile liest EINE logische Zeile (Zeile aus dem Cache, wenn schon gebaut) */
            uint32_t ly = fb_sy[y];
            if (!(zp->ly == ly && zp->a <= a && zp->b >= b)) {
                const uint32_t* src = (const uint32_t*)((const uint8_t*)fb_back + (size_t)ly * fb_pitch);
                for (size_t px = a; px < b; px++) zp->p[px] = src[fb_sx[px]];
                zp->ly = ly; zp->a = (uint32_t)a; zp->b = (uint32_t)b;
            }
        } else {
            /* 90/270 Grad: eine Bildschirmzeile liest eine logische SPALTE */
            const uint32_t* basis = (const uint32_t*)fb_back + fb_sy[y];
            size_t wpz = fb_pitch / 4;
            for (size_t px = a; px < b; px++) zp->p[px] = basis[(size_t)fb_sx[px] * wpz];
            zp->ly = 0xFFFFFFFFu;
        }
        neu = (const uint8_t*)zp->p;
    }

    if (!fb_gezeigt) {
        vram_kopieren(ziel, neu, rowbytes);
        return;
    }
    uint8_t* alt = (uint8_t*)fb_gezeigt + off;

    if (!fb_zeile_gueltig[y]) {
        vram_kopieren(ziel, neu, rowbytes);
        memcpy(alt, neu, rowbytes);
        fb_zeile_gueltig[y] = 1;
        return;
    }

    const uint32_t* a = (const uint32_t*)alt;
    const uint32_t* b = (const uint32_t*)neu;
    size_t n = rowbytes / 4;
    if (xb > n || xb == 0) xb = n;                /* nur [xa, xb) vergleichen (Teil-Praesentieren) */
    if (xa >= xb) return;
    n = xb;
    size_t first = xa & ~(size_t)1;
    if ((rowbytes & 7) == 0) {                    /* gleiche Bloecke in 8-Byte-Schritten ueberspringen */
        const uint64_t* a8 = (const uint64_t*)alt; const uint64_t* b8 = (const uint64_t*)neu;
        size_t n8 = n / 2, k = first / 2;
        while (k < n8 && a8[k] == b8[k]) k++;
        first = k * 2;
    }
    while (first < n && a[first] == b[first]) first++;
    if (first == n) return;                       /* Zeile unveraendert */
    size_t last = n - 1;
    /* "terminiert: first ist ein Unterschied" gilt nur, solange niemand die
     * Zeile WAEHREND des Vergleichs aendert. Zeichnet/praesentiert ein
     * anderer Kern gleichzeitig (QEMU -smp 2: Boot-Haenger, BSP/AP im
     * Daten-Race), gibt es u.U. keinen Unterschied mehr, `last` lief dann
     * unter 0 und vram_kopieren() schrieb Gigabytes quer durch den Speicher.
     * Deshalb hart bei `first` anhalten. */
    if ((rowbytes & 7) == 0) {
        const uint64_t* a8 = (const uint64_t*)alt; const uint64_t* b8 = (const uint64_t*)neu;
        size_t k = last / 2;                      /* 8-Byte-Block, der `last` enthaelt */
        while (k > first / 2 && a8[k] == b8[k]) k--;
        last = k * 2 + 1;
    }
    while (last > first && a[last] == b[last]) last--;
    first &= ~(size_t)1;                          /* 8-Byte-ausgerichteter Start */

    size_t bytes = (last - first + 1) * 4;
    vram_kopieren(ziel + first * 4, neu + first * 4, bytes);
    memcpy(alt + first * 4, neu + first * 4, bytes);
}

/* Nur EIN Kern/Task praesentiert gleichzeitig. Ein zweiter Aufrufer
 * ueberspringt einfach (das naechste Praesentieren holt den Rest nach, weil
 * das Schattenbild `fb_gezeigt` erst beim tatsaechlichen Kopieren
 * aktualisiert wird) — nie warten: das Praesentieren laeuft auch mit IF=0. */
static volatile int fb_praesentiert = 0;

/* Nach dem Ruhezustand kann der Bildspeicher leer sein: Schattenbild verwerfen, damit der naechste
 * fb_present() jede Zeile komplett neu schickt. */
void fb_neu_zeichnen_erzwingen(void) {
    if (fb_multi) {
        for (int i = 0; i < monitore_zahl(); i++) if (fb_mon[i].gueltig) memset(fb_mon[i].gueltig, 0, monitor_hole(i)->hoehe);
        return;
    }
    if (fb_zeile_gueltig) memset(fb_zeile_gueltig, 0, fb_ph);
}

/* Paralleles Praesentieren (hohe Aufloesungen): die Zeilen [p0, p1) werden in Streifen auf alle Kerne verteilt (par.h). Jede Zeile
 * gehoert genau einem Streifen: Bildspeicher, Schattenbild und fb_zeile_gueltig werden zeilenweise getrennt beschrieben. Beim
 * Hochskalieren holt sich jeder Streifen einen eigenen Zeilenpuffer. Lohnt erst ab etwa 200000 Pixeln (darunter seriell, wie bisher). */
struct praes_ctx { uint32_t p0; size_t xa, xb; };
static void praes_streifen(void* c_, int von, int bis) {
    struct praes_ctx* c = (struct praes_ctx*)c_;
    struct zpuf* zp = 0; int slot = -1;
    if (!fb_direkt) {
        while (slot < 0) {                                      /* hoechstens 8 Kerne arbeiten mit: es wird immer einer frei */
            for (int i = 0; i < FB_PAR_PUF && slot < 0; i++)
                if (fb_zp_par[i].p && !__sync_lock_test_and_set(&fb_zp_par_belegt[i], 1)) slot = i;
            if (slot < 0) __asm__ volatile("pause");
        }
        zp = &fb_zp_par[slot]; zp->ly = 0xFFFFFFFFu;
    }
    for (int r = von; r < bis; r++) {
        if (zp) zeile_praesentieren_mit(zp, c->p0 + (uint32_t)r, c->xa, c->xb);
        else zeile_praesentieren(c->p0 + (uint32_t)r, c->xa, c->xb);
    }
    if (slot >= 0) __sync_lock_release(&fb_zp_par_belegt[slot]);
}
static int fb_par_an = 1;
void fb_parallel_setzen(int an) { fb_par_an = an != 0; }
static void zeilen_praesentieren(uint32_t p0, uint32_t p1, size_t xa, size_t xb) {
    if (p1 <= p0) return;
    size_t breite = (xb > xa) ? xb - xa : fb_pw;
    long arbeit = (long)(p1 - p0) * (long)breite;
    uint64_t rfl; __asm__ volatile("pushfq; pop %0" : "=r"(rfl));
    int par_ok = fb_par_an && (rfl & (1ULL << 9)) && arbeit >= 200000L && par_bereit() && (fb_direkt || (fb_zp_par[0].p && fb_zp_par[FB_PAR_PUF - 1].p));
    if (par_ok) {
        struct praes_ctx c = { p0, xa, xb };
        par_fuer((int)(p1 - p0), 16, arbeit * 3, praes_streifen, &c);
        fb_zp_ly = 0xFFFFFFFFu;
        return;
    }
    for (uint32_t r = p0; r < p1; r++) zeile_praesentieren(r, xa, xb);
}

/* Mehrere Bildschirme: den Ausschnitt [x0,x1) x [y0,y1) des erweiterten Desktops auf die Bildschirme verteilen. Je Zeile wird nur der
 * Bereich zwischen dem ersten und letzten geaenderten Pixel geschrieben (Vergleich gegen das Schattenbild des jeweiligen Bildschirms,
 * wie beim Hauptbildschirm). Serielles Praesentieren; Skalierung/Drehung gibt es in diesem Modus nicht. */
static void mon_zeile_praesentieren(int i, const struct monitor* m, uint32_t vy, uint32_t xa, uint32_t xb) {
    uint32_t ly = vy - (uint32_t)m->y;
    const uint32_t* neu = (const uint32_t*)((const uint8_t*)fb_back + (size_t)vy * fb_pitch) + m->x;
    uint8_t* ziel = (uint8_t*)fb_mon[i].base + (size_t)ly * m->pitch;
    uint32_t* alt = (uint32_t*)((uint8_t*)fb_mon[i].gezeigt + (size_t)ly * m->pitch);
    if (!fb_mon[i].gueltig[ly]) {
        vram_kopieren(ziel, neu, (size_t)m->breite * 4);
        memcpy(alt, neu, (size_t)m->breite * 4);
        fb_mon[i].gueltig[ly] = 1;
        return;
    }
    size_t first = xa, n = xb;
    while (first < n && alt[first] == neu[first]) first++;
    if (first == n) return;
    size_t last = n - 1;
    while (last > first && alt[last] == neu[last]) last--;
    first &= ~(size_t)1;
    size_t bytes = (last - first + 1) * 4;
    vram_kopieren(ziel + first * 4, neu + first, bytes);
    memcpy((uint8_t*)alt + first * 4, neu + first, bytes);
}
static void multi_praesentieren(uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) {
    for (int i = 0; i < monitore_zahl(); i++) {
        const struct monitor* m = monitor_hole(i);
        int32_t ax = (int32_t)x0 > m->x ? (int32_t)x0 : m->x, ay = (int32_t)y0 > m->y ? (int32_t)y0 : m->y;
        int32_t bx = (int32_t)x1 < m->x + (int32_t)m->breite ? (int32_t)x1 : m->x + (int32_t)m->breite;
        int32_t by = (int32_t)y1 < m->y + (int32_t)m->hoehe ? (int32_t)y1 : m->y + (int32_t)m->hoehe;
        if (ax >= bx || ay >= by) continue;
        for (int32_t y = ay; y < by; y++) mon_zeile_praesentieren(i, m, (uint32_t)y, (uint32_t)(ax - m->x), (uint32_t)(bx - m->x));
    }
}

/* Zeichenpuffer und Schattenbilder fuer den erweiterten Desktop anlegen. 1 = aktiv; 0 = nicht moeglich (zu wenig Speicher): dann
 * laeuft alles wie mit einem Bildschirm weiter. */
static int fb_multi_aufbauen(void) {
    uint32_t vw, vh; monitore_flaeche(&vw, &vh);
    size_t vbytes = (size_t)vw * 4 * vh;
    uint32_t* puffer = (uint32_t*)kmalloc(vbytes);
    if (!puffer) return 0;
    int n = monitore_zahl(), ok = 1;
    for (int i = 0; i < n && ok; i++) {
        const struct monitor* m = monitor_hole(i);
        fb_mon[i].base = (uint32_t*)(uintptr_t)m->base;
        fb_mon[i].gezeigt = (uint32_t*)kmalloc((size_t)m->pitch * m->hoehe);
        fb_mon[i].gueltig = (uint8_t*)kmalloc(m->hoehe);
        if (!fb_mon[i].gezeigt || !fb_mon[i].gueltig) ok = 0; else memset(fb_mon[i].gueltig, 0, m->hoehe);
    }
    if (!ok) {                       /* Speicher knapp: bei einem Bildschirm bleiben (reservierte Teile bleiben ungenutzt) */
        kfree(puffer);
        for (int i = 0; i < n; i++) { if (fb_mon[i].gezeigt) kfree(fb_mon[i].gezeigt); if (fb_mon[i].gueltig) kfree(fb_mon[i].gueltig); fb_mon[i].gezeigt = 0; fb_mon[i].gueltig = 0; }
        return 0;
    }
    memset(puffer, 0, vbytes);
    fb_back = puffer; fb_width = vw; fb_height = vh; fb_pitch = vw * 4; fb_direkt = 0; fb_multi = 1;
    return 1;
}
int fb_multi_aktiv(void) { return fb_multi; }

/* Hauptbildschirm wechseln (nur bei mehreren Bildschirmen): Anordnung neu, Zeichenpuffer neu. 0 = ok */
int fb_haupt_setzen(int phys) {
    if (!fb_multi) return -1;
    int alt = monitore_haupt_lesen();
    if (monitore_haupt_setzen(phys) != 0) return -1;
    int n = monitore_zahl();
    kfree(fb_back); fb_back = 0;
    for (int i = 0; i < n; i++) {
        if (fb_mon[i].gezeigt) kfree(fb_mon[i].gezeigt);
        if (fb_mon[i].gueltig) kfree(fb_mon[i].gueltig);
        fb_mon[i].gezeigt = 0; fb_mon[i].gueltig = 0;
    }
    if (!fb_multi_aufbauen()) {                       /* sollte nicht vorkommen: alte Anordnung zurueck */
        monitore_haupt_setzen(alt);
        if (!fb_multi_aufbauen()) return -1;
        return -1;
    }
    return 0;
}

/* Messwerte fuer den Geraete-Manager (Zeile "Anzeige"): Dauer des letzten und des laengsten vollen Praesentierens in TSC-Takten */
static uint64_t fb_praes_letzt, fb_praes_max;
static int fb_praes_par;
void fb_praesent_messwerte(uint64_t* letzt, uint64_t* max, int* parallel) { *letzt = fb_praes_letzt; *max = fb_praes_max; *parallel = fb_praes_par; }
static inline uint64_t fb_tsc(void) { uint32_t lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((uint64_t)hi << 32) | lo; }

void fb_present(void) {
    if (!fb_back) return;   /* kein Puffer -> es wurde ohnehin direkt in fb_base gezeichnet */
    if (__sync_lock_test_and_set(&fb_praesentiert, 1)) return;
    fb_zp_ly = 0xFFFFFFFFu;
    uint64_t t0 = fb_tsc();
    if (fb_multi) multi_praesentieren(0, 0, fb_width, fb_height);
    else zeilen_praesentieren(0, fb_ph, 0, 0);
    fb_praes_letzt = fb_tsc() - t0; if (fb_praes_letzt > fb_praes_max) fb_praes_max = fb_praes_letzt;
    fb_praes_par = par_bereit() && fb_par_an ? par_kerne() : 1;
    __sync_lock_release(&fb_praesentiert);
}

/* Wie fb_present(), aber nur fuer einen horizontalen Zeilenstreifen
 * [y, y+h) -- fuer Faelle, wo von vornherein klar ist, dass sich nur
 * EIN kleiner Bereich geaendert hat (siehe console.c: eine einzelne
 * Boot-Log-Zeile aendert nur 1-2 Textzeilen, nicht den ganzen
 * Bildschirm).
 *
 * Gefunden ueber einen vom User auf echter Hardware fotografierten,
 * extrem "unfluessigen" (~3 Bilder/Sekunde) und mit sichtbar
 * doppelten Zeilen verzerrten Bootverlauf (Chat-Verlauf 27.09.,
 * NACHDEM der Heap/Seitentabellen-Reset-Bug bereits behoben war):
 * console_print() rief bisher fb_present() -- volle 3-MB-Kopie bei
 * 1024x768 -- bei JEDER EINZELNEN Boot-Log-Zeile auf, um den
 * Bootverlauf "live" sichtbar zu halten. Schreibzugriffe auf echtes
 * VRAM (Write-Combining/MMIO) sind aber, anders als auf normalen
 * Heap-Speicher, um Groessenordnungen teurer als in QEMUs rein
 * softwareemuliertem Framebuffer -- pro Zeile eine volle 3-MB-Kopie
 * dorthin hat den Bootvorgang sichtbar ausgebremst UND, weil eine
 * einzelne Kopie mehrere Bildschirm-Refreshes lang dauerte, Risse
 * (Tearing) verursacht: der Bildschirm wurde waehrend einer noch
 * laufenden Kopie mehrfach neu gescannt und zeigte dabei einen
 * Mischzustand aus altem und gerade erst teilweise geschriebenem
 * Inhalt -- daher der Eindruck "doppelter" Zeilen. Nebeneffekt: weil
 * jede neue Zeile den kompletten vorherigen Bootverlauf server
 * gleich mitkopierte, verschwand der erste Teil des Bootlogs (vor der
 * Doppelpuffer-Aktivierung) nach und nach von der sichtbar
 * einfrierenden/reissenden Anzeige.
 *
 * Fix: console_print()/console_printf() kopieren jetzt nur noch den
 * tatsaechlich beschriebenen Zeilenbereich (ueblicherweise eine
 * einzelne Textzeile, ein paar KB statt 3 MB). */
void fb_present_rect(uint32_t y, uint32_t h) {
    if (!fb_back) return;
    if (y >= fb_height || h == 0) return;
    if (y + h > fb_height) h = fb_height - y;
    if (__sync_lock_test_and_set(&fb_praesentiert, 1)) return;
    if (fb_multi) { multi_praesentieren(0, y, fb_width, y + h); __sync_lock_release(&fb_praesentiert); return; }
    uint32_t qx0, qx1, p0, p1;
    fb_log_zu_phys(0, y, fb_width, h, &qx0, &p0, &qx1, &p1);
    fb_zp_ly = 0xFFFFFFFFu;
    if (fb_direkt) zeilen_praesentieren(p0, p1, 0, 0);
    else           zeilen_praesentieren(p0, p1, qx0, qx1);
    __sync_lock_release(&fb_praesentiert);
}

/* Wie fb_present_rect(), aber auch waagerecht begrenzt auf [x, x+w): nur
 * dieser Ausschnitt wird mit dem Schattenbild verglichen und kopiert. */
void fb_present_area(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    if (!fb_back) return;
    if (y >= fb_height || h == 0 || x >= fb_width || w == 0) return;
    if (y + h > fb_height) h = fb_height - y;
    if (x + w > fb_width) w = fb_width - x;
    if (__sync_lock_test_and_set(&fb_praesentiert, 1)) return;
    if (fb_multi) { multi_praesentieren(x, y, x + w, y + h); __sync_lock_release(&fb_praesentiert); return; }
    uint32_t xa, xb, p0, p1;
    fb_log_zu_phys(x, y, w, h, &xa, &p0, &xb, &p1);
    fb_zp_ly = 0xFFFFFFFFu;
    zeilen_praesentieren(p0, p1, xa, xb);
    __sync_lock_release(&fb_praesentiert);
}

/*
 * Win95 3D-Bevel-Rahmen
 *
 * Raised (erhabener Button/Fensterrand):
 *   Oben + Links:  Weiß (Highlight)
 *   Unten + Rechts: Dunkelgrau (Shadow)
 *
 * Sunken (eingedrückter Bereich/Textfeld):
 *   Oben + Links:  Dunkelgrau
 *   Unten + Rechts: Weiß
 *
 * Win95 hat tatsächlich einen DOPPELTEN Bevel:
 *   Äußerer Rand: Weiß/Schwarz
 *   Innerer Rand: Hellgrau/Dunkelgrau
 */
void fb_draw_bevel_raised(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    /* Äußerer Rand */
    fb_draw_hline(x, y, w, WIN95_HIGHLIGHT);           /* Oben: Weiß */
    fb_draw_vline(x, y, h, WIN95_HIGHLIGHT);            /* Links: Weiß */
    fb_draw_hline(x, y + h - 1, w, WIN95_DARK_SHADOW); /* Unten: Schwarz */
    fb_draw_vline(x + w - 1, y, h, WIN95_DARK_SHADOW); /* Rechts: Schwarz */

    /* Innerer Rand */
    if (w > 2 && h > 2) {
        fb_draw_hline(x + 1, y + 1, w - 2, WIN95_BUTTON_FACE);  /* Oben innen */
        fb_draw_vline(x + 1, y + 1, h - 2, WIN95_BUTTON_FACE);  /* Links innen */
        fb_draw_hline(x + 1, y + h - 2, w - 2, WIN95_SHADOW);   /* Unten innen */
        fb_draw_vline(x + w - 2, y + 1, h - 2, WIN95_SHADOW);   /* Rechts innen */
    }
}

void fb_draw_bevel_sunken(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    /* Äußerer Rand */
    fb_draw_hline(x, y, w, WIN95_SHADOW);               /* Oben: Dunkelgrau */
    fb_draw_vline(x, y, h, WIN95_SHADOW);                /* Links: Dunkelgrau */
    fb_draw_hline(x, y + h - 1, w, WIN95_HIGHLIGHT);    /* Unten: Weiß */
    fb_draw_vline(x + w - 1, y, h, WIN95_HIGHLIGHT);    /* Rechts: Weiß */

    /* Innerer Rand */
    if (w > 2 && h > 2) {
        fb_draw_hline(x + 1, y + 1, w - 2, WIN95_DARK_SHADOW);
        fb_draw_vline(x + 1, y + 1, h - 2, WIN95_DARK_SHADOW);
        fb_draw_hline(x + 1, y + h - 2, w - 2, WIN95_BUTTON_FACE);
        fb_draw_vline(x + w - 2, y + 1, h - 2, WIN95_BUTTON_FACE);
    }
}
