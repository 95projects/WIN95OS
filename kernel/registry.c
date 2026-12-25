/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * registry.c - Registrierung (siehe registry.h)
 *
 * Speicher: je Wurzel ein Baum aus Schluesseln (Eltern/erstes Kind/Nachbar) mit einer Wertetabelle je Schluessel.
 * Alles kmalloc. Alle Zugriffe laufen unter der Kernelsperre (Syscalls) und sind damit nicht gleichzeitig.
 * Dateien: Kopf "W95REG01", Laenge, CRC32, dann die Schluessel rekursiv. Geschrieben wird erst in eine .NEU-Datei,
 * dann ersetzt sie die alte (bricht der Strom dazwischen ab, liest das Laden die .NEU-Datei).
 */
#include "registry.h"
#include "heap.h"
#include "string.h"
#include "vfs.h"
#include "crc32.h"
#include "config.h"
#include "konten.h"
#include "profil.h"
#include "console.h"
#include "serial.h"

extern int elf_eingeschraenkt(int task_id);
extern int puffer_gueltig(const void* ptr, uint64_t len, int schreibend);
extern int string_gueltig(const char* text, uint64_t max_len);

/* ───────── Datenstrukturen ───────── */
struct reg_wert { char* name; uint32_t typ, len; uint8_t* daten; };
struct reg_key {
    char* name;
    struct reg_key *eltern, *kind, *letztes, *nachbar;
    struct reg_wert* werte; uint32_t wn, wcap;
    uint8_t schutz;          /* 1 = Systemschluessel (nicht loeschen/umbenennen) */
    uint8_t virt;            /* 1 = Basis der gespiegelten Systemdateien, 2 = Basis der Benutzerdateien */
};
struct reg_hive {
    struct reg_key* wurzel;
    int geladen;
    uint32_t anz_keys;
    char benutzer[64];       /* HKCU: fuer welches Konto geladen */
};
static struct reg_hive g_hive[2];
static int g_stapel = 0;
static int g_stapel_dirty[2];

#define W_HKLM 0
#define W_HKCU 1

/* ───────── kleine Helfer ───────── */
static char g_gross(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
static int ci_gleich(const char* a, const char* b) {
    for (;; a++, b++) { if (g_gross(*a) != g_gross(*b)) return 0; if (!*a) return 1; }
}
static char* str_dup(const char* s) {
    size_t n = strlen(s);
    char* p = (char*)kmalloc(n + 1);
    if (!p) return 0;
    memcpy(p, s, n + 1);
    return p;
}
static void kopie_max(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }

/* ───────── Schluessel und Werte ───────── */
static struct reg_key* key_neu(const char* name) {
    struct reg_key* k = (struct reg_key*)kmalloc(sizeof *k);
    if (!k) return 0;
    memset(k, 0, sizeof *k);
    k->name = str_dup(name);
    if (!k->name) { kfree(k); return 0; }
    return k;
}
static void werte_frei(struct reg_key* k) {
    for (uint32_t i = 0; i < k->wn; i++) { kfree(k->werte[i].name); if (k->werte[i].daten) kfree(k->werte[i].daten); }
    if (k->werte) kfree(k->werte);
    k->werte = 0; k->wn = k->wcap = 0;
}
static uint32_t baum_frei(struct reg_key* k) {            /* Kind-Kette und k selbst; liefert die Zahl freigegebener Schluessel */
    uint32_t n = 0;
    struct reg_key* c = k->kind;
    while (c) { struct reg_key* nx = c->nachbar; n += baum_frei(c); c = nx; }
    werte_frei(k); kfree(k->name); kfree(k); n++;
    return n;
}
static void unterbaum_loesen(struct reg_key* k) {          /* k aus der Kinderliste des Elternteils nehmen */
    struct reg_key* p = k->eltern;
    if (!p) return;
    struct reg_key* v = 0; struct reg_key* c = p->kind;
    while (c && c != k) { v = c; c = c->nachbar; }
    if (!c) return;
    if (v) v->nachbar = c->nachbar; else p->kind = c->nachbar;
    if (p->letztes == c) p->letztes = v;
    c->nachbar = 0; c->eltern = 0;
}
static struct reg_key* kind_suchen(struct reg_key* p, const char* name) {
    for (struct reg_key* c = p->kind; c; c = c->nachbar) if (ci_gleich(c->name, name)) return c;
    return 0;
}
static struct reg_key* kind_anhaengen(struct reg_hive* h, struct reg_key* p, const char* name) {
    if (h->anz_keys >= REG_MAX_SCHLUESSEL) return 0;
    struct reg_key* k = key_neu(name);
    if (!k) return 0;
    k->eltern = p;
    if (p->letztes) p->letztes->nachbar = k; else p->kind = k;
    p->letztes = k;
    h->anz_keys++;
    return k;
}
static int wert_index(const struct reg_key* k, const char* name) {
    for (uint32_t i = 0; i < k->wn; i++) if (ci_gleich(k->werte[i].name, name)) return (int)i;
    return -1;
}
static int wert_setzen_intern(struct reg_key* k, const char* name, uint32_t typ, const void* daten, uint32_t len) {
    if (len > REG_MAX_DATEN) return REG_E_VOLL;
    uint8_t* kopie = 0;
    if (len) { kopie = (uint8_t*)kmalloc(len); if (!kopie) return REG_E_VOLL; memcpy(kopie, daten, len); }
    int i = wert_index(k, name);
    if (i >= 0) {
        if (k->werte[i].daten) kfree(k->werte[i].daten);
        k->werte[i].daten = kopie; k->werte[i].len = len; k->werte[i].typ = typ;
        return REG_OK;
    }
    if (k->wn >= REG_MAX_WERTE) { if (kopie) kfree(kopie); return REG_E_VOLL; }
    if (k->wn == k->wcap) {
        uint32_t nc = k->wcap ? k->wcap * 2 : 4;
        struct reg_wert* nw = (struct reg_wert*)kmalloc(nc * sizeof *nw);
        if (!nw) { if (kopie) kfree(kopie); return REG_E_VOLL; }
        if (k->wn) memcpy(nw, k->werte, k->wn * sizeof *nw);
        if (k->werte) kfree(k->werte);
        k->werte = nw; k->wcap = nc;
    }
    char* nn = str_dup(name);
    if (!nn) { if (kopie) kfree(kopie); return REG_E_VOLL; }
    k->werte[k->wn].name = nn; k->werte[k->wn].typ = typ; k->werte[k->wn].len = len; k->werte[k->wn].daten = kopie;
    k->wn++;
    return REG_OK;
}
static void wert_entfernen(struct reg_key* k, int i) {
    kfree(k->werte[i].name); if (k->werte[i].daten) kfree(k->werte[i].daten);
    for (uint32_t j = (uint32_t)i; j + 1 < k->wn; j++) k->werte[j] = k->werte[j + 1];
    k->wn--;
}

/* ───────── Speichern und Laden ───────── */
struct puf { uint8_t* d; uint32_t n, cap; int fehler; };
static void puf_an(struct puf* p, const void* x, uint32_t n) {
    if (p->fehler) return;
    if (p->n + n > p->cap) {
        uint32_t nc = p->cap ? p->cap : 4096;
        while (nc < p->n + n) nc *= 2;
        uint8_t* nd = (uint8_t*)kmalloc(nc);
        if (!nd) { p->fehler = 1; return; }
        if (p->n) memcpy(nd, p->d, p->n);
        if (p->d) kfree(p->d);
        p->d = nd; p->cap = nc;
    }
    memcpy(p->d + p->n, x, n); p->n += n;
}
static void puf_u16(struct puf* p, uint32_t v) { uint8_t b[2] = { (uint8_t)v, (uint8_t)(v >> 8) }; puf_an(p, b, 2); }
static void puf_u32(struct puf* p, uint32_t v) { uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) }; puf_an(p, b, 4); }

