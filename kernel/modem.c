/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * Mobilfunkmodem, siehe modem.h. Eigene Umsetzung nach 3GPP TS 27.007 / 27.005 (nur Standard-AT-Befehle).
 * STAND: nur gegen den Simulator tools/modem_sim.py getestet (QEMU, USB-Seriell); NICHT an echter Hardware geprueft.
 * Hinweis zum Suchen: Jede serielle USB-Schnittstelle, die nicht schon geoeffnet ist, bekommt einmal "AT" + CR gesendet
 * (mit gesetzter DTR-Leitung). Geraete, die darauf nicht mit "OK" antworten, werden nicht weiter benutzt.
 */
#include "modem.h"
#include "usb_seriell.h"
#include "treiber.h"
#include "timer.h"
#include "string.h"
#include "serial.h"

#define MQ 8
#define MEV_N 16
#define PROBE_TICKS 150      /* 1,5 s je Versuch (PIT 100 Hz) */
#define PROBE_VERSUCHE 3
#define ABFRAGE_TICKS 500    /* Signal/Netz alle 5 s */

struct anfrage {
    int benutzt, fertig, intern, gesendet, prompt_da;
    uint32_t seq, kennung;
    char cmd[160], daten[520];
    int klasse, code;
    char antw[3072]; int antw_n;
};
static struct anfrage q[MQ];
static int akt = -1;
static uint32_t seq_zaehler, kennung_zaehler;
static uint64_t sende_zeit; static int zeitgrenze_ticks;

static struct modem_zustand zst;
static int platz = -1;                 /* usb_seriell-Platz mit der AT-Schnittstelle */
static int geprueft[USB_SER_MAX];      /* 1 = schon ausprobiert (Adresse im Merker unten) */
static int geprueft_adr[USB_SER_MAX];
static int probe_platz = -1, probe_versuch; static uint64_t probe_start;
static struct mat_leser leser;
static int init_stufe;                 /* 0 = noch nichts, danach Einrichtungsbefehle */
static int sim_vor;                    /* letzter SIM-Zustand fuer den Wechsel nach READY */
static uint64_t abfrage_zeit;
static int gesehen_ok;

static struct { int art; char text[48]; } ev[MEV_N]; static int ev_k, ev_f;
static void ereignis(int art, const char* t) {
    if (ev_k - ev_f >= MEV_N) ev_f++;
    int i = ev_k++ % MEV_N; ev[i].art = art; ev[i].text[0] = 0;
    if (t) { int n = 0; while (t[n] && n < 47) { ev[i].text[n] = t[n]; n++; } ev[i].text[n] = 0; }
}
int modem_ereignis_holen(int* art, char* text, int max) {
    if (ev_f == ev_k) return 0;
    int i = ev_f++ % MEV_N;
    if (art) *art = ev[i].art;
    if (text && max > 0) { int n = 0; while (ev[i].text[n] && n < max - 1) { text[n] = ev[i].text[n]; n++; } text[n] = 0; }
    return 1;
}

int modem_vorhanden(void) { return zst.vorhanden; }
int modem_platz(void) { return platz; }
const struct modem_zustand* modem_zustand_lesen(void) { return &zst; }
int modem_registriert(void) { return zst.reg == 1 || zst.reg == 5 || zst.ereg == 1 || zst.ereg == 5; }

static void kopie(char* d, const char* s, int max) { int n = 0; while (s[n] && n < max - 1) { d[n] = s[n]; n++; } d[n] = 0; }

static void zustand_leeren(void) {
    memset(&zst, 0, sizeof zst);
    zst.rssi = 99; zst.reg = -1; zst.ereg = -1; zst.funk = -1;
    for (int i = 0; i < MQ; i++) q[i].benutzt = 0;
    akt = -1; init_stufe = 0; sim_vor = 0; mat_leser_leeren(&leser); gesehen_ok = 0;
}

