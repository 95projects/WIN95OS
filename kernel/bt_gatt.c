/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "bt_gatt.h"
#include "bt_gc.h"
#include "bt_l2cap.h"
#include "timer.h"
#include "string.h"

#define ATTR_MAX 72
#define SUB_MAX  8
#define MAP_MAX  640
#define SITZ_MAX 2

#define U_PRIMARY   0x2800
#define U_CCCD      0x2902
#define U_REPREF    0x2908
#define U_DECL      0x2803
#define U_HID       0x1812
#define U_HIDINFO   0x2A4A
#define U_MAP       0x2A4B
#define U_REPORT    0x2A4D
#define U_BOOT_KB   0x2A22
#define U_BOOT_MOUSE 0x2A33
#define U_PROTO     0x2A4E

enum { G_AUS = 0, G_MTU, G_DIENST, G_ATTR, G_MAP, G_REF, G_CCCD, G_FERTIG };

struct attr { uint16_t h, u; };
struct sub { uint16_t wert_h, cccd_h, ref_h; uint8_t id, typ, art; };   /* art: 0 Report, 1 Boot-Tastatur, 2 Boot-Maus */

struct sitz {
    int      schritt;
    uint16_t handle;
    struct bt_hid_dev* d;
    uint16_t mtu;
    uint16_t svc_von, svc_bis;
    struct attr a[ATTR_MAX]; int an;
    uint16_t map_h, proto_h;
    uint8_t  map[MAP_MAX]; uint16_t map_n;
    struct sub s[SUB_MAX]; int sn;
    int      lauf;               /* Index fuer REF / CCCD */
    uint64_t frist;
    int      offen;              /* Anfrage unterwegs */
    int      boot;
};
static struct sitz Z[SITZ_MAX];

static uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static void wr16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

static struct sitz* sitz_von(uint16_t h) { for (int i = 0; i < SITZ_MAX; i++) if (Z[i].schritt && Z[i].handle == h) return &Z[i]; return 0; }

static void att(struct sitz* z, const uint8_t* d, uint16_t n) {
    bt_l2cap_fest_senden(z->handle, BT_CID_ATT, d, n);
    z->frist = timer_get_ticks() + 500;
    z->offen = 1;
}

static void fehler(struct sitz* z, const char* t) {
    struct bt_hid_dev* d = z->d;
    z->schritt = G_AUS;
    if (d) bt_hid_le_fehler(d, t);
}

static void anfrage_dienst(struct sitz* z) {
    uint8_t d[9] = { 0x06 }; wr16(d + 1, 1); wr16(d + 3, 0xFFFF); wr16(d + 5, U_PRIMARY); wr16(d + 7, U_HID);
    z->schritt = G_DIENST;
    att(z, d, 9);
}
static void anfrage_attr(struct sitz* z, uint16_t von) {
    uint8_t d[5] = { 0x04 }; wr16(d + 1, von); wr16(d + 3, z->svc_bis);
    z->schritt = G_ATTR;
    att(z, d, 5);
}
static void anfrage_lesen(struct sitz* z, uint16_t h, uint16_t offset) {
    if (offset == 0) { uint8_t d[3] = { 0x0A }; wr16(d + 1, h); att(z, d, 3); }
    else { uint8_t d[5] = { 0x0C }; wr16(d + 1, h); wr16(d + 3, offset); att(z, d, 5); }
}
static void anfrage_schreiben(struct sitz* z, uint16_t h, uint16_t wert) {
    uint8_t d[5] = { 0x12 }; wr16(d + 1, h); wr16(d + 3, wert);
    att(z, d, 5);
}


/* Aus der Attributliste Berichte und Beschreibungen heraussuchen */
static void auswerten(struct sitz* z) {
    z->sn = 0; z->map_h = 0; z->proto_h = 0;
    for (int i = 0; i < z->an; i++) {
        uint16_t u = z->a[i].u;
        if (u == U_MAP) z->map_h = z->a[i].h;
        else if (u == U_PROTO) z->proto_h = z->a[i].h;
        else if ((u == U_REPORT || u == U_BOOT_KB || u == U_BOOT_MOUSE) && z->sn < SUB_MAX) {
            struct sub* s = &z->s[z->sn];
            memset(s, 0, sizeof(*s));
            s->wert_h = z->a[i].h;
            s->art = (u == U_REPORT) ? 0 : (u == U_BOOT_KB ? 1 : 2);
            s->typ = (u == U_REPORT) ? 0 : 1;        /* Boot-Eingaben sind Eingabeberichte; Reports: aus Report Reference */
            for (int k = i + 1; k < z->an && z->a[k].u != U_DECL; k++) {
                if (z->a[k].u == U_CCCD) s->cccd_h = z->a[k].h;
                else if (z->a[k].u == U_REPREF) s->ref_h = z->a[k].h;
            }
            z->sn++;
        }
    }
}