static void key_schreiben(struct puf* p, const struct reg_key* k) {
    uint32_t nl = (uint32_t)strlen(k->name);
    puf_u16(p, nl); puf_an(p, k->name, nl);
    puf_u32(p, k->wn);
    for (uint32_t i = 0; i < k->wn; i++) {
        uint32_t wl = (uint32_t)strlen(k->werte[i].name);
        puf_u32(p, k->werte[i].typ); puf_u16(p, wl); puf_an(p, k->werte[i].name, wl);
        puf_u32(p, k->werte[i].len); if (k->werte[i].len) puf_an(p, k->werte[i].daten, k->werte[i].len);
    }
    uint32_t kn = 0; for (const struct reg_key* c = k->kind; c; c = c->nachbar) kn++;
    puf_u32(p, kn);
    for (const struct reg_key* c = k->kind; c; c = c->nachbar) key_schreiben(p, c);
}

struct lese { const uint8_t* d; uint32_t n, pos; int fehler; };
static uint32_t les_u(struct lese* l, int bytes) {
    if (l->pos + (uint32_t)bytes > l->n) { l->fehler = 1; return 0; }
    uint32_t v = 0;
    for (int i = 0; i < bytes; i++) v |= (uint32_t)l->d[l->pos + (uint32_t)i] << (8 * i);
    l->pos += (uint32_t)bytes;
    return v;
}
static int key_lesen(struct reg_hive* h, struct lese* l, struct reg_key* k, int tiefe) {
    if (tiefe > REG_MAX_TIEFE + 2) return -1;
    uint32_t wn = les_u(l, 4);
    if (l->fehler || wn > REG_MAX_WERTE) return -1;
    for (uint32_t i = 0; i < wn; i++) {
        uint32_t typ = les_u(l, 4), nl = les_u(l, 2);
        if (l->fehler || nl > REG_MAX_NAME || l->pos + nl > l->n) return -1;
        char name[REG_MAX_NAME + 1]; memcpy(name, l->d + l->pos, nl); name[nl] = 0; l->pos += nl;
        uint32_t len = les_u(l, 4);
        if (l->fehler || len > REG_MAX_DATEN || l->pos + len > l->n) return -1;
        if (wert_setzen_intern(k, name, typ, l->d + l->pos, len) != REG_OK) return -1;
        l->pos += len;
    }
    uint32_t kn = les_u(l, 4);
    if (l->fehler || kn > REG_MAX_SCHLUESSEL) return -1;
    for (uint32_t i = 0; i < kn; i++) {
        uint32_t nl = les_u(l, 2);
        if (l->fehler || nl == 0 || nl > REG_MAX_NAME || l->pos + nl > l->n) return -1;
        char name[REG_MAX_NAME + 1]; memcpy(name, l->d + l->pos, nl); name[nl] = 0; l->pos += nl;
        struct reg_key* c = kind_anhaengen(h, k, name);
        if (!c) return -1;
        if (key_lesen(h, l, c, tiefe + 1) != 0) return -1;
    }
    return 0;
}

static int hive_pfad(int w, char* out, int max) {
    if (w == W_HKLM) { kopie_max(out, "C:\\WIN95OS\\SYSTEM\\REGISTRY.DAT", max); return 1; }
    const char* u = g_hive[W_HKCU].benutzer;
    if (!u[0]) { kopie_max(out, "C:\\WIN95OS\\SYSTEM\\REGGAST.DAT", max); return 1; }
    profil_ordner_pfad(u, out, max);
    int n = (int)strlen(out);
    if (n + 13 >= max) return 0;
    memcpy(out + n, "REGISTRY.DAT", 13);
    return 1;
}
static void pfad_mit_endung(const char* pfad, const char* endung, char* out, int max) {
    kopie_max(out, pfad, max);
    int n = (int)strlen(out);
    while (n > 0 && out[n - 1] != '.' && out[n - 1] != '\\') n--;
    if (n > 0 && out[n - 1] == '.') out[n - 1] = 0; else n = (int)strlen(out);
    n = (int)strlen(out);
    if (n + 1 + (int)strlen(endung) < max) { out[n] = '.'; memcpy(out + n + 1, endung, strlen(endung) + 1); }
}
static uint8_t* datei_lesen(const char* pfad, uint32_t* n) {
    struct vfs_dirent st;
    if (vfs_stat(pfad, &st) != 0 || st.size < 16 || st.size > 8u * 1024 * 1024) return 0;
    int fd = vfs_open(pfad);
    if (fd < 0) return 0;
    uint8_t* b = (uint8_t*)kmalloc(st.size);
    if (!b) { vfs_close(fd); return 0; }
    uint32_t got = 0;                           /* vfs_read liefert nicht unbedingt alles auf einmal */
    while (got < st.size) {
        int g = vfs_read(fd, b + got, st.size - got);
        if (g <= 0) break;
        got += (uint32_t)g;
    }
    vfs_close(fd);
    if (got != st.size) { kfree(b); return 0; }
    *n = st.size;
    return b;
}