static int anfrage_anlegen(const char* befehl, const char* daten, int intern) {
    for (int i = 0; i < MQ; i++) if (!q[i].benutzt) {
        struct anfrage* a = &q[i];
        memset(a, 0, sizeof *a);
        a->benutzt = 1; a->intern = intern; a->seq = ++seq_zaehler;
        a->kennung = ++kennung_zaehler; if (!a->kennung) a->kennung = ++kennung_zaehler;
        kopie(a->cmd, befehl, sizeof a->cmd);
        if (daten) kopie(a->daten, daten, sizeof a->daten);
        a->prompt_da = daten ? 1 : 0;
        return (int)a->kennung;
    }
    return 0;
}
int modem_anfrage(const char* befehl, const char* daten) {
    if (!zst.vorhanden || !befehl || !befehl[0]) return 0;
    return anfrage_anlegen(befehl, daten, 0);
}
static int pcm_besetzt;
int modem_pcm_besetzt(void) { return pcm_besetzt; }
void modem_vergessen(int kennung) {
    for (int i = 0; i < MQ; i++) {
        struct anfrage* a = &q[i];
        if (!a->benutzt || a->intern || (int)a->kennung != kennung) continue;
        if (a->fertig) a->benutzt = 0; else a->intern = 2;       /* 2 = fremde Anfrage ohne Abholer (nicht auswerten) */
    }
}
int modem_ergebnis(int kennung, int* klasse, int* code, char* antw, int max) {
    for (int i = 0; i < MQ; i++) {
        struct anfrage* a = &q[i];
        if (!a->benutzt || a->intern || (int)a->kennung != kennung) continue;
        if (!a->fertig) return 0;
        if (klasse) *klasse = a->klasse;
        if (code) *code = a->code;
        if (antw && max > 0) kopie(antw, a->antw, max);
        memset(a->cmd, 0, sizeof a->cmd); memset(a->daten, 0, sizeof a->daten);   /* z. B. eine PIN soll nicht im Speicher liegen bleiben */
        a->benutzt = 0;
        return 1;
    }
    if (klasse) *klasse = MAT_ERROR;
    if (code) *code = -3;                        /* Kennung unbekannt (z. B. Modem abgezogen) */
    if (antw && max > 0) antw[0] = 0;
    return 1;
}

/* Antworten der eigenen Abfragen in den Zustand uebernehmen */
static void auswerten(struct anfrage* a) {
    const char* c = a->cmd;
    char zeile[MAT_ZEILE];
    int pos = 0;
    if (mat_gleich(c, "AT+CPIN?")) {
        if (a->klasse == MAT_CME && a->code == CME_SIM_FEHLT) zst.sim = SIM_FEHLT;
        else if (a->klasse == MAT_OK) {
            while (pos < a->antw_n) {
                int n = 0; while (pos < a->antw_n && a->antw[pos] != '\n' && n < MAT_ZEILE - 1) zeile[n++] = a->antw[pos++];
                zeile[n] = 0; pos++;
                int s = mat_cpin(zeile); if (s >= 0) zst.sim = s;
            }
        }
        return;
    }
    if (a->klasse != MAT_OK) return;
    while (pos < a->antw_n) {
        int n = 0; while (pos < a->antw_n && a->antw[pos] != '\n' && n < MAT_ZEILE - 1) zeile[n++] = a->antw[pos++];
        zeile[n] = 0; pos++;
        int r, b, st, act;
        if (mat_gleich(c, "AT+CSQ") && mat_csq(zeile, &r, &b)) { zst.rssi = r; zst.balken = mat_csq_balken(r); }
        else if (mat_gleich(c, "AT+CREG?") && mat_creg(zeile, 1, &st)) zst.reg = st;
        else if (mat_gleich(c, "AT+CEREG?") && mat_creg(zeile, 1, &st)) zst.ereg = st;
        else if (mat_gleich(c, "AT+COPS?")) { char nm[32]; if (mat_cops(zeile, nm, sizeof nm, &act)) { kopie(zst.netz, nm, sizeof zst.netz); zst.funk = act; } }
        else if (mat_gleich(c, "AT+CGMM") && zeile[0] && !zst.modell[0]) kopie(zst.modell, zeile, sizeof zst.modell);
    }
}

static void zahl_ausgeben(int v) { char r[12]; int n = 0; if (v < 0) { serial_debug_print("-"); v = -v; } if (!v) r[n++] = '0'; while (v) { r[n++] = (char)('0' + v % 10); v /= 10; } char o[12]; int k = 0; while (n) o[k++] = r[--n]; o[k] = 0; serial_debug_print(o); }
static int zst_alt[5];
static void zustand_melden(void) {      /* nur bei Aenderung, nur Zustand (keine Kennungen, Nummern oder Inhalte) */
    int neu[5] = { zst.sim, zst.rssi, zst.reg, zst.ereg, zst.funk };
    if (!memcmp(neu, zst_alt, sizeof neu)) return;
    memcpy(zst_alt, neu, sizeof neu);
    serial_debug_print("[modem] SIM="); zahl_ausgeben(zst.sim); serial_debug_print(" rssi="); zahl_ausgeben(zst.rssi);
    serial_debug_print(" reg="); zahl_ausgeben(zst.reg); serial_debug_print(" ereg="); zahl_ausgeben(zst.ereg);
    serial_debug_print(" funk="); zahl_ausgeben(zst.funk); serial_debug_print(" netz="); serial_debug_print(zst.netz); serial_debug_print("\n");
}

