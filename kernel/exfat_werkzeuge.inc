/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* exFAT: ScanDisk (Pruefen/Reparieren) und Defragmentierung. Eingebunden am Ende von exfat.c (nutzt dessen statische
 * Hilfen: FAT-, Bitmap- und Eintragspuffer). Siehe exfat.h fuer die Schnittstelle, EXFAT_STATUS.md fuer die Einordnung.
 *
 * Pruefen liest nur. Es durchlaeuft den Verzeichnisbaum, merkt sich jeden benutzten Cluster und vergleicht am Ende mit
 * der Belegungstabelle (Bitmap). Dazu Eintragssaetze (Aufbau, Pruefsumme), Ketten (Bereich, Querverweise, Laenge passend
 * zur Datei) und den Bootbereich (Pruefsumme, Sicherungskopie).
 *
 * Defragmentieren: wie bei FAT32 (defrag.h) gilt fuer jede einzelne Datei: neue Cluster in der Bitmap reservieren,
 * kopieren und jeden Block zuruecklesen und vergleichen, erst dann den Eintragssatz umbiegen (die Datei liegt danach am
 * Stueck, NoFatChain), erst danach die alten Cluster freigeben. Ein Abbruch kostet hoechstens verlorene Cluster (ScanDisk
 * findet und gibt sie frei), nie Daten. Ordner werden nicht verschoben (offene Dateien merken sich die Lage ihres
 * Ordners), geoeffnete Dateien und der Tresor-Container auch nicht. */

static int cl_ok(const struct exfat_vol* v, uint32_t c) { return c >= 2 && c < v->cl_anzahl + 2; }
static int name_ist(const char* a, const char* b) {   /* gleich ohne Gross-/Kleinschreibung (ASCII) */
    for (; *a && *b; a++, b++) { char x = *a, y = *b; if (x >= 'a' && x <= 'z') x -= 32; if (y >= 'a' && y <= 'z') y -= 32; if (x != y) return 0; }
    return *a == *b;
}

/* ───── Bootbereich ───── */
/* Pruefsumme ueber die 11 Sektoren (echte Sektorgroesse) ab rel, ohne VolumeFlags (106/107) und PercentInUse (112) */
static int boot_summe(struct exfat_vol* v, uint64_t rel, uint32_t n512, uint32_t* out) {
    uint8_t s[SEK]; uint32_t sum = 0;
    for (uint32_t k = 0; k < n512 * 11; k++) {
        if (sek_l(v, rel + k, s)) return -1;
        for (uint32_t i = 0; i < SEK; i++) {
            if (k == 0 && (i == 106 || i == 107 || i == 112)) continue;
            sum = ((sum & 1) ? 0x80000000u : 0) + (sum >> 1) + s[i];
        }
    }
    *out = sum; return 0;
}
/* 1 = Pruefsummen-Sektor bei rel passt zu summe, 0 = nicht, -1 = Lesefehler */
static int boot_summe_steht(struct exfat_vol* v, uint64_t rel, uint32_t n512, uint32_t summe) {
    uint8_t s[SEK];
    for (uint32_t k = 0; k < n512; k++) {
        if (sek_l(v, rel + 11 * n512 + k, s)) return -1;
        for (uint32_t i = 0; i < SEK; i += 4) if (le32(s + i) != summe) return 0;
    }
    return 1;
}
static uint32_t boot_n512(struct exfat_vol* v) { uint8_t s[SEK]; if (sek_l(v, 0, s) || s[108] < 9 || s[108] > 12) return 0; return (1u << s[108]) / SEK; }