static int datei_schreiben(int fd, const void* d, uint32_t n) {
    const uint8_t* q = (const uint8_t*)d; uint32_t done = 0;
    while (done < n) {
        int g = vfs_write(fd, q + done, n - done);
        if (g <= 0) return 0;
        done += (uint32_t)g;
    }
    return 1;
}
static int hive_speichern(int w) {
    struct reg_hive* h = &g_hive[w];
    if (!h->wurzel) return REG_OK;
    char pfad[300], neu[300];
    if (!hive_pfad(w, pfad, sizeof pfad)) return REG_E_SPEICHERN;
    pfad_mit_endung(pfad, "NEU", neu, sizeof neu);
    struct puf p = { 0, 0, 0, 0 };
    key_schreiben(&p, h->wurzel);
    if (p.fehler) { if (p.d) kfree(p.d); return REG_E_SPEICHERN; }
    uint8_t kopf[16] = { 'W', '9', '5', 'R', 'E', 'G', '0', '1' };
    uint32_t crc = crc32_berechnen(p.d, p.n);
    for (int i = 0; i < 4; i++) { kopf[8 + i] = (uint8_t)(p.n >> (8 * i)); kopf[12 + i] = (uint8_t)(crc >> (8 * i)); }
    vfs_delete(neu);
    int erg = REG_E_SPEICHERN;
    if (vfs_create(neu) == 0) {
        int fd = vfs_open(neu);
        if (fd >= 0) {
            int ok = datei_schreiben(fd, kopf, 16) && datei_schreiben(fd, p.d, p.n);
            vfs_close(fd);
            if (ok) {
                vfs_delete(pfad);
                const char* name = pfad;
                for (const char* q = pfad; *q; q++) if (*q == '\\') name = q + 1;
                if (vfs_rename(neu, name) == 0) erg = REG_OK;
            }
        }
    }
    kfree(p.d);
    serial_debug_print("[registry] speichern "); serial_debug_print(pfad); serial_debug_print(erg == REG_OK ? " ok\n" : " FEHLER\n");
    return erg;
}
static int hive_aenderung(int w) {            /* nach jeder Aenderung: sofort sichern, ausser im Stapel */
    if (g_stapel) { g_stapel_dirty[w] = 1; return REG_OK; }
    return hive_speichern(w);
}

/* ───────── Gespiegelte Einstellungsdateien ───────── */
struct reg_virt { const char* name; const char* pfad; const char* alt; };
static const struct reg_virt g_virt_sys[] = {
    { "Bildschirmschoner", "C:\\WIN95OS\\SYSTEM\\BSCHIRM.DAT",   0 },
    { "Drucker",           "C:\\WIN95OS\\SYSTEM\\DRUCKER.DAT",   0 },
    { "Energie",           "C:\\WIN95OS\\SYSTEM\\ENERGIE.DAT",   0 },
    { "Explorer",          "C:\\WIN95OS\\SYSTEM\\EXPLORER.DAT",  0 },
    { "Freigabe",          "C:\\WIN95OS\\SYSTEM\\FREIGABE.CFG",  0 },
    { "Netzwerk",          "C:\\WIN95OS\\SYSTEM\\NETWORK.CFG",   "C:\\SYSTEM\\NETWORK.CFG" },
    { "Skalierung",        "C:\\WIN95OS\\SYSTEM\\SKALIERUNG.CFG", "C:\\SYSTEM\\SKALIERUNG.CFG" },
    { "Sprache",           "C:\\WIN95OS\\SYSTEM\\SPRACHE.CFG",   "C:\\SYSTEM\\SPRACHE.CFG" },
    { "Tastatur",          "C:\\WIN95OS\\SYSTEM\\TASTATUR.CFG",  "C:\\SYSTEM\\TASTATUR.CFG" },
    { "Toene",             "C:\\WIN95OS\\SYSTEM\\TOENE.DAT",     0 },
    { "Update",            "C:\\WIN95OS\\SYSTEM\\UPDATE.CFG",    "C:\\SYSTEM\\UPDATE.CFG" },
    { "USB",               "C:\\WIN95OS\\SYSTEM\\USBCFG.DAT",    "C:\\SYSTEM\\USBCFG.DAT" },
};
static const struct reg_virt g_virt_user[] = {      /* pfad = Dateiname im Profilordner */
    { "Desktop",      "DESKTOP.DAT", 0 },
    { "Eingabe",      "EINGABE.DAT", 0 },
    { "Farben",       "FARBEN.DAT",  0 },
    { "Schnellstart", "SCHNELL.DAT", 0 },
    { "Warnstufen",   "WARNUNG.DAT", 0 },
};
#define N_VIRT_SYS  ((int)(sizeof g_virt_sys / sizeof g_virt_sys[0]))
#define N_VIRT_USER ((int)(sizeof g_virt_user / sizeof g_virt_user[0]))

static struct config_datei g_cfg;      /* gross (ca. 21 KB): nicht auf den Stack; Zugriffe sind durch die Kernelsperre serialisiert */

