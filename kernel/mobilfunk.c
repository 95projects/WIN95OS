/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * Mobilfunk-Dienst, siehe mobilfunk.h. Eigene Umsetzung nach 3GPP TS 27.007 / 27.005.
 * STAND: nur gegen den Simulator getestet; NICHT an echter Hardware geprueft (MOBILFUNK_STATUS.md).
 * Datenschutz: SMS-Inhalte, Rufnummern, IMEI/IMSI/ICCID/eigene Nummer kommen in kein Protokoll (auch nicht auf die serielle
 * Konsole). Die PIN wird nur gespeichert, wenn der Benutzer es waehlt, und dann unverschluesselt in C:\WIN95OS\MOBIL.CFG.
 */
#include "mobilfunk.h"
#include "modem.h"
#include "vfs.h"
#include "timer.h"
#include "string.h"

#define NP 16
#define INBOX_N 12
#define PDU_MAX 400
#define CFG_PFAD "C:\\WIN95OS\\SYSTEM\\MOBIL.CFG"

enum { P_NICHTS = 0, P_CLCC, P_CMGL, P_CPINR, P_PIN, P_ANRUF, P_CMGD, P_DET_IMEI, P_DET_IMSI, P_DET_ICCID, P_DET_NUM, P_GENERISCH };
struct pend { int id, art, arg; };
static struct pend pe[NP];

static struct { int benutzt, handed, marke, index, laenge; char hex[PDU_MAX + 2]; } inbox[INBOX_N];
static int sms_zaehler;

static int anruf, anruf_ein, anruf_zaehler, anruf_grund;
static uint64_t anruf_beginn, anruf_verbunden_ab, clcc_zeit;
static char anruf_nr[40];

static int pin_antwort, pin_versuche = -1, pin_gespeichert;
static char cfg_pin[12], pin_tmp[12]; static int pin_tmp_speichern;
static char cfg_apn[48]; static int cfg_wecken; static int cfg_daten, cfg_geladen, auto_pin_versucht, daten_angewendet, apn_angewendet;
static int sim_vor = -1, modem_vor;
static uint64_t cmgl_zeit, cpinr_zeit;
static int sms_ids[4];

static char det_imei[24], det_imsi[24], det_iccid[28], det_nummer[40];

static void kopie(char* d, const char* s, int max) { int n = 0; while (s[n] && n < max - 1) { d[n] = s[n]; n++; } d[n] = 0; }
static int pend_neu(int id, int art, int arg) {
    if (id <= 0) return 0;
    for (int i = 0; i < NP; i++) if (!pe[i].id) { pe[i].id = id; pe[i].art = art; pe[i].arg = arg; return 1; }
    return 0;
}
static int pend_da(int art) { for (int i = 0; i < NP; i++) if (pe[i].id && pe[i].art == art) return 1; return 0; }
static void anfrage(const char* cmd, int art, int arg) { pend_neu(modem_anfrage(cmd, 0), art, arg); }

