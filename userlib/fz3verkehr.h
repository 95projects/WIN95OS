/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * fz3verkehr.h — Verkehr fuer die Strecke "Stadt" von "Fahrzeug". Header-only, ohne Systemaufrufe (PC: tools/fz3_verkehr_test.c).
 *   - Ferne Autos sind vereinfacht: sie fahren auf ihrer Spur (rechts), bremsen vor Hindernissen und roten Ampeln,
 *     biegen an Kreuzungen ab und weichen einem stehenden Fahrzeug ein Stueck aus.
 *   - Kommt eines dem eigenen Fahrzeug zu nah, wird es zum Weichkoerper (wie das eigene) und verbeult sich beim Stoss.
 * Ehrlich: Weichkoerper stossen mit einer Quader-Naeherung des anderen; stehen sich Verkehrsautos lange gegenseitig
 * im Weg, fahren sie nach einigen Sekunden durcheinander hindurch; Ampelmasten sind nicht fest.
 */
#ifndef FZ3VERKEHR_H
#define FZ3VERKEHR_H

#include "fz3kern.h"

#define VK_AUTOS  18
#define VK_WEICH  4
#define VK_SPUR   2.5f               /* Spurmitte rechts der Strassenmitte */
#define VK_HALT   7.5f               /* Haltelinie vor der Kreuzungsmitte */

typedef struct {
    float x, z, hx, hz, v, v0;
    int typ; uint32_t farbe;
    int ri, li, lj;                  /* Richtung 0:+x 1:+z 2:-x 3:-z; naechste Kreuzung */
    int biegt, ri2;                  /* 1 = in der Kreuzung */
    float t, len, p[3][2];           /* Kurve durch die Kreuzung */
    float seit, seit_ziel;           /* Ausweichversatz nach rechts */
    float warte, geist;              /* steht wegen eines anderen Autos / faehrt durch */
    int bremst;
    int weich;                       /* Platz im Weichkoerper-Vorrat, -1 = vereinfacht */
} vk_auto;
typedef struct { f3_welt w; f3_typ typ; int belegt, auto_nr, getroffen; float alter; } vk_weich;
typedef struct {
    vk_auto a[VK_AUTOS];
    vk_weich s[VK_WEICH];
    float zeit, weg;                 /* Ampeluhr, gefahrene Meter des Spielers */
    int unfaelle;
    unsigned rng;
} vk_welt;

static const int VK_DX[4] = { 1, 0, -1, 0 }, VK_DZ[4] = { 0, 1, 0, -1 };

static float vk_zufall(vk_welt* v) { v->rng = v->rng * 1664525u + 1013904223u; return (float)((v->rng >> 12) & 0xFFFF) / 65536.0f; }
static float vk_laenge(int typ) { return 4.0f * F3_TYP[typ].sx; }

/* 0 gruen, 1 gelb, 2 rot; achse 0 = Fahrt in x, 1 = Fahrt in z. Ecken der Stadt haben keine Ampel. */
static int vk_ampel(const vk_welt* v, int i, int j, int achse) {
    if ((i == 0 || i == F3_ST_N - 1) && (j == 0 || j == F3_ST_N - 1)) return 0;
    float t = v->zeit + (float)((i * 5 + j * 7) % 18);
    t -= 18.0f * (float)(int)(t / 18.0f);
    if (achse) { t += 9.0f; if (t >= 18.0f) t -= 18.0f; }
    return t < 6.5f ? 0 : t < 8.0f ? 1 : 2;
}
static int vk_gueltig(int i, int j) { return i >= 0 && j >= 0 && i < F3_ST_N && j < F3_ST_N; }

