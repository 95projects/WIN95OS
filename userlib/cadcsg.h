/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef CADCSG_H
#define CADCSG_H

/*
 * cadcsg.h — Boolesche Koerper-Operationen und Netzaufbau fuer das CAD
 * (Header-only, keine Standardbibliothek).
 *
 * Verfahren: BSP-CSG (wie csg.js). Beide Koerper werden als Dreiecks-
 * "Suppe" in BSP-Baeume gelegt und gegeneinander beschnitten; das
 * Ergebnis ist eine Menge konvexer Polygone. Danach:
 *   1. Ecken verschweissen (Raster 1e-4),
 *   2. T-Verbindungen reparieren (Ecken, die mitten auf einer fremden
 *      Kante liegen, in diese Kante einfuegen),
 *   3. Kanten zwischen Polygonen mit deutlich verschiedener Normale
 *      als "Merkmalskanten" fuer die Anzeige sammeln,
 *   4. Polygone (auch nicht konvexe) per Ohrenschnitt in Dreiecke teilen.
 *
 * Bekannte Grenzen (bewusst, siehe CAD_STATUS.md): Rechnung in double mit
 * fester Toleranz 1e-5; Koerper, deren Flaechen GENAU aufeinander liegen
 * und gleich orientiert sind, koennen kleine Reste/Luecken ergeben. Der
 * Arbeitsspeicher ist begrenzt — bei Ueberlauf wird die Operation
 * abgebrochen (Rueckgabe -1), die Szene bleibt unveraendert.
 *
 * Speicher: eine Arena (ca_*), die der Aufrufer mit csg_arena() bereitstellt
 * und vor jeder Operation mit csg_reset() leert.
 */

#include "w95lib.h"

typedef struct { double x, y, z; } D3;

struct cpoly {
    struct cpoly* next;
    int n;
    double nx, ny, nz, w;      /* Ebene: n . p = w */
    D3* v;
};

struct cnode {
    double nx, ny, nz, w;
    int hat;
    struct cnode *front, *back;
    struct cpoly* polys;
};

/* Ergebnis eines Netzes (alles in der Arena) */
struct csg_erg {
    int nv, nt, ne;
    D3* v;
    uint32_t (*t)[3];
    uint32_t (*e)[2];
};

#define CSG_EPS 1e-5
#define CSG_MAXV 30000
#define CSG_MAXT 60000

/* ───────────── Arena ───────────── */
static uint8_t* ca_basis;
static uint64_t ca_groesse, ca_pos, ca_weich;
static int ca_voll;

static void csg_arena(void* basis, uint64_t groesse) {
    ca_basis = (uint8_t*)basis; ca_groesse = groesse;
    ca_weich = groesse > (1u << 20) ? groesse - (1u << 20) : groesse / 2;
}
static void csg_reset(void) { ca_pos = 0; ca_voll = 0; }

static void* ca_alloc(uint64_t n) {
    n = (n + 15) & ~15ULL;
    if (ca_pos + n > ca_weich) ca_voll = 1;
    if (ca_pos + n > ca_groesse) return ca_basis;   /* Ueberlauf: Vorgang wird verworfen */
    void* r = ca_basis + ca_pos;
    ca_pos += n;
    return r;
}
static void ca_nullen(void* p, uint64_t n) { uint8_t* b = (uint8_t*)p; for (uint64_t i = 0; i < n; i++) b[i] = 0; }