static void naechstes_ref(struct sitz* z) {
    while (z->lauf < z->sn && !(z->s[z->lauf].art == 0 && z->s[z->lauf].ref_h)) z->lauf++;
    if (z->lauf < z->sn) { z->schritt = G_REF; anfrage_lesen(z, z->s[z->lauf].ref_h, 0); return; }
    /* Berichte bekannt: Modus waehlen */
    int fel = bt_hid_le_felder(z->d);
    int eingaenge = 0, boots = 0;
    for (int i = 0; i < z->sn; i++) {
        if (z->s[i].art == 0 && z->s[i].typ == 1 && z->s[i].cccd_h) eingaenge++;
        if (z->s[i].art != 0 && z->s[i].cccd_h) boots++;
    }
    z->boot = !(fel > 0 && eingaenge > 0);
    if (z->boot && !boots) { fehler(z, "Keine verwertbaren HID-Berichte"); return; }
    bt_hid_le_boot(z->d, z->boot);
    if (z->boot && z->proto_h) {
        uint8_t d[4] = { 0x52 }; wr16(d + 1, z->proto_h); d[3] = 0;    /* Protocol Mode: Boot (Write Command) */
        bt_l2cap_fest_senden(z->handle, BT_CID_ATT, d, 4);
    }
    z->lauf = 0;
    z->schritt = G_CCCD;
    /* naechste Zeile uebernimmt der Schreib-Zyklus */
    for (; z->lauf < z->sn; z->lauf++) {
        struct sub* s = &z->s[z->lauf];
        if (!s->cccd_h) continue;
        if (z->boot ? s->art == 0 : s->art != 0) continue;
        if (s->art == 0 && s->typ != 1) continue;
        anfrage_schreiben(z, s->cccd_h, 0x0001);
        return;
    }
    z->schritt = G_FERTIG;
    bt_hid_le_bereit(z->d);
}

