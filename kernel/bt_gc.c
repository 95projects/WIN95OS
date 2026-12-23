/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Allgemeiner GATT-Client, siehe bt_gc.h. Eigene Implementierung nach der Bluetooth-Core-Spezifikation (ATT/GATT). */
#include "bt_gc.h"
#include "bt_l2cap.h"
#include "timer.h"
#include "string.h"

#define GC_SITZE   2
#define GC_NQ      8
#define GC_NQ_MAX  185
#define GC_OP_PUF  512

enum { S_AUS = 0, S_MTU, S_DIENSTE, S_MERKMALE, S_CCCD, S_BEREIT, S_FEHLER };
enum { OP_KEINE = 0, OP_LESEN, OP_SCHREIBEN, OP_CCCD };

struct dst { uint8_t uuid[16]; uint16_t von, bis; };
struct nq_e { uint16_t h; uint8_t n; uint8_t d[GC_NQ_MAX]; };

struct gc {
    int      schritt;
    uint16_t handle, mtu;
    struct dst dienst[BT_GC_DIENSTE]; int dn;
    struct bt_gc_merkmal m[BT_GC_MERKMALE]; uint8_t m_dienst[BT_GC_MERKMALE]; int mn;
    int      lauf;                 /* Dienstnummer beim Merkmal-/CCCD-Suchen */
    uint16_t naechst;              /* naechstes Start-Handle */
    uint64_t frist; int offen;
    const char* fehler;
    /* laufende Operation */
    int      op, op_fertig, op_fehler_code; uint16_t op_h, op_n;
    uint8_t  op_puf[GC_OP_PUF];
    struct nq_e nq[GC_NQ]; int nk, nf;
};
static struct gc G[GC_SITZE];

static uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static void wr16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static struct gc* sitz(uint16_t h) { for (int i = 0; i < GC_SITZE; i++) if (G[i].schritt != S_AUS && G[i].handle == h) return &G[i]; return 0; }

void bt_gc_uuid16(uint16_t u, uint8_t* o) {
    static const uint8_t basis[16] = { 0xFB, 0x34, 0x9B, 0x5F, 0x80, 0x00, 0x00, 0x80, 0x00, 0x10, 0x00, 0x00, 0, 0, 0, 0 };
    memcpy(o, basis, 16); o[12] = (uint8_t)u; o[13] = (uint8_t)(u >> 8);
}
static void uuid_aus(const uint8_t* p, int len, uint8_t* o) { if (len == 2) bt_gc_uuid16(rd16(p), o); else memcpy(o, p, 16); }

static void att(struct gc* z, const uint8_t* d, uint16_t n) {
    bt_l2cap_fest_senden(z->handle, BT_CID_ATT, d, n);
    z->frist = timer_get_ticks() + 500;
    z->offen = 1;
}
static void fehler(struct gc* z, const char* t) { z->schritt = S_FEHLER; z->fehler = t; z->offen = 0; z->op = OP_KEINE; }

/* ─── Entdeckung ─── */
static void frage_dienste(struct gc* z) {
    uint8_t d[7] = { 0x10 }; wr16(d + 1, z->naechst); wr16(d + 3, 0xFFFF); wr16(d + 5, 0x2800);
    z->schritt = S_DIENSTE; att(z, d, 7);
}
static void frage_typ(struct gc* z, uint16_t von, uint16_t bis, uint16_t typ) {
    uint8_t d[7] = { 0x08 }; wr16(d + 1, von); wr16(d + 3, bis); wr16(d + 5, typ);
    att(z, d, 7);
}
static void merkmale_weiter(struct gc* z) {          /* naechsten Dienst mit Merkmalen abfragen */
    if (z->lauf >= z->dn) { z->lauf = 0; z->naechst = z->dienst[0].von; z->schritt = S_CCCD; if (z->dn == 0) { z->schritt = S_BEREIT; return; } frage_typ(z, z->dienst[0].von, z->dienst[0].bis, 0x2902); return; }
    z->naechst = z->dienst[z->lauf].von; z->schritt = S_MERKMALE;
    frage_typ(z, z->naechst, z->dienst[z->lauf].bis, 0x2803);
}
static void cccd_weiter(struct gc* z) {
    z->lauf++;
    if (z->lauf >= z->dn) { z->schritt = S_BEREIT; z->offen = 0; return; }
    z->naechst = z->dienst[z->lauf].von;
    frage_typ(z, z->naechst, z->dienst[z->lauf].bis, 0x2902);
}

