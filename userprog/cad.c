/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * cad.c — 3D-CAD fuer Win95OS (Stufe 1: Darstellung/Grundbedienung, Stufe 2: Modellieren).
 *
 * Alles wird in Software gerechnet: ein Z-Puffer-Rasterisierer (Flaechen mit
 * Flat-Shading, Kanten mit Tiefentest, Drahtmodell), ein Id-Puffer fuer die
 * Objektauswahl per Mausklick und eine Orbit-Kamera (perspektivisch oder
 * orthogonal). Das fertige Bild geht in EINEM Syscall (gfx_blit) ins Fenster.
 *
 * Koordinaten: x nach rechts, y nach hinten, z nach oben; Raster auf z = 0.
 * Speicher fuer Bild/Tiefe/Id kommt aus sys_alloc() (zu gross fuer das
 * 2-MB-Programmabbild).
 *
 * Alle Tasten gibt es auch als Knoepfe in der Werkzeugleiste oben (userlib/leiste.h); die Leiste wechselt
 * mit dem Modus (normal / Datei-Menue / Zahleneingabe mit Ziffernblock / Skizze / Extrusion).
 *
 * Bedienung (auch im Programm unter "Hilfe" rechts aufgelistet):
 *   Pfeile        Ansicht drehen        Bild hoch/runter   Zoom
 *   W A S D       Ansicht verschieben   H  Ansicht zuruecksetzen
 *   V             Ansicht: Persp / Vorne / Rechts / Oben      P  Persp <-> Ortho
 *   F             Darstellung: Draht / Flaechen / Flaechen+Kanten
 *   1 2 3 4       Quader / Zylinder / Kugel / Kegel einfuegen
 *   Tab, Klick    Objekt waehlen   Esc  abwaehlen   Rueck / Entf  loeschen
 *   M R G         Werkzeug: Verschieben / Drehen / Groesse
 *   X Y Z (U)     Achse (U = alle Achsen, nur Groesse)
 *   + / -         Werkzeug anwenden (Schrittweite mit N: 0.1 .. 5)
 *   C             Farbe wechseln       Q  Rueckgaengig (16 Schritte)
 *   B, dann J/K/L Boolesch: B merkt Objekt A, anderes Objekt B waehlen, dann
 *                 J = A+B (Vereinigung)  K = A-B (Differenz)  L = A&B (Schnitt)
 *   E             Skizze (Draufsicht, Ebene z = 0): Leertaste/Klick setzt Punkte
 *                 (Pfeile bewegen den Cursor, Raster = Schrittweite), Enter = fertig,
 *                 dann + / - = Hoehe, Enter = Extrusion erzeugen, Esc = zurueck
 *   Maus          Klick waehlt; Ziehen dreht die Ansicht; mit Werkzeug M ein
 *                 gewaehltes Objekt anfassen und auf der Grundflaeche ziehen
 */
#include "spiel.h"
#include "w95math.h"
#include "cadcsg.h"
#include "leiste.h"

/* ───────────── Fenster / Aufteilung ───────────── */
#define VW 560                 /* Zeichenflaeche */
#define VH 400
#define PANEL_B 152
#define STATUS_H 36
#define KLIENT_B (VW + PANEL_B)
#define LH LK_H(4)                  /* Werkzeugleiste oben (bis zu 4 Zeilen) */
#define KLIENT_H (LH + VH + STATUS_H)