static int virt_pfade(int user, const struct reg_virt* v, char* pfad, int pmax, char* alt, int amax) {
    alt[0] = 0;
    if (!user) { kopie_max(pfad, v->pfad, pmax); if (v->alt) kopie_max(alt, v->alt, amax); return 1; }
    const char* u = g_hive[W_HKCU].benutzer;
    if (!u[0]) return 0;                       /* ohne Anmeldung gibt es keinen Profilordner */
    profil_ordner_pfad(u, pfad, pmax);
    int n = (int)strlen(pfad), m = (int)strlen(v->pfad);
    if (n + m + 1 >= pmax) return 0;
    memcpy(pfad + n, v->pfad, (size_t)m + 1);
    return 1;
}
static void virt_laden(int user, const struct reg_virt* v) {
    char p[300], a[300];
    g_cfg.anzahl = 0;
    if (!virt_pfade(user, v, p, sizeof p, a, sizeof a)) return;
    if (a[0]) config_laden_verlegt(p, a, &g_cfg); else config_laden(p, &g_cfg);
}
static int virt_speichern(int user, const struct reg_virt* v) {
    char p[300], a[300];
    if (!virt_pfade(user, v, p, sizeof p, a, sizeof a)) return REG_E_ZUGRIFF;
    int r = a[0] ? config_speichern_verlegt(p, a, &g_cfg) : config_speichern(p, &g_cfg);
    return r == 0 ? REG_OK : REG_E_SPEICHERN;
}
static uint32_t virt_typ(const char* s, uint32_t* zahl) {
    int n = 0; uint64_t v = 0;
    if (!s[0]) return REG_SZ;
    if (s[0] == '0' && s[1]) return REG_SZ;
    while (s[n]) { if (s[n] < '0' || s[n] > '9') return REG_SZ; v = v * 10 + (uint64_t)(s[n] - '0'); if (++n > 10 || v > 0xFFFFFFFFull) return REG_SZ; }
    *zahl = (uint32_t)v;
    return REG_DWORD;
}
static int virt_eintrag_ausgeben(const struct config_eintrag* e, uint32_t* typ, void* daten, uint32_t daten_max, uint32_t* laenge) {
    uint32_t z = 0;
    uint32_t t = virt_typ(e->wert, &z);
    uint8_t tmp[CONFIG_MAX_WERT + 1];
    uint32_t l;
    if (t == REG_DWORD) { tmp[0] = (uint8_t)z; tmp[1] = (uint8_t)(z >> 8); tmp[2] = (uint8_t)(z >> 16); tmp[3] = (uint8_t)(z >> 24); l = 4; }
    else { l = (uint32_t)strlen(e->wert) + 1; memcpy(tmp, e->wert, l); }
    *typ = t; *laenge = l;
    if (daten) { if (daten_max < l) return REG_E_KLEIN; memcpy(daten, tmp, l); }
    return REG_OK;
}
static int virt_cfg_index(const char* name) {
    for (int i = 0; i < g_cfg.anzahl; i++) if (ci_gleich(g_cfg.eintraege[i].schluessel, name)) return i;
    return -1;
}
static int virt_wert_name_ok(const char* n) {
    int l = (int)strlen(n);
    if (l < 1 || l >= CONFIG_MAX_SCHLUESSEL) return 0;
    for (int i = 0; i < l; i++) if ((unsigned char)n[i] < 32 || n[i] == '=') return 0;
    return 1;
}

/* ───────── Wurzeln, Pfade, Rechte ───────── */
static int art_zwischen = -1;
static int ist_admin(void) {
    if (g_stapel && art_zwischen >= 0) return art_zwischen;
    int a = konten_aktuelle_art() == KONTOART_ADMINISTRATOR;
    if (g_stapel) art_zwischen = a;
    return a;
}

/* Richtlinien-Schluessel vorbelegen: Policies\Win95OS\System und \Browser mit allen DWORD-Richtlinien auf 0, damit sie im
 * Registrierungs-Editor sichtbar sind. Vorhandene Werte bleiben unberuehrt; geschrieben wird beim naechsten Speichern der Hive. */
static const char* const POL_SYSTEM[] = { "KeinCmd", "KeinTaskManager", "KeinAusfuehren", "KeineSystemsteuerung", "KeineSuche", "KeinRegistryEditor",
    "KeinBrowser", "NurErlaubteProgramme", "EinfacherDesktop", "Bildschirmzeit", "NutzungBisUhr", "KeineSpiele", "KeineBenutzerverwaltung",
    "KeineNetzwerkeinstellungen", "KeineAnzeigeeinstellungen", "KeineSoftwareinstallation", "KeineSystemwerkzeuge", "KeineBildschirmfotos" };
static const char* const POL_BROWSER[] = { "NurErlaubteWebseiten", "KeineDownloads" };
static char g_pol_vorbelegt[2];
static void richtlinien_vorbelegen(struct reg_hive* h, int w) {
    if (g_pol_vorbelegt[w == W_HKLM ? 0 : 1]) return;
    g_pol_vorbelegt[w == W_HKLM ? 0 : 1] = 1;
    struct reg_key* s = kind_suchen(h->wurzel, w == W_HKLM ? "SOFTWARE" : "Software");
    if (!s) return;
    struct reg_key* p = kind_suchen(s, "Policies"); if (!p) p = kind_anhaengen(h, s, "Policies");
    if (!p) return;
    struct reg_key* o = kind_suchen(p, "Win95OS"); if (!o) o = kind_anhaengen(h, p, "Win95OS");
    if (!o) return;
    for (int b = 0; b < 2; b++) {
        struct reg_key* k = kind_suchen(o, b ? "Browser" : "System"); if (!k) k = kind_anhaengen(h, o, b ? "Browser" : "System");
        if (!k) continue;
        const char* const* l = b ? POL_BROWSER : POL_SYSTEM; int n = b ? 2 : 18;
        for (int i = 0; i < n; i++) if (wert_index(k, l[i]) < 0) { uint32_t v = 0; wert_setzen_intern(k, l[i], REG_DWORD, &v, 4); }
    }
}

static void basis_pruefen(struct reg_hive* h, int w) {      /* gespiegelte Basisschluessel und Systemschluessel sicherstellen */
    struct reg_key* s = kind_suchen(h->wurzel, w == W_HKLM ? "SOFTWARE" : "Software");
    if (!s) s = kind_anhaengen(h, h->wurzel, w == W_HKLM ? "SOFTWARE" : "Software");
    if (!s) return;
    struct reg_key* o = kind_suchen(s, "Win95OS");
    if (!o) o = kind_anhaengen(h, s, "Win95OS");
    if (!o) return;
    struct reg_key* e = kind_suchen(o, "Einstellungen");
    if (!e) e = kind_anhaengen(h, o, "Einstellungen");
    s->schutz = o->schutz = e->schutz = 1;
    e->virt = (uint8_t)(w == W_HKLM ? 1 : 2);
    richtlinien_vorbelegen(h, w);
}