/* ───── Pruefen ───── */
struct ex_pr {
    struct exfat_vol* v; uint8_t* gesehen;
    void (*pause)(void); void (*melde)(void*, const struct exfat_problem*); void* ctx;
    int anzahl; uint32_t schritte, zaehler0; int geaendert;
    int sammeln;   /* Reparatur eines Sammelproblems: EXP_VERLOREN/EXP_BELEGT_ALS_FREI, sonst 0 */
    uint8_t satz[SATZ_MAX * 32];
};
static int pr_pause(struct ex_pr* P, uint32_t maske) {
    if ((++P->schritte & maske) != 0) return P->geaendert;
    if (P->pause) { P->pause(); if (g_ex_schreibzaehler != P->zaehler0) P->geaendert = 1; }
    return P->geaendert;
}
static int gesehen_setzen(struct ex_pr* P, uint32_t c) {   /* 1 = war schon gesehen */
    uint32_t b = c - 2; uint8_t m = (uint8_t)(1u << (b & 7));
    if (P->gesehen[b >> 3] & m) return 1;
    P->gesehen[b >> 3] |= m; return 0;
}
static int gesehen_ist(struct ex_pr* P, uint32_t c) { uint32_t b = c - 2; return (P->gesehen[b >> 3] >> (b & 7)) & 1; }
static void pr_melden(struct ex_pr* P, int typ, uint32_t cl, uint32_t anz, const struct ort* d, uint32_t idx, const char* name,
                      int ordner, uint32_t gueltige, uint32_t vorg) {
    struct exfat_problem p; mset(&p, 0, sizeof p);
    p.typ = typ; p.cluster = cl; p.anzahl = anz; p.gueltige_cl = gueltige; p.vorgaenger = vorg; p.ist_ordner = ordner;
    p.index = 0xFFFFFFFFu;
    if (d) { p.o_erster = d->erster; p.o_ohne_fat = d->ohne_fat; p.o_laenge = d->laenge; p.o_wurzel = d->wurzel; p.index = idx; }
    if (name) { int k = 0; while (name[k] && k < (int)sizeof p.name - 1) { p.name[k] = name[k]; k++; } p.name[k] = 0; }
    P->anzahl++;
    if (P->melde) P->melde(P->ctx, &p);
}

/* Kette pruefen und markieren. n_cl Cluster (bis_eoc: Stammordner - Kette bis zur Ende-Markierung). Gibt die Zahl der
 * gueltigen Cluster zurueck. d/idx/name: wem die Kette gehoert (0 = Systemdaten, dann ist keine Reparatur moeglich). */
static uint32_t kette_pruefen(struct ex_pr* P, uint32_t erster, int ohne_fat, uint64_t n_cl, int bis_eoc,
                              const struct ort* d, uint32_t idx, const char* name, int ordner) {
    struct exfat_vol* v = P->v; uint32_t k = 0, c = erster, vorher = 0;
    uint64_t grenze = bis_eoc ? (uint64_t)v->cl_anzahl + 1 : n_cl;
    while (k < grenze) {
        if (pr_pause(P, 0x3FF)) return k;
        if (!cl_ok(v, c)) {
            if (bis_eoc && c == EOC && k > 0) return k;
            if (!ohne_fat && c == EOC && k > 0) pr_melden(P, EXP_KETTE_ZU_KURZ, vorher, (uint32_t)(n_cl - k), d, idx, name, ordner, k, vorher);
            else pr_melden(P, EXP_UNGUELTIG, c, 0, d, idx, name, ordner, k, ohne_fat ? 0 : vorher);
            return k;
        }
        if (gesehen_setzen(P, c)) { pr_melden(P, EXP_QUERVERWEIS, c, 0, d, idx, name, ordner, k, ohne_fat ? 0 : vorher); return k; }
        vorher = c; k++;
        if (k < grenze || (!bis_eoc && !ohne_fat)) c = ohne_fat ? c + 1 : fat_l(v, c);
    }
    if (!bis_eoc && !ohne_fat && n_cl > 0 && c != EOC) pr_melden(P, EXP_KETTE_ZU_LANG, vorher, 0, d, idx, name, ordner, k, vorher);
    return k;
}