/* ── Konfiguration ── */
static void cfg_laden(void) {
    cfg_geladen = 1;
    int fd = vfs_open(CFG_PFAD);
    if (fd < 0) return;
    char buf[256]; int n = vfs_read(fd, buf, sizeof buf - 1); vfs_close(fd);
    if (n <= 0) return;
    buf[n] = 0;
    for (char* z = buf; *z; ) {
        char* e = z; while (*e && *e != '\n' && *e != '\r') e++;
        char sv = *e; *e = 0;
        if (mat_beginnt(z, "APN=")) kopie(cfg_apn, z + 4, sizeof cfg_apn);
        else if (mat_beginnt(z, "DATEN=")) cfg_daten = z[6] == '1';
        else if (mat_beginnt(z, "WECKEN=")) cfg_wecken = (z[7] >= '0' && z[7] <= '3') ? z[7] - '0' : 0;
        else if (mat_beginnt(z, "PIN=")) { kopie(cfg_pin, z + 4, sizeof cfg_pin); pin_gespeichert = cfg_pin[0] != 0; }
        *e = sv; while (*e == '\n' || *e == '\r') e++;
        z = e;
    }
}
static void cfg_speichern(void) {
    char buf[200]; int n = 0;
    const char wk[2] = { (char)('0' + cfg_wecken), 0 };
    const char* t[4] = { "APN=", "DATEN=", "PIN=", "WECKEN=" };
    const char* v[4] = { cfg_apn, cfg_daten ? "1" : "0", cfg_pin, wk };
    for (int i = 0; i < 4; i++) {
        if (i != 1 && !v[i][0]) continue;
        if (i == 3 && !cfg_wecken) continue;
        for (const char* c = t[i]; *c; c++) buf[n++] = *c;
        for (const char* c = v[i]; *c; c++) buf[n++] = *c;
        buf[n++] = '\n';
    }
    vfs_mkdir("C:\\WIN95OS"); vfs_mkdir("C:\\WIN95OS\\SYSTEM");
    if (vfs_exists(CFG_PFAD)) vfs_delete(CFG_PFAD);
    if (vfs_create(CFG_PFAD) != 0) return;
    int fd = vfs_open(CFG_PFAD);
    if (fd < 0) return;
    vfs_write(fd, buf, (size_t)n); vfs_close(fd);
    memset(buf, 0, sizeof buf);
}

/* Aufwachen aus dem Standby (aufwachen.c): Bit 0 = bei Anruf, Bit 1 = auch bei SMS */
int mobilfunk_wecken_lesen(void) { if (!cfg_geladen) cfg_laden(); return cfg_wecken; }
void mobilfunk_wecken_setzen(int w) { if (!cfg_geladen) cfg_laden(); cfg_wecken = (w & 1) ? (w & 3) : 0; cfg_speichern(); }

/* ── Anrufzustand ── */
static void anruf_ende(int grund) {
    if (anruf == ANRUF_KEINER) return;
    anruf = ANRUF_KEINER; anruf_grund = grund; anruf_verbunden_ab = 0;
}
static void anruf_neu(int eingehend) {
    anruf_ein = eingehend; anruf_zaehler++; anruf_grund = GRUND_KEIN; anruf_nr[0] = 0;
    anruf_beginn = timer_get_ticks(); anruf_verbunden_ab = 0; clcc_zeit = anruf_beginn;
}
static void anruf_zustand(int z) {
    if (z == ANRUF_VERBUNDEN && anruf != ANRUF_VERBUNDEN) anruf_verbunden_ab = timer_get_ticks();
    anruf = z;
}

/* ── SMS-Eingang ── */
static void inbox_aus_antwort(const char* antw) {
    for (int i = 0; i < INBOX_N; i++) inbox[i].marke = 0;
    const char* p = antw;
    while (*p) {
        char z[MAT_ZEILE]; int n = 0;
        while (*p && *p != '\n' && n < MAT_ZEILE - 1) z[n++] = *p++;
        z[n] = 0; if (*p == '\n') p++;
        int idx, st, len;
        if (!mat_cmgl(z, &idx, &st, &len)) continue;
        char hex[PDU_MAX + 2]; n = 0;
        while (*p && *p != '\n' && n < PDU_MAX) hex[n++] = *p++;
        hex[n] = 0; if (*p == '\n') p++;
        if (st != 0 && st != 1) continue;                          /* nur Empfangenes, nicht Gesendetes/Ungesendetes */
        if (!mat_ist_hex(hex) || (n & 1)) continue;
        int fund = -1, frei = -1;
        for (int i = 0; i < INBOX_N; i++) { if (inbox[i].benutzt && inbox[i].index == idx) fund = i; if (!inbox[i].benutzt && frei < 0) frei = i; }
        if (fund >= 0) { inbox[fund].marke = 1; continue; }
        if (frei < 0) continue;
        inbox[frei].benutzt = 1; inbox[frei].handed = 0; inbox[frei].marke = 1; inbox[frei].index = idx; inbox[frei].laenge = n;
        memcpy(inbox[frei].hex, hex, (uint32_t)n + 1);
        sms_zaehler++;
    }
    for (int i = 0; i < INBOX_N; i++) if (inbox[i].benutzt && !inbox[i].marke) { memset(&inbox[i], 0, sizeof inbox[i]); }
}