static int hive_bereit(int w) {
    struct reg_hive* h = &g_hive[w];
    if (w == W_HKCU) {
        const char* u = konten_aktueller_benutzer();
        if (!u) u = "";
        if (h->wurzel && strcmp(h->benutzer, u) != 0) {        /* anderes Konto angemeldet: Baum verwerfen */
            baum_frei(h->wurzel); h->wurzel = 0; h->geladen = 0; h->anz_keys = 0; g_pol_vorbelegt[1] = 0;
        }
        if (!h->wurzel) kopie_max(h->benutzer, u, sizeof h->benutzer);
    }
    if (h->wurzel) { basis_pruefen(h, w); return REG_OK; }
    h->wurzel = key_neu("");
    if (!h->wurzel) return REG_E_VOLL;
    h->anz_keys = 1;
    char pfad[300], neu[300]; uint32_t n = 0;
    hive_pfad(w, pfad, sizeof pfad);
    pfad_mit_endung(pfad, "NEU", neu, sizeof neu);
    uint8_t* b = datei_lesen(pfad, &n);
    if (!b) b = datei_lesen(neu, &n);          /* Strom fiel waehrend des Ersetzens aus */
    int vorhanden = b != 0;
    serial_debug_print("[registry] "); serial_debug_print(pfad); serial_debug_print(vorhanden ? " gelesen\n" : " nicht vorhanden - leer begonnen\n");
    if (b) {
        int ok = 0;
        if (n >= 16 && memcmp(b, "W95REG01", 8) == 0) {
            uint32_t pl = (uint32_t)b[8] | ((uint32_t)b[9] << 8) | ((uint32_t)b[10] << 16) | ((uint32_t)b[11] << 24);
            uint32_t cr = (uint32_t)b[12] | ((uint32_t)b[13] << 8) | ((uint32_t)b[14] << 16) | ((uint32_t)b[15] << 24);
            if (pl == n - 16 && crc32_berechnen(b + 16, pl) == cr) {
                struct lese l = { b + 16, pl, 0, 0 };
                uint32_t nl = les_u(&l, 2);            /* Name der Wurzel (leer) */
                if (!l.fehler && nl == 0 && key_lesen(h, &l, h->wurzel, 0) == 0) ok = 1;
            }
        }
        kfree(b);
        if (!ok) {                                      /* beschaedigt: nicht still wegwerfen, sondern beiseite legen */
            console_printf("Registry: %s ist beschaedigt - als .BAD beiseite gelegt, es wird leer begonnen.\n", pfad);
            baum_frei(h->wurzel); h->wurzel = key_neu(""); h->anz_keys = 1;
            char bad[300]; pfad_mit_endung(pfad, "BAD", bad, sizeof bad);
            const char* name = bad; for (const char* q = bad; *q; q++) if (*q == '\\') name = q + 1;
            vfs_delete(bad);
            vfs_rename(pfad, name);
        }
    }
    (void)vorhanden;
    h->geladen = 1;
    basis_pruefen(h, w);
    return REG_OK;
}

struct pfad_teile { int wurzel; int n; char* teil[REG_MAX_TIEFE]; char puf[REG_MAX_PFAD]; };
static int pfad_zerlegen(const char* pfad, struct pfad_teile* p) {
    p->n = 0; p->wurzel = -1;
    if (!pfad) return REG_E_UNGUELTIG;
    size_t l = strlen(pfad);
    if (l >= REG_MAX_PFAD) return REG_E_UNGUELTIG;
    memcpy(p->puf, pfad, l + 1);
    char* s = p->puf;
    while (*s == '\\') s++;
    size_t sl = strlen(s);
    while (sl > 0 && s[sl - 1] == '\\') s[--sl] = 0;
    if (!*s) return REG_OK;                              /* Pseudo-Wurzel: beide Wurzeln */
    char* t = s;
    for (char* q = s;; q++) {
        if (*q == '\\' || *q == 0) {
            int ende = *q == 0;
            *q = 0;
            if (!*t || p->n >= REG_MAX_TIEFE || strlen(t) > REG_MAX_NAME) return REG_E_UNGUELTIG;
            for (const char* c = t; *c; c++) if ((unsigned char)*c < 32) return REG_E_UNGUELTIG;
            p->teil[p->n++] = t;
            if (ende) break;
            t = q + 1;
        }
    }
    if (ci_gleich(p->teil[0], "HKLM") || ci_gleich(p->teil[0], "HKEY_LOCAL_MACHINE")) p->wurzel = W_HKLM;
    else if (ci_gleich(p->teil[0], "HKCU") || ci_gleich(p->teil[0], "HKEY_CURRENT_USER")) p->wurzel = W_HKCU;
    else return REG_E_UNGUELTIG;
    return REG_OK;
}

/* Ergebnis der Pfadaufloesung */
struct ziel {
    int wurzel;
    struct reg_key* key;               /* echter Schluessel (oder Basis der Spiegelung) */
    const struct reg_virt* vd;         /* != 0: gespiegelte Datei */
    int vuser;                         /* 1 = Benutzertabelle */
};
/* teile ab Index 1 durchlaufen; Rueckgabe REG_OK / NICHT_GEFUNDEN. Bei w == -1 (Pseudo-Wurzel) key = 0. */
static int ziel_aufloesen(const struct pfad_teile* p, struct ziel* z) {
    memset(z, 0, sizeof *z);
    z->wurzel = p->wurzel;
    if (p->wurzel < 0) return REG_OK;
    int r = hive_bereit(p->wurzel);
    if (r != REG_OK) return r;
    struct reg_key* k = g_hive[p->wurzel].wurzel;
    for (int i = 1; i < p->n; i++) {
        if (k->virt) {                                   /* Kind einer Spiegelung */
            int user = k->virt == 2;
            const struct reg_virt* tab = user ? g_virt_user : g_virt_sys;
            int n = user ? N_VIRT_USER : N_VIRT_SYS;
            for (int j = 0; j < n; j++) if (ci_gleich(tab[j].name, p->teil[i])) { z->vd = &tab[j]; z->vuser = user; }
            if (!z->vd || i != p->n - 1) return REG_E_NICHT_GEFUNDEN;
            z->key = k;
            return REG_OK;
        }
        k = kind_suchen(k, p->teil[i]);
        if (!k) return REG_E_NICHT_GEFUNDEN;
    }
    z->key = k;
    return REG_OK;
}

/* Richtlinien des Benutzers (HKCU\Software\Policies) und deren Oberschluessel: nur Administratoren duerfen aendern,
 * sonst koennte ein Standardkonto seine eigenen Einschraenkungen aufheben. */
static int richtlinien_zweig(const struct pfad_teile* p) {
    return p->wurzel == W_HKCU && p->n >= 2 && ci_gleich(p->teil[1], "Software") && (p->n == 2 || ci_gleich(p->teil[2], "Policies"));
}
static int schreibrecht(const struct pfad_teile* p, const struct ziel* z) {
    int w = p->wurzel;
    if (w == W_HKLM || (z && z->vd && !z->vuser) || richtlinien_zweig(p)) return ist_admin() ? REG_OK : REG_E_ZUGRIFF;
    return REG_OK;
}
static int name_gueltig(const char* n, int leer_ok) {
    size_t l = strlen(n);
    if (l == 0) return leer_ok ? 1 : 0;
    if (l > REG_MAX_NAME) return 0;
    for (size_t i = 0; i < l; i++) if ((unsigned char)n[i] < 32 || n[i] == '\\') return 0;
    return 1;
}
static int hat_schutz(const struct reg_key* k) {
    if (k->schutz) return 1;
    for (const struct reg_key* c = k->kind; c; c = c->nachbar) if (hat_schutz(c)) return 1;
    return 0;
}