static void ordner_pruefen(struct ex_pr* P, const struct ort* d, int tiefe) {
    struct exfat_vol* v = P->v; uint8_t e[32];
    for (uint32_t i = 0; ; ) {
        if (pr_pause(P, 0x3F)) return;
        if (ein_l(v, d, i, e) != 1 || e[0] == 0) return;
        if (!(e[0] & 0x80)) { i++; continue; }   /* unbenutzt/geloescht */
        if (e[0] != 0x85) {
            if (d->wurzel && (e[0] == 0x81 || e[0] == 0x82)) {   /* Bitmap(s), Grossschreibtabelle: Systemdaten */
                uint64_t l = le64(e + 24);
                kette_pruefen(P, le32(e + 20), 0, (l + v->cl_bytes - 1) / v->cl_bytes, 0, 0, 0, e[0] == 0x81 ? "(Belegungstabelle)" : "(Grossschreibtabelle)", 0);
            } else if (e[0] & 0x40) {   /* Folgeeintrag ohne Dateieintrag davor */
                pr_melden(P, EXP_EINTRAG_VERWAIST, 0, 0, d, i, "", 0, 0, 0);
            }   /* sonst: bekannter/harmloser Haupteintrag (Bezeichnung 0x83, GUID 0xA0, TexFAT 0xA1/0xA2) */
            i++; continue;
        }
        /* Dateisatz: 0x85, 0xC0 (Stream), 0xC1... (Name) */
        uint8_t* satz = P->satz; int sc = e[1], kaputt = 0, n = sc + 1;
        if (sc < 2 || n > SATZ_MAX) kaputt = 1;
        else {
            mcpy(satz, e, 32);
            for (int k = 1; k <= sc && !kaputt; k++)
                if (ein_l(v, d, i + (uint32_t)k, satz + k * 32) != 1 || (satz[k * 32] & 0xC0) != 0xC0) kaputt = 1;
            if (!kaputt && satz[32] != 0xC0) kaputt = 1;
            if (!kaputt) {
                int nl = satz[32 + 3], c1 = 0;
                for (int k = 2; k < n && satz[k * 32] == 0xC1; k++) c1++;
                if (nl < 1 || c1 < (nl + 14) / 15) kaputt = 1;
            }
        }
        if (kaputt) { pr_melden(P, EXP_SATZ_KAPUTT, 0, 0, d, i, "", 0, 0, 0); i++; continue; }
        char name[48]; name_aus_satz(satz, n, name, sizeof name);
        int ordner = (le16(satz + 4) & 0x10) != 0;
        if (le16(satz + 2) != satz_pruefsumme(satz, n)) pr_melden(P, EXP_SATZ_PRUEFSUMME, 0, 0, d, i, name, ordner, 0, 0);
        const uint8_t* st = satz + 32;
        int ohne_fat = (st[1] & 2) != 0; uint32_t erster = le32(st + 20); uint64_t dl = le64(st + 24), vdl = le64(st + 8);
        if (!ordner && vdl > dl) pr_melden(P, EXP_GUELTIG_ZU_GROSS, 0, 0, d, i, name, ordner, 0, 0);
        uint64_t ncl = (dl + v->cl_bytes - 1) / v->cl_bytes;
        if (ncl > 0) {
            uint32_t ok = kette_pruefen(P, erster, ohne_fat, ncl, 0, d, i, name, ordner);
            if (ordner && ok > 0 && tiefe < 32 && !P->geaendert) {
                struct ort u = { erster, ohne_fat, (uint64_t)ok * v->cl_bytes < dl ? (uint64_t)ok * v->cl_bytes : dl, 0 };
                ordner_pruefen(P, &u, tiefe + 1);
            }
        }
        i += (uint32_t)n;
    }
}