static void vk_neu_setzen(vk_welt* v, int n, float px, float pz, float mindest) {
    vk_auto* a = &v->a[n];
    a->weich = -1;
    for (int versuch = 0; versuch < 60; versuch++) {
        int ri = (int)(vk_zufall(v) * 4) & 3, li = (int)(vk_zufall(v) * F3_ST_N), lj = (int)(vk_zufall(v) * F3_ST_N);
        if (!vk_gueltig(li, lj) || !vk_gueltig(li - VK_DX[ri], lj - VK_DZ[ri])) continue;
        float d = 12.0f + vk_zufall(v) * 56.0f;
        float x = (float)li * F3_ST_ABST - (float)VK_DX[ri] * d - (float)VK_DZ[ri] * VK_SPUR;
        float z = (float)lj * F3_ST_ABST - (float)VK_DZ[ri] * d + (float)VK_DX[ri] * VK_SPUR;
        if (f3_abs(x - px) + f3_abs(z - pz) < mindest) continue;
        int frei = 1;
        for (int k = 0; k < VK_AUTOS; k++) if (k != n && f3_abs(v->a[k].x - x) + f3_abs(v->a[k].z - z) < 14.0f) frei = 0;
        if (!frei) continue;
        a->x = x; a->z = z; a->ri = ri; a->li = li; a->lj = lj;
        a->hx = (float)VK_DX[ri]; a->hz = (float)VK_DZ[ri];
        a->v0 = 7.0f + vk_zufall(v) * 6.0f; a->v = a->v0 * 0.7f;
        a->typ = vk_zufall(v) < 0.72f ? 0 : (vk_zufall(v) < 0.8f ? 1 : 2);
        static const uint32_t F[8] = { 0x00D8D8D8u, 0x00303840u, 0x002868B0u, 0x00A82828u, 0x00287848u, 0x00C89028u, 0x00606870u, 0x00783888u };
        a->farbe = F[(int)(vk_zufall(v) * 8) & 7];
        a->biegt = 0; a->seit = a->seit_ziel = 0; a->warte = a->geist = 0; a->bremst = 0;
        return;
    }
    a->x = -1000.0f - (float)n * 20.0f; a->z = -1000.0f; a->v = 0; a->v0 = 0; a->biegt = 0; a->li = a->lj = 0; a->ri = 0; a->hx = 1; a->hz = 0; a->typ = 0;
}

static void vk_start(vk_welt* v, unsigned seed, float px, float pz) {
    v->rng = seed | 1; v->zeit = 0; v->weg = 0; v->unfaelle = 0;
    for (int i = 0; i < VK_WEICH; i++) v->s[i].belegt = 0;
    for (int i = 0; i < VK_AUTOS; i++) { v->a[i].x = -2000.0f; v->a[i].z = -2000.0f; }
    for (int i = 0; i < VK_AUTOS; i++) vk_neu_setzen(v, i, px, pz, 30.0f);
}

/* Lage und Tempo eines Weichkoerpers (fuer die anderen Fahrer) */
static void vk_lage(const f3_welt* w, float* x, float* z, float* hx, float* hz, float* speed) {
    float cy, vx, vy, vz; f3_schwerpunkt(w, x, &cy, z, &vx, &vy, &vz);
    f3_dir d = f3_fahrtrichtung(w); *hx = d.fx; *hz = d.fz; *speed = f3_sqrt(vx * vx + vz * vz);
}

/* Weichkoerper aus einem vereinfachten Auto bauen: gleiche Lage, Richtung und Tempo */
static void vk_weich_bauen(vk_welt* v, int platz, int n) {
    vk_auto* a = &v->a[n]; vk_weich* s = &v->s[platz];
    s->belegt = 1; s->auto_nr = n; s->getroffen = 0; s->alter = 0; a->weich = platz;
    s->typ = F3_TYP[a->typ]; s->typ.lack = a->farbe;
    f3_welt* w = &s->w;
    w->strecke = F3_STADT; w->nbox = 0;
    f3_auto_bauen(w, &s->typ, 0, 0);
    for (int i = 0; i < w->nk; i++) {
        f3_k* k = &w->k[i];
        float lx = k->x, lz = k->z;
        k->x = a->x + lx * a->hx - lz * a->hz;
        k->z = a->z + lx * a->hz + lz * a->hx;
        k->vx = a->v * a->hx; k->vz = a->v * a->hz;
    }
    for (int i = 0; i < w->nr; i++) w->r[i].om = a->v / w->r[i].r;
    w->startx = a->x; w->startz = a->z;
}
static void vk_weich_frei(vk_welt* v, int platz) {
    vk_weich* s = &v->s[platz];
    if (!s->belegt) return;
    s->belegt = 0; v->a[s->auto_nr].weich = -1;
}