static char antw_puf[3072];

static void auswerten_pend(struct pend* p, int klasse, int code, const char* antw) {
    switch (p->art) {
    case P_PIN:
        if (klasse == MAT_OK) {
            pin_antwort = PINANT_ANGENOMMEN;
            if (p->arg && pin_tmp[0]) { kopie(cfg_pin, pin_tmp, sizeof cfg_pin); pin_gespeichert = 1; cfg_speichern(); }
        } else pin_antwort = (klasse == MAT_CME && code == 16) ? PINANT_FALSCH : PINANT_FEHLER;
        memset(pin_tmp, 0, sizeof pin_tmp);
        break;
    case P_CPINR:
        if (klasse == MAT_OK) {
            const char* q = antw;
            while (*q) {
                char z[MAT_ZEILE]; int n = 0; while (*q && *q != '\n' && n < MAT_ZEILE - 1) z[n++] = *q++;
                z[n] = 0; if (*q == '\n') q++;
                int r; if (mat_cpinr(z, &r)) pin_versuche = r;
            }
        }
        break;
    case P_CMGL: if (klasse == MAT_OK) inbox_aus_antwort(antw); break;
    case P_CMGD:
        if (klasse == MAT_OK) for (int i = 0; i < INBOX_N; i++) if (inbox[i].benutzt && inbox[i].index == p->arg) memset(&inbox[i], 0, sizeof inbox[i]);
        break;
    case P_CLCC:
        if (klasse == MAT_OK) {
            int gefunden = 0; const char* q = antw;
            while (*q) {
                char z[MAT_ZEILE]; int n = 0; while (*q && *q != '\n' && n < MAT_ZEILE - 1) z[n++] = *q++;
                z[n] = 0; if (*q == '\n') q++;
                int dir, st; char nr[40];
                if (!mat_clcc(z, &dir, &st, nr, sizeof nr)) continue;
                gefunden = 1;
                if (nr[0]) kopie(anruf_nr, nr, sizeof anruf_nr);
                anruf_ein = dir == 1;
                if (st == 0) anruf_zustand(ANRUF_VERBUNDEN);
                else if (st == 2) anruf_zustand(ANRUF_WAEHLT);
                else if (st == 3) anruf_zustand(ANRUF_KLINGELT_GEGEN);
                else if (st == 4 || st == 5) anruf_zustand(ANRUF_EINGEHEND);
            }
            if (!gefunden && anruf != ANRUF_KEINER && timer_get_ticks() > anruf_beginn + 300) anruf_ende(GRUND_ENDE);
        }
        break;
    case P_ANRUF:
        if (p->arg == 0) {                      /* waehlen */
            if (klasse == MAT_OK) { if (anruf == ANRUF_WAEHLT) clcc_zeit = 0; }
            else if (klasse == MAT_BUSY) anruf_ende(GRUND_BELEGT);
            else if (klasse == MAT_NO_ANSWER) anruf_ende(GRUND_KEINE_ANTWORT);
            else if (klasse == MAT_NO_CARRIER) anruf_ende(GRUND_ENDE);
            else anruf_ende(GRUND_FEHLER);
        } else if (p->arg == 1) {               /* annehmen */
            if (klasse == MAT_OK) anruf_zustand(ANRUF_VERBUNDEN);
        } else anruf_ende(GRUND_ENDE);          /* auflegen */
        break;
    case P_DET_IMEI: if (klasse == MAT_OK) { const char* q = antw; int n = 0; while (*q && *q != '\n' && n < (int)sizeof det_imei - 1) det_imei[n++] = *q++; det_imei[n] = 0; } break;
    case P_DET_IMSI: if (klasse == MAT_OK) { const char* q = antw; int n = 0; while (*q && *q != '\n' && n < (int)sizeof det_imsi - 1) det_imsi[n++] = *q++; det_imsi[n] = 0; } break;
    case P_DET_ICCID: if (klasse == MAT_OK) { char z[MAT_ZEILE]; int n = 0; const char* q = antw; while (*q && *q != '\n' && n < MAT_ZEILE - 1) z[n++] = *q++; z[n] = 0; mat_crsm_iccid(z, det_iccid, sizeof det_iccid); } break;
    case P_DET_NUM: if (klasse == MAT_OK) { char z[MAT_ZEILE]; int n = 0; const char* q = antw; while (*q && *q != '\n' && n < MAT_ZEILE - 1) z[n++] = *q++; z[n] = 0; mat_cnum(z, det_nummer, sizeof det_nummer); } break;
    }
}