static int pruefen_intern(struct exfat_vol* v, void (*pause)(void), void (*melde)(void*, const struct exfat_problem*), void* ctx, int sammeln) {
    struct ex_pr* P = ex_alloc(sizeof *P); if (!P) return -1;
    P->sammeln = sammeln;
    P->gesehen = ex_alloc(((uint64_t)v->cl_anzahl + 7) / 8 + 8);
    if (!P->gesehen) { ex_frei(P); return -1; }
    P->v = v; P->pause = pause; P->melde = melde; P->ctx = ctx;
    exfat_sync(v);                       /* eigene Zwischenspeicher zuerst auf die Platte */
    P->zaehler0 = g_ex_schreibzaehler;
    kette_vergessen(v);

    /* 1. Bootbereich: Pruefsumme, Sicherungskopie (Sektoren 12..23 in echter Sektorgroesse) */
    uint32_t n512 = boot_n512(v), summe = 0;
    if (n512 && boot_summe(v, 0, n512, &summe) == 0) {
        int ok = boot_summe_steht(v, 0, n512, summe);
        if (ok == 0) pr_melden(P, EXP_BOOT_PRUEFSUMME, 0, 0, 0, 0, "(Bootbereich)", 0, 0, 0);
        uint32_t s2 = 0; int gleich = 1;
        if (boot_summe(v, 12 * n512, n512, &s2) != 0 || boot_summe_steht(v, 12 * n512, n512, s2) != 1) gleich = 0;
        else {
            uint8_t a[SEK], b[SEK];
            for (uint32_t k = 0; k < n512 * 11 && gleich; k++) {
                if (sek_l(v, k, a) || sek_l(v, 12 * n512 + k, b)) { gleich = 0; break; }
                for (uint32_t i = 0; i < SEK; i++) { if (k == 0 && (i == 106 || i == 107 || i == 112)) continue; if (a[i] != b[i]) { gleich = 0; break; } }
            }
        }
        if (!gleich) pr_melden(P, EXP_BOOT_SICHERUNG, 0, 0, 0, 0, "(Sicherung Bootbereich)", 0, 0, 0);
    }

    /* 2. Verzeichnisbaum: Stammordner-Kette, Systemdaten, alle Dateien und Ordner */
    kette_pruefen(P, v->wurzel_cl, 0, 0, 1, 0, 0, "(Stammordner)", 1);
    struct ort w = { v->wurzel_cl, 0, 0, 1 };
    if (!P->geaendert) ordner_pruefen(P, &w, 0);

    /* 3. Bitmap gegen den Baum: belegt aber unbenutzt (verloren) / benutzt aber frei. Zusammenhaengende Laeufe als ein
     * Problem; ab dem 17. Lauf einer Art kommt der Rest als EIN Sammelproblem (cluster 0, anzahl = Cluster gesamt), dessen
     * Reparatur alle verbleibenden Faelle dieser Art neu ermittelt und behebt (exfat_reparieren). */
    uint32_t laeufe[2] = { 0, 0 }, rest[2] = { 0, 0 };
    for (uint32_t c = 2; c < v->cl_anzahl + 2 && !P->geaendert; ) {
        if (pr_pause(P, 0xFFF)) break;
        int b = bm_belegt(v, c), g = gesehen_ist(P, c);
        if (b == g) { c++; continue; }
        uint32_t start = c;
        while (c < v->cl_anzahl + 2 && bm_belegt(v, c) == b && gesehen_ist(P, c) == g) c++;
        if (laeufe[b]++ < 16) pr_melden(P, b ? EXP_VERLOREN : EXP_BELEGT_ALS_FREI, start, c - start, 0, 0, 0, 0, 0, 0);
        else rest[b] += c - start;
    }
    for (int b = 0; b < 2 && !P->geaendert; b++)
        if (rest[b]) pr_melden(P, b ? EXP_VERLOREN : EXP_BELEGT_ALS_FREI, 0, rest[b], 0, 0, b ? "(weitere verlorene Cluster)" : "(weitere als frei markierte)", 0, 0, 0);
    if (P->sammeln && !P->geaendert) {   /* Reparatur eines Sammelproblems: alle Faelle der Art beheben */
        for (uint32_t c = 2; c < v->cl_anzahl + 2; c++) {
            int b = bm_belegt(v, c), g = gesehen_ist(P, c);
            if (b != g && b == (P->sammeln == EXP_VERLOREN)) bm_setzen(v, c, g);
        }
    }
    int r = P->geaendert || (!sammeln && g_ex_schreibzaehler != P->zaehler0) ? -2 : P->anzahl;
    kette_vergessen(v);
    ex_frei(P->gesehen); ex_frei(P);
    return r;
}
int exfat_pruefen(struct exfat_vol* v, void (*pause)(void), void (*melde)(void*, const struct exfat_problem*), void* ctx) {
    return pruefen_intern(v, pause, melde, ctx, 0);
}

int exfat_problem_verlust(int typ) { return typ == EXP_QUERVERWEIS || typ == EXP_SATZ_KAPUTT; }

