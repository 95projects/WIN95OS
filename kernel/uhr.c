/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Retro Watch ueber BLE, siehe uhr.h und uhr_protokoll.h. Eigene Implementierung. */
#include "uhr.h"
#include "uhr_protokoll.h"
#include "bt.h"
#include "bt_gc.h"
#include "bt_l2cap.h"
#include "bt_pair.h"
#include "bt_store.h"
#include "zeitabgleich.h"
#include "timer.h"
#include "string.h"

enum { P_SUCHE = 0, P_ABO, P_FERTIG };

static struct {
    int      zustand;
    int      pha;                       /* Teilschritt der Entdeckung */
    uint8_t  addr[6]; uint8_t addr_typ;
    uint16_t handle;
    char     name[24];
    char     fehler[48];
    int      automatisch;               /* Wiederverbinden nach dem Start erlaubt */
    int      manuell_getrennt;          /* Nutzer hat getrennt: nicht von allein verbinden */
    int      auto_versuch;              /* laufender Verbindungsversuch war ein automatischer */
    uint64_t versuch_start, naechster_versuch;
    struct bt_gc_merkmal wr, nt;
    /* Senden */
    uint8_t  tx[UHR_RAHMEN_MAX]; uint32_t tx_n, tx_pos; int tx_aktiv, tx_wartet;
    uint8_t  tx_typ;
    /* Antwort erwartet */
    int      warte_typ; uint64_t warte_frist;
    struct uhr_empfang rx; uint64_t rx_zeit;
    /* Stand */
    struct uhr_status st;
    uint32_t crc_fehler, ignoriert, version_neu, zaehler, fehlerrahmen;
    uint8_t  ignoriert_typ, version_wert;
} U;