/* Knoten von A, die im Quader um B stecken, herausschieben; der Gegenimpuls geht auf die 4 naechsten Knoten von B */
static int vk_stoss(f3_welt* A, f3_welt* B) {
    float bx, by, bz, bvx, bvy, bvz; f3_schwerpunkt(B, &bx, &by, &bz, &bvx, &bvy, &bvz);
    float ax, ay, az, avx, avy, avz; f3_schwerpunkt(A, &ax, &ay, &az, &avx, &avy, &avz);
    if (f3_abs(ax - bx) > 7.0f || f3_abs(az - bz) > 7.0f || f3_abs(ay - by) > 3.0f) return 0;
    f3_dir d = f3_fahrtrichtung(B);
    float hl = 1.98f * B->typ->sx, hb = 0.92f * B->typ->sz, unten = 1e9f, oben = -1e9f;
    for (int i = 0; i < B->nkoerper; i++) { if (B->k[i].y < unten) unten = B->k[i].y; if (B->k[i].y > oben) oben = B->k[i].y; }
    int treffer = 0;
    for (int i = 0; i < A->nk; i++) {
        f3_k* n = &A->k[i];
        float rx = n->x - bx, rz = n->z - bz;
        float l = rx * d.fx + rz * d.fz, q = -rx * d.fz + rz * d.fx;
        if (l < -hl || l > hl || q < -hb || q > hb || n->y < unten - n->r || n->y > oben + n->r) continue;
        float pl = hl - f3_abs(l), pq = hb - f3_abs(q), nx, nz, pen;
        if (pl < pq) { float s = l < 0 ? -1.0f : 1.0f; nx = d.fx * s; nz = d.fz * s; pen = pl; }
        else { float s = q < 0 ? -1.0f : 1.0f; nx = -d.fz * s; nz = d.fx * s; pen = pq; }
        if (pen > 0.25f) pen = 0.25f;
        int nah[4] = { -1, -1, -1, -1 }; float ab[4] = { 1e9f, 1e9f, 1e9f, 1e9f };
        for (int k = 0; k < B->nkoerper; k++) {
            float dx = B->k[k].x - n->x, dy = B->k[k].y - n->y, dz = B->k[k].z - n->z, dd = dx * dx + dy * dy + dz * dz;
            for (int j = 0; j < 4; j++) if (dd < ab[j]) { for (int m = 3; m > j; m--) { ab[m] = ab[m - 1]; nah[m] = nah[m - 1]; } ab[j] = dd; nah[j] = k; break; }
        }
        float mb = 0, wx = 0, wz = 0;
        for (int j = 0; j < 4; j++) if (nah[j] >= 0) { f3_k* b = &B->k[nah[j]]; mb += b->m; wx += b->vx * b->m; wz += b->vz * b->m; }
        if (mb <= 0) continue;
        wx /= mb; wz /= mb;
        float anteil = mb / (mb + n->m);
        n->x += nx * pen * anteil; n->z += nz * pen * anteil;
        for (int j = 0; j < 4; j++) if (nah[j] >= 0) { B->k[nah[j]].x -= nx * pen * (1.0f - anteil) * 0.25f; B->k[nah[j]].z -= nz * pen * (1.0f - anteil) * 0.25f; }
        float vn = (n->vx - wx) * nx + (n->vz - wz) * nz;
        if (vn < 0) {
            float j_ = -1.1f * vn / (1.0f / n->m + 1.0f / mb);
            n->vx += j_ / n->m * nx; n->vz += j_ / n->m * nz;
            for (int j = 0; j < 4; j++) if (nah[j] >= 0) { B->k[nah[j]].vx -= j_ / mb * nx; B->k[nah[j]].vz -= j_ / mb * nz; }
            A->kontakt_n[i] += j_;
            if (j_ > n->m * 1.0f) treffer = 1;
        }
    }
    return treffer;
}

/* alles, was einem Fahrer im Weg sein kann */
typedef struct { float x, z, v, lang; int fremd; /* 1 = Spieler oder Wrack */ } vk_hind;