static void pend_tick(void) {
    for (int i = 0; i < NP; i++) {
        if (!pe[i].id) continue;
        int kl = 0, code = 0;
        if (modem_ergebnis(pe[i].id, &kl, &code, antw_puf, sizeof antw_puf)) {
            struct pend p = pe[i]; pe[i].id = 0;
            auswerten_pend(&p, kl, code, antw_puf);
        }
    }
}

static void zustand_zuruecksetzen(void) {
    memset(pe, 0, sizeof pe); memset(inbox, 0, sizeof inbox); memset(sms_ids, 0, sizeof sms_ids);
    anruf = 0; pin_antwort = 0; pin_versuche = -1; auto_pin_versucht = 0; daten_angewendet = 0; apn_angewendet = 0; sim_vor = -1;
    memset(pin_tmp, 0, sizeof pin_tmp);
}

void mobilfunk_tick(void) {
    uint64_t jetzt = timer_get_ticks();
    if (!cfg_geladen) cfg_laden();
    const struct modem_zustand* m = modem_zustand_lesen();
    if (!m->vorhanden) {
        if (modem_vor) { zustand_zuruecksetzen(); modem_vor = 0; }
        return;
    }
    modem_vor = 1;
    pend_tick();

    /* unaufgeforderte Meldungen */
    int art; char text[48];
    while (modem_ereignis_holen(&art, text, sizeof text)) {
        if (art == MEV_RING) { if (anruf == ANRUF_KEINER) { anruf_neu(1); anruf = ANRUF_EINGEHEND; } }
        else if (art == MEV_CLIP) { if (anruf == ANRUF_KEINER) { anruf_neu(1); anruf = ANRUF_EINGEHEND; } kopie(anruf_nr, text, sizeof anruf_nr); }
        else if (art == MEV_CMTI) { if (!pend_da(P_CMGL)) anfrage("AT+CMGL=4", P_CMGL, 0); cmgl_zeit = jetzt; }
        else if (art == MEV_ENDE) anruf_ende(GRUND_ENDE);
        else if (art == MEV_BELEGT) anruf_ende(GRUND_BELEGT);
        else if (art == MEV_KEINE_ANTWORT) anruf_ende(GRUND_KEINE_ANTWORT);
    }

    /* SIM-Wechsel */
    if (m->sim != sim_vor) {
        if (m->sim == SIM_BEREIT) {
            if (cfg_apn[0] && !apn_angewendet) {
                char c[96]; int n = 0; const char* a = "AT+CGDCONT=1,\"IP\",\"";
                for (; *a; a++) c[n++] = *a;
                for (const char* b = cfg_apn; *b; b++) c[n++] = *b;
                c[n++] = '"'; c[n] = 0;
                anfrage(c, P_GENERISCH, 0); apn_angewendet = 1;
            }
            anfrage("AT+CMGL=4", P_CMGL, 0); cmgl_zeit = jetzt;
        }
        if (m->sim != SIM_PIN) pin_versuche = -1;
        sim_vor = m->sim;
    }
    /* PIN: verbleibende Versuche abfragen (nur anzeigen), gespeicherte PIN einmal verwenden */
    if (m->sim == SIM_PIN) {
        if (!pend_da(P_CPINR) && !pend_da(P_PIN) && jetzt > cpinr_zeit + 500) { anfrage("AT+CPINR=\"SIM PIN\"", P_CPINR, 0); cpinr_zeit = jetzt; }
        if (cfg_pin[0] && !auto_pin_versucht && !pend_da(P_PIN)) {
            char c[40]; int n = 0; const char* a = "AT+CPIN=\"";
            for (; *a; a++) c[n++] = *a;
            for (const char* b = cfg_pin; *b; b++) c[n++] = *b;
            c[n++] = '"'; c[n] = 0;
            pend_neu(modem_anfrage(c, 0), P_PIN, 0); memset(c, 0, sizeof c);
            auto_pin_versucht = 1;
        }
    }
    /* Datenverbindung nach Wunsch */
    if (m->sim == SIM_BEREIT && modem_registriert() && cfg_daten && !daten_angewendet) {
        anfrage("AT+CGACT=1,1", P_GENERISCH, 0); daten_angewendet = 1;
    }
    /* SMS gelegentlich nachsehen (falls eine Meldung verloren ging) */
    if (m->sim == SIM_BEREIT && jetzt > cmgl_zeit + 6000 && !pend_da(P_CMGL)) { anfrage("AT+CMGL=4", P_CMGL, 0); cmgl_zeit = jetzt; }
    /* Anruf verfolgen */
    if (anruf != ANRUF_KEINER && !pend_da(P_CLCC) && jetzt > clcc_zeit + 200) { anfrage("AT+CLCC", P_CLCC, 0); clcc_zeit = jetzt; }
}