static void op_fertig(struct gc* z, int ok, int code) { z->op_fertig = ok ? 1 : -1; z->op_fehler_code = code; z->offen = 0; }

static void att_fehlerantwort(struct gc* z, const uint8_t* d, uint16_t n) {
    int err = n > 4 ? d[4] : 0;
    if (z->schritt == S_MTU) { z->naechst = 1; frage_dienste(z); return; }                  /* MTU-Austausch nicht unterstuetzt */
    if (z->schritt == S_DIENSTE) { if (err == 0x0A) { z->lauf = 0; merkmale_weiter(z); } else fehler(z, err == 0x05 || err == 0x0F || err == 0x08 ? "Geraet verlangt Kopplung/Verschluesselung" : "Dienstsuche fehlgeschlagen"); return; }
    if (z->schritt == S_MERKMALE) { if (err == 0x0A) { z->lauf++; merkmale_weiter(z); } else fehler(z, "Merkmalsuche fehlgeschlagen"); return; }
    if (z->schritt == S_CCCD) { if (err == 0x0A) cccd_weiter(z); else fehler(z, "CCCD-Suche fehlgeschlagen"); return; }
    if (z->schritt == S_BEREIT && z->op != OP_KEINE) { op_fertig(z, 0, err); return; }
    fehler(z, "Fehlerantwort vom Geraet");
}

int bt_gc_att_rx(uint16_t handle, const uint8_t* d, uint16_t n) {
    struct gc* z = sitz(handle);
    if (!z || n < 1) return 0;
    uint8_t op = d[0];
    if (op == 0x1B || op == 0x1D) {                      /* Benachrichtigung / Anzeige */
        if (op == 0x1D) { uint8_t c = 0x1E; bt_l2cap_fest_senden(handle, BT_CID_ATT, &c, 1); }
        if (n < 3) return 1;
        if (z->nk - z->nf >= GC_NQ) z->nf++;             /* voll: aeltester faellt weg */
        struct nq_e* e = &z->nq[z->nk % GC_NQ]; z->nk++;
        e->h = rd16(d + 1); e->n = (uint8_t)(n - 3 > GC_NQ_MAX ? GC_NQ_MAX : n - 3); memcpy(e->d, d + 3, e->n);
        return 1;
    }
    if (op == 0x02) { uint8_t r[3] = { 0x03 }; wr16(r + 1, 23); bt_l2cap_fest_senden(handle, BT_CID_ATT, r, 3); return 1; }
    if (!z->offen) return 1;
    z->offen = 0;
    if (op == 0x01) { att_fehlerantwort(z, d, n); return 1; }
    switch (z->schritt) {
    case S_MTU:
        if (op == 0x03 && n >= 3) { uint16_t m = rd16(d + 1); z->mtu = m < 23 ? 23 : (m > 185 ? 185 : m); }
        z->naechst = 1; frage_dienste(z); break;
    case S_DIENSTE: {
        if (op != 0x11 || n < 2) { fehler(z, "Dienstsuche unlesbar"); break; }
        int len = d[1]; uint16_t letzte = 0;
        if (len != 6 && len != 20) { fehler(z, "Dienstsuche unlesbar"); break; }
        for (int p = 2; p + len <= n; p += len) {
            uint16_t von = rd16(d + p), bis = rd16(d + p + 2);
            if (z->dn < BT_GC_DIENSTE) { struct dst* s = &z->dienst[z->dn++]; s->von = von; s->bis = bis; uuid_aus(d + p + 4, len - 4, s->uuid); }
            letzte = bis;
        }
        if (letzte == 0 || letzte >= 0xFFFF) { z->lauf = 0; merkmale_weiter(z); }
        else { z->naechst = (uint16_t)(letzte + 1); frage_dienste(z); }
        break;
    }
    case S_MERKMALE: {
        if (op != 0x09 || n < 2) { fehler(z, "Merkmalsuche unlesbar"); break; }
        int len = d[1]; uint16_t letzte = 0;
        if (len != 7 && len != 21) { fehler(z, "Merkmalsuche unlesbar"); break; }
        for (int p = 2; p + len <= n; p += len) {
            letzte = rd16(d + p);
            if (z->mn < BT_GC_MERKMALE) {
                struct bt_gc_merkmal* m = &z->m[z->mn]; memset(m, 0, sizeof *m);
                m->eig = d[p + 2]; m->wert_h = rd16(d + p + 3); uuid_aus(d + p + 5, len - 5, m->uuid);
                z->m_dienst[z->mn] = (uint8_t)z->lauf; z->mn++;
            }
        }
        if (letzte == 0 || letzte >= z->dienst[z->lauf].bis) { z->lauf++; merkmale_weiter(z); }
        else { z->naechst = (uint16_t)(letzte + 1); frage_typ(z, z->naechst, z->dienst[z->lauf].bis, 0x2803); }
        break;
    }
    case S_CCCD: {
        if (op != 0x09 || n < 2 || d[1] != 4) { cccd_weiter(z); break; }
        uint16_t letzte = 0;
        for (int p = 2; p + 4 <= n; p += 4) {
            uint16_t ch = rd16(d + p); letzte = ch;
            int best = -1;                                  /* Merkmal dieses Dienstes mit dem groessten Wert-Handle unter ch */
            for (int i = 0; i < z->mn; i++) if (z->m_dienst[i] == z->lauf && z->m[i].wert_h < ch && (best < 0 || z->m[i].wert_h > z->m[best].wert_h)) best = i;
            if (best >= 0 && !z->m[best].cccd_h) z->m[best].cccd_h = ch;
        }
        if (letzte == 0 || letzte >= z->dienst[z->lauf].bis) cccd_weiter(z);
        else { z->naechst = (uint16_t)(letzte + 1); frage_typ(z, z->naechst, z->dienst[z->lauf].bis, 0x2902); }
        break;
    }
    case S_BEREIT:
        if (z->op == OP_LESEN) {
            if ((op != 0x0B && op != 0x0D) || n < 1) { op_fertig(z, 0, 0); break; }
            uint16_t k = (uint16_t)(n - 1);
            if (z->op_n + k > GC_OP_PUF) k = (uint16_t)(GC_OP_PUF - z->op_n);
            memcpy(z->op_puf + z->op_n, d + 1, k); z->op_n = (uint16_t)(z->op_n + k);
            if (n >= z->mtu && z->op_n < GC_OP_PUF) {        /* volle Antwort: es koennte mehr geben */
                uint8_t b[5] = { 0x0C }; wr16(b + 1, z->op_h); wr16(b + 3, z->op_n); att(z, b, 5); break;
            }
            op_fertig(z, 1, 0);
        } else if (z->op == OP_SCHREIBEN || z->op == OP_CCCD) {
            op_fertig(z, op == 0x13, 0);
        }
        break;
    default: break;
    }
    return 1;
}