/* ───────────── Mathe (float) ───────────── */
typedef struct { float x, y, z; } V3;
static inline V3 v3(float x, float y, float z) { V3 r = { x, y, z }; return r; }
static inline V3 v_add(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline V3 v_sub(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline V3 v_mul(V3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
static inline float v_dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline V3 v_cross(V3 a, V3 b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
static inline float v_len(V3 a) { return __builtin_sqrtf(v_dot(a, a)); }
static inline V3 v_norm(V3 a) { float l = v_len(a); return l > 1e-12f ? v_mul(a, 1.0f / l) : a; }
static int text_an(char* buf, int p, const char* s) { while (*s) buf[p++] = *s++; buf[p] = 0; return p; }
static int lc(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static inline float f_abs(float a) { return a < 0 ? -a : a; }
static inline float f_min(float a, float b) { return a < b ? a : b; }
static inline float f_max(float a, float b) { return a > b ? a : b; }
static inline float f_sin(float a) { return (float)w_sin((double)a); }
static inline float f_cos(float a) { return (float)w_cos((double)a); }
#define PIF 3.14159265358979f
#define GRAD (PIF / 180.0f)

/* ───────────── Netze (Einheitskoerper, Mitte im Ursprung) ───────────── */
#define MV 256
#define MT 512
#define ME 512
struct mesh {
    int nv, nt, ne;
    V3* v;
    uint32_t (*t)[3];
    uint32_t (*e)[2];
};
enum { T_QUADER, T_ZYLINDER, T_KUGEL, T_KEGEL, T_ANZ, T_NETZ = T_ANZ };
static V3 pv_[T_ANZ][MV];
static uint32_t pt_[T_ANZ][MT][3];
static uint32_t pe_[T_ANZ][ME][2];
static struct mesh netze[T_ANZ];
static const char* const TYP_NAME[T_ANZ] = { "Quader", "Zylinder", "Kugel", "Kegel" };

static void n_tri(struct mesh* m, int a, int b, int c) {
    if (m->nt < MT) { m->t[m->nt][0] = (uint32_t)a; m->t[m->nt][1] = (uint32_t)b; m->t[m->nt][2] = (uint32_t)c; m->nt++; }
}
static void n_quad(struct mesh* m, int a, int b, int c, int d) { n_tri(m, a, b, c); n_tri(m, a, c, d); }
static void n_kante(struct mesh* m, int a, int b) {
    if (m->ne < ME) { m->e[m->ne][0] = (uint32_t)a; m->e[m->ne][1] = (uint32_t)b; m->ne++; }
}

/* Alle Dreiecke so drehen, dass die Normale nach aussen zeigt (die Netze sind
 * konvex, der Mittelpunkt der Ecken liegt innen). */
static void n_aussen(struct mesh* m) {
    V3 mitte = v3(0, 0, 0);
    for (int i = 0; i < m->nv; i++) mitte = v_add(mitte, m->v[i]);
    mitte = v_mul(mitte, 1.0f / (float)m->nv);
    for (int i = 0; i < m->nt; i++) {
        V3 a = m->v[m->t[i][0]], b = m->v[m->t[i][1]], c = m->v[m->t[i][2]];
        V3 n = v_cross(v_sub(b, a), v_sub(c, a));
        V3 s = v_mul(v_add(v_add(a, b), c), 1.0f / 3.0f);
        if (v_dot(n, v_sub(s, mitte)) < 0) { uint32_t t = m->t[i][1]; m->t[i][1] = m->t[i][2]; m->t[i][2] = t; }
    }
}

static void netze_bauen(void) {
    struct mesh* m;
    for (int i = 0; i < T_ANZ; i++) { netze[i].v = pv_[i]; netze[i].t = pt_[i]; netze[i].e = pe_[i]; netze[i].nv = netze[i].nt = netze[i].ne = 0; }
    /* Quader */
    m = &netze[T_QUADER];
    m->nv = 8;
    for (int i = 0; i < 8; i++) m->v[i] = v3((i & 1) ? 0.5f : -0.5f, (i & 2) ? 0.5f : -0.5f, (i & 4) ? 0.5f : -0.5f);
    n_quad(m, 0, 4, 6, 2); n_quad(m, 1, 3, 7, 5);
    n_quad(m, 0, 1, 5, 4); n_quad(m, 2, 6, 7, 3);
    n_quad(m, 0, 2, 3, 1); n_quad(m, 4, 5, 7, 6);
    for (int i = 0; i < 8; i++) for (int b = 0; b < 3; b++) if (!(i & (1 << b))) n_kante(m, i, i | (1 << b));
    n_aussen(m);

    const int N = 24;
    /* Zylinder: Achse z */
    m = &netze[T_ZYLINDER];
    m->nv = 2 * N + 2;
    for (int i = 0; i < N; i++) {
        float a = 2 * PIF * (float)i / (float)N;
        m->v[i] = v3(0.5f * f_cos(a), 0.5f * f_sin(a), -0.5f);
        m->v[N + i] = v3(0.5f * f_cos(a), 0.5f * f_sin(a), 0.5f);
    }
    m->v[2 * N] = v3(0, 0, -0.5f); m->v[2 * N + 1] = v3(0, 0, 0.5f);
    for (int i = 0; i < N; i++) {
        int j = (i + 1) % N;
        n_quad(m, i, j, N + j, N + i);
        n_tri(m, 2 * N, i, j); n_tri(m, 2 * N + 1, N + i, N + j);
        n_kante(m, i, j); n_kante(m, N + i, N + j);
        if (i % 3 == 0) n_kante(m, i, N + i);
    }
    n_aussen(m);

    /* Kegel: Spitze oben */
    m = &netze[T_KEGEL];
    m->nv = N + 2;
    for (int i = 0; i < N; i++) {
        float a = 2 * PIF * (float)i / (float)N;
        m->v[i] = v3(0.5f * f_cos(a), 0.5f * f_sin(a), -0.5f);
    }
    m->v[N] = v3(0, 0, 0.5f); m->v[N + 1] = v3(0, 0, -0.5f);
    for (int i = 0; i < N; i++) {
        int j = (i + 1) % N;
        n_tri(m, i, j, N); n_tri(m, N + 1, i, j);
        n_kante(m, i, j);
        if (i % 3 == 0) n_kante(m, i, N);
    }
    n_aussen(m);

    /* Kugel: 12 Baender, 20 Laengenstreifen */
    const int LAT = 12, LON = 20;
    m = &netze[T_KUGEL];
    m->nv = 2 + (LAT - 1) * LON;
    m->v[0] = v3(0, 0, 0.5f);
    for (int k = 1; k < LAT; k++) {
        float ph = PIF * (float)k / (float)LAT;
        for (int j = 0; j < LON; j++) {
            float a = 2 * PIF * (float)j / (float)LON;
            m->v[1 + (k - 1) * LON + j] = v3(0.5f * f_sin(ph) * f_cos(a), 0.5f * f_sin(ph) * f_sin(a), 0.5f * f_cos(ph));
        }
    }
    int sued = m->nv - 1;
    m->v[sued] = v3(0, 0, -0.5f);
#define KV(k, j) (1 + ((k) - 1) * LON + ((j) % LON))
    for (int j = 0; j < LON; j++) {
        n_tri(m, 0, KV(1, j), KV(1, j + 1));
        n_tri(m, sued, KV(LAT - 1, j + 1), KV(LAT - 1, j));
        for (int k = 1; k < LAT - 1; k++) n_quad(m, KV(k, j), KV(k + 1, j), KV(k + 1, j + 1), KV(k, j + 1));
    }
    for (int k = 1; k < LAT; k++) for (int j = 0; j < LON; j++) n_kante(m, KV(k, j), KV(k, j + 1));
    for (int j = 0; j < LON; j += 2) {
        n_kante(m, 0, KV(1, j));
        for (int k = 1; k < LAT - 1; k++) n_kante(m, KV(k, j), KV(k + 1, j));
        n_kante(m, KV(LAT - 1, j), sued);
    }
    n_aussen(m);
}

/* ───────────── Szene ───────────── */
#define OBJ_MAX 32
struct obj {
    int benutzt, typ, nummer;
    const struct mesh* netz;   /* Primitive: &netze[typ]; sonst eigenes Netz (Arena) */
    char name[20];
    V3 pos, rot, groesse;      /* rot in Grad (x, y, z), groesse = Abmessungen */
    uint32_t farbe;
};
static struct obj szene[OBJ_MAX];
static int sel = -1;
static int marke = -1;          /* Operand A der Booleschen Operation */
static int zaehler[T_ANZ];
static void skizze_zeichnen(void);
static void alles_zeichnen(void);
static void skizze_vorschau_zeichnen(void);
static void marker(V3 w, uint32_t farbe);
static void masse_zeichnen(void);
static void labels_zeichnen(void);
static void label_setzen(V3 w, float v);
static int lab_n;
static void datei_menue_taste(int c);
static int dmenu;
static void eingabe_start(int modus_);

static const uint32_t PALETTE[8] = {
    0x00D8B060, 0x0060A0D8, 0x0090C070, 0x00D87070, 0x00B090D0, 0x00D8D060, 0x00A0A0A0, 0x0070C8C0
};

static int objekt_neu(int typ) {
    for (int i = 0; i < OBJ_MAX; i++) if (!szene[i].benutzt) {
        struct obj* o = &szene[i];
        o->benutzt = 1; o->typ = typ; o->nummer = ++zaehler[typ];
        o->netz = &netze[typ];
        { const char* nm = TYP_NAME[typ]; int k = 0; while (nm[k] && k < 18) { o->name[k] = nm[k]; k++; } o->name[k] = 0; }
        o->rot = v3(0, 0, 0);
        o->groesse = v3(2, 2, 2);
        if (typ == T_KUGEL) o->groesse = v3(2, 2, 2);
        {   /* freie Stelle auf dem Raster: Reihen zu je 5, Abstand 3 */
            int n = 0; for (int k = 0; k < OBJ_MAX; k++) n += szene[k].benutzt && k != i;
            o->pos = v3((float)((n % 5) * 3 - 6), (float)((n / 5) * 3), o->groesse.z * 0.5f);
        }
        o->farbe = PALETTE[(i + typ) & 7];
        return i;
    }
    return -1;
}

/* ───────────── Kamera ───────────── */
static V3 k_ziel = { 0, 0, 0.5f };
static float k_gier = -50.0f, k_nick = 30.0f, k_abst = 9.0f;
static int k_ortho = 0;
static int ansicht_nr = 0;     /* 0 Persp, 1 Vorne, 2 Rechts, 3 Oben */
static V3 k_aug, k_r, k_u, k_b;   /* Auge; rechts, oben, zum Betrachter */
static float k_fl, k_os;          /* Brennweite (Pixel), Ortho-Massstab */

static void kamera_update(void) {
    float g = k_gier * GRAD, n = k_nick * GRAD;
    V3 e = v3(f_cos(n) * f_cos(g), f_cos(n) * f_sin(g), f_sin(n));   /* Richtung Ziel -> Auge */
    k_aug = v_add(k_ziel, v_mul(e, k_abst));
    k_b = e;
    k_r = v_norm(v3(-f_sin(g), f_cos(g), 0));
    k_u = v_cross(k_b, k_r);            /* oben = zum Betrachter x rechts */
    k_fl = 1.2f * VH;
    k_os = k_fl / k_abst;
}

static void kamera_zurueck(void) {
    k_ziel = v3(0, 0, 0.5f); k_gier = -50; k_nick = 30; k_abst = 9; k_ortho = 0; ansicht_nr = 0;
}

/* ───────────── Zeichenpuffer ───────────── */
static uint32_t* bild;      /* VW*VH, 0x00RRGGBB */
static float*    tiefe;     /* Tiefenschluessel: groesser = naeher */
static uint16_t* idpuf;     /* Objektnummer + 1 */
#define HINTERGRUND 0x00D4D8DC

static int modus = 2;       /* 0 Draht, 1 Flaechen, 2 Flaechen + Kanten */
#define NAH 0.05f

/* Kamerakoordinaten -> Bildschirm; false, wenn hinter der Kamera */
static int projiziere(V3 c, float* sx, float* sy, float* key) {
    if (k_ortho) {
        *sx = VW * 0.5f + c.x * k_os; *sy = VH * 0.5f - c.y * k_os; *key = c.z;
        return 1;
    }
    float d = -c.z;
    if (d < NAH) return 0;
    float inv = 1.0f / d;
    *sx = VW * 0.5f + k_fl * c.x * inv; *sy = VH * 0.5f - k_fl * c.y * inv; *key = inv;
    return 1;
}

static void dreieck(const float* X, const float* Y, const float* K, uint32_t farbe, uint16_t id, int farbe_schreiben) {
    float minx = f_min(X[0], f_min(X[1], X[2])), maxx = f_max(X[0], f_max(X[1], X[2]));
    float miny = f_min(Y[0], f_min(Y[1], Y[2])), maxy = f_max(Y[0], f_max(Y[1], Y[2]));
    if (maxx < 0 || maxy < 0 || minx > VW || miny > VH) return;
    int x0 = minx < 0 ? 0 : (int)minx, x1 = maxx > VW - 1 ? VW - 1 : (int)maxx;
    int y0 = miny < 0 ? 0 : (int)miny, y1 = maxy > VH - 1 ? VH - 1 : (int)maxy;
    float A = (X[1] - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (Y[1] - Y[0]);
    if (f_abs(A) < 1e-8f) return;
    float inv = 1.0f / A;
    /* w0 gehoert zu Ecke 0 (Kante 1-2), usw.; w(x,y) = (ax*(py-ay') ... ) / A */
    float d0x = -(Y[2] - Y[1]) * inv, d0y = (X[2] - X[1]) * inv;
    float d1x = -(Y[0] - Y[2]) * inv, d1y = (X[0] - X[2]) * inv;
    float d2x = -(Y[1] - Y[0]) * inv, d2y = (X[1] - X[0]) * inv;
    float px = (float)x0 + 0.5f, py = (float)y0 + 0.5f;
    float r0 = ((X[2] - X[1]) * (py - Y[1]) - (Y[2] - Y[1]) * (px - X[1])) * inv;
    float r1 = ((X[0] - X[2]) * (py - Y[2]) - (Y[0] - Y[2]) * (px - X[2])) * inv;
    float r2 = ((X[1] - X[0]) * (py - Y[0]) - (Y[1] - Y[0]) * (px - X[0])) * inv;
    (void)d0y; (void)d1y; (void)d2y;
    /* Schrittweiten: w_i aendert sich in x um -dEdge_y/A, in y um +dEdge_x/A */
    float sx0 = d0x, sx1 = d1x, sx2 = d2x;
    float sy0 = (X[2] - X[1]) * inv, sy1 = (X[0] - X[2]) * inv, sy2 = (X[1] - X[0]) * inv;
    const float eps = -0.0005f;
    for (int y = y0; y <= y1; y++) {
        float w0 = r0, w1 = r1, w2 = r2;
        int idx = y * VW + x0;
        for (int x = x0; x <= x1; x++, idx++) {
            if (w0 >= eps && w1 >= eps && w2 >= eps) {
                float k = w0 * K[0] + w1 * K[1] + w2 * K[2];
                if (k > tiefe[idx]) {
                    tiefe[idx] = k; idpuf[idx] = id;
                    if (farbe_schreiben) bild[idx] = farbe;
                }
            }
            w0 += sx0; w1 += sx1; w2 += sx2;
        }
        r0 += sy0; r1 += sy1; r2 += sy2;
    }
}

/* Strecke in Kamerakoordinaten; test = Tiefentest, tol = Toleranz-Faktor */
static void linie_cam(V3 a, V3 b, uint32_t farbe, int test, float tol) {
    if (!k_ortho) {
        float da = -a.z, db = -b.z;
        if (da < NAH && db < NAH) return;
        if (da < NAH) { float t = (NAH - da) / (db - da); a = v_add(a, v_mul(v_sub(b, a), t)); }
        else if (db < NAH) { float t = (NAH - db) / (da - db); b = v_add(b, v_mul(v_sub(a, b), t)); }
    }
    float x0, y0, k0, x1, y1, k1;
    if (!projiziere(a, &x0, &y0, &k0) || !projiziere(b, &x1, &y1, &k1)) return;
    if ((x0 < 0 && x1 < 0) || (y0 < 0 && y1 < 0) || (x0 >= VW && x1 >= VW) || (y0 >= VH && y1 >= VH)) return;
    if (f_abs(x0) > 1e6f || f_abs(x1) > 1e6f || f_abs(y0) > 1e6f || f_abs(y1) > 1e6f) return;
    float dx = x1 - x0, dy = y1 - y0;
    int n = (int)f_max(f_abs(dx), f_abs(dy)) + 1;
    if (n > 6000) n = 6000;
    for (int i = 0; i <= n; i++) {
        float t = (float)i / (float)n;
        int x = (int)(x0 + dx * t), y = (int)(y0 + dy * t);
        if (x < 0 || y < 0 || x >= VW || y >= VH) continue;
        int idx = y * VW + x;
        if (test) {
            float k = k0 + (k1 - k0) * t;
            float toleranz = k_ortho ? 0.03f * tol : f_abs(k) * 0.004f * tol;
            if (k + toleranz < tiefe[idx]) continue;
        }
        bild[idx] = farbe;
    }
}

static uint32_t farbe_licht(uint32_t c, float l) {
    int r = (int)(((c >> 16) & 255) * l), g = (int)(((c >> 8) & 255) * l), b = (int)((c & 255) * l);
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return rgb(r, g, b);
}

/* Matrix R = Rz * Ry * Rx (Grad) */
static void drehmatrix(V3 rot, float R[3][3]) {
    float cx = f_cos(rot.x * GRAD), sx = f_sin(rot.x * GRAD);
    float cy = f_cos(rot.y * GRAD), sy = f_sin(rot.y * GRAD);
    float cz = f_cos(rot.z * GRAD), sz = f_sin(rot.z * GRAD);
    R[0][0] = cz * cy; R[0][1] = cz * sy * sx - sz * cx; R[0][2] = cz * sy * cx + sz * sx;
    R[1][0] = sz * cy; R[1][1] = sz * sy * sx + cz * cx; R[1][2] = sz * sy * cx - cz * sx;
    R[2][0] = -sy;     R[2][1] = cy * sx;                R[2][2] = cy * cx;
}

static V3 cam_von_welt(V3 p) {
    V3 d = v_sub(p, k_aug);
    return v3(v_dot(d, k_r), v_dot(d, k_u), v_dot(d, k_b));
}

static V3* cv;      /* Kamerakoordinaten des gerade gezeichneten Objekts (CSG_MAXV Ecken) */

static void objekt_cam(const struct obj* o, const struct mesh* m) {
    float R[3][3]; drehmatrix(o->rot, R);
    V3 q[3] = { k_r, k_u, k_b };
    float M[3][3];
    float S[3] = { o->groesse.x, o->groesse.y, o->groesse.z };
    for (int k = 0; k < 3; k++)
        for (int j = 0; j < 3; j++)
            M[k][j] = (q[k].x * R[0][j] + q[k].y * R[1][j] + q[k].z * R[2][j]) * S[j];
    V3 po = v_sub(o->pos, k_aug);
    V3 off = v3(v_dot(po, k_r), v_dot(po, k_u), v_dot(po, k_b));
    for (int i = 0; i < m->nv; i++) {
        V3 v = m->v[i];
        cv[i] = v3(M[0][0] * v.x + M[0][1] * v.y + M[0][2] * v.z + off.x,
                   M[1][0] * v.x + M[1][1] * v.y + M[1][2] * v.z + off.y,
                   M[2][0] * v.x + M[2][1] * v.y + M[2][2] * v.z + off.z);
    }
}

static void objekt_flaechen(const struct obj* o, int id) {
    const struct mesh* m = o->netz;
    objekt_cam(o, m);
    const V3 L = { 0.35f, 0.5f, 0.8f };
    float Ln = 1.0f / v_len(L);
    for (int i = 0; i < m->nt; i++) {
        V3 a = cv[m->t[i][0]], b = cv[m->t[i][1]], c = cv[m->t[i][2]];
        V3 n = v_cross(v_sub(b, a), v_sub(c, a));
        if (k_ortho) { if (n.z <= 0) continue; }
        else if (v_dot(n, a) >= 0) continue;
        float nl = v_len(n);
        if (nl < 1e-12f) continue;
        float diff = v_dot(n, L) * Ln / nl;
        if (diff < 0) diff = 0;
        uint32_t farbe = farbe_licht(o->farbe, 0.35f + 0.75f * diff);
        V3 pts[4]; int np = 0;
        if (k_ortho) { pts[0] = a; pts[1] = b; pts[2] = c; np = 3; }
        else {
            V3 in[3] = { a, b, c };
            for (int k = 0; k < 3; k++) {
                V3 p = in[k], q2 = in[(k + 1) % 3];
                int pi = -p.z >= NAH, qi = -q2.z >= NAH;
                if (pi) pts[np++] = p;
                if (pi != qi) {
                    float t = (-p.z - NAH) / ((-p.z) - (-q2.z));
                    pts[np++] = v_add(p, v_mul(v_sub(q2, p), t));
                }
            }
        }
        if (np < 3) continue;
        float X[4], Y[4], K[4];
        int ok = 1;
        for (int k = 0; k < np; k++) if (!projiziere(pts[k], &X[k], &Y[k], &K[k])) ok = 0;
        if (!ok) continue;
        for (int k = 1; k + 1 < np; k++) {
            float tx[3] = { X[0], X[k], X[k + 1] }, ty[3] = { Y[0], Y[k], Y[k + 1] }, tk[3] = { K[0], K[k], K[k + 1] };
            dreieck(tx, ty, tk, farbe, (uint16_t)id, modus != 0);
        }
    }
}

static void objekt_kanten(const struct obj* o, int gewaehlt) {
    const struct mesh* m = o->netz;
    objekt_cam(o, m);
    uint32_t farbe = gewaehlt ? rgb(255, 128, 0) : (modus == 0 ? farbe_licht(o->farbe, 0.55f) : rgb(32, 32, 32));
    for (int i = 0; i < m->ne; i++)
        linie_cam(cv[m->e[i][0]], cv[m->e[i][1]], farbe, modus != 0, gewaehlt ? 3.0f : 1.0f);
}

static void raster_zeichnen(void) {
    /* Bild / Tiefe / Id leeren */
    for (int i = 0; i < VW * VH; i++) { bild[i] = HINTERGRUND; tiefe[i] = -1e30f; idpuf[i] = 0; }
    kamera_update();
    lab_n = 0;

    for (int i = 0; i < OBJ_MAX; i++) if (szene[i].benutzt) objekt_flaechen(&szene[i], i + 1);
    skizze_vorschau_zeichnen();

    /* Raster z = 0 und Achsen */
    int test = (modus != 0);
    const int G = 10;
    for (int i = -G; i <= G; i++) {
        uint32_t f = (i % 5 == 0) ? rgb(150, 154, 160) : rgb(186, 190, 196);
        if (i == 0) continue;
        linie_cam(cam_von_welt(v3((float)i, -G, 0)), cam_von_welt(v3((float)i, G, 0)), f, test, 1.0f);
        linie_cam(cam_von_welt(v3(-G, (float)i, 0)), cam_von_welt(v3(G, (float)i, 0)), f, test, 1.0f);
    }
    linie_cam(cam_von_welt(v3(-G, 0, 0)), cam_von_welt(v3(G, 0, 0)), rgb(200, 40, 40), test, 1.0f);
    linie_cam(cam_von_welt(v3(0, -G, 0)), cam_von_welt(v3(0, G, 0)), rgb(40, 160, 40), test, 1.0f);
    linie_cam(cam_von_welt(v3(0, 0, 0)), cam_von_welt(v3(0, 0, 3)), rgb(40, 40, 220), test, 1.0f);

    for (int i = 0; i < OBJ_MAX; i++)
        if (szene[i].benutzt && modus != 1 && i != sel) objekt_kanten(&szene[i], 0);
    if (sel >= 0 && szene[sel].benutzt) objekt_kanten(&szene[sel], 1);
    skizze_zeichnen();
    masse_zeichnen();
}

/* ───────────── Auswahl, Strahl ───────────── */
static int win;
static int dirty = 1;
static int werkzeug = 0;      /* 0 Verschieben, 1 Drehen, 2 Groesse */
static int achse = 0;         /* 0 X, 1 Y, 2 Z, 3 alle */
static int schritt_nr = 3;
static const float SCHRITTE[5] = { 0.1f, 0.25f, 0.5f, 1.0f, 5.0f };
static const float WINKEL[5] = { 1.0f, 5.0f, 15.0f, 45.0f, 90.0f };
static int winkel_nr = 2;
static int fang = 1;            /* Raster-Fang fuer Maus und Skizze */
static int masse = 1;           /* Bemassung des gewaehlten Objekts */
static int hilfe_seite = 0;
static const char* const WERKZEUG_NAME[3] = { "Verschieben", "Drehen", "Groesse" };

static void strahl(int px, int py, V3* o, V3* d) {
    float x = (float)px - VW * 0.5f, y = VH * 0.5f - (float)py;
    V3 vor = v_mul(k_b, -1.0f);
    if (k_ortho) {
        *o = v_add(k_aug, v_add(v_mul(k_r, x / k_os), v_mul(k_u, y / k_os)));
        *d = vor;
    } else {
        *o = k_aug;
        *d = v_norm(v_add(v_add(v_mul(k_r, x / k_fl), v_mul(k_u, y / k_fl)), vor));
    }
}

/* Schnitt des Strahls mit der Ebene z = h; 0 wenn parallel/hinter dem Auge */
static int ebene_schnitt(int px, int py, float h, V3* p) {
    V3 o, d; strahl(px, py, &o, &d);
    if (f_abs(d.z) < 0.02f) return 0;
    float t = (h - o.z) / d.z;
    if (!k_ortho && t < 0) return 0;
    *p = v_add(o, v_mul(d, t));
    return 1;
}

static void auswahl_cyclus(void) {
    for (int k = 1; k <= OBJ_MAX; k++) {
        int i = (sel + k + OBJ_MAX) % OBJ_MAX;
        if (szene[i].benutzt) { sel = i; return; }
    }
}

static void einfuegen(int typ) {
    int i = objekt_neu(typ);
    if (i >= 0) sel = i;
}

static void loeschen(void) {
    if (sel >= 0) { szene[sel].benutzt = 0; sel = -1; auswahl_cyclus(); if (sel >= 0 && !szene[sel].benutzt) sel = -1; }
}

static void werkzeug_anwenden(int vorz) {
    if (sel < 0) return;
    struct obj* o = &szene[sel];
    float s = SCHRITTE[schritt_nr] * (float)vorz;
    float* pos[3] = { &o->pos.x, &o->pos.y, &o->pos.z };
    float* rot[3] = { &o->rot.x, &o->rot.y, &o->rot.z };
    float* gr[3]  = { &o->groesse.x, &o->groesse.y, &o->groesse.z };
    if (werkzeug == 0) {
        if (achse < 3) *pos[achse] += s;
    } else if (werkzeug == 1) {
        if (achse < 3) {
            *rot[achse] += WINKEL[winkel_nr] * (float)vorz;
            if (*rot[achse] >= 360.0f) *rot[achse] -= 360.0f;
            if (*rot[achse] < 0.0f) *rot[achse] += 360.0f;
        }
    } else {
        if (achse < 3) { *gr[achse] += s; if (*gr[achse] < 0.1f) *gr[achse] = 0.1f; }
        else { float f = vorz > 0 ? 1.1f : 1.0f / 1.1f; for (int k = 0; k < 3; k++) { *gr[k] *= f; if (*gr[k] < 0.1f) *gr[k] = 0.1f; } }
    }
}

static void ansicht_setzen(int nr) {
    ansicht_nr = nr;
    if (nr == 0) { k_gier = -50; k_nick = 30; k_ortho = 0; }
    else if (nr == 1) { k_gier = -90; k_nick = 0; k_ortho = 1; }
    else if (nr == 2) { k_gier = 0; k_nick = 0; k_ortho = 1; }
    else { k_gier = -90; k_nick = 89.9f; k_ortho = 1; }
}


/* ───────────── Rueckgaengig ───────────── */
#define UNDO_N 16
struct snap { struct obj o[OBJ_MAX]; int sel, marke; int zaehler[T_ANZ]; };
static struct snap undo_ring[UNDO_N];
static int undo_n = 0, undo_kopf = 0;
static char meldung[128];

static void melde(const char* t) { int i = 0; while (t[i] && i < 126) { meldung[i] = t[i]; i++; } meldung[i] = 0; }

static void snapshot(void) {
    struct snap* s = &undo_ring[undo_kopf];
    for (int i = 0; i < OBJ_MAX; i++) s->o[i] = szene[i];
    s->sel = sel; s->marke = marke;
    for (int i = 0; i < T_ANZ; i++) s->zaehler[i] = zaehler[i];
    undo_kopf = (undo_kopf + 1) % UNDO_N;
    if (undo_n < UNDO_N) undo_n++;
}

static void rueckgaengig(void) {
    if (undo_n == 0) { melde("Nichts rueckgaengig zu machen"); return; }
    undo_kopf = (undo_kopf + UNDO_N - 1) % UNDO_N; undo_n--;
    struct snap* s = &undo_ring[undo_kopf];
    for (int i = 0; i < OBJ_MAX; i++) szene[i] = s->o[i];
    sel = s->sel; marke = s->marke;
    for (int i = 0; i < T_ANZ; i++) zaehler[i] = s->zaehler[i];
    melde("Rueckgaengig");
}

/* ───────────── Speicher: Netz-Arena (dauerhaft) und CSG-Arbeitsspeicher ───────────── */
#define MA_SEITEN 2048        /* 8 MB fuer eigene Netze */
#define CA_SEITEN 6144        /* 24 MB Arbeitsspeicher fuer Boolesche Operationen */
static uint8_t* ma_basis;
static uint64_t ma_pos;
static int arenen_ok = 0;

static int arenen_sicher(void) {
    if (arenen_ok) return 1;
    ma_basis = (uint8_t*)sys_alloc(MA_SEITEN);
    uint8_t* ca = (uint8_t*)sys_alloc(CA_SEITEN);
    if (!ma_basis || !ca) return 0;
    csg_arena(ca, (uint64_t)CA_SEITEN * 4096);
    arenen_ok = 1;
    return 1;
}

static void* ma_alloc(uint64_t n) {
    n = (n + 15) & ~15ULL;
    if (ma_pos + n > (uint64_t)MA_SEITEN * 4096) return 0;
    void* r = ma_basis + ma_pos; ma_pos += n; return r;
}

/* Ergebnisnetz (Weltkoordinaten) -> dauerhaftes Netz. Die Ecken werden auf die
 * Umgebungsbox normiert (Mitte -> pos, Ausdehnung -> groesse), damit Drehen und
 * Groesse danach genauso wirken wie bei den Grundkoerpern. */
static struct mesh* netz_aus_erg(const struct csg_erg* e, V3* pos, V3* groesse) {
    D3 lo = e->v[0], hi = e->v[0];
    for (int i = 1; i < e->nv; i++) {
        D3 v = e->v[i];
        if (v.x < lo.x) lo.x = v.x; if (v.y < lo.y) lo.y = v.y; if (v.z < lo.z) lo.z = v.z;
        if (v.x > hi.x) hi.x = v.x; if (v.y > hi.y) hi.y = v.y; if (v.z > hi.z) hi.z = v.z;
    }
    double dx = hi.x - lo.x, dy = hi.y - lo.y, dz = hi.z - lo.z;
    if (dx < 1e-4) dx = 1; if (dy < 1e-4) dy = 1; if (dz < 1e-4) dz = 1;
    struct mesh* m = (struct mesh*)ma_alloc(sizeof(struct mesh));
    if (!m) return 0;
    m->nv = e->nv; m->nt = e->nt; m->ne = e->ne;
    m->v = (V3*)ma_alloc(sizeof(V3) * (uint64_t)e->nv);
    m->t = (uint32_t (*)[3])ma_alloc(sizeof(uint32_t) * 3 * (uint64_t)e->nt);
    m->e = (uint32_t (*)[2])ma_alloc(sizeof(uint32_t) * 2 * (uint64_t)(e->ne ? e->ne : 1));
    if (!m->v || !m->t || !m->e) return 0;
    for (int i = 0; i < e->nv; i++)
        m->v[i] = v3((float)((e->v[i].x - lo.x) / dx - 0.5), (float)((e->v[i].y - lo.y) / dy - 0.5), (float)((e->v[i].z - lo.z) / dz - 0.5));
    for (int i = 0; i < e->nt; i++) { m->t[i][0] = e->t[i][0]; m->t[i][1] = e->t[i][1]; m->t[i][2] = e->t[i][2]; }
    for (int i = 0; i < e->ne; i++) { m->e[i][0] = e->e[i][0]; m->e[i][1] = e->e[i][1]; }
    *pos = v3((float)((lo.x + hi.x) * 0.5), (float)((lo.y + hi.y) * 0.5), (float)((lo.z + hi.z) * 0.5));
    *groesse = v3((float)dx, (float)dy, (float)dz);
    return m;
}

/* ───────────── Boolesche Operationen ───────────── */
static D3* welt_dreiecke(const struct obj* o, int* nt) {
    const struct mesh* m = o->netz;
    float R[3][3]; drehmatrix(o->rot, R);
    D3* wv = (D3*)ca_alloc(sizeof(D3) * (uint64_t)m->nv);
    for (int i = 0; i < m->nv; i++) {
        float x = m->v[i].x * o->groesse.x, y = m->v[i].y * o->groesse.y, z = m->v[i].z * o->groesse.z;
        wv[i] = d3((double)(R[0][0] * x + R[0][1] * y + R[0][2] * z + o->pos.x),
                   (double)(R[1][0] * x + R[1][1] * y + R[1][2] * z + o->pos.y),
                   (double)(R[2][0] * x + R[2][1] * y + R[2][2] * z + o->pos.z));
    }
    D3* t = (D3*)ca_alloc(sizeof(D3) * 3 * (uint64_t)m->nt);
    for (int i = 0; i < m->nt; i++) { t[i * 3] = wv[m->t[i][0]]; t[i * 3 + 1] = wv[m->t[i][1]]; t[i * 3 + 2] = wv[m->t[i][2]]; }
    *nt = m->nt;
    return t;
}

static int objekt_slot(void) { for (int i = 0; i < OBJ_MAX; i++) if (!szene[i].benutzt) return i; return -1; }

static void objekt_aus_netz(const char* name, struct mesh* m, V3 pos, V3 groesse, uint32_t farbe) {
    int i = objekt_slot();
    if (i < 0) return;
    struct obj* o = &szene[i];
    o->benutzt = 1; o->typ = T_NETZ; o->nummer = 0; o->netz = m;
    int k = 0; while (name[k] && k < 18) { o->name[k] = name[k]; k++; } o->name[k] = 0;
    o->pos = pos; o->rot = v3(0, 0, 0); o->groesse = groesse; o->farbe = farbe;
    sel = i;
}

static void boolesch(int op) {
    if (marke < 0 || !szene[marke].benutzt) { melde("Erst Objekt A mit B merken"); return; }
    if (sel < 0 || !szene[sel].benutzt || sel == marke) { melde("Jetzt ein ANDERES Objekt B waehlen"); return; }
    melde("Rechne ..."); alles_zeichnen();
    if (!arenen_sicher()) { melde("Kein Speicher fuer Boolesche Operation"); return; }
    uint64_t t0 = sys_get_ticks();
    csg_reset();
    int na, nb;
    D3* ta = welt_dreiecke(&szene[marke], &na);
    D3* tb = welt_dreiecke(&szene[sel], &nb);
    struct csg_erg erg;
    int r = csg_boolesch(op, ta, na, tb, nb, &erg);
    if (r == -1) { melde("Zu komplex / Speicher voll - abgebrochen"); return; }
    if (r != 0) { melde("Leeres Ergebnis - nichts geaendert"); return; }
    V3 pos, gr;
    struct mesh* m = netz_aus_erg(&erg, &pos, &gr);
    if (!m) { melde("Netzspeicher voll"); return; }
    snapshot();
    uint32_t farbe = szene[marke].farbe;
    szene[marke].benutzt = 0; szene[sel].benutzt = 0; marke = -1;
    objekt_aus_netz(op == CSG_VEREINIGUNG ? "Vereinigung" : op == CSG_DIFFERENZ ? "Differenz" : "Schnitt", m, pos, gr, farbe);
    {
        char t[80]; int p = text_an(t, 0, op == CSG_VEREINIGUNG ? "Vereinigt" : op == CSG_DIFFERENZ ? "Differenz gebildet" : "Schnittmenge gebildet");
        p = text_an(t, p, " ("); p += sp_zahl(t + p, (int)((sys_get_ticks() - t0) * 10)); p = text_an(t, p, " ms, ");
        p += sp_zahl(t + p, m->nt); p = text_an(t, p, " Dreiecke)");
        melde(t);
    }
}

/* ───────────── Skizze und Extrusion ───────────── */
static int skizze = 0;                    /* 0 aus, 1 Punkte setzen, 2 Hoehe */
static double sk_x[64], sk_y[64];
static int sk_n = 0;
static float sk_cx = 0, sk_cy = 0;
static double sk_h = 2.0;
static struct { V3 ziel; float gier, nick, abst; int ortho, ansicht; } sk_kam;

static V3 vs_v[512];
static uint32_t vs_t[1024][3];
static uint32_t vs_e[1024][2];
static struct mesh vorschau = { 0, 0, 0, vs_v, vs_t, vs_e };
static struct obj vs_obj;
static int vs_ok = 0;

static void vorschau_bauen(void) {
    vs_ok = 0;
    if (!arenen_sicher()) return;
    csg_reset();
    struct csg_erg erg;
    if (csg_extrusion(sk_x, sk_y, sk_n, sk_h, &erg) != 0) return;
    if (erg.nv > 512 || erg.nt > 1024 || erg.ne > 1024) return;
    for (int i = 0; i < erg.nv; i++) vs_v[i] = v3((float)erg.v[i].x, (float)erg.v[i].y, (float)erg.v[i].z);
    for (int i = 0; i < erg.nt; i++) { vs_t[i][0] = erg.t[i][0]; vs_t[i][1] = erg.t[i][1]; vs_t[i][2] = erg.t[i][2]; }
    for (int i = 0; i < erg.ne; i++) { vs_e[i][0] = erg.e[i][0]; vs_e[i][1] = erg.e[i][1]; }
    vorschau.nv = erg.nv; vorschau.nt = erg.nt; vorschau.ne = erg.ne;
    vs_obj.benutzt = 1; vs_obj.typ = T_NETZ; vs_obj.netz = &vorschau;
    vs_obj.pos = v3(0, 0, 0); vs_obj.rot = v3(0, 0, 0); vs_obj.groesse = v3(1, 1, 1);
    vs_obj.farbe = 0x00F0A0C8;
    vs_ok = 1;
}

static void skizze_start(void) {
    sk_kam.ziel = k_ziel; sk_kam.gier = k_gier; sk_kam.nick = k_nick; sk_kam.abst = k_abst;
    sk_kam.ortho = k_ortho; sk_kam.ansicht = ansicht_nr;
    ansicht_setzen(3);
    k_ziel.z = 0;
    skizze = 1; sk_n = 0; sk_cx = sk_cy = 0; sk_h = 2.0; vs_ok = 0;
    melde("Skizze: Punkte setzen (Leertaste/Klick), Enter = fertig");
}

static void skizze_ende(void) {
    skizze = 0; vs_ok = 0;
    k_ziel = sk_kam.ziel; k_gier = sk_kam.gier; k_nick = sk_kam.nick; k_abst = sk_kam.abst;
    k_ortho = sk_kam.ortho; ansicht_nr = sk_kam.ansicht;
}

static float rasten(float v) { if (!fang) return v; float s = SCHRITTE[schritt_nr]; return (float)(w_floor((double)(v / s) + 0.5) * (double)s); }

static void skizze_punkt(float x, float y) {
    if (sk_n >= 64) { melde("Hoechstens 64 Punkte"); return; }
    if (sk_n > 0 && f_abs((float)sk_x[sk_n - 1] - x) < 1e-4f && f_abs((float)sk_y[sk_n - 1] - y) < 1e-4f) return;
    sk_x[sk_n] = (double)x; sk_y[sk_n] = (double)y; sk_n++;
}

static void skizze_fertig(void) {
    if (sk_n < 3) { melde("Mindestens 3 Punkte"); return; }
    if (csg_selbstschnitt(sk_x, sk_y, sk_n)) { melde("Die Skizze schneidet sich selbst"); return; }
    skizze = 2; vorschau_bauen();
    if (!vs_ok) { skizze = 1; melde("Skizze ungueltig (Flaeche null?)"); return; }
    melde("Hoehe mit + / - aendern, Enter = erzeugen");
}

static void extrusion_erzeugen(void) {
    if (!arenen_sicher()) { melde("Kein Speicher"); return; }
    csg_reset();
    struct csg_erg erg;
    if (csg_extrusion(sk_x, sk_y, sk_n, sk_h, &erg) != 0) { melde("Extrusion fehlgeschlagen"); return; }
    V3 pos, gr;
    struct mesh* m = netz_aus_erg(&erg, &pos, &gr);
    if (!m) { melde("Netzspeicher voll"); return; }
    if (objekt_slot() < 0) { melde("Zu viele Objekte"); return; }
    snapshot();
    objekt_aus_netz("Extrusion", m, pos, gr, PALETTE[(sk_n + 3) & 7]);
    skizze_ende();
    melde("Extrusion erzeugt");
}

/* true = Taste gehoert der Skizze (nicht weiterreichen) */
static int skizze_taste(int c) {
    int k = lc(c);
    if (c == 0x0B || c == 0x0C || k == 'w' || k == 'a' || k == 's' || k == 'd' || k == 'n' || k == 'i' || k == 'o' || c == '5' || c == '?' || c == '/') return 0;
    if (k == 't') { if (skizze == 1) eingabe_start(1); else eingabe_start(2); return 1; }
    if (skizze == 1) {
        float s = SCHRITTE[schritt_nr];
        if (c == KEY_LINKS) sk_cx -= s; else if (c == KEY_RECHTS) sk_cx += s;
        else if (c == KEY_HOCH) sk_cy += s; else if (c == KEY_RUNTER) sk_cy -= s;
        else if (c == ' ') skizze_punkt(rasten(sk_cx), rasten(sk_cy));
        else if (c == 10 || c == 13) skizze_fertig();
        else if (c == 8 || c == 0x7F) { if (sk_n > 0) sk_n--; }
        else if (c == 27) { skizze_ende(); melde("Skizze verworfen"); }
    } else if (skizze == 2) {
        float s = SCHRITTE[schritt_nr];
        if (c == '+' || c == '=') { sk_h += (double)s; if (d_abs(sk_h) < 1e-6) sk_h += (double)s; vorschau_bauen(); }
        else if (c == '-') { sk_h -= (double)s; if (d_abs(sk_h) < 1e-6) sk_h -= (double)s; vorschau_bauen(); }
        else if (c == 10 || c == 13) extrusion_erzeugen();
        else if (c == 27) { skizze = 1; vs_ok = 0; melde("Zurueck zur Skizze"); }
    }
    return 1;
}

static void marker(V3 w, uint32_t farbe) {
    float x, y, kk;
    V3 c = cam_von_welt(w);
    if (!projiziere(c, &x, &y, &kk)) return;
    int px = (int)x, py = (int)y;
    for (int dy = -2; dy <= 2; dy++) for (int dx = -2; dx <= 2; dx++) {
        int X = px + dx, Y = py + dy;
        if (X >= 0 && Y >= 0 && X < VW && Y < VH) bild[Y * VW + X] = farbe;
    }
}

static void skizze_vorschau_zeichnen(void) {
    if (skizze == 2 && vs_ok) objekt_flaechen(&vs_obj, 0);
}

static void skizze_zeichnen(void) {
    if (!skizze) return;
    if (skizze == 2 && vs_ok) objekt_kanten(&vs_obj, 1);
    uint32_t f = rgb(220, 0, 160);
    for (int i = 0; i + 1 < sk_n; i++) {
        double ddx = sk_x[i + 1] - sk_x[i], ddy = sk_y[i + 1] - sk_y[i];
        label_setzen(v3((float)(sk_x[i] + sk_x[i + 1]) * 0.5f, (float)(sk_y[i] + sk_y[i + 1]) * 0.5f, 0), (float)__builtin_sqrt(ddx * ddx + ddy * ddy));
    }
    for (int i = 0; i + 1 < sk_n; i++)
        linie_cam(cam_von_welt(v3((float)sk_x[i], (float)sk_y[i], 0)), cam_von_welt(v3((float)sk_x[i + 1], (float)sk_y[i + 1], 0)), f, 0, 1.0f);
    if (skizze == 2 && sk_n > 2)
        linie_cam(cam_von_welt(v3((float)sk_x[sk_n - 1], (float)sk_y[sk_n - 1], 0)), cam_von_welt(v3((float)sk_x[0], (float)sk_y[0], 0)), f, 0, 1.0f);
    for (int i = 0; i < sk_n; i++) marker(v3((float)sk_x[i], (float)sk_y[i], 0), i == 0 ? rgb(0, 160, 0) : f);
    if (skizze == 1) {
        float cx = rasten(sk_cx), cy = rasten(sk_cy);
        V3 c = v3(cx, cy, 0);
        if (sk_n > 0) {
            linie_cam(cam_von_welt(v3((float)sk_x[sk_n - 1], (float)sk_y[sk_n - 1], 0)), cam_von_welt(c), rgb(150, 150, 150), 0, 1.0f);
            double ddx = (double)cx - sk_x[sk_n - 1], ddy = (double)cy - sk_y[sk_n - 1];
            if (ddx != 0 || ddy != 0)
                label_setzen(v3((cx + (float)sk_x[sk_n - 1]) * 0.5f, (cy + (float)sk_y[sk_n - 1]) * 0.5f, 0), (float)__builtin_sqrt(ddx * ddx + ddy * ddy));
        }
        float g = 0.4f;
        linie_cam(cam_von_welt(v3(cx - g, cy, 0)), cam_von_welt(v3(cx + g, cy, 0)), rgb(0, 0, 0), 0, 1.0f);
        linie_cam(cam_von_welt(v3(cx, cy - g, 0)), cam_von_welt(v3(cx, cy + g, 0)), rgb(0, 0, 0), 0, 1.0f);
    }
}


/* ───────────── Bemassung ───────────── */
struct label { int x, y; char t[16]; };
#define LAB_MAX 96
static struct label lab[LAB_MAX];

static void label_setzen(V3 w, float v) {
    if (lab_n >= LAB_MAX) return;
    float x, y, k;
    if (!projiziere(cam_von_welt(w), &x, &y, &k)) return;
    int ix = (int)x, iy = (int)y;
    if (ix < -100 || iy < -100 || ix > VW + 100 || iy > VH + 100) return;
    lab[lab_n].x = ix; lab[lab_n].y = iy;
    w_dtoa(lab[lab_n].t, (double)v, 2, 1);
    lab_n++;
}

static void obj_aabb(const struct obj* o, V3* lo, V3* hi) {
    const struct mesh* m = o->netz;
    float R[3][3]; drehmatrix(o->rot, R);
    *lo = v3(1e30f, 1e30f, 1e30f); *hi = v3(-1e30f, -1e30f, -1e30f);
    for (int i = 0; i < m->nv; i++) {
        float x = m->v[i].x * o->groesse.x, y = m->v[i].y * o->groesse.y, z = m->v[i].z * o->groesse.z;
        V3 w = v3(R[0][0] * x + R[0][1] * y + R[0][2] * z + o->pos.x,
                  R[1][0] * x + R[1][1] * y + R[1][2] * z + o->pos.y,
                  R[2][0] * x + R[2][1] * y + R[2][2] * z + o->pos.z);
        if (w.x < lo->x) lo->x = w.x; if (w.y < lo->y) lo->y = w.y; if (w.z < lo->z) lo->z = w.z;
        if (w.x > hi->x) hi->x = w.x; if (w.y > hi->y) hi->y = w.y; if (w.z > hi->z) hi->z = w.z;
    }
}

static void masslinie(V3 a, V3 b, V3 ea, V3 eb) {
    uint32_t f = rgb(0, 40, 170);
    linie_cam(cam_von_welt(a), cam_von_welt(b), f, 0, 1.0f);
    linie_cam(cam_von_welt(ea), cam_von_welt(a), rgb(110, 130, 200), 0, 1.0f);   /* Hilfslinien */
    linie_cam(cam_von_welt(eb), cam_von_welt(b), rgb(110, 130, 200), 0, 1.0f);
    marker(a, f); marker(b, f);
    label_setzen(v3((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, (a.z + b.z) * 0.5f), v_len(v_sub(b, a)));
}

static void masse_zeichnen(void) {
    if (!masse || sel < 0 || !szene[sel].benutzt || skizze) return;
    V3 lo, hi; obj_aabb(&szene[sel], &lo, &hi);
    float d = 0.25f + k_abst * 0.03f;
    /* X: vor dem Koerper, am Boden des Koerpers */
    masslinie(v3(lo.x, lo.y - d, lo.z), v3(hi.x, lo.y - d, lo.z), v3(lo.x, lo.y, lo.z), v3(hi.x, lo.y, lo.z));
    /* Y: rechts neben dem Koerper */
    masslinie(v3(hi.x + d, lo.y, lo.z), v3(hi.x + d, hi.y, lo.z), v3(hi.x, lo.y, lo.z), v3(hi.x, hi.y, lo.z));
    /* Z: an der linken vorderen Kante */
    masslinie(v3(lo.x - d, lo.y - d, lo.z), v3(lo.x - d, lo.y - d, hi.z), v3(lo.x, lo.y - d, lo.z), v3(lo.x, lo.y - d, hi.z));
}

static void labels_zeichnen(void) {
    for (int i = 0; i < lab_n; i++) {
        int w = (int)w95_strlen(lab[i].t) * 8 + 4;
        int x = lab[i].x - w / 2, y = lab[i].y - 8;
        if (x < 0) x = 0; if (x + w > VW) x = VW - w;
        if (y < 0) y = 0; if (y + 16 > VH) y = VH - 16;
        gfx_fill_rect(win, x, y + LH, w, 16, rgb(255, 255, 225));
        gfx_draw_rect(win, x, y + LH, w, 16, rgb(0, 40, 170));
        gfx_draw_text(win, x + 2, y + LH, lab[i].t, rgb(0, 40, 170));
    }
}

/* ───────────── Zahleneingabe ───────────── */
static char dateiname[16];
static int d_aktion;
static int ein_aktiv = 0, ein_modus = 0, ein_n = 0;
static char ein_buf[40];
static char ein_label[48];

static void eingabe_start(int modus_) {
    ein_modus = modus_; ein_n = 0; ein_buf[0] = 0; ein_aktiv = 1;
    int p = 0;
    if (modus_ == 3) {
        p = text_an(ein_label, 0, d_aktion == 1 ? "Speichern als (EIGENE\\NAME.CAD)" : d_aktion == 2 ? "Oeffnen (EIGENE\\NAME.CAD)" :
                                  d_aktion == 3 ? "STL-Export (NAME.STL)" : "OBJ-Export (NAME.OBJ)");
        ein_label[p] = 0;
        for (int i = 0; dateiname[i]; i++) ein_buf[ein_n++] = dateiname[i];
        ein_buf[ein_n] = 0;
        return;
    }
    if (modus_ == 1) p = text_an(ein_label, 0, "Punkt  x y");
    else if (modus_ == 2) p = text_an(ein_label, 0, "Hoehe");
    else {
        const struct obj* o = &szene[sel];
        static const char* const W[3] = { "Position", "Drehung (Grad)", "Groesse" };
        p = text_an(ein_label, 0, W[werkzeug]);
        const V3 v3w = werkzeug == 0 ? o->pos : werkzeug == 1 ? o->rot : o->groesse;
        if (achse < 3) {
            p = text_an(ein_label, p, achse == 0 ? " X" : achse == 1 ? " Y" : " Z");
            p = text_an(ein_label, p, " (jetzt "); char t[16];
            w_dtoa(t, (double)(achse == 0 ? v3w.x : achse == 1 ? v3w.y : v3w.z), 3, 1); p = text_an(ein_label, p, t); p = text_an(ein_label, p, ")");
        } else p = text_an(ein_label, p, "  x y z (1 Zahl = alle)");
    }
    ein_label[p] = 0;
}

static int ein_parse(const char* t, double* out, int max) {
    int n = 0;
    const char* p = t;
    while (*p && n < max) {
        while (*p == ' ') p++;
        if (!*p) break;
        const char* e = p;
        double v = w_strtod(p, &e);
        if (e == p) { p++; continue; }
        out[n++] = v; p = e;
    }
    return n;
}

static void datei_ausfuehren(void);
static void eingabe_anwenden(void) {
    if (ein_modus == 3) {
        if (ein_n == 0) { melde("Kein Dateiname"); return; }
        int i = 0; while (ein_buf[i] && i < 12) { dateiname[i] = ein_buf[i]; i++; } dateiname[i] = 0;
        datei_ausfuehren();
        return;
    }
    double v[3]; int k = ein_parse(ein_buf, v, 3);
    if (k == 0) { melde("Keine Zahl eingegeben"); return; }
    if (ein_modus == 1) {
        if (k < 2) { melde("Zwei Zahlen: x y"); return; }
        skizze_punkt((float)v[0], (float)v[1]); sk_cx = (float)v[0]; sk_cy = (float)v[1];
    } else if (ein_modus == 2) {
        if (d_abs(v[0]) < 1e-6) { melde("Hoehe darf nicht 0 sein"); return; }
        sk_h = v[0]; vorschau_bauen();
    } else {
        if (sel < 0 || !szene[sel].benutzt) return;
        snapshot();
        struct obj* o = &szene[sel];
        float* feld[3];
        if (werkzeug == 0) { feld[0] = &o->pos.x; feld[1] = &o->pos.y; feld[2] = &o->pos.z; }
        else if (werkzeug == 1) { feld[0] = &o->rot.x; feld[1] = &o->rot.y; feld[2] = &o->rot.z; }
        else { feld[0] = &o->groesse.x; feld[1] = &o->groesse.y; feld[2] = &o->groesse.z; }
        if (achse < 3) *feld[achse] = (float)v[0];
        else for (int i = 0; i < 3; i++) { if (k == 1) *feld[i] = (float)v[0]; else if (i < k) *feld[i] = (float)v[i]; }
        if (werkzeug == 1) for (int i = 0; i < 3; i++) { float* r = feld[i]; while (*r >= 360.0f) *r -= 360.0f; while (*r < 0.0f) *r += 360.0f; }
        if (werkzeug == 2) for (int i = 0; i < 3; i++) if (*feld[i] < 0.01f) *feld[i] = 0.01f;
    }
}

static void eingabe_taste(int c) {
    if (c == 27) { ein_aktiv = 0; return; }
    if (c == 10 || c == 13) { ein_aktiv = 0; eingabe_anwenden(); return; }
    if (c == 8 || c == 0x7F) { if (ein_n > 0) ein_buf[--ein_n] = 0; return; }
    if (ein_modus == 3) {
        if (c >= 'a' && c <= 'z') c -= 32;
        if (((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || c == '_' || c == '-') && ein_n < 12) { ein_buf[ein_n++] = (char)c; ein_buf[ein_n] = 0; }
        return;
    }
    if (((c >= '0' && c <= '9') || c == '.' || c == ',' || c == '-' || c == '+' || c == ' ') && ein_n < 38) {
        ein_buf[ein_n++] = (char)c; ein_buf[ein_n] = 0;
    }
}


/* ───────────── Dateien: eigenes Format (.CAD), STL, OBJ ───────────── */
/*
 * .CAD (little-endian):
 *   "W95CAD1\0", u32 Version(1), u32 nObjekte, u32 nNetze,
 *   Kamera: f32 ziel.xyz, gier, nick, abst, u32 ortho
 *   je Objekt (72 Byte): u32 typ, nummer, farbe, i32 netzIndex(-1 = Grundkoerper),
 *                        char name[20], f32 pos[3], rot[3], groesse[3]
 *   je Netz: u32 nv, nt, ne; f32 v[nv*3]; u32 t[nt*3]; u32 e[ne*2]
 * STL: binaer, Weltkoordinaten, Z oben (Einheit = Szeneneinheit).
 * OBJ: Text, Weltkoordinaten, Z oben, je Objekt eine Gruppe "o".
 */
#define ALT_ORDNER "C:\\WIN95OS\\CAD"    /* bis v0.3.4 gespeichert; wird nur noch gelesen */
static int dmenu = 0;                 /* Datei-Menue wartet auf eine Taste */
static int exp_nur_sel = 0;           /* Export: nur das gewaehlte Objekt */
#define DATEI_MAX (20u << 20)         /* groesste lesbare Datei: 20 MB */

static void pfad_in(char* out, const char* ordner, const char* ext) {
    int p = text_an(out, 0, ordner);
    if (p > 0 && out[p - 1] != '\\') p = text_an(out, p, "\\");
    p = text_an(out, p, dateiname);
    p = text_an(out, p, ".");
    text_an(out, p, ext);
}
static void pfad_bauen(char* out, const char* ext) { pfad_in(out, eigene_ordner(), ext); }

/* ganze Datei schreiben (vorhandene wird ersetzt); 0 = ok */
static int datei_schreiben(const char* pfad, const uint8_t* buf, uint64_t n) {
    file_delete(pfad);
    if (file_create(pfad) != 0) return -1;
    int fd = file_open(pfad);
    if (fd < 0) return -1;
    uint64_t pos = 0;
    while (pos < n) {
        uint64_t c = n - pos; if (c > 32768) c = 32768;
        int w = file_write(fd, buf + pos, (size_t)c);
        if (w <= 0) { file_close(fd); return -1; }
        pos += (uint64_t)w;
    }
    file_close(fd);
    return 0;
}

/* ganze Datei lesen -> Arena; Rueckgabe Laenge oder -1 */
static int64_t datei_lesen(const char* pfad, uint8_t** out) {
    int fd = file_open(pfad);
    if (fd < 0) return -1;
    uint8_t* buf = (uint8_t*)ca_alloc(DATEI_MAX + 16);
    if (ca_voll) { file_close(fd); return -2; }
    uint64_t n = 0;
    for (;;) {
        int r = file_read(fd, buf + n, 32768);
        if (r <= 0) break;
        n += (uint64_t)r;
        if (n > DATEI_MAX) { file_close(fd); return -2; }
    }
    file_close(fd);
    *out = buf;
    return (int64_t)n;
}

struct wr { uint8_t* b; uint64_t n; };
static void w_u32(struct wr* w, uint32_t v) { for (int i = 0; i < 4; i++) w->b[w->n++] = (uint8_t)(v >> (8 * i)); }
static void w_f32(struct wr* w, float f) { union { float f; uint32_t u; } c; c.f = f; w_u32(w, c.u); }

struct rd { const uint8_t* b; uint64_t n, p; int fehler; };
static uint32_t r_u32(struct rd* r) {
    if (r->p + 4 > r->n) { r->fehler = 1; return 0; }
    uint32_t v = 0; for (int i = 0; i < 4; i++) v |= (uint32_t)r->b[r->p + i] << (8 * i);
    r->p += 4; return v;
}
static float r_f32(struct rd* r) { union { float f; uint32_t u; } c; c.u = r_u32(r); return c.f; }
/* Reihenfolge der Auswertung von Funktionsargumenten ist in C nicht festgelegt -> nie r_f32 in v3(...) schachteln */
static V3 r_v3(struct rd* r) { V3 v; v.x = r_f32(r); v.y = r_f32(r); v.z = r_f32(r); return v; }

static int datei_speichern(void) {
    if (!arenen_sicher()) return -3;
    csg_reset();
    const struct mesh* netze_l[OBJ_MAX]; int nm = 0, no = 0;
    int idx[OBJ_MAX];
    for (int i = 0; i < OBJ_MAX; i++) {
        idx[i] = -1;
        if (!szene[i].benutzt) continue;
        no++;
        if (szene[i].typ == T_NETZ) {
            int j; for (j = 0; j < nm; j++) if (netze_l[j] == szene[i].netz) break;
            if (j == nm) netze_l[nm++] = szene[i].netz;
            idx[i] = j;
        }
    }
    uint64_t gesamt = 8 + 12 + 28 + (uint64_t)no * 72;
    for (int j = 0; j < nm; j++) gesamt += 12 + 12ULL * netze_l[j]->nv + 12ULL * netze_l[j]->nt + 8ULL * netze_l[j]->ne;
    if (gesamt > DATEI_MAX) return -2;
    struct wr w; w.b = (uint8_t*)ca_alloc(gesamt + 16); w.n = 0;
    if (ca_voll) return -2;
    const char* mg = "W95CAD1"; for (int i = 0; i < 8; i++) w.b[w.n++] = (uint8_t)mg[i];
    w_u32(&w, 1); w_u32(&w, (uint32_t)no); w_u32(&w, (uint32_t)nm);
    w_f32(&w, k_ziel.x); w_f32(&w, k_ziel.y); w_f32(&w, k_ziel.z);
    w_f32(&w, k_gier); w_f32(&w, k_nick); w_f32(&w, k_abst); w_u32(&w, (uint32_t)k_ortho);
    for (int i = 0; i < OBJ_MAX; i++) {
        if (!szene[i].benutzt) continue;
        const struct obj* o = &szene[i];
        w_u32(&w, (uint32_t)o->typ); w_u32(&w, (uint32_t)o->nummer); w_u32(&w, o->farbe); w_u32(&w, (uint32_t)idx[i]);
        for (int k = 0; k < 20; k++) w.b[w.n++] = (uint8_t)(k < 19 ? o->name[k] : 0);
        w_f32(&w, o->pos.x); w_f32(&w, o->pos.y); w_f32(&w, o->pos.z);
        w_f32(&w, o->rot.x); w_f32(&w, o->rot.y); w_f32(&w, o->rot.z);
        w_f32(&w, o->groesse.x); w_f32(&w, o->groesse.y); w_f32(&w, o->groesse.z);
    }
    for (int j = 0; j < nm; j++) {
        const struct mesh* m = netze_l[j];
        w_u32(&w, (uint32_t)m->nv); w_u32(&w, (uint32_t)m->nt); w_u32(&w, (uint32_t)m->ne);
        for (int i = 0; i < m->nv; i++) { w_f32(&w, m->v[i].x); w_f32(&w, m->v[i].y); w_f32(&w, m->v[i].z); }
        for (int i = 0; i < m->nt; i++) { w_u32(&w, m->t[i][0]); w_u32(&w, m->t[i][1]); w_u32(&w, m->t[i][2]); }
        for (int i = 0; i < m->ne; i++) { w_u32(&w, m->e[i][0]); w_u32(&w, m->e[i][1]); }
    }
    char pfad[360]; pfad_bauen(pfad, "CAD");
    return datei_schreiben(pfad, w.b, w.n);
}

static char start_pfad[264];          /* per Doppelklick uebergebene Datei */
static char gelesen[360];           /* zuletzt geoeffneter Pfad, fuer die Meldung */
static int datei_oeffnen(void) {
    if (!arenen_sicher()) return -3;
    csg_reset();
    char pfad[360]; pfad_bauen(pfad, "CAD");
    { struct dir_eintrag st; if (file_stat(pfad, &st) != 0) { char alt[360]; pfad_in(alt, ALT_ORDNER, "CAD"); if (file_stat(alt, &st) == 0) pfad_in(pfad, ALT_ORDNER, "CAD"); } }
    if (start_pfad[0]) { int k = 0; while (start_pfad[k] && k < 262) { pfad[k] = start_pfad[k]; k++; } pfad[k] = 0; start_pfad[0] = 0; }
    text_an(gelesen, 0, pfad);
    uint8_t* buf; int64_t len = datei_lesen(pfad, &buf);
    if (len == -1) return -1;
    if (len < 0) return -2;
    struct rd r = { buf, (uint64_t)len, 0, 0 };
    const char* mg = "W95CAD1";
    for (int i = 0; i < 8; i++) if (r.b[i] != (uint8_t)mg[i]) return -4;
    r.p = 8;
    if (r_u32(&r) != 1) return -4;
    uint32_t no = r_u32(&r), nm = r_u32(&r);
    if (no > OBJ_MAX || nm > OBJ_MAX) return -4;
    V3 kz = r_v3(&r);
    float kg = r_f32(&r); float kn = r_f32(&r); float ka = r_f32(&r); uint32_t ko = r_u32(&r);
    struct obj neu[OBJ_MAX]; int nidx[OBJ_MAX];
    for (int i = 0; i < OBJ_MAX; i++) { neu[i].benutzt = 0; nidx[i] = -1; }
    for (uint32_t i = 0; i < no; i++) {
        struct obj* o = &neu[i];
        o->benutzt = 1;
        o->typ = (int)r_u32(&r);
        o->nummer = (int)r_u32(&r);
        o->farbe = r_u32(&r);
        nidx[i] = (int)r_u32(&r);
        for (int k = 0; k < 20; k++) { if (r.p >= r.n) { r.fehler = 1; break; } o->name[k] = (char)r.b[r.p++]; }
        o->name[19] = 0;
        o->pos = r_v3(&r);
        o->rot = r_v3(&r);
        o->groesse = r_v3(&r);
        if (o->typ < 0 || o->typ > T_NETZ) return -4;
        if (o->typ == T_NETZ ? (nidx[i] < 0 || nidx[i] >= (int)nm) : 0) return -4;
        o->netz = o->typ == T_NETZ ? 0 : &netze[o->typ];
    }
    struct mesh* mm[OBJ_MAX];
    uint64_t ma_alt = ma_pos;
    for (uint32_t j = 0; j < nm && !r.fehler; j++) {
        uint32_t nv = r_u32(&r), nt = r_u32(&r), ne = r_u32(&r);
        if (nv > CSG_MAXV || nt > CSG_MAXT || ne > 4 * CSG_MAXV || nv == 0) { ma_pos = ma_alt; return -4; }
        if (r.p + 12ULL * nv + 12ULL * nt + 8ULL * ne > r.n) { ma_pos = ma_alt; return -4; }
        struct mesh* m = (struct mesh*)ma_alloc(sizeof(struct mesh));
        if (!m) { ma_pos = ma_alt; return -5; }
        m->nv = (int)nv; m->nt = (int)nt; m->ne = (int)ne;
        m->v = (V3*)ma_alloc(sizeof(V3) * nv);
        m->t = (uint32_t (*)[3])ma_alloc(12ULL * nt);
        m->e = (uint32_t (*)[2])ma_alloc(8ULL * (ne ? ne : 1));
        if (!m->v || !m->t || !m->e) { ma_pos = ma_alt; return -5; }
        for (uint32_t i = 0; i < nv; i++) m->v[i] = r_v3(&r);
        for (uint32_t i = 0; i < nt; i++) for (int k = 0; k < 3; k++) { m->t[i][k] = r_u32(&r); if (m->t[i][k] >= nv) r.fehler = 1; }
        for (uint32_t i = 0; i < ne; i++) for (int k = 0; k < 2; k++) { m->e[i][k] = r_u32(&r); if (m->e[i][k] >= nv) r.fehler = 1; }
        mm[j] = m;
    }
    if (r.fehler) { ma_pos = ma_alt; return -4; }
    for (uint32_t i = 0; i < no; i++) if (neu[i].typ == T_NETZ) neu[i].netz = mm[nidx[i]];
    snapshot();
    for (int i = 0; i < OBJ_MAX; i++) szene[i] = neu[i];
    for (int i = 0; i < T_ANZ; i++) zaehler[i] = 0;
    for (int i = 0; i < OBJ_MAX; i++) if (szene[i].benutzt && szene[i].typ < T_ANZ && szene[i].nummer > zaehler[szene[i].typ]) zaehler[szene[i].typ] = szene[i].nummer;
    sel = -1; marke = -1;
    k_ziel = kz; k_gier = kg; k_nick = kn; k_abst = ka; k_ortho = (int)ko; ansicht_nr = 0;
    return 0;
}

/* Welt-Ecken eines Objekts (Arena) */
static V3* welt_ecken(const struct obj* o) {
    const struct mesh* m = o->netz;
    float R[3][3]; drehmatrix(o->rot, R);
    V3* wv = (V3*)ca_alloc(sizeof(V3) * (uint64_t)m->nv);
    for (int i = 0; i < m->nv; i++) {
        float x = m->v[i].x * o->groesse.x, y = m->v[i].y * o->groesse.y, z = m->v[i].z * o->groesse.z;
        wv[i] = v3(R[0][0] * x + R[0][1] * y + R[0][2] * z + o->pos.x,
                   R[1][0] * x + R[1][1] * y + R[1][2] * z + o->pos.y,
                   R[2][0] * x + R[2][1] * y + R[2][2] * z + o->pos.z);
    }
    return wv;
}

static int exp_nimmt(int i) { return szene[i].benutzt && (!exp_nur_sel || i == sel); }

static int datei_stl(void) {
    if (!arenen_sicher()) return -3;
    csg_reset();
    uint64_t nt = 0;
    for (int i = 0; i < OBJ_MAX; i++) if (exp_nimmt(i)) nt += (uint64_t)szene[i].netz->nt;
    if (nt == 0) return -6;
    uint64_t gesamt = 84 + 50 * nt;
    if (gesamt > DATEI_MAX) return -2;
    struct wr w; w.b = (uint8_t*)ca_alloc(gesamt + 16); w.n = 0;
    if (ca_voll) return -2;
    const char* kopf = "Win95OS CAD binary STL";
    for (int i = 0; i < 80; i++) w.b[w.n++] = (uint8_t)(i < 22 ? kopf[i] : 0);
    w_u32(&w, (uint32_t)nt);
    for (int i = 0; i < OBJ_MAX; i++) {
        if (!exp_nimmt(i)) continue;
        const struct mesh* m = szene[i].netz;
        V3* wv = welt_ecken(&szene[i]);
        if (ca_voll) return -2;
        for (int t = 0; t < m->nt; t++) {
            V3 a = wv[m->t[t][0]], b = wv[m->t[t][1]], c = wv[m->t[t][2]];
            V3 n = v_norm(v_cross(v_sub(b, a), v_sub(c, a)));
            w_f32(&w, n.x); w_f32(&w, n.y); w_f32(&w, n.z);
            w_f32(&w, a.x); w_f32(&w, a.y); w_f32(&w, a.z);
            w_f32(&w, b.x); w_f32(&w, b.y); w_f32(&w, b.z);
            w_f32(&w, c.x); w_f32(&w, c.y); w_f32(&w, c.z);
            w.b[w.n++] = 0; w.b[w.n++] = 0;
        }
    }
    char pfad[360]; pfad_bauen(pfad, "STL");
    return datei_schreiben(pfad, w.b, w.n);
}

static uint64_t t_zahl(uint8_t* b, uint64_t n, double v) { char t[40]; int l = w_dtoa(t, v, 5, 1); for (int i = 0; i < l; i++) b[n++] = (uint8_t)t[i]; return n; }
static uint64_t t_text(uint8_t* b, uint64_t n, const char* s) { while (*s) b[n++] = (uint8_t)*s++; return n; }

static int datei_obj(void) {
    if (!arenen_sicher()) return -3;
    csg_reset();
    uint64_t nv = 0, nt = 0; int no = 0;
    for (int i = 0; i < OBJ_MAX; i++) if (exp_nimmt(i)) { nv += (uint64_t)szene[i].netz->nv; nt += (uint64_t)szene[i].netz->nt; no++; }
    if (no == 0) return -6;
    uint64_t gesamt = 64 + (uint64_t)no * 48 + nv * 64 + nt * 40;
    if (gesamt > DATEI_MAX) return -2;
    uint8_t* b = (uint8_t*)ca_alloc(gesamt + 16);
    if (ca_voll) return -2;
    uint64_t n = 0;
    n = t_text(b, n, "# Win95OS CAD (Z oben)\n");
    uint64_t basis = 1;
    for (int i = 0; i < OBJ_MAX; i++) {
        if (!exp_nimmt(i)) continue;
        const struct mesh* m = szene[i].netz;
        V3* wv = welt_ecken(&szene[i]);
        if (ca_voll) return -2;
        n = t_text(b, n, "o "); n = t_text(b, n, szene[i].name);
        if (szene[i].typ != T_NETZ) { char t[12]; sp_zahl(t, szene[i].nummer); n = t_text(b, n, "_"); n = t_text(b, n, t); }
        n = t_text(b, n, "\n");
        for (int k = 0; k < m->nv; k++) {
            n = t_text(b, n, "v "); n = t_zahl(b, n, (double)wv[k].x); n = t_text(b, n, " ");
            n = t_zahl(b, n, (double)wv[k].y); n = t_text(b, n, " "); n = t_zahl(b, n, (double)wv[k].z); n = t_text(b, n, "\n");
        }
        for (int k = 0; k < m->nt; k++) {
            char t[16];
            n = t_text(b, n, "f ");
            for (int c = 0; c < 3; c++) { sp_zahl(t, (int)(basis + m->t[k][c])); n = t_text(b, n, t); n = t_text(b, n, c < 2 ? " " : "\n"); }
        }
        basis += (uint64_t)m->nv;
    }
    char pfad[360]; pfad_bauen(pfad, "OBJ");
    return datei_schreiben(pfad, b, n);
}

static void datei_ausfuehren(void) {
    char pfad[360]; const char* ext = d_aktion == 1 || d_aktion == 2 ? "CAD" : d_aktion == 3 ? "STL" : "OBJ";
    pfad_bauen(pfad, ext);
    melde("Arbeite ..."); alles_zeichnen();
    int r = d_aktion == 1 ? datei_speichern() : d_aktion == 2 ? datei_oeffnen() : d_aktion == 3 ? datei_stl() : datei_obj();
    if (d_aktion == 2 && (r == 0 || r == -4)) text_an(pfad, 0, gelesen);
    char t[400]; int p = 0;
    if (r == 0) {
        p = text_an(t, 0, d_aktion == 1 ? "Gespeichert: " : d_aktion == 2 ? "Geoeffnet: " : "Exportiert: ");
        p = text_an(t, p, pfad);
    } else {
        p = text_an(t, 0, r == -1 ? "Datei nicht gefunden: " : r == -2 ? "Zu gross / Speicher voll: " : r == -3 ? "Kein Speicher: " :
                          r == -4 ? "Keine gueltige CAD-Datei: " : r == -5 ? "Netzspeicher voll: " : r == -6 ? "Nichts zu exportieren: " : "Fehler beim Schreiben: ");
        p = text_an(t, p, pfad);
    }
    t[p] = 0;
    melde(t);
}

static void datei_menue_taste(int c) {
    int k = lc(c);
    dmenu = 0;
    if (c == 27) return;
    if (k == 'n') { snapshot(); for (int i = 0; i < OBJ_MAX; i++) szene[i].benutzt = 0; sel = marke = -1; for (int i = 0; i < T_ANZ; i++) zaehler[i] = 0; melde("Neue Szene (Q macht rueckgaengig)"); return; }
    if (k == 'a') { exp_nur_sel = !exp_nur_sel; melde(exp_nur_sel ? "Export: nur das gewaehlte Objekt" : "Export: alle Objekte"); return; }
    if (k == 's') d_aktion = 1; else if (k == 'o') d_aktion = 2; else if (k == 't') d_aktion = 3; else if (k == 'b') d_aktion = 4; else return;
    eingabe_start(3);
}

/* ───────────── Oberflaeche ───────────── */
static const char* const ANSICHT_NAME[4] = { "Perspektive", "Vorne", "Rechts", "Oben" };
static const char* const MODUS_NAME[3] = { "Draht", "Flaechen", "Flaechen+Kanten" };

static void zahl(char* buf, float v) { w_dtoa(buf, (double)v, 2, 1); }


static void zeile3(int y, const char* label, V3 v, int x0) {
    char buf[64]; int p = text_an(buf, 0, label);
    char t[24];
    zahl(t, v.x); p = text_an(buf, p, t); p = text_an(buf, p, " ");
    zahl(t, v.y); p = text_an(buf, p, t); p = text_an(buf, p, " ");
    zahl(t, v.z); p = text_an(buf, p, t);
    gfx_draw_text(win, x0, y, buf, COLOR_BLACK);
}

#define LISTE_ZEILEN 6
/* Erster sichtbarer Eintrag der Objektliste (so, dass die Auswahl sichtbar bleibt) */
static int liste_start(void) {
    int pos = 0, n = 0;
    for (int i = 0; i < OBJ_MAX; i++) if (szene[i].benutzt) { if (i == sel) pos = n; n++; }
    int st = pos - (LISTE_ZEILEN - 1);
    if (st < 0) st = 0;
    return st;
}

static void panel_zeichnen(void) {
    int x0 = VW;
    gfx_fill_rect(win, x0, LH, PANEL_B, KLIENT_H - LH, COLOR_GREY);
    gfx_draw_bevel(win, x0, LH, PANEL_B, KLIENT_H - LH, 0);
    gfx_draw_text(win, x0 + 6, LH + 4, "Objekte", COLOR_NAVY);
    int y = LH + 22;
    int n = 0, st = liste_start(), skip = st;
    for (int i = 0; i < OBJ_MAX && n < LISTE_ZEILEN; i++) {
        if (!szene[i].benutzt) continue;
        if (skip > 0) { skip--; continue; }
        char buf[32]; int p = 0;
        if (i == marke) buf[p++] = 'A';
        p = text_an(buf, p, szene[i].name);
        if (szene[i].typ != T_NETZ) { buf[p++] = ' '; p += sp_zahl(buf + p, szene[i].nummer); buf[p] = 0; }
        if (i == sel) {
            gfx_fill_rect(win, x0 + 4, y - 1, PANEL_B - 8, 16, COLOR_NAVY);
            gfx_draw_text(win, x0 + 8, y, buf, COLOR_WHITE);
        } else gfx_draw_text(win, x0 + 8, y, buf, COLOR_BLACK);
        y += 16; n++;
    }
    if (n == 0) gfx_draw_text(win, x0 + 8, y, "(leer: 1-4)", COLOR_DARK_GREY);

    y = LH + 22 + LISTE_ZEILEN * 16 + 6;
    gfx_draw_line(win, x0 + 4, y - 3, x0 + PANEL_B - 5, y - 3, COLOR_DARK_GREY);
    if (sel >= 0 && szene[sel].benutzt) {
        struct obj* o = &szene[sel];
        zeile3(y, "P ", o->pos, x0 + 6);        y += 16;
        zeile3(y, "D ", o->rot, x0 + 6);        y += 16;
        zeile3(y, "G ", o->groesse, x0 + 6);    y += 16;
    } else {
        gfx_draw_text(win, x0 + 6, y, "kein Objekt", COLOR_DARK_GREY); y += 48;
    }
    if (marke >= 0 && sel >= 0 && marke != sel && szene[marke].benutzt && szene[sel].benutzt) {
        char buf[32]; int p = text_an(buf, 0, "A-B "); char t[16];
        w_dtoa(t, (double)v_len(v_sub(szene[sel].pos, szene[marke].pos)), 2, 1);
        p = text_an(buf, p, t); text_an(buf, p, " (Mitten)");
        gfx_draw_text(win, x0 + 6, y - 2, buf, rgb(0, 40, 170));
    }
    y += 16;
    gfx_draw_text(win, x0 + 6, y, "Hilfe", COLOR_NAVY); y += 16;
    static const char* const HILFE1[] = {
        "Pfeile  drehen", "BildAuf/Ab Zoom", "WASD  verschieb.", "H Reset  V Ansicht",
        "6 Persp 7 Vorne", "8 Rechts 9 Oben", "P Ortho  F Modus", "1-4 neues Objekt",
        "Tab/Klick waehlen", "Rueck loeschen", "C Farbe  Q Undo", "? Seite 2"
    };
    static const char* const HILFE2[] = {
        "M R G  Werkzeug", "X Y Z U  Achse", "+ -  anwenden", "T  Zahl eingeben",
        "N Schritt I Winkel", "5 Fang  O Masse", "E Skizze/Extrus.", "B merkt A, dann",
        "J A+B K A-B L A&B", "0  Datei-Menue", "? Seite 1"
    };
    const char* const* HILFE = hilfe_seite ? HILFE2 : HILFE1;
    unsigned nh = hilfe_seite ? sizeof(HILFE2) / sizeof(HILFE2[0]) : sizeof(HILFE1) / sizeof(HILFE1[0]);
;
;
;
    for (unsigned i = 0; i < nh; i++) {
        if (y + 14 > KLIENT_H - 2) break;
        gfx_draw_text(win, x0 + 6, y, HILFE[i], COLOR_DARK_GREY);
        y += 14;
    }
}

static void status_zeichnen(void) {
    int y = LH + VH;
    gfx_fill_rect(win, 0, y, VW, STATUS_H, COLOR_GREY);
    gfx_draw_line(win, 0, y, VW - 1, y, COLOR_DARK_GREY);
    char buf[100]; int p = 0;
    if (dmenu) {
        gfx_draw_text(win, 6, y + 3, "DATEI: S speichern  O oeffnen  T STL  B OBJ  N neu  Esc", COLOR_BLACK);
        gfx_draw_text(win, 6, y + 19, exp_nur_sel ? "A: Export = nur gewaehltes Objekt (A schaltet um)" : "A: Export = alle Objekte (A schaltet um)", COLOR_DARK_GREY);
        return;
    }
    if (ein_aktiv) {
        gfx_draw_text(win, 6, y + 3, ein_label, COLOR_BLACK);
        p = text_an(buf, 0, "> "); p = text_an(buf, p, ein_buf); text_an(buf, p, "_");
        gfx_fill_rect(win, 4, y + 18, VW - 8, 16, COLOR_WHITE);
        gfx_draw_text(win, 6, y + 19, buf, COLOR_BLACK);
        return;
    }
    if (skizze == 1) {
        p = text_an(buf, 0, "SKIZZE  Punkte: "); p += sp_zahl(buf + p, sk_n); buf[p] = 0;
        p = text_an(buf, p, "  Cursor: ");
        { char t[16]; zahl(t, rasten(sk_cx)); p = text_an(buf, p, t); p = text_an(buf, p, " / "); zahl(t, rasten(sk_cy)); p = text_an(buf, p, t); }
        gfx_draw_text(win, 6, y + 3, buf, COLOR_BLACK);
        gfx_draw_text(win, 6, y + 19, "Leertaste/Klick Punkt  Enter fertig  Rueck zurueck  Esc Abbruch", COLOR_DARK_GREY);
        return;
    }
    if (skizze == 2) {
        p = text_an(buf, 0, "EXTRUSION  Hoehe: "); { char t[16]; zahl(t, (float)sk_h); p = text_an(buf, p, t); }
        p = text_an(buf, p, "  Schritt: "); { char t[16]; zahl(t, SCHRITTE[schritt_nr]); p = text_an(buf, p, t); }
        gfx_draw_text(win, 6, y + 3, buf, COLOR_BLACK);
        gfx_draw_text(win, 6, y + 19, "+ / - Hoehe  N Schritt  Enter erzeugen  Esc zurueck zur Skizze", COLOR_DARK_GREY);
        return;
    }
    p = text_an(buf, 0, "Werkzeug: "); p = text_an(buf, p, WERKZEUG_NAME[werkzeug]);
    p = text_an(buf, p, "  Achse: ");
    p = text_an(buf, p, achse == 0 ? "X" : achse == 1 ? "Y" : achse == 2 ? "Z" : "alle");
    p = text_an(buf, p, "  Schritt: "); { char t[16]; zahl(t, SCHRITTE[schritt_nr]); p = text_an(buf, p, t); }
    p = text_an(buf, p, "  Winkel: "); { char t[16]; zahl(t, WINKEL[winkel_nr]); p = text_an(buf, p, t); }
    p = text_an(buf, p, fang ? "  Fang" : "  frei");
    gfx_draw_text(win, 6, y + 3, buf, COLOR_BLACK);
    if (meldung[0]) { gfx_draw_text(win, 6, y + 19, meldung, rgb(180, 0, 0)); return; }
    p = 0;
    p = text_an(buf, p, ansicht_nr == 0 && k_ortho ? "Ortho" : ANSICHT_NAME[ansicht_nr]);
    p = text_an(buf, p, "  |  "); p = text_an(buf, p, MODUS_NAME[modus]);
    p = text_an(buf, p, "  |  Objekte: ");
    { int c = 0; for (int i = 0; i < OBJ_MAX; i++) c += szene[i].benutzt; p += sp_zahl(buf + p, c); buf[p] = 0; }
    gfx_draw_text(win, 6, y + 19, buf, COLOR_DARK_GREY);
}

/* ───────────── Werkzeugleiste: jeder Knopf = eine Taste (siehe Bedienung oben) ───────────── */
static int a_sel(void) { return sel >= 0 && szene[sel].benutzt; }
static int a_bool(void) { return marke >= 0 && a_sel() && marke != sel && szene[marke].benutzt; }
static int an_werk0(void) { return werkzeug == 0; }
static int an_werk1(void) { return werkzeug == 1; }
static int an_werk2(void) { return werkzeug == 2; }
static int an_achse0(void) { return achse == 0; }
static int an_achse1(void) { return achse == 1; }
static int an_achse2(void) { return achse == 2; }
static int an_achse3(void) { return achse == 3; }
static int an_ansicht0(void) { return ansicht_nr == 0 && !k_ortho; }
static int an_ansicht1(void) { return ansicht_nr == 1; }
static int an_ansicht2(void) { return ansicht_nr == 2; }
static int an_ansicht3(void) { return ansicht_nr == 3; }
static int an_ortho(void) { return k_ortho; }
static int an_fang(void) { return fang; }
static int an_masse(void) { return masse; }
static int an_hilfe(void) { return hilfe_seite; }
static int an_exp(void) { return exp_nur_sel; }

static const lk_t K_NORMAL[] = {
    { "Datei", '0', 0, 0, 0 },
    LK_TRENNER,
    { "Persp", '6', 0, an_ansicht0, 0 }, { "Vorne", '7', 0, an_ansicht1, 0 }, { "Rechts", '8', 0, an_ansicht2, 0 }, { "Oben", '9', 0, an_ansicht3, 0 },
    { "Ortho", 'p', 0, an_ortho, 0 }, { "Modus", 'f', 0, 0, 0 }, { "Reset", 'h', 0, 0, 0 }, { "Hilfe", '?', 0, an_hilfe, 0 },
    LK_TRENNER,
    { "Quader", '1', 0, 0, 0 }, { "Zylinder", '2', 0, 0, 0 }, { "Kugel", '3', 0, 0, 0 }, { "Kegel", '4', 0, 0, 0 }, { "Skizze", 'e', 0, 0, 0 },
    LK_TRENNER,
    { "Versch.", 'm', 0, an_werk0, 0 }, { "Drehen", 'r', 0, an_werk1, 0 }, { "Groesse", 'g', 0, an_werk2, 0 },
    LK_TRENNER,
    { "X", 'x', 0, an_achse0, 0 }, { "Y", 'y', 0, an_achse1, 0 }, { "Z", 'z', 0, an_achse2, 0 }, { "Alle", 'u', 0, an_achse3, 0 },
    LK_TRENNER,
    { "+", '+', 0, 0, a_sel }, { "-", '-', 0, 0, a_sel }, { "Schritt", 'n', 0, 0, 0 }, { "Winkel", 'i', 0, 0, 0 },
    { "Zahl", 't', 0, 0, a_sel }, { "Fang", '5', 0, an_fang, 0 }, { "Masse", 'o', 0, an_masse, 0 },
    LK_TRENNER,
    { "Merke A", 'b', 0, 0, a_sel }, { "A+B", 'j', 0, 0, a_bool }, { "A-B", 'k', 0, 0, a_bool }, { "A&B", 'l', 0, 0, a_bool },
    LK_TRENNER,
    { "Waehlen", 9, 0, 0, 0 }, { "Farbe", 'c', 0, 0, a_sel }, { "Loeschen", 0x7F, 0, 0, a_sel }, { "Undo", 'q', 0, 0, 0 }, { "Abwaehlen", 27, 0, 0, a_sel },
    LK_TRENNER,
    { "<", KEY_LINKS, 0, 0, 0 }, { ">", KEY_RECHTS, 0, 0, 0 }, { "^", KEY_HOCH, 0, 0, 0 }, { "v", KEY_RUNTER, 0, 0, 0 },
    { "Zoom+", 0x0B, 0, 0, 0 }, { "Zoom-", 0x0C, 0, 0, 0 },
    { "Pan<", 'a', 0, 0, 0 }, { "Pan>", 'd', 0, 0, 0 }, { "Pan^", 'w', 0, 0, 0 }, { "Panv", 's', 0, 0, 0 },
};
static const lk_t K_DATEI[] = {
    { "Speichern", 's', 0, 0, 0 }, { "Oeffnen", 'o', 0, 0, 0 }, { "STL", 't', 0, 0, 0 }, { "OBJ", 'b', 0, 0, 0 }, { "Neu", 'n', 0, 0, 0 },
    LK_TRENNER,
    { "Export nur Auswahl", 'a', 0, an_exp, 0 },
    LK_TRENNER,
    { "Abbruch", 27, 0, 0, 0 },
};
static const lk_t K_EINGABE[] = {
    { "7", '7', 0, 0, 0 }, { "8", '8', 0, 0, 0 }, { "9", '9', 0, 0, 0 }, { "4", '4', 0, 0, 0 }, { "5", '5', 0, 0, 0 }, { "6", '6', 0, 0, 0 },
    { "1", '1', 0, 0, 0 }, { "2", '2', 0, 0, 0 }, { "3", '3', 0, 0, 0 }, { "0", '0', 0, 0, 0 }, { ".", '.', 0, 0, 0 }, { "-", '-', 0, 0, 0 }, { "Leer", ' ', 0, 0, 0 },
    LK_TRENNER,
    { "Rueck", 8, 0, 0, 0 }, { "OK", 10, 0, 0, 0 }, { "Abbruch", 27, 0, 0, 0 },
};
static const lk_t K_NAME[] = {
    { "A", 'A', 0, 0, 0 }, { "B", 'B', 0, 0, 0 }, { "C", 'C', 0, 0, 0 }, { "D", 'D', 0, 0, 0 }, { "E", 'E', 0, 0, 0 }, { "F", 'F', 0, 0, 0 }, { "G", 'G', 0, 0, 0 }, { "H", 'H', 0, 0, 0 }, { "I", 'I', 0, 0, 0 }, { "J", 'J', 0, 0, 0 }, { "K", 'K', 0, 0, 0 }, { "L", 'L', 0, 0, 0 }, { "M", 'M', 0, 0, 0 },
    { "N", 'N', 0, 0, 0 }, { "O", 'O', 0, 0, 0 }, { "P", 'P', 0, 0, 0 }, { "Q", 'Q', 0, 0, 0 }, { "R", 'R', 0, 0, 0 }, { "S", 'S', 0, 0, 0 }, { "T", 'T', 0, 0, 0 }, { "U", 'U', 0, 0, 0 }, { "V", 'V', 0, 0, 0 }, { "W", 'W', 0, 0, 0 }, { "X", 'X', 0, 0, 0 }, { "Y", 'Y', 0, 0, 0 }, { "Z", 'Z', 0, 0, 0 },
    { "0", '0', 0, 0, 0 }, { "1", '1', 0, 0, 0 }, { "2", '2', 0, 0, 0 }, { "3", '3', 0, 0, 0 }, { "4", '4', 0, 0, 0 }, { "5", '5', 0, 0, 0 }, { "6", '6', 0, 0, 0 }, { "7", '7', 0, 0, 0 }, { "8", '8', 0, 0, 0 }, { "9", '9', 0, 0, 0 }, { "_", '_', 0, 0, 0 }, { "-", '-', 0, 0, 0 },
    LK_TRENNER,
    { "Rueck", 8, 0, 0, 0 }, { "OK", 10, 0, 0, 0 }, { "Abbruch", 27, 0, 0, 0 },
};
static const lk_t K_SKIZZE1[] = {
    { "Punkt", ' ', 0, 0, 0 }, { "Fertig", 10, 0, 0, 0 }, { "Zurueck", 8, 0, 0, 0 }, { "Abbruch", 27, 0, 0, 0 },
    LK_TRENNER,
    { "<", KEY_LINKS, 0, 0, 0 }, { ">", KEY_RECHTS, 0, 0, 0 }, { "^", KEY_HOCH, 0, 0, 0 }, { "v", KEY_RUNTER, 0, 0, 0 },
    LK_TRENNER,
    { "Zahl", 't', 0, 0, 0 }, { "Schritt", 'n', 0, 0, 0 }, { "Fang", '5', 0, an_fang, 0 },
    LK_TRENNER,
    { "Zoom+", 0x0B, 0, 0, 0 }, { "Zoom-", 0x0C, 0, 0, 0 },
    { "Pan<", 'a', 0, 0, 0 }, { "Pan>", 'd', 0, 0, 0 }, { "Pan^", 'w', 0, 0, 0 }, { "Panv", 's', 0, 0, 0 },
};
static const lk_t K_SKIZZE2[] = {
    { "Hoehe +", '+', 0, 0, 0 }, { "Hoehe -", '-', 0, 0, 0 }, { "Zahl", 't', 0, 0, 0 }, { "Schritt", 'n', 0, 0, 0 },
    LK_TRENNER,
    { "Erzeugen", 10, 0, 0, 0 }, { "Zurueck", 27, 0, 0, 0 },
    LK_TRENNER,
    { "Zoom+", 0x0B, 0, 0, 0 }, { "Zoom-", 0x0C, 0, 0, 0 },
    { "Pan<", 'a', 0, 0, 0 }, { "Pan>", 'd', 0, 0, 0 }, { "Pan^", 'w', 0, 0, 0 }, { "Panv", 's', 0, 0, 0 },
};
/* Welche Leiste gilt gerade? Folgt den gleichen Modi wie taste(). */
static const lk_t* leiste_aktuell(int* n) {
    if (ein_aktiv && ein_modus == 3) { *n = LK_N(K_NAME); return K_NAME; }
    if (ein_aktiv) { *n = LK_N(K_EINGABE); return K_EINGABE; }
    if (dmenu)     { *n = LK_N(K_DATEI); return K_DATEI; }
    if (skizze == 1) { *n = LK_N(K_SKIZZE1); return K_SKIZZE1; }
    if (skizze == 2) { *n = LK_N(K_SKIZZE2); return K_SKIZZE2; }
    *n = LK_N(K_NORMAL); return K_NORMAL;
}

static void alles_zeichnen(void) {
    raster_zeichnen();
    zeiger_bereich(0, LH, VW, VH, ZG_FADENKREUZ);
    gfx_blit(win, 0, LH, VW, VH, bild);
    { int n; const lk_t* k = leiste_aktuell(&n); gfx_fill_rect(win, 0, 0, KLIENT_B, LH, COLOR_GREY); leiste_zeichnen(win, k, n, KLIENT_B); }
    labels_zeichnen();
    panel_zeichnen();
    status_zeichnen();
    gfx_flush();
}

/* ───────────── Eingabe ───────────── */

static void taste(int c) {
    int k = lc(c);
    meldung[0] = 0;
    if (ein_aktiv) { eingabe_taste(c); dirty = 1; return; }
    if (dmenu) { datei_menue_taste(c); dirty = 1; return; }
    if (skizze && skizze_taste(c)) { dirty = 1; return; }
    float pan = k_abst * 0.08f;
    if (c == KEY_LINKS) k_gier -= 5; else if (c == KEY_RECHTS) k_gier += 5;
    else if (c == KEY_HOCH) { k_nick += 5; if (k_nick > 89.9f) k_nick = 89.9f; }
    else if (c == KEY_RUNTER) { k_nick -= 5; if (k_nick < -89.9f) k_nick = -89.9f; }
    else if (c == 0x0B) { k_abst /= 1.15f; if (k_abst < 0.5f) k_abst = 0.5f; }
    else if (c == 0x0C) { k_abst *= 1.15f; if (k_abst > 200) k_abst = 200; }
    else if (k == 'w') k_ziel = v_add(k_ziel, v_mul(k_u, pan));
    else if (k == 's') k_ziel = v_sub(k_ziel, v_mul(k_u, pan));
    else if (k == 'a') k_ziel = v_sub(k_ziel, v_mul(k_r, pan));
    else if (k == 'd') k_ziel = v_add(k_ziel, v_mul(k_r, pan));
    else if (k == 'h') kamera_zurueck();
    else if (k == 'v') ansicht_setzen((ansicht_nr + 1) & 3);
    else if (k == 'p') k_ortho = !k_ortho;
    else if (k == 'f') modus = (modus + 1) % 3;
    else if (c >= '1' && c <= '4') { snapshot(); einfuegen(c - '1'); }
    else if (k == 'e') skizze_start();
    else if (k == 'b') { if (sel >= 0) { marke = sel; melde("Objekt A gemerkt - jetzt B waehlen, dann J / K / L"); } }
    else if (k == 'j') boolesch(CSG_VEREINIGUNG);
    else if (k == 'k') boolesch(CSG_DIFFERENZ);
    else if (k == 'l') boolesch(CSG_SCHNITT);
    else if (k == 'q') rueckgaengig();
    else if (c == 9) auswahl_cyclus();
    else if (c == 27) sel = -1;
    else if (c == 8 || c == 0x7F) { if (sel >= 0) snapshot(); loeschen(); }
    else if (k == 'm') werkzeug = 0;
    else if (k == 'r') werkzeug = 1;
    else if (k == 'g') werkzeug = 2;
    else if (k == 'x') achse = 0;
    else if (k == 'y') achse = 1;
    else if (k == 'z') achse = 2;
    else if (k == 'u') achse = 3;
    else if (c == '+' || c == '=') { if (sel >= 0) snapshot(); werkzeug_anwenden(1); }
    else if (c == '-') { if (sel >= 0) snapshot(); werkzeug_anwenden(-1); }
    else if (k == 'n') schritt_nr = (schritt_nr + 1) % 5;
    else if (k == 'i') winkel_nr = (winkel_nr + 1) % 5;
    else if (c == '5') { fang = !fang; melde(fang ? "Raster-Fang an" : "Raster-Fang aus"); }
    else if (k == 'o') masse = !masse;
    else if (k == 't') { if (sel >= 0 && szene[sel].benutzt) eingabe_start(0); else melde("Erst ein Objekt waehlen"); }
    else if (c == '6') ansicht_setzen(0);
    else if (c == '7') ansicht_setzen(1);
    else if (c == '8') ansicht_setzen(2);
    else if (c == '9') ansicht_setzen(3);
    else if (c == '?' || c == '/') hilfe_seite = !hilfe_seite;
    else if (c == '0') dmenu = 1;
    else if (k == 'c' && sel >= 0) {
        snapshot();
        int j = 0; for (int i = 0; i < 8; i++) if (PALETTE[i] == szene[sel].farbe) j = i;
        szene[sel].farbe = PALETTE[(j + 1) & 7];
    }
    else return;
    dirty = 1;
}

/* Maus */
static int m_down = 0, m_x0, m_y0, m_lx, m_ly, m_bewegt = 0;
static int m_greift = 0;                 /* gewaehltes Objekt wird gezogen */
static V3 m_start, m_pos0;

static void klick(int x, int y) {
    if (y < LH) {                                   /* Werkzeugleiste */
        int c, m, n; const lk_t* k = leiste_aktuell(&n);
        if (leiste_klick(k, n, KLIENT_B, x, y, &c, &m)) taste(c);
        dirty = 1; return;
    }
    y -= LH;
    if (x >= VW) {                       /* Objektliste */
        if (skizze) return;
        int row = (y - 22) / 16, n = -liste_start();
        if (y >= 22 && row < LISTE_ZEILEN)
            for (int i = 0; i < OBJ_MAX; i++) if (szene[i].benutzt) { if (n++ == row) { sel = i; dirty = 1; break; } }
        return;
    }
    if (y < 0 || y >= VH) return;
    if (skizze == 1) {
        V3 p;
        if (ebene_schnitt(x, y, 0.0f, &p)) { skizze_punkt(rasten(p.x), rasten(p.y)); sk_cx = p.x; sk_cy = p.y; dirty = 1; }
        return;
    }
    if (skizze) return;
    m_down = 1; m_x0 = m_lx = x; m_y0 = m_ly = y; m_bewegt = 0; m_greift = 0;
    int id = idpuf[y * VW + x];
    if (id > 0) {
        if (sel != id - 1) { sel = id - 1; dirty = 1; }
        if (werkzeug == 0) {
            struct obj* o = &szene[sel];
            if (ebene_schnitt(x, y, o->pos.z, &m_start)) { m_greift = 1; m_pos0 = o->pos; snapshot(); }
        }
    }
}

static void bewegung(int x, int y) {
    y -= LH;
    if (skizze == 1 && x >= 0 && x < VW && y >= 0 && y < VH) {
        V3 p;
        if (ebene_schnitt(x, y, 0.0f, &p)) { sk_cx = p.x; sk_cy = p.y; dirty = 1; }
        return;
    }
    if (skizze) return;
    if (!m_down) return;
    if (!mouse_left_held()) { m_down = 0; m_greift = 0; return; }
    int dx = x - m_lx, dy = y - m_ly;
    if (!m_bewegt && f_abs((float)(x - m_x0)) + f_abs((float)(y - m_y0)) < 4) return;
    m_bewegt = 1;
    if (m_greift && sel >= 0) {
        V3 p;
        if (ebene_schnitt(x, y, m_pos0.z, &p)) {
            float s = SCHRITTE[schritt_nr];
            V3 d = v_sub(p, m_start);
            float nx = m_pos0.x + d.x, ny = m_pos0.y + d.y;
            if (fang) { nx = w_floor(nx / s + 0.5) * s; ny = w_floor(ny / s + 0.5) * s; }
            szene[sel].pos.x = nx; szene[sel].pos.y = ny;
        }
    } else {
        k_gier -= (float)dx * 0.4f;
        k_nick += (float)dy * 0.4f;
        if (k_nick > 89.9f) k_nick = 89.9f;
        if (k_nick < -89.9f) k_nick = -89.9f;
    }
    m_lx = x; m_ly = y;
    dirty = 1;
}

void _start(void) {
    win = win_create("3D-CAD", 20, 8, KLIENT_B + 6, KLIENT_H + 24);
    if (win < 0) sys_exit();
    /* Bild (4 B) + Tiefe (4 B) + Id (2 B) je Pixel */
    uint64_t bytes = (uint64_t)VW * VH * 10 + (uint64_t)CSG_MAXV * sizeof(V3);
    uint8_t* mem = (uint8_t*)sys_alloc((bytes + 4095) / 4096);
    if (!mem) {
        gfx_fill_rect(win, 0, 0, KLIENT_B, KLIENT_H, COLOR_GREY);
        gfx_draw_text(win, 10, 10, "Kein Speicher fuer das CAD.", COLOR_RED);
        gfx_flush();
        struct event e; while (evt_wait(&e)) if (e.type == EVT_CLOSE) break;
        win_destroy(win); sys_exit();
    }
    bild = (uint32_t*)mem;
    tiefe = (float*)(mem + (uint64_t)VW * VH * 4);
    idpuf = (uint16_t*)(mem + (uint64_t)VW * VH * 8);
    cv = (V3*)(mem + (uint64_t)VW * VH * 10);
    netze_bauen();
    kamera_zurueck();
    { const char* n0 = "MODELL"; int k = 0; while (n0[k]) { dateiname[k] = n0[k]; k++; } dateiname[k] = 0; }

    {   /* Doppelklick im Explorer: Datei sofort laden */
        char a[264];
        int n = start_arg(a, 264);
        if (n > 0) {
            for (int k = 0; k <= n; k++) start_pfad[k] = a[k];
            int r = datei_oeffnen();
            melde(r == 0 ? "Datei geoeffnet." : r == -1 ? "Datei nicht gefunden." : r == -4 ? "Keine gueltige CAD-Datei." : "Datei konnte nicht geoeffnet werden.");
            start_pfad[0] = 0;
        }
    }
    struct event e;
    int laeuft = 1;
    while (laeuft) {
        evt_wait(&e);
        do {
            if (e.type == EVT_CLOSE) laeuft = 0;
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) taste(e.param1);
            else if (e.type == EVT_CLICK) klick(e.param1, e.param2);
            else if (e.type == EVT_MOVE) bewegung(e.param1, e.param2);
            else if (e.type == EVT_SCROLL && !ein_aktiv && !dmenu) {   /* Mausrad = Zoom (hoch = naeher), wie Zoom+/Zoom- */
                for (int d = e.param1; d < 0; d++) { k_abst /= 1.15f; if (k_abst < 0.5f) k_abst = 0.5f; }
                for (int d = e.param1; d > 0; d--) { k_abst *= 1.15f; if (k_abst > 200) k_abst = 200; }
                dirty = 1;
            }
        } while (evt_poll(&e));
        if (dirty) { alles_zeichnen(); dirty = 0; }
    }
    win_destroy(win);
    sys_exit();
}