static void kopie(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static const uint8_t UUID_DIENST[16] = UHR_UUID_DIENST, UUID_SCHREIBEN[16] = UHR_UUID_SCHREIBEN, UUID_NOTIFY[16] = UHR_UUID_BENACHRICHTIGEN;

static void fehler(const char* t) {
    kopie(U.fehler, t, sizeof U.fehler);
    U.zustand = UHR_FEHLER; U.tx_aktiv = 0; U.warte_typ = 0;
    if (U.handle) { bt_gc_ende(U.handle); if (bt_verb_von_handle(U.handle)) bt_trennen(U.handle); }
    U.handle = 0;
}

int uhr_zustand(void) { return U.zustand; }
void uhr_automatisch_erlauben(int an) { U.automatisch = an ? 1 : 0; }
int uhr_ist_adresse(const uint8_t* a) { return U.zustand != UHR_AUS && U.zustand != UHR_FEHLER && memcmp(U.addr, a, 6) == 0; }

int uhr_gekoppelt_adresse(uint8_t* addr, int* addr_typ, char* name24) {
    for (int i = 0; i < BT_BOND_MAX; i++) {
        struct bt_bond* b = bt_bond_nr(i);
        if (!b) break;
        if (b->le && b->art == BT_ART_UHR) { if (addr) memcpy(addr, b->addr, 6); if (addr_typ) *addr_typ = b->addr_typ; if (name24) kopie(name24, b->name, 24); return 1; }
    }
    return 0;
}

int uhr_verbinden(const uint8_t* addr, int addr_typ, const char* name) {
    if (!bt_bereit()) return 0;
    if (U.zustand != UHR_AUS && U.zustand != UHR_FEHLER) return 0;
    struct bt_verb* v = bt_verb_von_addr(addr, 1);
    memset(&U.st, 0, sizeof U.st); U.fehler[0] = 0;
    U.rx.n = 0; U.tx_aktiv = 0; U.warte_typ = 0; U.crc_fehler = U.ignoriert = U.version_neu = U.fehlerrahmen = 0; U.handle = 0;
    memcpy(U.addr, addr, 6); U.addr_typ = (uint8_t)addr_typ;
    kopie(U.name, name ? name : "", sizeof U.name);
    U.manuell_getrennt = 0; U.auto_versuch = 0;
    U.zustand = UHR_VERBINDE; U.versuch_start = timer_get_ticks();
    if (v) { U.handle = v->handle; U.zustand = UHR_SICHER; if (v->verschluesselt) uhr_sicher(v, 0); return 1; }
    if (bt_verbinden(addr, addr_typ ? 2 : 1) != 0) { U.zustand = UHR_AUS; return 0; }
    return 1;
}

int uhr_verbinden_gekoppelt(void) {
    uint8_t a[6]; int t; char nm[24];
    if (!uhr_gekoppelt_adresse(a, &t, nm)) return -1;
    return uhr_verbinden(a, t, nm) ? 0 : -1;
}

void uhr_trennen(void) {
    U.manuell_getrennt = 1;
    if (U.zustand == UHR_AUS) return;
    uint16_t h = U.handle;
    if (h) { bt_gc_ende(h); bt_trennen(h); }
    else if (U.zustand == UHR_VERBINDE) { bt_befehl(0x200E, 0, 0); }   /* laufenden Verbindungsversuch abbrechen */
    U.zustand = UHR_AUS; U.handle = 0; U.tx_aktiv = 0; U.warte_typ = 0;
}

void uhr_verbindung_neu(struct bt_verb* v, uint8_t status) {
    (void)status;
    if (!v) {                                           /* Verbindungsaufbau gescheitert oder abgebrochen */
        if (U.zustand == UHR_VERBINDE) {
            if (U.auto_versuch) { U.zustand = UHR_AUS; }
            else fehler("Verbindungsaufbau gescheitert");
        }
        return;
    }
    if (U.zustand == UHR_VERBINDE && v->le && memcmp(v->addr, U.addr, 6) == 0) { U.handle = v->handle; U.zustand = UHR_SICHER; U.versuch_start = timer_get_ticks(); }
}

void uhr_sicher(struct bt_verb* v, uint8_t status) {
    if (U.zustand != UHR_SICHER || !U.handle || v->handle != U.handle) return;
    if (status != 0) { fehler(status == 0xF1 ? "Nicht gekoppelt" : status == 0x05 || status == 0x06 ? "Kopplung nicht (mehr) gueltig" : "Sicherheitsaufbau fehlgeschlagen"); return; }
    struct bt_bond* b = bt_bond_finden(v->addr, 1);
    if (b && b->art != BT_ART_UHR) { b->art = BT_ART_UHR; if (U.name[0]) kopie(b->name, U.name, sizeof b->name); bt_store_sichern(); }
    if (bt_gc_start(U.handle) != 0) { fehler("Keine freie GATT-Sitzung"); return; }
    U.zustand = UHR_ENTDECKEN; U.pha = P_SUCHE; U.versuch_start = timer_get_ticks();
}

void uhr_weg(struct bt_verb* v) {
    if (!U.handle || v->handle != U.handle) return;
    int war = U.zustand;
    U.handle = 0; U.tx_aktiv = 0; U.warte_typ = 0; U.st.beschaeftigt = 0;
    if (war == UHR_BEREIT) { U.zustand = UHR_AUS; }                  /* normal getrennt (Reichweite, Uhr aus): kein Fehler */
    else if (war != UHR_AUS && war != UHR_FEHLER) { kopie(U.fehler, "Verbindung wurde getrennt", sizeof U.fehler); U.zustand = UHR_FEHLER; }
}

/* ─── Senden ─── */
static int senden_start(uint8_t typ, const uint8_t* nutz, uint32_t n, int antwort_erwartet) {
    if (U.zustand != UHR_BEREIT || U.tx_aktiv || U.warte_typ) return -1;
    uint32_t rn = uhr_rahmen_bauen(U.tx, typ, nutz, n);
    if (!rn) return -1;
    U.tx_n = rn; U.tx_pos = 0; U.tx_aktiv = 1; U.tx_wartet = 0; U.tx_typ = typ;
    U.warte_typ = antwort_erwartet ? typ : 0;
    U.warte_frist = timer_get_ticks() + 600;           /* 6 s ab jetzt, wird nach dem letzten Stueck neu gesetzt */
    U.st.beschaeftigt = 1;
    return 0;
}

static void sende_tick(void) {
    if (!U.tx_aktiv) return;
    if (U.tx_wartet) {
        int n = 0, code = 0;
        int r = bt_gc_ergebnis(U.handle, 0, 0, &n, &code);
        if (r == 0) return;
        U.tx_wartet = 0;
        if (r < 0) { U.tx_aktiv = 0; U.warte_typ = 0; U.st.beschaeftigt = 0; U.st.letzte_typ = U.tx_typ; U.st.letzte_status = -2; return; }
    }
    uint32_t k = bt_gc_mtu(U.handle) - 3;
    uint32_t n = U.tx_n - U.tx_pos < k ? U.tx_n - U.tx_pos : k;
    int ohne = (U.wr.eig & BT_GC_EIG_OHNE_ANTWORT) != 0;
    if (bt_gc_schreiben(U.handle, U.wr.wert_h, U.tx + U.tx_pos, (int)n, ohne ? 0 : 1) != 0) return;   /* naechster Tick */
    U.tx_pos += n;
    if (!ohne) U.tx_wartet = 1;
    if (U.tx_pos >= U.tx_n) {
        U.tx_aktiv = 0;
        if (!U.warte_typ) U.st.beschaeftigt = 0;
        else U.warte_frist = timer_get_ticks() + 400;   /* 4 s auf die Antwort */
    }
}

/* ─── Empfangen ─── */
static void fertig(uint8_t typ, int status) {
    U.st.letzte_typ = typ; U.st.letzte_status = status;
    if (U.warte_typ == typ) { U.warte_typ = 0; if (!U.tx_aktiv) U.st.beschaeftigt = 0; }
}

/* Antwort der Uhr (Typ | 0x80) oder Fehlerrahmen. Nicht Passendes wird gezaehlt und uebergangen. */
static void rahmen_verarbeiten(uint8_t art, const uint8_t* d, uint32_t n) {
    U.zaehler++; U.st.antwort_zaehler = U.zaehler;
    if (art == UHR_FEHLERRAHMEN && n >= 2 && d[1]) {
        U.fehlerrahmen++;
        uint8_t typ = d[0];
        if ((d[1] == UHR_F_LAENGE || d[1] == UHR_F_SUMME) && U.warte_typ) typ = (uint8_t)U.warte_typ;   /* der genannte Typ kann verfaelscht sein */
        if (typ == U.warte_typ) fertig(typ, d[1]);
        return;
    }
    uint8_t typ = art & 0x7F;
    if (!(art & UHR_ANTWORT)) { U.ignoriert++; U.ignoriert_typ = art; return; }
    switch (typ) {
    case UHR_ZEIT_LESEN:
        if (n != 6) break;
        memset(U.st.zeit, 0, sizeof U.st.zeit); memcpy(U.st.zeit, d, 6); U.st.zeit_gueltig = 1;
        fertig(typ, 0); return;
    case UHR_WECKER_LESEN:
        if (n < 1 || d[0] > UHR_WECKER_MAX || n != 1u + d[0] * 5u) break;
        for (int i = 0; i < d[0]; i++) { U.st.wecker[i].id = d[1 + i * 5]; U.st.wecker[i].stunde = d[2 + i * 5]; U.st.wecker[i].minute = d[3 + i * 5]; U.st.wecker[i].tage = d[4 + i * 5]; U.st.wecker[i].flags = d[5 + i * 5]; }
        U.st.wecker_n = d[0]; U.st.wecker_gueltig = 1;
        fertig(typ, 0); return;
    case UHR_STOPPUHR_STATUS: {                       /* laeuft, h, min, s, 1/100 s; auch von der Uhr von sich aus */
        if (n != 5) break;
        uint32_t ms = (((uint32_t)d[1] * 3600 + (uint32_t)d[2] * 60 + d[3]) * 100 + d[4]) * 10;
        U.st.stopp_ms = ms; U.st.stopp_zustand = d[0] ? 1 : ms ? 2 : 0; U.st.stopp_gueltig = 1;
        fertig(typ, 0); return;
    }
    case UHR_ZEIT_SETZEN: case UHR_MELDUNG: case UHR_WECKER_SETZEN:
        if (n != 0) break;
        fertig(typ, 0); return;
    }
    U.ignoriert++; U.ignoriert_typ = art;
}

static void empfang_tick(void) {
    uint8_t buf[192]; uint16_t wh;
    if (U.rx.n && timer_get_ticks() - U.rx_zeit > UHR_STILLE_MS / 10) U.rx.n = 0;   /* 100 Ticks je Sekunde */
    for (int runde = 0; runde < 8; runde++) {
        int k = bt_gc_benachrichtigung(U.handle, &wh, buf, sizeof buf);
        if (k < 0) return;
        if (wh != U.nt.wert_h) continue;
        U.rx_zeit = timer_get_ticks();
        for (int i = 0; i < k; i++) {
            int r = uhr_empfang_byte(&U.rx, buf[i]);
            if (r == 1) rahmen_verarbeiten(U.rx.typ, uhr_nutz(&U.rx), U.rx.laenge);
            else if (r == 2) { U.version_neu++; U.version_wert = U.rx.version; }
            else if (r == -1) U.crc_fehler++;
        }
    }
}

/* ─── Hauptschleife ─── */
void uhr_tick(void) {
    static int init;
    if (!init) { init = 1; U.automatisch = 1; }
    uint64_t jetzt = timer_get_ticks();
    switch (U.zustand) {
    case UHR_VERBINDE:
        if (U.auto_versuch && jetzt - U.versuch_start > 800) { bt_befehl(0x200E, 0, 0); U.versuch_start = jetzt + 100000; }   /* Wiederverbinden: nach 8 s aufgeben */
        else if (!U.auto_versuch && jetzt - U.versuch_start > 3000) fehler("Keine Antwort vom Geraet beim Verbinden");
        break;
    case UHR_SICHER:
        if (bt_pair_pin_offen(0)) { U.versuch_start = jetzt; break; }
        if (jetzt - U.versuch_start > 6000) fehler("Keine Antwort vom Geraet bei der Kopplung");
        break;
    case UHR_ENTDECKEN: {
        int z = bt_gc_zustand(U.handle);
        if (z == BT_GC_FEHLER) { fehler(bt_gc_fehlertext(U.handle)); break; }
        if (U.pha == P_SUCHE && z == BT_GC_BEREIT) {
            if (!bt_gc_dienst_da(U.handle, UUID_DIENST)) { fehler("Kein Uhr-Dienst am Geraet"); break; }
            if (!bt_gc_merkmal_suchen(U.handle, UUID_DIENST, UUID_SCHREIBEN, &U.wr) || !bt_gc_merkmal_suchen(U.handle, UUID_DIENST, UUID_NOTIFY, &U.nt) || !U.nt.cccd_h ||
                !(U.wr.eig & (BT_GC_EIG_SCHREIBEN | BT_GC_EIG_OHNE_ANTWORT)) || !(U.nt.eig & BT_GC_EIG_BENACHRICHTIGEN)) { fehler("Uhr-Dienst unvollstaendig"); break; }
            if (bt_gc_abonnieren(U.handle, &U.nt, 0) != 0) { fehler("Benachrichtigungen nicht einschaltbar"); break; }
            U.pha = P_ABO;
        } else if (U.pha == P_ABO) {
            int n, code, r = bt_gc_ergebnis(U.handle, 0, 0, &n, &code);
            if (r > 0) { U.zustand = UHR_BEREIT; U.st.beschaeftigt = 0; U.fehler[0] = 0; }
            else if (r < 0) fehler(code == 0x05 || code == 0x0F || code == 0x08 ? "Uhr verlangt Verschluesselung" : "Benachrichtigungen abgelehnt");
        }
        break;
    }
    case UHR_BEREIT:
        empfang_tick();
        sende_tick();
        if (U.warte_typ && !U.tx_aktiv && jetzt > U.warte_frist) { U.st.letzte_typ = U.warte_typ; U.st.letzte_status = -1; U.warte_typ = 0; U.st.beschaeftigt = 0; }
        break;
    case UHR_AUS:
    case UHR_FEHLER:
        /* Wiederverbinden nach dem Start: gekoppelte Uhr, Adapter bereit, Nutzer hat nicht getrennt, keine Suche/HID-Verbindung laeuft */
        if (U.zustand == UHR_AUS && U.automatisch && !U.manuell_getrennt && bt_bereit() && jetzt >= U.naechster_versuch && !bt_suche_laeuft()) {
            uint8_t a[6]; int t; char nm[24];
            if (uhr_gekoppelt_adresse(a, &t, nm)) {
                U.naechster_versuch = jetzt + 3000;       /* hoechstens alle 30 s */
                if (uhr_verbinden(a, t, nm)) U.auto_versuch = 1; 
                U.manuell_getrennt = 0;
            } else U.naechster_versuch = jetzt + 3000;
        }
        break;
    default: break;
    }
}

/* ─── Anfragen ─── */
int uhr_zeit_setzen(uint32_t s, int versatz_min) {
    uint8_t n[6];
    if (uhr_zeit_packen(n, (int64_t)s + versatz_min * 60) != 0) return -1;   /* die Uhr bekommt Ortszeit */
    return senden_start(UHR_ZEIT_SETZEN, n, 6, 1);
}
int uhr_zeit_abgleichen(void) { uint32_t s; int v; zeit_jetzt_utc(&s, &v); return uhr_zeit_setzen(s, v); }
int uhr_zeit_anfragen(void) { return senden_start(UHR_ZEIT_LESEN, 0, 0, 1); }
int uhr_meldung_senden(int prio, const char* text) {
    uint8_t n[1 + UHR_MELDUNG_MAX];
    if (!text) return -1;
    n[0] = (uint8_t)(prio ? 1 : 0);
    int l = uhr_ascii(text, (char*)n + 1, UHR_MELDUNG_MAX);
    if (l < 1 || l > UHR_MELDUNG_MAX) return -1;          /* nichts wird still abgeschnitten */
    return senden_start(UHR_MELDUNG, n, (uint32_t)(1 + l), 1);
}
int uhr_wecker_setzen(int n, const struct uhr_wecker_st* w) {
    uint8_t b[1 + 5 * UHR_WECKER_MAX];
    if (n < 0 || n > UHR_WECKER_MAX || (n && !w)) return -1;
    b[0] = (uint8_t)n;
    for (int i = 0; i < n; i++) { b[1 + i * 5] = w[i].id; b[2 + i * 5] = w[i].stunde; b[3 + i * 5] = w[i].minute; b[4 + i * 5] = w[i].tage; b[5 + i * 5] = w[i].flags; }
    return senden_start(UHR_WECKER_SETZEN, b, (uint32_t)(1 + n * 5), 1);
}
int uhr_wecker_anfragen(void) { return senden_start(UHR_WECKER_LESEN, 0, 0, 1); }
int uhr_stoppuhr_anfragen(void) { return senden_start(UHR_STOPPUHR_STATUS, 0, 0, 1); }

int uhr_status(struct uhr_status* s) {
    if (!s) return -1;
    int g = s->groesse;
    struct uhr_status t = U.st;
    t.groesse = (int32_t)sizeof t; t.zustand = U.zustand; t.bereit = U.zustand == UHR_BEREIT; t.gekoppelt = uhr_gekoppelt_adresse(0, 0, 0);
    t.beschaeftigt = U.st.beschaeftigt;
    kopie(t.name, U.name[0] ? U.name : "Retro Watch", sizeof t.name);
    kopie(t.fehler, U.zustand == UHR_FEHLER ? U.fehler : "", sizeof t.fehler);
    if (g > 0 && g <= (int)sizeof t) { memcpy(s, &t, (uint32_t)g); s->groesse = g; } else if (g == (int)sizeof t) memcpy(s, &t, sizeof t); else return -1;
    return 0;
}

static void zahl(char* o, uint32_t v, int max) { char t[12]; int n = 0; if (!v) t[n++] = '0'; while (v) { t[n++] = (char)('0' + v % 10); v /= 10; } int l = (int)strlen(o); while (n && l < max - 1) o[l++] = t[--n]; o[l] = 0; }
static void an(char* o, const char* s, int max) { int l = (int)strlen(o); for (int i = 0; s[i] && l < max - 1; i++) o[l++] = s[i]; o[l] = 0; }

/* Diagnose fuer "Details >>". Die Geraeteadresse zeigt nur die Bluetooth-Oberflaeche. */
int uhr_details_zeile(int i, char* b, int m) {
    b[0] = 0;
    switch (i) {
    case 0: an(b, "Verbindung: ", m); an(b, U.zustand == UHR_BEREIT ? "bereit" : U.zustand == UHR_ENTDECKEN ? "Dienste werden gelesen" : U.zustand == UHR_SICHER ? "Kopplung/Verschluesselung" : U.zustand == UHR_VERBINDE ? "Verbindungsaufbau" : U.zustand == UHR_FEHLER ? "Fehler" : "getrennt", m); return 1;
    case 1: if (!U.handle) return 0; an(b, "MTU: ", m); zahl(b, bt_gc_mtu(U.handle), m); an(b, "  Dienste: ", m); zahl(b, (uint32_t)bt_gc_dienste_anzahl(U.handle), m); an(b, "  Merkmale: ", m); zahl(b, (uint32_t)bt_gc_merkmale_anzahl(U.handle), m); return 1;
    case 2: an(b, "Rahmen: ", m); zahl(b, U.zaehler, m); an(b, "  falsche Pruefsumme: ", m); zahl(b, U.crc_fehler, m); an(b, "  Fehlerantworten: ", m); zahl(b, U.fehlerrahmen, m); return 1;
    case 3: an(b, "Ignoriert: ", m); zahl(b, U.ignoriert, m); an(b, " unbek. Typ", m); if (U.ignoriert) { an(b, " (", m); zahl(b, U.ignoriert_typ, m); an(b, ")", m); } an(b, ", ", m); zahl(b, U.version_neu, m); an(b, " andere Version", m); if (U.version_neu) { an(b, " (", m); zahl(b, U.version_wert, m); an(b, ")", m); } return 1;
    case 4: an(b, "Schreiben: ", m); an(b, (U.wr.eig & BT_GC_EIG_OHNE_ANTWORT) ? "ohne Antwort" : "mit Antwort", m); return U.zustand == UHR_BEREIT ? 1 : 0;
    default: return 0;
    }
}