/* ── Aufrufe fuer Programme ── */
int mobilfunk_status(struct mobil_status* s) {
    const struct modem_zustand* m = modem_zustand_lesen();
    memset(s, 0, sizeof *s);
    s->groesse = (int32_t)sizeof *s;
    s->vorhanden = m->vorhanden; s->sim = m->sim; s->rssi = m->rssi; s->balken = m->balken;
    s->reg = m->reg; s->ereg = m->ereg; s->funk = m->funk; s->im_netz = modem_registriert();
    s->anruf = anruf; s->anruf_eingehend = anruf_ein; s->anruf_grund = anruf_grund; s->anruf_zaehler = anruf_zaehler;
    s->anruf_dauer_s = (anruf == ANRUF_VERBUNDEN && anruf_verbunden_ab) ? (int32_t)((timer_get_ticks() - anruf_verbunden_ab) / 100) : 0;
    s->sms_zaehler = sms_zaehler;
    int w = 0; for (int i = 0; i < INBOX_N; i++) if (inbox[i].benutzt && !inbox[i].handed) w++;
    s->sms_wartend = w;
    s->sms_senden_frei = m->vorhanden && m->sim == SIM_BEREIT && modem_registriert();
    s->daten_ein = cfg_daten; s->pin_antwort = pin_antwort; s->pin_versuche = pin_versuche; s->pin_gespeichert = pin_gespeichert;
    kopie(s->netz, m->netz, sizeof s->netz); kopie(s->modell, m->modell, sizeof s->modell);
    kopie(s->anruf_nr, anruf_nr, sizeof s->anruf_nr); kopie(s->apn, cfg_apn, sizeof s->apn);
    return 0;
}

