/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "bt_store.h"
#include "config.h"
#include "string.h"

static struct bt_bond bonds[BT_BOND_MAX];
static int geladen;
static int anruf_da; static uint8_t anruf_addr[6]; static char anruf_name[24];

static const char HX[] = "0123456789ABCDEF";
static void hex_aus(const uint8_t* d, int n, char* o) { for (int i = 0; i < n; i++) { o[2 * i] = HX[d[i] >> 4]; o[2 * i + 1] = HX[d[i] & 15]; } o[2 * n] = 0; }
static int hx1(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : 0; }
static void hex_ein(const char* s, uint8_t* d, int n) { for (int i = 0; i < n; i++) d[i] = (uint8_t)(hx1(s[2 * i]) << 4 | hx1(s[2 * i + 1])); }

static int zahl_an(char* o, unsigned v) { char t[8]; int n = 0; if (!v) t[n++] = '0'; while (v) { t[n++] = (char)('0' + v % 10); v /= 10; } int p = 0; while (n) o[p++] = t[--n]; return p; }

void bt_store_sichern(void) {
    static struct config_datei cfg;
    cfg.anzahl = 0;
    int k = 0;
    for (int i = 0; i < BT_BOND_MAX; i++) {
        struct bt_bond* b = &bonds[i];
        if (!b->belegt) continue;
        char sch[8] = "B"; sch[1 + zahl_an(sch + 1, (unsigned)k)] = 0; k++;
        char w[192]; int p = 0;
        hex_aus(b->addr, 6, w + p); p += 12; w[p++] = ';';
        w[p++] = (char)('0' + b->le); w[p++] = ';';
        w[p++] = (char)('0' + b->addr_typ); w[p++] = ';';
        p += zahl_an(w + p, b->key_typ); w[p++] = ';';
        hex_aus(b->key, 16, w + p); p += 32; w[p++] = ';';
        p += zahl_an(w + p, b->ediv); w[p++] = ';';
        hex_aus(b->rand, 8, w + p); p += 16; w[p++] = ';';
        w[p++] = (char)('0' + b->sc); w[p++] = ';';
        w[p++] = (char)('0' + b->art); w[p++] = ';';
        for (int j = 0; b->name[j] && j < 23; j++) w[p++] = (b->name[j] == ';' || b->name[j] == '=') ? ' ' : b->name[j];
        w[p] = 0;
        config_setzen(&cfg, sch, w);
    }
    if (anruf_da) {
        char w[40]; hex_aus(anruf_addr, 6, w); int p = 12; w[p++] = ';';
        for (int j = 0; anruf_name[j] && j < 23; j++) w[p++] = (anruf_name[j] == ';' || anruf_name[j] == '=') ? ' ' : anruf_name[j];
        w[p] = 0;
        config_setzen(&cfg, "ANRUF", w);
    }
    config_speichern(BT_BOND_PFAD, &cfg);   /* Fehler (schreibgeschuetzt) werden bewusst nicht gemeldet */
    config_datei_verlegen(BT_BOND_PFAD, BT_BOND_PFAD_ALT);   /* alte Datei nach dem Speichern entfernen */
}

void bt_store_laden(void) {
    if (geladen) return;
    geladen = 1;
    static struct config_datei cfg;
    memset(bonds, 0, sizeof(bonds));
    config_datei_verlegen(BT_BOND_PFAD, BT_BOND_PFAD_ALT);
    if (config_laden(BT_BOND_PFAD, &cfg) != 0) return;
    int n = 0;
    for (int i = 0; i < cfg.anzahl && n < BT_BOND_MAX; i++) {
        const char* w = cfg.eintraege[i].wert;
        if (!strcmp(cfg.eintraege[i].schluessel, "ANRUF") && strlen(w) >= 13) {
            hex_ein(w, anruf_addr, 6); anruf_da = 1;
            int j = 0; while (w[13 + j] && j < 23) { anruf_name[j] = w[13 + j]; j++; }
            anruf_name[j] = 0;
            continue;
        }
        if (cfg.eintraege[i].schluessel[0] != 'B' || strlen(w) < 12 + 1 + 6 + 32) continue;
        struct bt_bond* b = &bonds[n];
        memset(b, 0, sizeof(*b));
        int p = 0;
        hex_ein(w + p, b->addr, 6); p += 13;
        b->le = (uint8_t)(w[p] - '0'); p += 2;
        b->addr_typ = (uint8_t)(w[p] - '0'); p += 2;
        unsigned v = 0; while (w[p] >= '0' && w[p] <= '9') v = v * 10 + (unsigned)(w[p++] - '0'); b->key_typ = (uint8_t)v; p++;
        hex_ein(w + p, b->key, 16); p += 33;
        v = 0; while (w[p] >= '0' && w[p] <= '9') v = v * 10 + (unsigned)(w[p++] - '0'); b->ediv = (uint16_t)v; p++;
        hex_ein(w + p, b->rand, 8); p += 17;
        b->sc = (uint8_t)(w[p] - '0'); p += 2;
        b->art = (uint8_t)(w[p] - '0'); p += 2;
        int j = 0; while (w[p] && j < 23) b->name[j++] = w[p++];
        b->belegt = 1;
        n++;
    }
}

struct bt_bond* bt_bond_finden(const uint8_t* addr, int le) {
    bt_store_laden();
    for (int i = 0; i < BT_BOND_MAX; i++)
        if (bonds[i].belegt && bonds[i].le == le && memcmp(bonds[i].addr, addr, 6) == 0) return &bonds[i];
    return 0;
}

struct bt_bond* bt_bond_anlegen(const uint8_t* addr, int le) {
    struct bt_bond* b = bt_bond_finden(addr, le);
    if (b) return b;
    for (int i = 0; i < BT_BOND_MAX; i++) {
        if (bonds[i].belegt) continue;
        memset(&bonds[i], 0, sizeof(bonds[i]));
        bonds[i].belegt = 1; bonds[i].le = (uint8_t)le; memcpy(bonds[i].addr, addr, 6);
        return &bonds[i];
    }
    return 0;
}

void bt_bond_loeschen(const uint8_t* addr, int le) {
    struct bt_bond* b = bt_bond_finden(addr, le);
    if (b) {
        if (!le && anruf_da && !memcmp(addr, anruf_addr, 6)) anruf_da = 0;
        memset(b, 0, sizeof(*b)); bt_store_sichern();
    }
}

struct bt_bond* bt_bond_nr(int i) {
    bt_store_laden();
    int n = 0;
    for (int k = 0; k < BT_BOND_MAX; k++) if (bonds[k].belegt) { if (n == i) return &bonds[k]; n++; }
    return 0;
}

int bt_bond_anzahl(void) { bt_store_laden(); int n = 0; for (int k = 0; k < BT_BOND_MAX; k++) if (bonds[k].belegt) n++; return n; }

void bt_store_anruf_setzen(const uint8_t* addr, const char* name) {
    bt_store_laden();
    anruf_da = addr != 0;
    if (addr) {
        memcpy(anruf_addr, addr, 6);
        int j = 0; while (name && name[j] && j < 23) { anruf_name[j] = name[j]; j++; }
        anruf_name[j] = 0;
    }
    bt_store_sichern();
}
int bt_store_anruf(uint8_t* addr, char* name24) {
    bt_store_laden();
    if (!anruf_da) return 0;
    if (addr) memcpy(addr, anruf_addr, 6);
    if (name24) memcpy(name24, anruf_name, 24);
    return 1;
}