int bt_gc_start(uint16_t handle) {
    if (sitz(handle)) return 0;
    struct gc* z = 0;
    for (int i = 0; i < GC_SITZE; i++) if (G[i].schritt == S_AUS) { z = &G[i]; break; }
    if (!z) return -1;
    memset(z, 0, sizeof *z);
    z->handle = handle; z->mtu = 23; z->fehler = "";
    z->schritt = S_MTU;
    uint8_t m[3] = { 0x02 }; wr16(m + 1, 185);
    att(z, m, 3);
    return 0;
}
void bt_gc_ende(uint16_t handle) { struct gc* z = sitz(handle); if (z) z->schritt = S_AUS; }
void bt_gc_weg(uint16_t handle) { bt_gc_ende(handle); }
int bt_gc_zustand(uint16_t h) { struct gc* z = sitz(h); if (!z) return BT_GC_AUS; return z->schritt == S_BEREIT ? BT_GC_BEREIT : z->schritt == S_FEHLER ? BT_GC_FEHLER : BT_GC_LAEUFT; }
const char* bt_gc_fehlertext(uint16_t h) { struct gc* z = sitz(h); return z ? z->fehler : ""; }
uint16_t bt_gc_mtu(uint16_t h) { struct gc* z = sitz(h); return z ? z->mtu : 23; }
int bt_gc_dienste_anzahl(uint16_t h) { struct gc* z = sitz(h); return z ? z->dn : 0; }
int bt_gc_merkmale_anzahl(uint16_t h) { struct gc* z = sitz(h); return z ? z->mn : 0; }
int bt_gc_dienst_da(uint16_t h, const uint8_t* u) { struct gc* z = sitz(h); if (!z) return 0; for (int i = 0; i < z->dn; i++) if (!memcmp(z->dienst[i].uuid, u, 16)) return 1; return 0; }
int bt_gc_merkmal_suchen(uint16_t h, const uint8_t* dienst, const uint8_t* merkmal, struct bt_gc_merkmal* aus) {
    struct gc* z = sitz(h); if (!z || z->schritt != S_BEREIT) return 0;
    for (int i = 0; i < z->mn; i++) {
        if (memcmp(z->m[i].uuid, merkmal, 16)) continue;
        if (dienst && memcmp(z->dienst[z->m_dienst[i]].uuid, dienst, 16)) continue;
        if (aus) *aus = z->m[i];
        return 1;
    }
    return 0;
}