int mobilfunk_pin_senden(const char* pin, int speichern) {
    const struct modem_zustand* m = modem_zustand_lesen();
    if (!m->vorhanden || m->sim != SIM_PIN || !pin || pend_da(P_PIN)) return -1;
    int n = 0; while (pin[n]) { if (pin[n] < '0' || pin[n] > '9') return -1; n++; }
    if (n < 4 || n > 8) return -1;
    char c[32]; int k = 0; const char* a = "AT+CPIN=\"";
    for (; *a; a++) c[k++] = *a;
    for (int i = 0; i < n; i++) c[k++] = pin[i];
    c[k++] = '"'; c[k] = 0;
    int id = modem_anfrage(c, 0);
    memset(c, 0, sizeof c);
    if (!pend_neu(id, P_PIN, speichern ? 1 : 0)) return -1;
    pin_antwort = PINANT_KEINE;
    pin_tmp_speichern = speichern;
    if (speichern) kopie(pin_tmp, pin, sizeof pin_tmp); else memset(pin_tmp, 0, sizeof pin_tmp);
    return 0;
}
int mobilfunk_pin_vergessen(void) { memset(cfg_pin, 0, sizeof cfg_pin); pin_gespeichert = 0; cfg_speichern(); return 0; }

int mobilfunk_sms_senden(const char* pdu_hex, int tpdu_laenge) {
    const struct modem_zustand* m = modem_zustand_lesen();
    if (!m->vorhanden || !pdu_hex || tpdu_laenge < 7 || tpdu_laenge > 176) return -1;
    int n = (int)strlen(pdu_hex);
    if (n > PDU_MAX || (n & 1) || !mat_ist_hex(pdu_hex)) return -1;
    char c[24]; int k = 0; const char* a = "AT+CMGS=";
    for (; *a; a++) c[k++] = *a;
    char r[8]; int rn = 0, v = tpdu_laenge; while (v) { r[rn++] = (char)('0' + v % 10); v /= 10; }
    while (rn) c[k++] = r[--rn];
    c[k] = 0;
    for (int i = 0; i < 4; i++) if (!sms_ids[i]) {
        int id = modem_anfrage(c, pdu_hex);
        if (id <= 0) return -1;
        sms_ids[i] = id; return id;
    }
    return -1;
}
int mobilfunk_sms_ergebnis(int kennung, int* code) {
    for (int i = 0; i < 4; i++) if (sms_ids[i] && sms_ids[i] == kennung) {
        int kl = 0, cd = 0;
        if (!modem_ergebnis(kennung, &kl, &cd, 0, 0)) return 0;
        sms_ids[i] = 0;
        if (code) *code = cd;
        return kl == MAT_OK ? 1 : 2;
    }
    if (code) *code = 0;
    return 2;
}
int mobilfunk_sms_holen(char* pdu_hex, int max, int* index) {
    for (int i = 0; i < INBOX_N; i++) if (inbox[i].benutzt && !inbox[i].handed) {
        if (inbox[i].laenge + 1 > max) return 0;
        memcpy(pdu_hex, inbox[i].hex, (uint32_t)inbox[i].laenge + 1);
        if (index) *index = inbox[i].index;
        inbox[i].handed = 1;
        return inbox[i].laenge;
    }
    return 0;
}
int mobilfunk_sms_loeschen(int index) {
    if (index < 0 || index > 9999 || !modem_vorhanden()) return -1;
    char c[24]; int k = 0; const char* a = "AT+CMGD=";
    for (; *a; a++) c[k++] = *a;
    char r[8]; int rn = 0, v = index; if (!v) r[rn++] = '0'; while (v) { r[rn++] = (char)('0' + v % 10); v /= 10; }
    while (rn) c[k++] = r[--rn];
    c[k] = 0;
    return pend_neu(modem_anfrage(c, 0), P_CMGD, index) ? 0 : -1;
}