/* ───────── Operationen ───────── */
int reg_key_erstellen(const char* pfad) {
    struct pfad_teile p; int r = pfad_zerlegen(pfad, &p);
    if (r != REG_OK) return r;
    if (p.wurzel < 0 || p.n < 2) return REG_E_GESCHUETZT;
    r = hive_bereit(p.wurzel); if (r != REG_OK) return r;
    r = schreibrecht(&p, 0); if (r != REG_OK) return r;
    struct reg_hive* h = &g_hive[p.wurzel];
    struct reg_key* k = h->wurzel; int neu = 0;
    for (int i = 1; i < p.n; i++) {
        if (k->virt) return REG_E_GESCHUETZT;             /* unterhalb der Spiegelung gibt es keine neuen Schluessel */
        struct reg_key* c = kind_suchen(k, p.teil[i]);
        if (!c) { c = kind_anhaengen(h, k, p.teil[i]); if (!c) return REG_E_VOLL; neu = 1; }
        k = c;
    }
    if (!neu) return REG_E_VORHANDEN;
    return hive_aenderung(p.wurzel);
}
int reg_key_loeschen(const char* pfad, int rekursiv) {
    struct pfad_teile p; int r = pfad_zerlegen(pfad, &p);
    if (r != REG_OK) return r;
    if (p.wurzel < 0 || p.n < 2) return REG_E_GESCHUETZT;
    struct ziel z; r = ziel_aufloesen(&p, &z); if (r != REG_OK) return r;
    if (z.vd) return REG_E_GESCHUETZT;
    r = schreibrecht(&p, &z); if (r != REG_OK) return r;
    if (hat_schutz(z.key)) return REG_E_GESCHUETZT;
    if (z.key->kind && !rekursiv) return REG_E_NICHT_LEER;
    unterbaum_loesen(z.key);
    g_hive[p.wurzel].anz_keys -= baum_frei(z.key);
    return hive_aenderung(p.wurzel);
}
int reg_key_umbenennen(const char* pfad, const char* neuer_name) {
    struct pfad_teile p; int r = pfad_zerlegen(pfad, &p);
    if (r != REG_OK) return r;
    if (p.wurzel < 0 || p.n < 2) return REG_E_GESCHUETZT;
    if (!name_gueltig(neuer_name, 0)) return REG_E_UNGUELTIG;
    struct ziel z; r = ziel_aufloesen(&p, &z); if (r != REG_OK) return r;
    if (z.vd || z.key->schutz) return REG_E_GESCHUETZT;
    r = schreibrecht(&p, &z); if (r != REG_OK) return r;
    struct reg_key* g = kind_suchen(z.key->eltern, neuer_name);
    if (g && g != z.key) return REG_E_VORHANDEN;
    char* nn = str_dup(neuer_name); if (!nn) return REG_E_VOLL;
    kfree(z.key->name); z.key->name = nn;
    return hive_aenderung(p.wurzel);
}
int reg_key_info(const char* pfad, uint32_t* anz_keys, uint32_t* anz_werte) {
    struct pfad_teile p; int r = pfad_zerlegen(pfad, &p);
    if (r != REG_OK) return r;
    if (p.wurzel < 0) { *anz_keys = 2; *anz_werte = 0; return REG_OK; }
    struct ziel z; r = ziel_aufloesen(&p, &z); if (r != REG_OK) return r;
    if (z.vd) {
        virt_laden(z.vuser, z.vd);
        *anz_keys = 0; *anz_werte = (uint32_t)g_cfg.anzahl; return REG_OK;
    }
    uint32_t n = 0;
    if (z.key->virt) n = (uint32_t)(z.key->virt == 2 ? (g_hive[W_HKCU].benutzer[0] ? N_VIRT_USER : 0) : N_VIRT_SYS);
    else for (struct reg_key* c = z.key->kind; c; c = c->nachbar) n++;
    *anz_keys = n; *anz_werte = z.key->wn;
    return REG_OK;
}
int reg_key_ist_virtuell(const char* pfad) {
    struct pfad_teile p; if (pfad_zerlegen(pfad, &p) != REG_OK || p.wurzel < 0) return 0;
    struct ziel z; if (ziel_aufloesen(&p, &z) != REG_OK) return 0;
    return z.vd != 0;
}
int reg_key_enum(const char* pfad, uint32_t index, char* name, uint32_t max) {
    struct pfad_teile p; int r = pfad_zerlegen(pfad, &p);
    if (r != REG_OK) return r;
    if (max == 0) return REG_E_UNGUELTIG;
    if (p.wurzel < 0) {
        if (index > 1) return REG_E_NICHT_GEFUNDEN;
        kopie_max(name, index == 0 ? "HKEY_LOCAL_MACHINE" : "HKEY_CURRENT_USER", (int)max);
        return REG_OK;
    }
    struct ziel z; r = ziel_aufloesen(&p, &z); if (r != REG_OK) return r;
    if (z.vd) return REG_E_NICHT_GEFUNDEN;
    if (z.key->virt) {
        int user = z.key->virt == 2;
        int n = user ? (g_hive[W_HKCU].benutzer[0] ? N_VIRT_USER : 0) : N_VIRT_SYS;
        if ((int)index >= n) return REG_E_NICHT_GEFUNDEN;
        kopie_max(name, (user ? g_virt_user : g_virt_sys)[index].name, (int)max);
        return REG_OK;
    }
    uint32_t i = 0;
    for (struct reg_key* c = z.key->kind; c; c = c->nachbar, i++) if (i == index) { kopie_max(name, c->name, (int)max); return REG_OK; }
    return REG_E_NICHT_GEFUNDEN;
}
int reg_wert_enum(const char* pfad, uint32_t index, char* name, uint32_t name_max, uint32_t* typ, void* daten, uint32_t daten_max, uint32_t* laenge) {
    struct pfad_teile p; int r = pfad_zerlegen(pfad, &p);
    if (r != REG_OK) return r;
    if (p.wurzel < 0) return REG_E_NICHT_GEFUNDEN;
    struct ziel z; r = ziel_aufloesen(&p, &z); if (r != REG_OK) return r;
    if (z.vd) {
        virt_laden(z.vuser, z.vd);
        if ((int)index >= g_cfg.anzahl) return REG_E_NICHT_GEFUNDEN;
        kopie_max(name, g_cfg.eintraege[index].schluessel, (int)name_max);
        return virt_eintrag_ausgeben(&g_cfg.eintraege[index], typ, daten, daten_max, laenge);
    }
    if (index >= z.key->wn) return REG_E_NICHT_GEFUNDEN;
    const struct reg_wert* w = &z.key->werte[index];
    kopie_max(name, w->name, (int)name_max);
    *typ = w->typ; *laenge = w->len;
    if (daten) { if (daten_max < w->len) return REG_E_KLEIN; if (w->len) memcpy(daten, w->daten, w->len); }
    return REG_OK;
}
int reg_wert_lesen(const char* pfad, const char* name, uint32_t* typ, void* daten, uint32_t daten_max, uint32_t* laenge) {
    struct pfad_teile p; int r = pfad_zerlegen(pfad, &p);
    if (r != REG_OK) return r;
    if (p.wurzel < 0) return REG_E_NICHT_GEFUNDEN;
    struct ziel z; r = ziel_aufloesen(&p, &z); if (r != REG_OK) return r;
    if (z.vd) {
        virt_laden(z.vuser, z.vd);
        int i = virt_cfg_index(name); if (i < 0) return REG_E_NICHT_GEFUNDEN;
        return virt_eintrag_ausgeben(&g_cfg.eintraege[i], typ, daten, daten_max, laenge);
    }
    int i = wert_index(z.key, name); if (i < 0) return REG_E_NICHT_GEFUNDEN;
    const struct reg_wert* w = &z.key->werte[i];
    *typ = w->typ; *laenge = w->len;
    if (daten) { if (daten_max < w->len) return REG_E_KLEIN; if (w->len) memcpy(daten, w->daten, w->len); }
    return REG_OK;
}
int reg_wert_setzen(const char* pfad, const char* name, uint32_t typ, const void* daten, uint32_t laenge) {
    struct pfad_teile p; int r = pfad_zerlegen(pfad, &p);
    if (r != REG_OK) return r;
    if (p.wurzel < 0 || p.n < 2) return REG_E_GESCHUETZT;          /* auf den Wurzeln selbst gibt es keine Werte */
    if (!name_gueltig(name, 1)) return REG_E_UNGUELTIG;
    if (typ != REG_NONE && typ != REG_SZ && typ != REG_EXPAND_SZ && typ != REG_BINARY && typ != REG_DWORD && typ != REG_MULTI_SZ && typ != REG_QWORD) return REG_E_UNGUELTIG;
    if (typ == REG_DWORD && laenge != 4) return REG_E_UNGUELTIG;
    if (typ == REG_QWORD && laenge != 8) return REG_E_UNGUELTIG;
    struct ziel z; r = ziel_aufloesen(&p, &z); if (r != REG_OK) return r;
    r = schreibrecht(&p, &z); if (r != REG_OK) return r;
    if (z.vd) {
        if (!virt_wert_name_ok(name)) return REG_E_UNGUELTIG;
        char text[CONFIG_MAX_WERT];
        if (typ == REG_DWORD) {
            const uint8_t* b = (const uint8_t*)daten;
            uint32_t v = (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
            char t[12]; int n = 0; if (v == 0) t[n++] = '0'; while (v) { t[n++] = (char)('0' + v % 10); v /= 10; }
            for (int i = 0; i < n; i++) text[i] = t[n - 1 - i];
            text[n] = 0;
        } else if (typ == REG_SZ) {
            const char* s = (const char*)daten;
            uint32_t n = 0; while (n < laenge && s[n]) n++;
            if (n >= CONFIG_MAX_WERT) return REG_E_UNGUELTIG;
            for (uint32_t i = 0; i < n; i++) if (s[i] == '\r' || s[i] == '\n') return REG_E_UNGUELTIG;
            memcpy(text, s, n); text[n] = 0;
        } else return REG_E_UNGUELTIG;                              /* Einstellungsdateien kennen nur Zeichenfolgen und Zahlen */
        virt_laden(z.vuser, z.vd);
        int i = virt_cfg_index(name);
        if (i < 0 && g_cfg.anzahl >= CONFIG_MAX_ZEILEN) return REG_E_VOLL;
        config_setzen(&g_cfg, name, text);
        return virt_speichern(z.vuser, z.vd);
    }
    int e = wert_setzen_intern(z.key, name, typ, daten, laenge);
    if (e != REG_OK) return e;
    return hive_aenderung(p.wurzel);
}
int reg_wert_loeschen(const char* pfad, const char* name) {
    struct pfad_teile p; int r = pfad_zerlegen(pfad, &p);
    if (r != REG_OK) return r;
    if (p.wurzel < 0) return REG_E_NICHT_GEFUNDEN;
    struct ziel z; r = ziel_aufloesen(&p, &z); if (r != REG_OK) return r;
    r = schreibrecht(&p, &z); if (r != REG_OK) return r;
    if (z.vd) {
        virt_laden(z.vuser, z.vd);
        int i = virt_cfg_index(name); if (i < 0) return REG_E_NICHT_GEFUNDEN;
        for (int j = i; j + 1 < g_cfg.anzahl; j++) g_cfg.eintraege[j] = g_cfg.eintraege[j + 1];
        g_cfg.anzahl--;
        return virt_speichern(z.vuser, z.vd);
    }
    int i = wert_index(z.key, name); if (i < 0) return REG_E_NICHT_GEFUNDEN;
    wert_entfernen(z.key, i);
    return hive_aenderung(p.wurzel);
}
int reg_wert_umbenennen(const char* pfad, const char* alt, const char* neu) {
    struct pfad_teile p; int r = pfad_zerlegen(pfad, &p);
    if (r != REG_OK) return r;
    if (p.wurzel < 0) return REG_E_NICHT_GEFUNDEN;
    if (!name_gueltig(neu, 1)) return REG_E_UNGUELTIG;
    struct ziel z; r = ziel_aufloesen(&p, &z); if (r != REG_OK) return r;
    r = schreibrecht(&p, &z); if (r != REG_OK) return r;
    if (z.vd) {
        if (!virt_wert_name_ok(neu)) return REG_E_UNGUELTIG;
        virt_laden(z.vuser, z.vd);
        int i = virt_cfg_index(alt); if (i < 0) return REG_E_NICHT_GEFUNDEN;
        int j = virt_cfg_index(neu); if (j >= 0 && j != i) return REG_E_VORHANDEN;
        kopie_max(g_cfg.eintraege[i].schluessel, neu, CONFIG_MAX_SCHLUESSEL);
        return virt_speichern(z.vuser, z.vd);
    }
    int i = wert_index(z.key, alt); if (i < 0) return REG_E_NICHT_GEFUNDEN;
    int j = wert_index(z.key, neu); if (j >= 0 && j != i) return REG_E_VORHANDEN;
    char* nn = str_dup(neu); if (!nn) return REG_E_VOLL;
    kfree(z.key->werte[i].name); z.key->werte[i].name = nn;
    return hive_aenderung(p.wurzel);
}
void reg_stapel(int an) {
    if (an) { g_stapel = 1; art_zwischen = -1; g_stapel_dirty[0] = g_stapel_dirty[1] = 0; return; }
    g_stapel = 0; art_zwischen = -1;
    for (int w = 0; w < 2; w++) if (g_stapel_dirty[w]) { hive_speichern(w); g_stapel_dirty[w] = 0; }
}

/* ───────── Syscall ───────── */
/* Eingeschraenkte (Paket-)Programme: nur unterhalb von HKCU\SOFTWARE\<Name>, ohne den Zweig Win95OS. */
static int eingeschraenkt_erlaubt(const char* pfad) {
    struct pfad_teile p;
    if (pfad_zerlegen(pfad, &p) != REG_OK) return 0;
    if (p.wurzel != W_HKCU || p.n < 3) return 0;
    if (!ci_gleich(p.teil[1], "SOFTWARE")) return 0;
    if (ci_gleich(p.teil[2], "Win95OS")) return 0;
    return 1;
}

int64_t registry_syscall(int task_id, uint64_t op, uint64_t aufruf_ptr) {
    struct reg_aufruf a;
    if (!puffer_gueltig((const void*)aufruf_ptr, sizeof a, 1)) return REG_E_UNGUELTIG;
    memcpy(&a, (const void*)aufruf_ptr, sizeof a);
    struct reg_aufruf* aus = (struct reg_aufruf*)aufruf_ptr;

    if (op == REG_OP_STAPEL) { reg_stapel((int)(a.flags & 1)); return REG_OK; }

    char pfad[REG_MAX_PFAD], n1[REG_MAX_NAME + 2], n2[REG_MAX_NAME + 2];
    if (!a.pfad || !string_gueltig(a.pfad, REG_MAX_PFAD)) return REG_E_UNGUELTIG;
    kopie_max(pfad, a.pfad, sizeof pfad);
    n1[0] = n2[0] = 0;
    if (a.name) { if (!string_gueltig(a.name, REG_MAX_NAME + 1)) return REG_E_UNGUELTIG; kopie_max(n1, a.name, sizeof n1); }
    if (a.name2) { if (!string_gueltig(a.name2, REG_MAX_NAME + 1)) return REG_E_UNGUELTIG; kopie_max(n2, a.name2, sizeof n2); }
    if (task_id >= 0 && elf_eingeschraenkt(task_id) && !eingeschraenkt_erlaubt(pfad)) return REG_E_ZUGRIFF;

    int64_t r;
    switch (op) {
    case REG_OP_KEY_ERSTELLEN:  return reg_key_erstellen(pfad);
    case REG_OP_KEY_LOESCHEN:   return reg_key_loeschen(pfad, (int)(a.flags & 1));
    case REG_OP_KEY_UMBENENNEN: return reg_key_umbenennen(pfad, n1);
    case REG_OP_KEY_INFO: {
        uint32_t k = 0, w = 0;
        r = reg_key_info(pfad, &k, &w);
        if (r == REG_OK) { aus->anz1 = k; aus->anz2 = w; }
        return r; }
    case REG_OP_KEY_VIRTUELL: aus->anz1 = (uint32_t)reg_key_ist_virtuell(pfad); return REG_OK;
    case REG_OP_KEY_ENUM: {
        if (!a.name_aus || a.name_aus_max == 0 || a.name_aus_max > REG_MAX_NAME + 1 || !puffer_gueltig(a.name_aus, a.name_aus_max, 1)) return REG_E_UNGUELTIG;
        char tmp[REG_MAX_NAME + 1];
        r = reg_key_enum(pfad, a.index, tmp, sizeof tmp);
        if (r == REG_OK) kopie_max(a.name_aus, tmp, (int)a.name_aus_max);
        return r; }
    case REG_OP_WERT_ENUM:
    case REG_OP_WERT_LESEN: {
        if (a.daten_len && (!a.daten || !puffer_gueltig(a.daten, a.daten_len, 1))) return REG_E_UNGUELTIG;
        uint32_t typ = 0, len = 0;
        uint8_t* tmp = a.daten_len ? (uint8_t*)kmalloc(a.daten_len) : 0;
        if (a.daten_len && !tmp) return REG_E_VOLL;
        if (op == REG_OP_WERT_ENUM) {
            if (!a.name_aus || a.name_aus_max == 0 || a.name_aus_max > REG_MAX_NAME + 1 || !puffer_gueltig(a.name_aus, a.name_aus_max, 1)) { if (tmp) kfree(tmp); return REG_E_UNGUELTIG; }
            char nm[REG_MAX_NAME + 1];
            r = reg_wert_enum(pfad, a.index, nm, sizeof nm, &typ, tmp, a.daten_len, &len);
            if (r == REG_OK || r == REG_E_KLEIN) kopie_max(a.name_aus, nm, (int)a.name_aus_max);
        } else r = reg_wert_lesen(pfad, n1, &typ, tmp, a.daten_len, &len);
        if (r == REG_OK || r == REG_E_KLEIN) { aus->typ = typ; aus->len_aus = len; }
        if (r == REG_OK && len && tmp) memcpy(a.daten, tmp, len);
        if (tmp) kfree(tmp);
        return r; }
    case REG_OP_WERT_SETZEN: {
        if (a.daten_len > REG_MAX_DATEN) return REG_E_VOLL;
        if (a.daten_len && (!a.daten || !puffer_gueltig(a.daten, a.daten_len, 0))) return REG_E_UNGUELTIG;
        uint8_t* tmp = a.daten_len ? (uint8_t*)kmalloc(a.daten_len) : 0;
        if (a.daten_len && !tmp) return REG_E_VOLL;
        if (a.daten_len) memcpy(tmp, a.daten, a.daten_len);
        r = reg_wert_setzen(pfad, n1, a.typ, tmp, a.daten_len);
        if (tmp) kfree(tmp);
        return r; }
    case REG_OP_WERT_LOESCHEN:   return reg_wert_loeschen(pfad, n1);
    case REG_OP_WERT_UMBENENNEN: return reg_wert_umbenennen(pfad, n1, n2);
    default: return REG_E_UNGUELTIG;
    }
}