/* ───── Reparieren ───── */
/* Eintragssatz des Problems frisch lesen und pruefen, dass dort noch dieselbe Datei steht */
static int rep_satz(struct exfat_vol* v, const struct exfat_problem* p, struct ort* d, uint8_t* satz, int* n) {
    if (p->index == 0xFFFFFFFFu) return -1;
    d->erster = p->o_erster; d->ohne_fat = p->o_ohne_fat; d->laenge = p->o_laenge; d->wurzel = p->o_wurzel;
    if (satz_l(v, d, p->index, satz, n) || satz[32] != 0xC0) return -1;
    char name[48]; name_aus_satz(satz, *n, name, sizeof name);
    for (int k = 0; k < (int)sizeof name; k++) { if (name[k] != p->name[k]) return -1; if (!name[k]) break; }
    return 0;
}

int exfat_reparieren(struct exfat_vol* v, const struct exfat_problem* p) {
    if (v->nur_lesen) return -1;
    uint8_t satz[SATZ_MAX * 32]; int n = 0; struct ort d; int r = -1;
    kette_vergessen(v);
    switch (p->typ) {
    case EXP_VERLOREN:
    case EXP_BELEGT_ALS_FREI: {
        int soll = p->typ == EXP_BELEGT_ALS_FREI;
        if (p->cluster == 0) {   /* Sammelproblem: Baum neu durchlaufen und alle Faelle dieser Art beheben */
            r = pruefen_intern(v, 0, 0, 0, p->typ) < 0 ? -1 : 0;
            break;
        }
        r = 0;
        for (uint32_t k = 0; k < p->anzahl && r == 0; k++) {
            uint32_t c = p->cluster + k; if (!cl_ok(v, c)) { r = -1; break; }
            if (bm_belegt(v, c) != soll && bm_setzen(v, c, soll)) r = -1;
        }
        break;
    }
    case EXP_SATZ_PRUEFSUMME:
        if (rep_satz(v, p, &d, satz, &n) == 0) r = satz_s(v, &d, p->index, satz, n);   /* satz_s rechnet die Summe neu */
        break;
    case EXP_GUELTIG_ZU_GROSS:
        if (rep_satz(v, p, &d, satz, &n) == 0) { uint8_t* st = satz + 32; if (le64(st + 8) > le64(st + 24)) s64(st + 8, le64(st + 24)); r = satz_s(v, &d, p->index, satz, n); }
        break;
    case EXP_KETTE_ZU_KURZ:
    case EXP_UNGUELTIG:
    case EXP_QUERVERWEIS: {
        /* Datei hinter dem letzten gueltigen Cluster abschneiden; die Cluster dahinter (eigene) werden zu "verlorenen" */
        if (rep_satz(v, p, &d, satz, &n)) break;
        uint8_t* st = satz + 32; int ohne_fat = (st[1] & 2) != 0;
        uint64_t neu = (uint64_t)p->gueltige_cl * v->cl_bytes, dl = le64(st + 24);
        if (p->gueltige_cl == 0 && p->ist_ordner) break;   /* ein Ordner braucht mindestens einen Cluster */
        if (!ohne_fat && p->vorgaenger >= 2 && fat_s(v, p->vorgaenger, EOC)) break;
        if (neu < dl) s64(st + 24, neu);
        if (le64(st + 8) > le64(st + 24)) s64(st + 8, le64(st + 24));
        if (p->gueltige_cl == 0) { s32(st + 20, 0); s64(st + 24, 0); s64(st + 8, 0); st[1] = 1; }
        r = satz_s(v, &d, p->index, satz, n);
        break;
    }
    case EXP_KETTE_ZU_LANG:
        if (rep_satz(v, p, &d, satz, &n) == 0 && p->vorgaenger >= 2) r = fat_s(v, p->vorgaenger, EOC);
        break;
    case EXP_SATZ_KAPUTT:
    case EXP_EINTRAG_VERWAIST: {
        /* Eintrag (bei KAPUTT: Haupteintrag und die direkt folgenden Folgeeintraege) als unbenutzt markieren */
        if (p->index == 0xFFFFFFFFu) break;
        d.erster = p->o_erster; d.ohne_fat = p->o_ohne_fat; d.laenge = p->o_laenge; d.wurzel = p->o_wurzel;
        uint8_t e[32];
        if (ein_l(v, &d, p->index, e) != 1) break;
        if (p->typ == EXP_SATZ_KAPUTT ? e[0] != 0x85 : (e[0] & 0xC0) != 0xC0) break;   /* steht dort noch das Gemeldete? */
        int sc = p->typ == EXP_SATZ_KAPUTT ? e[1] : 0; if (sc > SATZ_MAX - 1) sc = SATZ_MAX - 1;
        e[0] &= 0x7F; if (ein_s(v, &d, p->index, e)) break;
        r = 0;
        for (int k = 1; k <= sc; k++) {
            if (ein_l(v, &d, p->index + (uint32_t)k, e) != 1 || (e[0] & 0xC0) != 0xC0) break;
            e[0] &= 0x7F; if (ein_s(v, &d, p->index + (uint32_t)k, e)) { r = -1; break; }
        }
        break;
    }
    case EXP_BOOT_PRUEFSUMME: {
        uint32_t n512 = boot_n512(v), summe; if (!n512 || boot_summe(v, 0, n512, &summe)) break;
        uint8_t s[SEK]; for (uint32_t i = 0; i < SEK; i += 4) s32(s + i, summe);
        r = 0; for (uint32_t k = 0; k < n512; k++) if (sek_s(v, 11 * n512 + k, s)) r = -1;
        break;
    }
    case EXP_BOOT_SICHERUNG: {
        uint32_t n512 = boot_n512(v), summe; if (!n512 || boot_summe(v, 0, n512, &summe)) break;
        if (boot_summe_steht(v, 0, n512, summe) != 1) break;   /* erst den Hauptbereich reparieren */
        uint8_t s[SEK]; r = 0;
        for (uint32_t k = 0; k < n512 * 12 && r == 0; k++) if (sek_l(v, k, s) || sek_s(v, 12 * n512 + k, s)) r = -1;
        break;
    }
    default: break;
    }
    if (exfat_sync(v)) r = -1;
    kette_vergessen(v);
    return r;
}