int mobilfunk_anruf(int aktion, const char* nummer) {
    const struct modem_zustand* m = modem_zustand_lesen();
    if (!m->vorhanden) return -1;
    if (aktion == 0) {
        if (anruf != ANRUF_KEINER || !nummer || !mat_nummer_ok(nummer)) return -1;
        char c[40]; int k = 0; c[k++] = 'A'; c[k++] = 'T'; c[k++] = 'D';
        for (const char* p = nummer; *p; p++) c[k++] = *p;
        c[k++] = ';'; c[k] = 0;                                 /* Semikolon: Sprachanruf */
        anruf_neu(0); anruf = ANRUF_WAEHLT; kopie(anruf_nr, nummer, sizeof anruf_nr);
        if (!pend_neu(modem_anfrage(c, 0), P_ANRUF, 0)) { anruf_ende(GRUND_FEHLER); return -1; }
        return 0;
    }
    if (aktion == 1) {
        if (anruf != ANRUF_EINGEHEND) return -1;
        return pend_neu(modem_anfrage("ATA", 0), P_ANRUF, 1) ? 0 : -1;
    }
    if (aktion == 2) {
        if (anruf == ANRUF_KEINER) return -1;
        return pend_neu(modem_anfrage("AT+CHUP", 0), P_ANRUF, 2) ? 0 : -1;
    }
    return -1;
}

int mobilfunk_apn_setzen(const char* apn) {
    int n = 0;
    if (!apn) return -1;
    for (; apn[n]; n++) {
        char c = apn[n];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_')) return -1;
    }
    if (n > 47) return -1;
    kopie(cfg_apn, apn, sizeof cfg_apn); apn_angewendet = 0;
    cfg_speichern();
    const struct modem_zustand* m = modem_zustand_lesen();
    if (m->vorhanden && m->sim == SIM_BEREIT && cfg_apn[0]) {
        char c[96]; int k = 0; const char* a = "AT+CGDCONT=1,\"IP\",\"";
        for (; *a; a++) c[k++] = *a;
        for (const char* b = cfg_apn; *b; b++) c[k++] = *b;
        c[k++] = '"'; c[k] = 0;
        anfrage(c, P_GENERISCH, 0); apn_angewendet = 1;
    }
    return 0;
}
int mobilfunk_daten(int ein) {
    cfg_daten = ein ? 1 : 0; cfg_speichern();
    const struct modem_zustand* m = modem_zustand_lesen();
    if (m->vorhanden && m->sim == SIM_BEREIT) { anfrage(ein ? "AT+CGACT=1,1" : "AT+CGACT=0,1", P_GENERISCH, 0); daten_angewendet = ein; }
    return 0;
}

void mobilfunk_details_anfordern(void) {
    if (!modem_vorhanden()) return;
    if (!pend_da(P_DET_IMEI)) anfrage("AT+CGSN", P_DET_IMEI, 0);
    if (modem_zustand_lesen()->sim == SIM_BEREIT) {
        if (!pend_da(P_DET_IMSI)) anfrage("AT+CIMI", P_DET_IMSI, 0);
        if (!pend_da(P_DET_ICCID)) anfrage("AT+CRSM=176,12258,0,0,10", P_DET_ICCID, 0);
        if (!pend_da(P_DET_NUM)) anfrage("AT+CNUM", P_DET_NUM, 0);
    }
}
void mobilfunk_details_lesen(char* imei, char* imsi, char* iccid, char* nummer, int max) {
    kopie(imei, det_imei, max); kopie(imsi, det_imsi, max); kopie(iccid, det_iccid, max); kopie(nummer, det_nummer, max);
}
void mobilfunk_details_vergessen(void) { memset(det_imei, 0, sizeof det_imei); memset(det_imsi, 0, sizeof det_imsi); memset(det_iccid, 0, sizeof det_iccid); memset(det_nummer, 0, sizeof det_nummer); }

const char* mobilfunk_fehlertext(int klasse, int code) {
    if (code == -2) return "Zeitueberschreitung: das Modul hat nicht geantwortet";
    if (klasse == MAT_CME) { const char* t = mat_cme_text(code); return t ? t : ""; }
    if (klasse == MAT_CMS) { const char* t = mat_cms_text(code); return t ? t : ""; }
    return "";
}