static void fertig_setzen(struct anfrage* a, int klasse, int code) {
    a->klasse = klasse; a->code = code; a->fertig = 1;
    if (a->intern == 1) auswerten(a);
    if (a->intern) a->benutzt = 0;
    akt = -1;
}

static void anhaengen(struct anfrage* a, const char* z) {
    int n = (int)strlen(z);
    if (a->antw_n + n + 2 >= (int)sizeof a->antw) return;
    memcpy(a->antw + a->antw_n, z, (uint32_t)n); a->antw_n += n; a->antw[a->antw_n++] = '\n'; a->antw[a->antw_n] = 0;
}

static void senden_text(const char* t, int n) { if (platz >= 0) usb_seriell_senden(platz, t, n); }

static void zeile_verarbeiten(const char* z) {
    int code; int k = mat_klasse(z, &code);
    struct anfrage* a = akt >= 0 ? &q[akt] : 0;
    if (a && mat_gleich(z, a->cmd)) return;                    /* Echo des eigenen Befehls */
    if (mat_beginnt(z, "+QPCMV: ") && !(z[9] == ',')) { pcm_besetzt = z[8] == '0'; return; }
    switch (k) {
        case MAT_RING: ereignis(MEV_RING, ""); return;
        case MAT_CLIP: { char nr[48]; if (mat_clip(z, nr, sizeof nr)) ereignis(MEV_CLIP, nr); return; }
        case MAT_CMTI: { char sp[8]; int idx; if (mat_cmti(z, sp, sizeof sp, &idx)) { char t[24]; int n = 0, v = idx; char r[12]; int rn = 0; if (!v) r[rn++] = '0'; while (v) { r[rn++] = (char)('0' + v % 10); v /= 10; } while (rn) t[n++] = r[--rn]; t[n] = 0; ereignis(MEV_CMTI, t); } return; }
        case MAT_NO_CARRIER: case MAT_BUSY: case MAT_NO_ANSWER: case MAT_NO_DIALTONE: {
            int art = k == MAT_NO_CARRIER ? MEV_ENDE : k == MAT_BUSY ? MEV_BELEGT : k == MAT_NO_ANSWER ? MEV_KEINE_ANTWORT : MEV_ENDE;
            ereignis(art, "");
            if (a && a->gesendet && (a->cmd[2] == 'D' || a->cmd[2] == 'A')) fertig_setzen(a, k, 0);   /* Endergebnis von ATD/ATA */
            return;
        }
        case MAT_OK: gesehen_ok = 1; if (a && a->gesendet) fertig_setzen(a, MAT_OK, 0); return;
        case MAT_ERROR: if (a && a->gesendet) fertig_setzen(a, MAT_ERROR, 0); return;
        case MAT_CME: case MAT_CMS: if (a && a->gesendet) fertig_setzen(a, k, code); return;
    }
    /* Eingabeaufforderung fuer SMS-Text */
    if (a && a->gesendet && a->prompt_da && z[0] == '>' ) {
        int n = (int)strlen(a->daten);
        senden_text(a->daten, n); senden_text("\x1A", 1);
        a->prompt_da = 0; return;
    }
    /* +CREG/+CEREG: Antwort auf die eigene Abfrage oder unaufgeforderte Meldung */
    {
        int st;
        int abfr = a && a->gesendet && (mat_gleich(a->cmd, "AT+CREG?") || mat_gleich(a->cmd, "AT+CEREG?"));
        if (!abfr && mat_creg(z, 0, &st)) { if (z[2] == 'E' || z[3] == 'E') zst.ereg = st; else zst.reg = st; return; }
    }
    if (a && a->gesendet) anhaengen(a, z);
}

static void naechste_senden(void) {
    if (akt >= 0) return;
    int best = -1;
    for (int i = 0; i < MQ; i++) if (q[i].benutzt && !q[i].fertig && !q[i].gesendet && (best < 0 || q[i].seq < q[best].seq)) best = i;
    if (best < 0) return;
    struct anfrage* a = &q[best];
    akt = best; a->gesendet = 1;
    senden_text(a->cmd, (int)strlen(a->cmd)); senden_text("\r", 1);
    sende_zeit = timer_get_ticks();
    zeitgrenze_ticks = mat_zeit_ms(a->cmd) / 10;
}