static void vk_abbiegen(vk_welt* v, vk_auto* a) {
    int moeg[3], n = 0;
    for (int k = 0; k < 3; k++) {
        int r = (a->ri + (k == 0 ? 0 : k == 1 ? 1 : 3)) & 3;
        if (vk_gueltig(a->li + VK_DX[r], a->lj + VK_DZ[r])) { moeg[n++] = r; if (k == 0) moeg[n++] = r; }   /* geradeaus doppelt so oft */
        if (n >= 3) break;
    }
    if (!n) { a->ri2 = (a->ri + 2) & 3; }
    else a->ri2 = moeg[(int)(vk_zufall(v) * (float)n) % n];
    float cx = (float)a->li * F3_ST_ABST, cz = (float)a->lj * F3_ST_ABST;
    float rx = -(float)VK_DZ[a->ri], rz = (float)VK_DX[a->ri], r2x = -(float)VK_DZ[a->ri2], r2z = (float)VK_DX[a->ri2];
    a->p[0][0] = a->x; a->p[0][1] = a->z;
    a->p[2][0] = cx + (float)VK_DX[a->ri2] * VK_HALT + r2x * VK_SPUR; a->p[2][1] = cz + (float)VK_DZ[a->ri2] * VK_HALT + r2z * VK_SPUR;
    if (a->ri2 == a->ri) { a->p[1][0] = (a->p[0][0] + a->p[2][0]) * 0.5f; a->p[1][1] = (a->p[0][1] + a->p[2][1]) * 0.5f; }
    else { a->p[1][0] = cx + (rx + r2x) * VK_SPUR; a->p[1][1] = cz + (rz + r2z) * VK_SPUR; }
    float x1 = a->p[1][0] - a->p[0][0], z1 = a->p[1][1] - a->p[0][1], x2 = a->p[2][0] - a->p[1][0], z2 = a->p[2][1] - a->p[1][1];
    a->len = f3_sqrt(x1 * x1 + z1 * z1) + f3_sqrt(x2 * x2 + z2 * z2);
    if (a->len < 4.0f) a->len = 4.0f;
    a->biegt = 1; a->t = 0;
}