/* ───────────── Kleine Vektorhilfen (double) ───────────── */
static inline D3 d3(double x, double y, double z) { D3 r = { x, y, z }; return r; }
static inline D3 d_sub(D3 a, D3 b) { return d3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline double d_dot(D3 a, D3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline D3 d_cross(D3 a, D3 b) { return d3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
static inline double d_abs(double a) { return a < 0 ? -a : a; }

/* ───────────── Polygone ───────────── */
static struct cpoly* cp_neu(int n, double nx, double ny, double nz, double w) {
    struct cpoly* p = (struct cpoly*)ca_alloc(sizeof(struct cpoly));
    p->v = (D3*)ca_alloc(sizeof(D3) * (uint64_t)n);
    p->n = n; p->nx = nx; p->ny = ny; p->nz = nz; p->w = w; p->next = 0;
    return p;
}

static void cp_umdrehen(struct cpoly* p) {
    for (int i = 0, j = p->n - 1; i < j; i++, j--) { D3 t = p->v[i]; p->v[i] = p->v[j]; p->v[j] = t; }
    p->nx = -p->nx; p->ny = -p->ny; p->nz = -p->nz; p->w = -p->w;
}

/* Polygon schneiden. Koplanare Teile -> cf/cb, sonst f/b (Listen, vorne angehaengt).
 * p selbst wird weiterverwendet, wenn es nicht zerteilt wird. */
static void ca_teilen(double nx, double ny, double nz, double w, struct cpoly* p,
                      struct cpoly** cf, struct cpoly** cb, struct cpoly** f, struct cpoly** b) {
    enum { KOP = 0, VOR = 1, HIN = 2, SPA = 3 };
    int n = p->n;
    if (n > 120) n = 120;
    int typ = 0, t[128];
    double d[128];
    for (int i = 0; i < n; i++) {
        double dd = nx * p->v[i].x + ny * p->v[i].y + nz * p->v[i].z - w;
        int ty = dd < -CSG_EPS ? HIN : (dd > CSG_EPS ? VOR : KOP);
        typ |= ty; t[i] = ty; d[i] = dd;
    }
    if (typ == KOP) {
        if (nx * p->nx + ny * p->ny + nz * p->nz > 0) { p->next = *cf; *cf = p; }
        else { p->next = *cb; *cb = p; }
    } else if (typ == VOR) { p->next = *f; *f = p; }
    else if (typ == HIN) { p->next = *b; *b = p; }
    else {
        D3 fv[130], bv[130]; int nf = 0, nb = 0;
        for (int i = 0; i < n; i++) {
            int j = (i + 1) % n;
            int ti = t[i], tj = t[j];
            D3 vi = p->v[i], vj = p->v[j];
            if (ti != HIN) fv[nf++] = vi;
            if (ti != VOR) bv[nb++] = vi;
            if ((ti | tj) == SPA) {
                double s = d[i] / (d[i] - d[j]);
                D3 m = d3(vi.x + (vj.x - vi.x) * s, vi.y + (vj.y - vi.y) * s, vi.z + (vj.z - vi.z) * s);
                fv[nf++] = m; bv[nb++] = m;
            }
        }
        if (nf >= 3) {
            struct cpoly* q = cp_neu(nf, p->nx, p->ny, p->nz, p->w);
            for (int i = 0; i < nf; i++) q->v[i] = fv[i];
            q->next = *f; *f = q;
        }
        if (nb >= 3) {
            struct cpoly* q = cp_neu(nb, p->nx, p->ny, p->nz, p->w);
            for (int i = 0; i < nb; i++) q->v[i] = bv[i];
            q->next = *b; *b = q;
        }
    }
}

/* ───────────── BSP (alles iterativ, kein Rekursionsrisiko) ───────────── */
struct cwork { struct cnode* nd; struct cpoly* list; };
#define CSG_STK 32768
static struct cwork* ca_stk;
static int ca_sp;

static void ca_push(struct cnode* nd, struct cpoly* list) {
    if (ca_sp >= CSG_STK) { ca_voll = 1; return; }
    ca_stk[ca_sp].nd = nd; ca_stk[ca_sp].list = list; ca_sp++;
}

static struct cnode* cn_neu(void) {
    struct cnode* n = (struct cnode*)ca_alloc(sizeof(struct cnode));
    ca_nullen(n, sizeof(*n));
    return n;
}

/* Trennebene waehlen: von einigen Kandidaten den, der (in einer Stichprobe) am wenigsten zerschneidet und gut teilt.
 * Immer die erste Flaeche zu nehmen zerlegte z. B. Lochkreise in zehntausende Splitter. */
static struct cpoly* bsp_waehlen(struct cpoly* list) {
    int n = 0; for (struct cpoly* p = list; p; p = p->next) n++;
    if (n <= 3) return list;
    int schritt = n / 24 + 1, stich = n / 160 + 1, i = 0;
    struct cpoly* best = list; long wert = -1;
    for (struct cpoly* c = list; c; c = c->next, i++) {
        if (i % schritt) continue;
        long spalt = 0, vor = 0, hin = 0; int j = 0;
        for (struct cpoly* p = list; p; p = p->next, j++) {
            if (j % stich) continue;
            int v = 0, h = 0;
            for (int k = 0; k < p->n; k++) {
                double d = c->nx * p->v[k].x + c->ny * p->v[k].y + c->nz * p->v[k].z - c->w;
                if (d > CSG_EPS) v = 1; else if (d < -CSG_EPS) h = 1;
            }
            if (v && h) spalt++; else if (v) vor++; else if (h) hin++;
        }
        long w = spalt * 8 + (vor > hin ? vor - hin : hin - vor);
        if (wert < 0 || w < wert) { wert = w; best = c; }
    }
    return best;
}

static void bsp_bauen(struct cnode* root, struct cpoly* list) {
    ca_sp = 0; ca_push(root, list);
    while (ca_sp > 0 && !ca_voll) {
        struct cwork w = ca_stk[--ca_sp];
        if (!w.list) continue;
        struct cnode* nd = w.nd;
        if (!nd->hat) { const struct cpoly* t = bsp_waehlen(w.list); nd->nx = t->nx; nd->ny = t->ny; nd->nz = t->nz; nd->w = t->w; nd->hat = 1; }
        struct cpoly *cf = 0, *cb = 0, *f = 0, *b = 0;
        struct cpoly* p = w.list;
        while (p) { struct cpoly* nx = p->next; ca_teilen(nd->nx, nd->ny, nd->nz, nd->w, p, &cf, &cb, &f, &b); p = nx; if (ca_voll) break; }
        for (p = cf; p;) { struct cpoly* nx = p->next; p->next = nd->polys; nd->polys = p; p = nx; }
        for (p = cb; p;) { struct cpoly* nx = p->next; p->next = nd->polys; nd->polys = p; p = nx; }
        if (f) { if (!nd->front) nd->front = cn_neu(); ca_push(nd->front, f); }
        if (b) { if (!nd->back) nd->back = cn_neu(); ca_push(nd->back, b); }
    }
}

static void bsp_umkehren(struct cnode* root) {
    ca_sp = 0; ca_push(root, 0);
    while (ca_sp > 0) {
        struct cnode* nd = ca_stk[--ca_sp].nd;
        for (struct cpoly* p = nd->polys; p; p = p->next) cp_umdrehen(p);
        nd->nx = -nd->nx; nd->ny = -nd->ny; nd->nz = -nd->nz; nd->w = -nd->w;
        struct cnode* t = nd->front; nd->front = nd->back; nd->back = t;
        if (nd->front) ca_push(nd->front, 0);
        if (nd->back) ca_push(nd->back, 0);
    }
}

/* Liste an 'bsp' beschneiden: alles, was im Inneren liegt, faellt weg */
static struct cpoly* bsp_beschneiden(struct cnode* root, struct cpoly* list) {
    struct cpoly* out = 0;
    int basis = ca_sp;     /* Stapel koennte vom Aufrufer in Benutzung sein -> nur ueber Basis arbeiten */
    (void)basis;
    ca_sp = 0; ca_push(root, list);
    while (ca_sp > 0 && !ca_voll) {
        struct cwork w = ca_stk[--ca_sp];
        if (!w.list) continue;
        struct cnode* nd = w.nd;
        if (!nd->hat) { struct cpoly* p = w.list; while (p) { struct cpoly* nx = p->next; p->next = out; out = p; p = nx; } continue; }
        struct cpoly *cf = 0, *cb = 0, *f = 0, *b = 0;
        struct cpoly* p = w.list;
        while (p) { struct cpoly* nx = p->next; ca_teilen(nd->nx, nd->ny, nd->nz, nd->w, p, &cf, &cb, &f, &b); p = nx; if (ca_voll) break; }
        /* koplanar vorne -> vorne, koplanar hinten -> hinten */
        for (p = cf; p;) { struct cpoly* nx = p->next; p->next = f; f = p; p = nx; }
        for (p = cb; p;) { struct cpoly* nx = p->next; p->next = b; b = p; p = nx; }
        if (nd->front) ca_push(nd->front, f);
        else for (p = f; p;) { struct cpoly* nx = p->next; p->next = out; out = p; p = nx; }
        if (nd->back) ca_push(nd->back, b);       /* sonst: verworfen */
    }
    return out;
}

/* Alle Polygone des Baumes von 'a' gegen den Baum 'b' beschneiden */
static void bsp_gegen(struct cnode* a, struct cnode* b) {
    /* Knotenliste von a zuerst einsammeln (der Stapel wird von bsp_beschneiden benutzt) */
    int cap = 4096, n = 0;
    struct cnode** liste = (struct cnode**)ca_alloc(sizeof(struct cnode*) * (uint64_t)cap);
    struct cnode** arbeit = (struct cnode**)ca_alloc(sizeof(struct cnode*) * 32768);
    int ap = 0; arbeit[ap++] = a;
    while (ap > 0 && !ca_voll) {
        struct cnode* nd = arbeit[--ap];
        if (n >= cap) {
            struct cnode** neu = (struct cnode**)ca_alloc(sizeof(struct cnode*) * (uint64_t)cap * 2);
            for (int i = 0; i < n; i++) neu[i] = liste[i];
            liste = neu; cap *= 2;
        }
        liste[n++] = nd;
        if (nd->front && ap < 32768) arbeit[ap++] = nd->front;
        if (nd->back && ap < 32768) arbeit[ap++] = nd->back;
    }
    for (int i = 0; i < n && !ca_voll; i++) liste[i]->polys = bsp_beschneiden(b, liste[i]->polys);
}

static struct cpoly* bsp_alle(struct cnode* root) {
    struct cpoly* out = 0;
    ca_sp = 0; ca_push(root, 0);
    while (ca_sp > 0) {
        struct cnode* nd = ca_stk[--ca_sp].nd;
        for (struct cpoly* p = nd->polys; p;) { struct cpoly* nx = p->next; p->next = out; out = p; p = nx; }
        nd->polys = 0;      /* Polygone gehen an den Aufrufer */
        if (nd->front) ca_push(nd->front, 0);
        if (nd->back) ca_push(nd->back, 0);
    }
    return out;
}

/* Dreiecke (3 D3 je Dreieck, gegen den Uhrzeigersinn von aussen) -> Polygonliste */
static struct cpoly* csg_polys_aus_dreiecken(const D3* tri, int nt) {
    struct cpoly* list = 0;
    for (int i = 0; i < nt; i++) {
        D3 a = tri[i * 3], b = tri[i * 3 + 1], c = tri[i * 3 + 2];
        D3 n = d_cross(d_sub(b, a), d_sub(c, a));
        double l = __builtin_sqrt(d_dot(n, n));
        if (l < 1e-12) continue;
        n.x /= l; n.y /= l; n.z /= l;
        struct cpoly* p = cp_neu(3, n.x, n.y, n.z, d_dot(n, a));
        p->v[0] = a; p->v[1] = b; p->v[2] = c;
        p->next = list; list = p;
    }
    return list;
}

/* ───────────── Polygonmenge -> Netz ───────────── */
struct cw_wert { int64_t x, y, z; int idx; };

static void ca_sort_u64(uint64_t* key, int* pay, int n) {
    for (int gap = n / 2; gap > 0; gap /= 2)
        for (int i = gap; i < n; i++) {
            uint64_t k = key[i]; int pl = pay[i]; int j = i;
            while (j >= gap && key[j - gap] > k) { key[j] = key[j - gap]; pay[j] = pay[j - gap]; j -= gap; }
            key[j] = k; pay[j] = pl;
        }
}
static void ca_sort_dbl(double* key, int* pay, int n) {
    for (int gap = n / 2; gap > 0; gap /= 2)
        for (int i = gap; i < n; i++) {
            double k = key[i]; int pl = pay[i]; int j = i;
            while (j >= gap && key[j - gap] > k) { key[j] = key[j - gap]; pay[j] = pay[j - gap]; j -= gap; }
            key[j] = k; pay[j] = pl;
        }
}

/* Polygone ('ids': Ecken-Indexlisten) -> Dreiecke + Merkmalskanten */
static int csg_netz(struct cpoly* list, struct csg_erg* erg) {
    erg->nv = erg->nt = erg->ne = 0;
    int np = 0, nsum = 0;
    for (struct cpoly* p = list; p; p = p->next) { np++; nsum += p->n; }
    if (np == 0) return -2;
    if (nsum > 4 * CSG_MAXV) return -1;

    /* 1. verschweissen */
    int tsize = 1; while (tsize < nsum * 2) tsize <<= 1;
    struct cw_wert* tab = (struct cw_wert*)ca_alloc(sizeof(struct cw_wert) * (uint64_t)tsize);
    for (int i = 0; i < tsize; i++) tab[i].idx = -1;
    D3* verts = (D3*)ca_alloc(sizeof(D3) * (uint64_t)nsum);
    int nv = 0;
    int* pstart = (int*)ca_alloc(sizeof(int) * (uint64_t)(np + 1));
    int* pidx = (int*)ca_alloc(sizeof(int) * (uint64_t)nsum);
    int k = 0, pi = 0;
    if (ca_voll) return -1;
    for (struct cpoly* p = list; p; p = p->next, pi++) {
        pstart[pi] = k;
        int first = k;
        for (int i = 0; i < p->n; i++) {
            D3 v = p->v[i];
            int64_t qx = (int64_t)(v.x * 1e4 + (v.x < 0 ? -0.5 : 0.5));
            int64_t qy = (int64_t)(v.y * 1e4 + (v.y < 0 ? -0.5 : 0.5));
            int64_t qz = (int64_t)(v.z * 1e4 + (v.z < 0 ? -0.5 : 0.5));
            uint64_t h = (uint64_t)qx * 73856093ULL ^ (uint64_t)qy * 19349663ULL ^ (uint64_t)qz * 83492791ULL;
            int s = (int)(h & (uint64_t)(tsize - 1));
            int id = -1;
            while (tab[s].idx >= 0) {
                if (tab[s].x == qx && tab[s].y == qy && tab[s].z == qz) { id = tab[s].idx; break; }
                s = (s + 1) & (tsize - 1);
            }
            if (id < 0) {
                id = nv++; verts[id] = v;
                tab[s].x = qx; tab[s].y = qy; tab[s].z = qz; tab[s].idx = id;
            }
            /* gleiche Nachbarn nacheinander ueberspringen */
            if (k > first && pidx[k - 1] == id) continue;
            pidx[k++] = id;
        }
        while (k - first > 1 && pidx[k - 1] == pidx[first]) k--;
    }
    pstart[np] = k;
    if (nv > CSG_MAXV) return -1;

    /* 2. T-Verbindungen reparieren */
    double* sx = (double*)ca_alloc(sizeof(double) * (uint64_t)nv);
    int* ord = (int*)ca_alloc(sizeof(int) * (uint64_t)nv);
    for (int i = 0; i < nv; i++) { sx[i] = verts[i].x; ord[i] = i; }
    ca_sort_dbl(sx, ord, nv);
    int* q2start = (int*)ca_alloc(sizeof(int) * (uint64_t)(np + 1));
    int cap2 = nsum * 2 + 64;
    int* q2 = (int*)ca_alloc(sizeof(int) * (uint64_t)cap2);
    int k2 = 0;
    if (ca_voll) return -1;
    for (int p = 0; p < np; p++) {
        q2start[p] = k2;
        int n = pstart[p + 1] - pstart[p];
        const int* q = pidx + pstart[p];
        for (int i = 0; i < n; i++) {
            int a = q[i], b = q[(i + 1) % n];
            if (k2 + 20 >= cap2) return -1;
            q2[k2++] = a;
            D3 va = verts[a], vb = verts[b];
            D3 ab = d_sub(vb, va);
            double ll = d_dot(ab, ab);
            if (ll < 1e-12) continue;
            double xmin = (va.x < vb.x ? va.x : vb.x) - 2e-4, xmax = (va.x > vb.x ? va.x : vb.x) + 2e-4;
            double ymin = (va.y < vb.y ? va.y : vb.y) - 2e-4, ymax = (va.y > vb.y ? va.y : vb.y) + 2e-4;
            double zmin = (va.z < vb.z ? va.z : vb.z) - 2e-4, zmax = (va.z > vb.z ? va.z : vb.z) + 2e-4;
            int lo = 0, hi = nv;
            while (lo < hi) { int mid = (lo + hi) / 2; if (sx[mid] < xmin) lo = mid + 1; else hi = mid; }
            int cnt = 0; int cid[16]; double ct[16];
            for (int s = lo; s < nv && sx[s] <= xmax; s++) {
                int c = ord[s];
                if (c == a || c == b) continue;
                D3 vc = verts[c];
                if (vc.y < ymin || vc.y > ymax || vc.z < zmin || vc.z > zmax) continue;
                D3 ac = d_sub(vc, va);
                double t = d_dot(ac, ab) / ll;
                if (t <= 1e-6 || t >= 1 - 1e-6) continue;
                D3 r = d3(ac.x - ab.x * t, ac.y - ab.y * t, ac.z - ab.z * t);
                if (d_dot(r, r) > 4e-8) continue;
                if (cnt < 16) {
                    int j = cnt++;
                    while (j > 0 && ct[j - 1] > t) { ct[j] = ct[j - 1]; cid[j] = cid[j - 1]; j--; }
                    ct[j] = t; cid[j] = c;
                }
            }
            for (int j = 0; j < cnt; j++) q2[k2++] = cid[j];
        }
    }
    q2start[np] = k2;

    /* Normalen (Newell) je Polygon */
    D3* pn = (D3*)ca_alloc(sizeof(D3) * (uint64_t)np);
    for (int p = 0; p < np; p++) {
        int n = q2start[p + 1] - q2start[p];
        const int* q = q2 + q2start[p];
        D3 nn = d3(0, 0, 0);
        for (int i = 0; i < n; i++) {
            D3 a = verts[q[i]], b = verts[q[(i + 1) % n]];
            nn.x += (a.y - b.y) * (a.z + b.z);
            nn.y += (a.z - b.z) * (a.x + b.x);
            nn.z += (a.x - b.x) * (a.y + b.y);
        }
        double l = __builtin_sqrt(d_dot(nn, nn));
        if (l > 1e-18) { nn.x /= l; nn.y /= l; nn.z /= l; }
        pn[p] = nn;
    }

    /* 3. Merkmalskanten */
    int ner = k2;
    uint64_t* ekey = (uint64_t*)ca_alloc(sizeof(uint64_t) * (uint64_t)ner);
    int* epol = (int*)ca_alloc(sizeof(int) * (uint64_t)ner);
    int* ea = (int*)ca_alloc(sizeof(int) * (uint64_t)ner);
    int* eb = (int*)ca_alloc(sizeof(int) * (uint64_t)ner);
    int ne = 0;
    for (int p = 0; p < np; p++) {
        int n = q2start[p + 1] - q2start[p];
        const int* q = q2 + q2start[p];
        for (int i = 0; i < n; i++) {
            int a = q[i], b = q[(i + 1) % n];
            if (a == b) continue;
            int lo2 = a < b ? a : b, hi2 = a < b ? b : a;
            ekey[ne] = ((uint64_t)lo2 << 32) | (uint64_t)hi2; epol[ne] = p; ea[ne] = lo2; eb[ne] = hi2; ne++;
        }
    }
    if (ca_voll) return -1;
    ca_sort_u64(ekey, epol, ne);
    int ecap = 4096;
    uint32_t (*kanten)[2] = (uint32_t (*)[2])ca_alloc(sizeof(uint32_t) * 2 * (uint64_t)ecap);
    int nk = 0;
    for (int i = 0; i < ne;) {
        int j = i; while (j < ne && ekey[j] == ekey[i]) j++;
        int cnt = j - i, feature = 0;
        if (cnt == 2) {
            D3 n1 = pn[epol[i]], n2 = pn[epol[i + 1]];
            if (d_dot(n1, n2) < 0.93) feature = 1;
        } else if (cnt > 2) feature = 1;
        if (feature) {
            if (nk >= ecap) {
                uint32_t (*neu)[2] = (uint32_t (*)[2])ca_alloc(sizeof(uint32_t) * 2 * (uint64_t)ecap * 2);
                for (int m = 0; m < nk; m++) { neu[m][0] = kanten[m][0]; neu[m][1] = kanten[m][1]; }
                kanten = neu; ecap *= 2;
            }
            kanten[nk][0] = (uint32_t)(ekey[i] >> 32); kanten[nk][1] = (uint32_t)(ekey[i] & 0xFFFFFFFFu); nk++;
        }
        i = j;
    }

    /* 4. Dreiecke (Ohrenschnitt) */
    uint32_t (*tris)[3] = (uint32_t (*)[3])ca_alloc(sizeof(uint32_t) * 3 * (uint64_t)CSG_MAXT);
    int nt = 0;
    int work[256];
    for (int p = 0; p < np && !ca_voll; p++) {
        int n = q2start[p + 1] - q2start[p];
        if (n < 3) continue;
        if (n > 256) n = 256;
        const int* q = q2 + q2start[p];
        for (int i = 0; i < n; i++) work[i] = q[i];
        D3 nn = pn[p];
        /* Projektion: dominante Achse weglassen */
        double ax = d_abs(nn.x), ay = d_abs(nn.y), az = d_abs(nn.z);
        int drop = (ax >= ay && ax >= az) ? 0 : (ay >= az ? 1 : 2);
        double sgn = (drop == 0 ? nn.x : drop == 1 ? -nn.y : nn.z) < 0 ? -1.0 : 1.0;
#define PX(i) (drop == 0 ? verts[work[i]].y : verts[work[i]].x)
#define PY(i) (drop == 2 ? verts[work[i]].y : verts[work[i]].z)
        int m = n, guard = 0;
        while (m > 3 && guard++ < 4000) {
            int ear = -1, kollinear = -1;
            for (int i = 0; i < m && ear < 0; i++) {
                int ip = (i + m - 1) % m, in = (i + 1) % m;
                double ux = PX(i) - PX(ip), uy = PY(i) - PY(ip), vx = PX(in) - PX(i), vy = PY(in) - PY(i);
                double cr = (ux * vy - uy * vx) * sgn;
                if (d_abs(cr) < 1e-12) { if (kollinear < 0) kollinear = i; continue; }
                if (cr < 0) continue;
                int frei = 1;
                for (int j = 0; j < m && frei; j++) {
                    if (j == i || j == ip || j == in) continue;
                    double px = PX(j), py = PY(j);
                    double d1 = ((PX(i) - PX(ip)) * (py - PY(ip)) - (PY(i) - PY(ip)) * (px - PX(ip))) * sgn;
                    double d2 = ((PX(in) - PX(i)) * (py - PY(i)) - (PY(in) - PY(i)) * (px - PX(i))) * sgn;
                    double d3v = ((PX(ip) - PX(in)) * (py - PY(in)) - (PY(ip) - PY(in)) * (px - PX(in))) * sgn;
                    if (d1 > 1e-12 && d2 > 1e-12 && d3v > -1e-12) frei = 0;   /* auch ein Punkt genau auf der Diagonale sperrt */
                }
                if (frei) ear = i;
            }
            int weg;
            if (ear >= 0) {
                int ip = (ear + m - 1) % m, in = (ear + 1) % m;
                if (nt < CSG_MAXT) { tris[nt][0] = (uint32_t)work[ip]; tris[nt][1] = (uint32_t)work[ear]; tris[nt][2] = (uint32_t)work[in]; nt++; }
                weg = ear;
            } else if (kollinear >= 0) weg = kollinear;
            else weg = 0;     /* Notfall (numerisch kaputtes Polygon) */
            for (int i = weg; i < m - 1; i++) work[i] = work[i + 1];
            m--;
        }
        if (m == 3) {
            double cr = ((PX(1) - PX(0)) * (PY(2) - PY(0)) - (PY(1) - PY(0)) * (PX(2) - PX(0))) * sgn;
            if (cr > 1e-12 && nt < CSG_MAXT) { tris[nt][0] = (uint32_t)work[0]; tris[nt][1] = (uint32_t)work[1]; tris[nt][2] = (uint32_t)work[2]; nt++; }
        }
#undef PX
#undef PY
    }
    if (ca_voll) return -1;
    if (nt == 0) return -2;
    erg->nv = nv; erg->v = verts; erg->nt = nt; erg->t = tris; erg->ne = nk; erg->e = kanten;
    return 0;
}

/* ───────────── Operationen ───────────── */
enum { CSG_VEREINIGUNG, CSG_DIFFERENZ, CSG_SCHNITT };

static int csg_boolesch(int op, const D3* ta, int na, const D3* tb, int nb, struct csg_erg* erg) {
    ca_stk = (struct cwork*)ca_alloc(sizeof(struct cwork) * CSG_STK);
    struct cnode* a = cn_neu();
    struct cnode* b = cn_neu();
    bsp_bauen(a, csg_polys_aus_dreiecken(ta, na));
    bsp_bauen(b, csg_polys_aus_dreiecken(tb, nb));
    if (ca_voll) return -1;
    if (op == CSG_VEREINIGUNG) {
        bsp_gegen(a, b); bsp_gegen(b, a);
        bsp_umkehren(b); bsp_gegen(b, a); bsp_umkehren(b);
        bsp_bauen(a, bsp_alle(b));
    } else if (op == CSG_DIFFERENZ) {
        bsp_umkehren(a); bsp_gegen(a, b); bsp_gegen(b, a);
        bsp_umkehren(b); bsp_gegen(b, a); bsp_umkehren(b);
        bsp_bauen(a, bsp_alle(b)); bsp_umkehren(a);
    } else {
        bsp_umkehren(a); bsp_gegen(b, a); bsp_umkehren(b);
        bsp_gegen(a, b); bsp_gegen(b, a);
        bsp_bauen(a, bsp_alle(b)); bsp_umkehren(a);
    }
    if (ca_voll) return -1;
    return csg_netz(bsp_alle(a), erg);
}

/* Extrusion eines Streckenzugs (x,y) auf z = 0 um h nach oben (h < 0: nach unten) */
static int csg_extrusion(const double* px, const double* py, int n, double h, struct csg_erg* erg) {
    if (n < 3 || n > 64 || d_abs(h) < 1e-9) return -2;
    double flaeche = 0;
    for (int i = 0; i < n; i++) { int j = (i + 1) % n; flaeche += px[i] * py[j] - px[j] * py[i]; }
    if (d_abs(flaeche) < 1e-9) return -2;
    double zlo = h < 0 ? h : 0, zhi = h < 0 ? 0 : h;
    int rev = flaeche < 0;
    struct cpoly* list = 0;
    struct cpoly* top = cp_neu(n, 0, 0, 1, zhi);
    struct cpoly* bot = cp_neu(n, 0, 0, -1, -zlo);
    for (int i = 0; i < n; i++) {
        int s = rev ? n - 1 - i : i;
        top->v[i] = d3(px[s], py[s], zhi);
        bot->v[n - 1 - i] = d3(px[s], py[s], zlo);
    }
    top->next = list; list = top; bot->next = list; list = bot;
    for (int i = 0; i < n; i++) {
        int s0 = rev ? n - 1 - i : i, s1 = rev ? n - 1 - ((i + 1) % n) : (i + 1) % n;
        struct cpoly* q = cp_neu(4, 0, 0, 0, 0);
        q->v[0] = d3(px[s0], py[s0], zlo); q->v[1] = d3(px[s1], py[s1], zlo);
        q->v[2] = d3(px[s1], py[s1], zhi); q->v[3] = d3(px[s0], py[s0], zhi);
        q->next = list; list = q;
    }
    return csg_netz(list, erg);
}

/* Schneidet sich der Streckenzug selbst? (O(n^2), n <= 64) */
static int csg_selbstschnitt(const double* px, const double* py, int n) {
    for (int i = 0; i < n; i++) {
        int i2 = (i + 1) % n;
        for (int j = i + 1; j < n; j++) {
            int j2 = (j + 1) % n;
            if (j == i2 || j2 == i) continue;
            double d1x = px[i2] - px[i], d1y = py[i2] - py[i], d2x = px[j2] - px[j], d2y = py[j2] - py[j];
            double den = d1x * d2y - d1y * d2x;
            if (d_abs(den) < 1e-12) continue;
            double t = ((px[j] - px[i]) * d2y - (py[j] - py[i]) * d2x) / den;
            double u = ((px[j] - px[i]) * d1y - (py[j] - py[i]) * d1x) / den;
            if (t > 1e-9 && t < 1 - 1e-9 && u > 1e-9 && u < 1 - 1e-9) return 1;
        }
    }
    return 0;
}

#endif /* CADCSG_H */