static void abfragen_einstellen(void) {
    for (int i = 0; i < MQ; i++) if (q[i].benutzt && q[i].intern == 1) return;     /* noch eine eigene Abfrage offen */
    uint64_t jetzt = timer_get_ticks();
    if (init_stufe == 0) {
        anfrage_anlegen("ATE0", 0, 1);
        anfrage_anlegen("AT+CMEE=1", 0, 1);
        anfrage_anlegen("AT+CGMM", 0, 1);
        anfrage_anlegen("AT+CPIN?", 0, 1);
        init_stufe = 1; abfrage_zeit = jetzt; return;
    }
    if (jetzt < abfrage_zeit + ABFRAGE_TICKS) return;
    abfrage_zeit = jetzt;
    anfrage_anlegen("AT+CPIN?", 0, 1);
    if (zst.sim == SIM_BEREIT) {
        anfrage_anlegen("AT+CSQ", 0, 1);
        anfrage_anlegen("AT+CREG?", 0, 1);
        anfrage_anlegen("AT+CEREG?", 0, 1);
        anfrage_anlegen("AT+COPS?", 0, 1);
    }
}

static void sim_wechsel(void) {
    if (zst.sim == sim_vor) return;
    if (zst.sim == SIM_BEREIT) {
        /* Standardeinstellungen fuer Anruf- und SMS-Meldungen (TS 27.007 +CLIP, TS 27.005 +CMGF/+CNMI) */
        anfrage_anlegen("AT+CLIP=1", 0, 1);
        anfrage_anlegen("AT+CMGF=0", 0, 1);
        anfrage_anlegen("AT+CNMI=2,1,0,0,0", 0, 1);
        anfrage_anlegen("AT+CREG=1", 0, 1);
        anfrage_anlegen("AT+CEREG=1", 0, 1);
    }
    sim_vor = zst.sim;
}

static void suchen(void) {
    uint64_t jetzt = timer_get_ticks();
    if (probe_platz < 0) {
        for (int i = 0; i < USB_SER_MAX; i++) {
            if (!usb_seriell_vorhanden(i) || usb_seriell_offen(i)) continue;
            int adr = usb_seriell_geraet_adresse(i);
            if (geprueft[i] && geprueft_adr[i] == adr) continue;
            geprueft[i] = 1; geprueft_adr[i] = adr;
            if (usb_seriell_oeffnen(i, 115200, 8, 0, 1) != 0) continue;
            probe_platz = i; probe_versuch = 0; probe_start = 0; mat_leser_leeren(&leser);
            break;
        }
        if (probe_platz < 0) return;
    }
    if (!usb_seriell_vorhanden(probe_platz)) { probe_platz = -1; return; }
    if (probe_start == 0 || jetzt > probe_start + PROBE_TICKS) {
        if (probe_start != 0 && ++probe_versuch >= PROBE_VERSUCHE) { usb_seriell_schliessen(probe_platz); probe_platz = -1; return; }
        usb_seriell_senden(probe_platz, "AT\r", 3);
        probe_start = jetzt ? jetzt : 1;
    }
    uint8_t b[64]; int n = usb_seriell_lesen(probe_platz, b, sizeof b);
    if (n < 0) { probe_platz = -1; return; }
    for (int i = 0; i < n; i++) {
        if (mat_zeichen(&leser, b[i])) {
            int c; int k = mat_klasse(leser.z, &c);
            mat_leser_leeren(&leser);
            if (k == MAT_OK) {
                platz = probe_platz; probe_platz = -1;
                usb_seriell_modem_markieren(platz, 1);
                zustand_leeren();
                zst.vorhanden = 1; memset(zst_alt, 0x7F, sizeof zst_alt);
                serial_debug_print("[modem] AT-Schnittstelle gefunden.\n");
                treiber_eintragen("modem0", "1.0", "Mobilfunkmodem (Standard-AT-Befehle, ungetestet auf echter Hardware)", TR_LAEUFT, TK_ANSCHLUESSE);
                return;
            }
        }
    }
}

void modem_tick(void) {
    if (platz < 0) { suchen(); return; }
    uint8_t b[128];
    int n = usb_seriell_lesen(platz, b, sizeof b);
    if (n < 0) {                                   /* abgezogen */
        platz = -1; zustand_leeren();
        treiber_eintragen("modem0", "1.0", "Mobilfunkmodem: abgezogen", TR_KEIN_GERAET, TK_ANSCHLUESSE);
        return;
    }
    for (int i = 0; i < n; i++) {
        if (mat_zeichen(&leser, b[i])) { zeile_verarbeiten(leser.z); mat_leser_leeren(&leser); }
    }
    /* Zeitgrenze der laufenden Anfrage */
    if (akt >= 0 && q[akt].gesendet) {
        if (timer_get_ticks() > sende_zeit + (uint64_t)zeitgrenze_ticks) {
            if (q[akt].prompt_da || q[akt].daten[0]) senden_text("\x1B", 1);     /* SMS-Eingabe abbrechen */
            fertig_setzen(&q[akt], MAT_ERROR, -2);
        }
    }
    sim_wechsel();
    zustand_melden();
    abfragen_einstellen();
    naechste_senden();
}