/* ───── Defragmentieren ───── */
struct ex_df {
    struct exfat_vol* v; struct exfat_defrag_status* st;
    int (*ist_offen)(struct exfat_vol*, uint32_t, uint32_t); void (*pause)(void);
    uint32_t hinweis; int abbruch; uint32_t eintraege;
    uint8_t* pruef;   /* Vergleichspuffer (64 Sektoren) */
    uint64_t* bewegt; uint32_t bewegt_n, bewegt_max;   /* schon verschobene Dateien (Ordner<<32 | Eintrag): jede nur einmal zaehlen */
};
static void df_bewegt(struct ex_df* D, uint32_t ordner, uint32_t idx) {
    uint64_t k = ((uint64_t)ordner << 32) | idx;
    for (uint32_t i = 0; i < D->bewegt_n; i++) if (D->bewegt[i] == k) return;
    if (D->bewegt && D->bewegt_n < D->bewegt_max) D->bewegt[D->bewegt_n++] = k;
    D->st->dateien_verschoben++;
}
static void df_pause(struct ex_df* D, int erzwingen) {
    if (D->abbruch || !D->pause) return;
    if (!erzwingen && (++D->eintraege & 63) != 0) return;
    exfat_sync(D->v);
    uint32_t erwartet = g_ex_schreibzaehler;
    D->pause();
    if (g_ex_schreibzaehler != erwartet) { D->abbruch = 1; D->st->abgebrochen_fremd = 1; }
}
/* erste Strecke von n freien Clustern ab "ab"; 0 = keine */
static uint32_t df_strecke(struct ex_df* D, uint32_t ab, uint32_t n) {
    struct exfat_vol* v = D->v; uint32_t lauf = 0, ende = v->cl_anzahl + 2;
    if (ab < 2) ab = 2;
    for (uint32_t c = ab; c < ende; c++) {
        if (bm_belegt(v, c)) { lauf = 0; continue; }
        if (++lauf == n) return c - n + 1;
    }
    return 0;
}
/* Datei (Satz an d/idx) mit ncl Clustern ab erster nach ziel verschieben. 0 = ok, -1 = Original unveraendert */
static int df_verschieben(struct ex_df* D, const struct ort* d, uint32_t idx, uint32_t erster, int ohne_fat, uint32_t ncl, uint32_t ziel) {
    struct exfat_vol* v = D->v;
    /* 1. Ziel reservieren (noch von nichts benutzt: ein Abbruch hinterlaesst hoechstens verlorene Cluster) */
    for (uint32_t k = 0; k < ncl; k++) if (bm_setzen(v, ziel + k, 1)) { for (uint32_t j = 0; j < k; j++) bm_setzen(v, ziel + j, 0); return -1; }
    /* 2. Kopieren, jeden Block zuruecklesen und vergleichen */
    kette_vergessen(v);
    for (uint32_t k = 0; k < ncl; k++) {
        uint32_t alt = cl_von(v, erster, ohne_fat, k);
        if (!alt) goto fehler;
        for (uint32_t s = 0; s < v->spc; s += 64) {
            uint32_t ns = v->spc - s < 64 ? v->spc - s : 64;
            if (ex_lesen(v->drive, v->lba + cl_sek(v, alt) + s, ns, v->zwischen)) goto fehler;
            if (ex_schreiben_z(v->drive, v->lba + cl_sek(v, ziel + k) + s, ns, v->zwischen)) goto fehler;
            if (ex_lesen(v->drive, v->lba + cl_sek(v, ziel + k) + s, ns, D->pruef)) goto fehler;
            const uint8_t* a = v->zwischen; const uint8_t* b = D->pruef;
            for (uint32_t i = 0; i < ns * SEK; i++) if (a[i] != b[i]) goto fehler;
        }
        D->st->cluster_verschoben++;
    }
    if (exfat_sync(v)) goto fehler;   /* Reservierung steht auf der Platte, bevor der Eintrag umgebogen wird */
    /* 3. Eintragssatz umbiegen: der Punkt, an dem die neue Lage gilt */
    {
        uint8_t satz[SATZ_MAX * 32]; int n;
        if (satz_l(v, d, idx, satz, &n) || satz[32] != 0xC0 || le32(satz + 32 + 20) != erster) goto fehler;
        satz[32 + 1] = (uint8_t)((satz[32 + 1] & ~2u) | 1 | 2);   /* AllocationPossible + NoFatChain */
        s32(satz + 32 + 20, ziel);
        if (satz_s(v, d, idx, satz, n)) goto fehler;
    }
    /* 4. Erst jetzt die alten Cluster freigeben (die alte FAT-Kette ist unveraendert und noch lesbar) */
    kette_vergessen(v);
    for (uint32_t k = 0, c = erster; k < ncl; k++) {
        if (!cl_ok(v, c)) break;
        bm_setzen(v, c, 0);
        c = ohne_fat ? c + 1 : fat_l(v, c);
    }
    exfat_sync(v);
    kette_vergessen(v);
    df_bewegt(D, d->erster, idx);
    return 0;
fehler:
    for (uint32_t j = 0; j < ncl; j++) bm_setzen(v, ziel + j, 0);
    exfat_sync(v);
    kette_vergessen(v);
    return -1;
}
static void df_ordner(struct ex_df* D, const struct ort* d, int tiefe) {
    struct exfat_vol* v = D->v; uint8_t e[32];
    for (uint32_t i = 0; ; ) {
        df_pause(D, 0); if (D->abbruch) return;
        if (ein_l(v, d, i, e) != 1 || e[0] == 0) return;
        if (e[0] != 0x85) { i++; continue; }
        static uint8_t satz[SATZ_MAX * 32]; int n;   /* static: Rekursion; vor dem Abstieg ist alles Noetige kopiert */
        if (satz_l(v, d, i, satz, &n) || satz[32] != 0xC0 || le16(satz + 2) != satz_pruefsumme(satz, n)) { i++; continue; }   /* Kaputtes: ScanDisk */
        const uint8_t* st = satz + 32;
        int ordner = (le16(satz + 4) & 0x10) != 0, ohne_fat = (st[1] & 2) != 0;
        uint32_t erster = le32(st + 20); uint64_t dl = le64(st + 24);
        uint64_t ncl64 = (dl + v->cl_bytes - 1) / v->cl_bytes; uint32_t ncl = ncl64 > v->cl_anzahl ? 0 : (uint32_t)ncl64;
        char name[48]; name_aus_satz(satz, n, name, sizeof name);
        if (ordner) {
            if (ncl && cl_ok(v, erster) && tiefe < 32) { struct ort u = { erster, ohne_fat, dl, 0 }; df_ordner(D, &u, tiefe + 1); }
        } else if (ncl && cl_ok(v, erster)) {
            D->st->dateien_geprueft++;
            /* zusammenhaengend? (bei NoFatChain immer) - Kette pruefen, bei Fehlern nichts anfassen (ScanDisk) */
            int fragmentiert = 0, kaputt = 0;
            if (!ohne_fat) {
                uint32_t c = erster;
                for (uint32_t k = 1; k < ncl; k++) {
                    uint32_t nx = fat_l(v, c);
                    if (!cl_ok(v, nx)) { kaputt = 1; break; }
                    if (nx != c + 1) fragmentiert = 1;
                    c = nx;
                    if ((k & 0xFFF) == 0) { df_pause(D, 1); if (D->abbruch) return; }
                }
            } else if ((uint64_t)erster + ncl > (uint64_t)v->cl_anzahl + 2) kaputt = 1;
            int fest = tiefe == 0 && name_ist(name, "TRESOR.W95");   /* Tresor-Container: Lage wird gemerkt (wie FAT32) */
            int offen = D->ist_offen && D->ist_offen(v, d->erster, i);
            uint32_t neu = erster;
            if (kaputt) D->st->fehlgeschlagen++;
            else if (fest || offen) { D->st->uebersprungen++; }
            else {
                uint32_t ziel = df_strecke(D, D->hinweis, ncl);
                if (!ziel && fragmentiert) ziel = df_strecke(D, 2, ncl);
                if (ziel && ziel != erster && (ziel < erster || fragmentiert)) {
                    if (df_verschieben(D, d, i, erster, ohne_fat, ncl, ziel) == 0) { neu = ziel; df_pause(D, 1); }
                    else D->st->fehlgeschlagen++;
                }
            }
            if (!kaputt && (!fragmentiert || neu != erster) && neu + ncl > D->hinweis) D->hinweis = neu + ncl;
            if (D->abbruch) return;
        }
        i += (uint32_t)n;
    }
}
int exfat_defrag(struct exfat_vol* v, struct exfat_defrag_status* st, int (*ist_offen)(struct exfat_vol*, uint32_t, uint32_t), void (*pause)(void)) {
    mset(st, 0, sizeof *st);
    if (v->nur_lesen) return -1;
    struct ex_df D; mset(&D, 0, sizeof D);
    D.v = v; D.st = st; D.ist_offen = ist_offen; D.pause = pause; D.hinweis = 2;
    D.pruef = ex_alloc(SEK * 64); if (!D.pruef) return -1;
    D.bewegt_max = 4096; D.bewegt = ex_alloc((uint64_t)D.bewegt_max * 8);   /* fehlt der Speicher: Zaehlung ggf. doppelt */
    exfat_sync(v); kette_vergessen(v);
    struct ort w = { v->wurzel_cl, 0, 0, 1 };
    /* Durchgang 1 macht fragmentierte Dateien zusammenhaengend (oft hinter allen Daten, wo Platz am Stueck ist) und
     * hinterlaesst vorn Luecken; Durchgang 2 packt nach vorn. Weitere Durchgaenge bringen kaum noch etwas. */
    for (int durchgang = 0; durchgang < 2 && !D.abbruch; durchgang++) {
        uint32_t vorher = st->cluster_verschoben;
        uint32_t geprueft = st->dateien_geprueft;
        D.hinweis = 2;
        df_ordner(&D, &w, 0);
        if (durchgang == 1) st->dateien_geprueft = geprueft;   /* jede Datei nur einmal zaehlen */
        if (st->cluster_verschoben == vorher) break;
    }
    exfat_sync(v); kette_vergessen(v);
    ex_frei(D.pruef); if (D.bewegt) ex_frei(D.bewegt);
    return 0;
}