/* ─── Operationen ─── */
static int frei(struct gc* z) { return z && z->schritt == S_BEREIT && z->op == OP_KEINE; }
int bt_gc_lesen(uint16_t h, uint16_t wh) {
    struct gc* z = sitz(h); if (!frei(z)) return -1;
    z->op = OP_LESEN; z->op_h = wh; z->op_n = 0; z->op_fertig = 0;
    uint8_t b[3] = { 0x0A }; wr16(b + 1, wh); att(z, b, 3);
    return 0;
}
int bt_gc_schreiben(uint16_t h, uint16_t wh, const void* daten, int n, int mit_antwort) {
    struct gc* z = sitz(h); if (!z || z->schritt != S_BEREIT || n < 0 || n > (int)z->mtu - 3) return -1;
    uint8_t b[3 + 185]; b[0] = mit_antwort ? 0x12 : 0x52; wr16(b + 1, wh); memcpy(b + 3, daten, (uint32_t)n);
    if (!mit_antwort) { return bt_l2cap_fest_senden(z->handle, BT_CID_ATT, b, (uint16_t)(3 + n)) == 0 ? 0 : -1; }
    if (!frei(z)) return -1;
    z->op = OP_SCHREIBEN; z->op_h = wh; z->op_fertig = 0;
    att(z, b, (uint16_t)(3 + n));
    return 0;
}
int bt_gc_abonnieren(uint16_t h, const struct bt_gc_merkmal* m, int anzeige) {
    struct gc* z = sitz(h); if (!m || !m->cccd_h || !frei(z)) return -1;
    uint8_t b[5] = { 0x12 }; wr16(b + 1, m->cccd_h); b[3] = (uint8_t)(anzeige ? 2 : 1); b[4] = 0;
    z->op = OP_CCCD; z->op_h = m->cccd_h; z->op_fertig = 0;
    att(z, b, 5);
    return 0;
}
int bt_gc_ergebnis(uint16_t h, void* puf, int max, int* n, int* code) {
    struct gc* z = sitz(h); if (!z) return -1;
    if (z->op == OP_KEINE) return -1;
    if (!z->op_fertig) return 0;
    int r = z->op_fertig;
    if (code) *code = z->op_fehler_code;
    if (r > 0 && z->op == OP_LESEN) { int k = z->op_n < max ? z->op_n : max; if (puf && k > 0) memcpy(puf, z->op_puf, (uint32_t)k); if (n) *n = k; }
    else if (n) *n = 0;
    z->op = OP_KEINE; z->op_fertig = 0;
    return r;
}
int bt_gc_benachrichtigung(uint16_t h, uint16_t* wh, void* puf, int max) {
    struct gc* z = sitz(h); if (!z || z->nf == z->nk) return -1;
    struct nq_e* e = &z->nq[z->nf % GC_NQ]; z->nf++;
    int k = e->n < max ? e->n : max; if (puf && k > 0) memcpy(puf, e->d, (uint32_t)k);
    if (wh) *wh = e->h;
    return k;
}

void bt_gc_tick(void) {
    uint64_t jetzt = timer_get_ticks();
    for (int i = 0; i < GC_SITZE; i++) {
        struct gc* z = &G[i];
        if (z->schritt == S_AUS || z->schritt == S_FEHLER || !z->offen) continue;
        if (jetzt > z->frist) {
            if (z->schritt == S_BEREIT) { z->offen = 0; op_fertig(z, 0, 0); }
            else fehler(z, "Keine Antwort vom Geraet (GATT)");
        }
    }
}