/* ein vereinfachtes Auto weiterfahren lassen */
static void vk_fahren(vk_welt* v, int n, const vk_hind* h, int nh, float dt) {
    vk_auto* a = &v->a[n];
    float lang = vk_laenge(a->typ), luecke = 1000.0f, vv = 0;
    int wegen_auto = 0;
    float rx = -a->hz, rz = a->hx;
    a->seit_ziel = 0;
    for (int i = 0; i < nh; i++) {
        if (i == n) continue;                                /* die ersten VK_AUTOS Eintraege sind die Autos selbst */
        float dx = h[i].x - a->x, dz = h[i].z - a->z;
        float vor = dx * a->hx + dz * a->hz, quer = dx * rx + dz * rz;
        if (vor <= 0 || vor > 45.0f) continue;
        if (!h[i].fremd && a->geist > 0) continue;
        if (h[i].fremd && h[i].v < 1.5f && !a->biegt && vor < 25.0f && f3_abs(quer) > 0.7f && f3_abs(quer) < 3.0f)
            a->seit_ziel = quer > 0 ? -1.9f : 1.9f;          /* steht halb in der Spur: ausweichen */
        float breite = h[i].fremd ? 2.3f : 1.9f;
        if (f3_abs(quer - (a->seit_ziel - a->seit)) > breite) continue;
        float g = vor - (lang + h[i].lang) * 0.5f;
        if (g < luecke) { luecke = g; vv = h[i].v; wegen_auto = !h[i].fremd; }
    }
    if (!a->biegt) {
        float cx = (float)a->li * F3_ST_ABST, cz = (float)a->lj * F3_ST_ABST;
        float bis = (cx - a->x) * a->hx + (cz - a->z) * a->hz;
        int ampel = vk_ampel(v, a->li, a->lj, a->ri & 1);
        float halt = bis - VK_HALT - lang * 0.5f;
        if (ampel != 0 && halt > -0.5f && !(ampel == 1 && halt < a->v * 0.9f) && halt < luecke) { luecke = halt + 1.0f; vv = 0; wegen_auto = 0; }
        if (bis <= VK_HALT) vk_abbiegen(v, a);
    }
    float tempo = a->biegt && a->ri2 != a->ri ? f3_min(a->v0, 5.0f) : a->v0;
    float soll = 2.0f + a->v * 0.9f + a->v * (a->v - vv) / 4.9f;
    if (soll < 1.0f) soll = 1.0f;
    float q = a->v / f3_max(tempo, 1.0f), g = f3_max(luecke, 0.3f);
    float acc = 2.2f * (1.0f - q * q * q * q - (luecke < 45.0f ? (soll / g) * (soll / g) : 0.0f));
    if (acc < -9.0f) acc = -9.0f;
    a->bremst = acc < -1.0f || a->v < 0.5f;
    a->v += acc * dt;
    if (a->v < 0 || luecke < 0.4f) a->v = 0;
    if (a->v < 0.2f && wegen_auto) { a->warte += dt; if (a->warte > 5.0f) { a->geist = 3.0f; a->warte = 0; } } else a->warte = 0;
    if (a->geist > 0) a->geist -= dt;

    if (a->biegt) {
        a->t += a->v * dt / a->len;
        if (a->t >= 1.0f) {
            a->x = a->p[2][0]; a->z = a->p[2][1];
            a->ri = a->ri2; a->li += VK_DX[a->ri]; a->lj += VK_DZ[a->ri];
            if (!vk_gueltig(a->li, a->lj)) { a->li -= VK_DX[a->ri]; a->lj -= VK_DZ[a->ri]; }
            a->hx = (float)VK_DX[a->ri]; a->hz = (float)VK_DZ[a->ri]; a->biegt = 0;
        } else {
            float t = a->t, u = 1.0f - t;
            a->x = u * u * a->p[0][0] + 2 * u * t * a->p[1][0] + t * t * a->p[2][0];
            a->z = u * u * a->p[0][1] + 2 * u * t * a->p[1][1] + t * t * a->p[2][1];
            float tx = u * (a->p[1][0] - a->p[0][0]) + t * (a->p[2][0] - a->p[1][0]);
            float tz = u * (a->p[1][1] - a->p[0][1]) + t * (a->p[2][1] - a->p[1][1]);
            float l = f3_sqrt(tx * tx + tz * tz);
            if (l > 0.01f) { a->hx = tx / l; a->hz = tz / l; }
        }
        return;
    }
    a->hx = (float)VK_DX[a->ri]; a->hz = (float)VK_DZ[a->ri];
    rx = -a->hz; rz = a->hx;
    float schritt = f3_min(a->v * 0.35f, 2.5f) * dt;
    a->seit += f3_klemm(a->seit_ziel - a->seit, -schritt, schritt);
    a->x += a->hx * a->v * dt; a->z += a->hz * a->v * dt;
    float cx = (float)a->li * F3_ST_ABST, cz = (float)a->lj * F3_ST_ABST;
    float quer = (a->x - cx) * rx + (a->z - cz) * rz;
    float kor = f3_klemm(VK_SPUR + a->seit - quer, -2.5f * dt, 2.5f * dt);
    a->x += rx * kor; a->z += rz * kor;
}