int wgw_bt_att_rx(uint16_t handle, const uint8_t* d, uint16_t n);
static void rx(uint16_t handle, const uint8_t* d, uint16_t n) {
    if (wgw_bt_att_rx(handle, d, n)) return;
    if (bt_gc_att_rx(handle, d, n)) return;   /* allgemeiner GATT-Client (bt_gc.c), nur fuer eigene Sitzungen */
    struct sitz* z = sitz_von(handle);
    if (!z || n < 1) return;
    uint8_t op = d[0];
    if (op == 0x1B) {   /* Handle Value Notification */
        if (n < 3 || z->schritt != G_FERTIG) return;
        uint16_t h = rd16(d + 1);
        for (int i = 0; i < z->sn; i++) {
            struct sub* s = &z->s[i];
            if (s->wert_h != h) continue;
            if (s->art == 0) { if (!z->boot) bt_hid_bericht(z->d, s->id, d + 3, n - 3); }
            else if (z->boot) bt_hid_boot_bericht(z->d, s->art == 2, d + 3, n - 3);
            return;
        }
        return;
    }
    if (op == 0x1D) { uint8_t c = 0x1E; bt_l2cap_fest_senden(handle, BT_CID_ATT, &c, 1); return; }   /* Indication quittieren */
    if (op == 0x02) { uint8_t r[3] = { 0x03 }; wr16(r + 1, 23); bt_l2cap_fest_senden(handle, BT_CID_ATT, r, 3); return; }
    if (!z->offen) return;
    z->offen = 0;
    if (op == 0x01) {   /* Fehler */
        uint8_t req = n > 1 ? d[1] : 0, err = n > 4 ? d[4] : 0;
        if (z->schritt == G_MTU) { anfrage_dienst(z); return; }                      /* MTU-Austausch nicht unterstuetzt */
        if (z->schritt == G_ATTR && req == 0x04 && err == 0x0A && z->an > 0) { goto attr_fertig; }
        if (z->schritt == G_DIENST) { fehler(z, "Kein HID-Dienst am Geraet"); return; }
        if (err == 0x05 || err == 0x0F || err == 0x08) { fehler(z, "Geraet verlangt Kopplung/Verschluesselung"); return; }
        if (z->schritt == G_REF) { z->lauf++; naechstes_ref(z); return; }              /* ohne Report Reference: Typ unbekannt */
        if (z->schritt == G_CCCD) { z->lauf++; goto cccd_weiter; }
        fehler(z, "Fehlerantwort vom Geraet");
        return;
    }
    switch (z->schritt) {
    case G_MTU:
        if (op == 0x03 && n >= 3) { uint16_t m = rd16(d + 1); z->mtu = m < 23 ? 23 : (m > 185 ? 185 : m); }
        anfrage_dienst(z);
        break;
    case G_DIENST:
        if (op != 0x07 || n < 5) { fehler(z, "Kein HID-Dienst am Geraet"); return; }
        z->svc_von = rd16(d + 1); z->svc_bis = rd16(d + 3);
        anfrage_attr(z, z->svc_von);
        break;
    case G_ATTR: {
        if (op != 0x05 || n < 6) { fehler(z, "Dienst-Beschreibung unlesbar"); return; }
        int fmt = d[1], sz = fmt == 1 ? 4 : 18;
        uint16_t letzte = 0;
        for (int p = 2; p + sz <= n; p += sz) {
            uint16_t h = rd16(d + p);
            if (z->an < ATTR_MAX) { z->a[z->an].h = h; z->a[z->an].u = fmt == 1 ? rd16(d + p + 2) : 0xFFFF; z->an++; }
            letzte = h;
        }
        if (letzte >= z->svc_bis || letzte == 0) goto attr_fertig;
        anfrage_attr(z, (uint16_t)(letzte + 1));
        break;
    }
    case G_MAP:
        if ((op != 0x0B && op != 0x0D) || n < 1) { fehler(z, "Report Map unlesbar"); return; }
        {
            uint16_t k = n - 1;
            if (z->map_n + k > MAP_MAX) k = (uint16_t)(MAP_MAX - z->map_n);
            memcpy(z->map + z->map_n, d + 1, k); z->map_n += k;
            if (n - 1 >= z->mtu - 1 && z->map_n < MAP_MAX) { anfrage_lesen(z, z->map_h, z->map_n); break; }
        }
        bt_hid_deskriptor_setzen(z->d, z->map, z->map_n);
        z->lauf = 0;
        naechstes_ref(z);
        break;
    case G_REF:
        if (op == 0x0B && n >= 3) { z->s[z->lauf].id = d[1]; z->s[z->lauf].typ = d[2]; }
        z->lauf++;
        naechstes_ref(z);
        break;
    case G_CCCD:
        z->lauf++;
    cccd_weiter:
        for (; z->lauf < z->sn; z->lauf++) {
            struct sub* s = &z->s[z->lauf];
            if (!s->cccd_h) continue;
            if (z->boot ? s->art == 0 : s->art != 0) continue;
            if (s->art == 0 && s->typ != 1) continue;
            anfrage_schreiben(z, s->cccd_h, 0x0001);
            return;
        }
        z->schritt = G_FERTIG;
        bt_hid_le_bereit(z->d);
        break;
    default: break;
    }
    return;
attr_fertig:
    auswerten(z);
    if (z->map_h) { z->schritt = G_MAP; z->map_n = 0; anfrage_lesen(z, z->map_h, 0); }
    else { z->lauf = 0; naechstes_ref(z); }
}

int bt_gatt_hid_start(uint16_t handle, struct bt_hid_dev* d) {
    struct sitz* z = 0;
    for (int i = 0; i < SITZ_MAX; i++) if (!Z[i].schritt) { z = &Z[i]; break; }
    if (!z) return -1;
    memset(z, 0, sizeof(*z));
    z->handle = handle; z->d = d; z->mtu = 23;
    z->schritt = G_MTU;
    uint8_t m[3] = { 0x02 }; wr16(m + 1, 185);
    att(z, m, 3);
    return 0;
}

void bt_gatt_weg(struct bt_verb* v) {
    struct sitz* z = sitz_von(v->handle);
    if (z) z->schritt = G_AUS;
    bt_gc_weg(v->handle);
}

void bt_gatt_tick(void) {
    static int angemeldet;
    if (!angemeldet) { angemeldet = 1; bt_l2cap_fest_registrieren(BT_CID_ATT, rx); }
    bt_gc_tick();
    uint64_t jetzt = timer_get_ticks();
    for (int i = 0; i < SITZ_MAX; i++) {
        struct sitz* z = &Z[i];
        if (!z->schritt || z->schritt == G_FERTIG || !z->offen) continue;
        if (jetzt > z->frist) fehler(z, "Keine Antwort vom Geraet (GATT)");
    }
}