/* Ein Bild: Verkehr und das Fahrzeug des Spielers (p) gemeinsam; ersetzt f3_schritt(p, dt) */
static void vk_schritt(vk_welt* v, f3_welt* p, float dt) {
    v->zeit += dt;
    float px, pz, phx, phz, pv; vk_lage(p, &px, &pz, &phx, &phz, &pv);
    v->weg += pv > 0.4f ? pv * dt : 0;

    vk_hind h[VK_AUTOS + 1];
    for (int i = 0; i < VK_AUTOS; i++) {
        const vk_auto* a = &v->a[i];
        h[i].x = a->x; h[i].z = a->z; h[i].v = a->v; h[i].lang = vk_laenge(a->typ); h[i].fremd = 0;
        if (a->weich >= 0) {
            float x, z, hx, hz, s; vk_lage(&v->s[a->weich].w, &x, &z, &hx, &hz, &s);
            h[i].x = x; h[i].z = z; h[i].v = s; h[i].fremd = 1;
        }
    }
    h[VK_AUTOS].x = px; h[VK_AUTOS].z = pz; h[VK_AUTOS].v = pv; h[VK_AUTOS].lang = vk_laenge((int)(p->typ - F3_TYP) % F3_TYPEN); h[VK_AUTOS].fremd = 1;

    for (int i = 0; i < VK_AUTOS; i++) {
        vk_auto* a = &v->a[i];
        float d = f3_abs(h[i].x - px) + f3_abs(h[i].z - pz);
        if (a->weich < 0) {
            vk_fahren(v, i, h, VK_AUTOS + 1, dt);
            if (d > 190.0f || a->x < -500.0f) { vk_neu_setzen(v, i, px, pz, 70.0f); continue; }
            /* kommt es dem Spieler oder einem Wrack zu nah? */
            int nah = 0;
            for (int k = -1; k < VK_WEICH && !nah; k++) {
                if (k >= 0 && !v->s[k].belegt) continue;
                float x, z, hx, hz, s;
                if (k < 0) { x = px; z = pz; hx = phx; hz = phz; s = pv; } else vk_lage(&v->s[k].w, &x, &z, &hx, &hz, &s);
                float dx = x - a->x, dz = z - a->z, ab = f3_sqrt(dx * dx + dz * dz);
                float naehern = ab > 0.1f ? ((a->v * a->hx - s * hx) * dx + (a->v * a->hz - s * hz) * dz) / ab : 0;
                if (ab < 4.6f || (ab < 6.0f + naehern * 0.12f && naehern > 2.0f)) {
                    float quer = f3_abs(-dx * a->hz + dz * a->hx);
                    if (quer < 3.0f || s > 2.0f) nah = 1;
                }
            }
            if (nah) {
                int platz = -1;
                for (int k = 0; k < VK_WEICH; k++) if (!v->s[k].belegt) { platz = k; break; }
                if (platz < 0) {                             /* den fernsten aufgeben */
                    float weit = 0;
                    for (int k = 0; k < VK_WEICH; k++) {
                        float x, z, hx, hz, s; vk_lage(&v->s[k].w, &x, &z, &hx, &hz, &s);
                        float e = f3_abs(x - px) + f3_abs(z - pz);
                        if (e > weit) { weit = e; platz = k; }
                    }
                    if (weit > 12.0f) { int alt = v->s[platz].auto_nr; vk_weich_frei(v, platz); vk_neu_setzen(v, alt, px, pz, 70.0f); }
                    else platz = -1;
                }
                if (platz >= 0) vk_weich_bauen(v, platz, i);
            }
        }
    }

    /* Weichkoerper gemeinsam in Teilschritten, damit sie sich stossen koennen */
    f3_vorher vp = f3_anfang(p, dt), vs[VK_WEICH];
    for (int k = 0; k < VK_WEICH; k++) if (v->s[k].belegt) {
        v->s[k].w.bremse_t = 0.5f; v->s[k].w.gas = 0;
        vs[k] = f3_anfang(&v->s[k].w, dt);
    }
    int getroffen[VK_WEICH] = { 0 };
    float ts = dt / (float)F3_SUB;
    for (int s = 0; s < F3_SUB; s++) {
        f3_teilschritt(p, ts);
        for (int k = 0; k < VK_WEICH; k++) if (v->s[k].belegt) f3_teilschritt(&v->s[k].w, ts);
        for (int k = 0; k < VK_WEICH; k++) {
            if (!v->s[k].belegt) continue;
            f3_welt* w = &v->s[k].w;
            if (vk_stoss(w, p)) getroffen[k] = 1;
            if (vk_stoss(p, w)) getroffen[k] = 1;
            for (int m = 0; m < VK_WEICH; m++) if (m != k && v->s[m].belegt) vk_stoss(w, &v->s[m].w);
        }
    }
    f3_ende(p, dt, vp);
    for (int k = 0; k < VK_WEICH; k++) {
        vk_weich* s = &v->s[k];
        if (!s->belegt) continue;
        f3_ende(&s->w, dt, vs[k]);
        s->alter += dt;
        if (getroffen[k] && !s->getroffen) { s->getroffen = 1; v->unfaelle++; }
        float x, z, hx, hz, sp; vk_lage(&s->w, &x, &z, &hx, &hz, &sp);
        float d = f3_abs(x - px) + f3_abs(z - pz);
        int n = s->auto_nr;
        if (s->w.nan_reset || d > 110.0f) { vk_weich_frei(v, k); vk_neu_setzen(v, n, px, pz, 70.0f); continue; }
        if (!s->getroffen && s->alter > 1.0f && d > 10.0f && s->w.dmg_prozent < 1.0f) {   /* nichts passiert: faehrt weiter */
            v->a[n].x = x; v->a[n].z = z; v->a[n].v = sp;
            vk_weich_frei(v, k);
        }
    }
}

#endif
