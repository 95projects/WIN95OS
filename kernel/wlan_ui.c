/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * wlan_ui.c - Systemsteuerung > WLAN.
 *
 * Netze suchen, eines aus der Liste waehlen, verbinden (offen oder WPA2-Personal mit Passwort).
 * Suchen, Verbinden und die Adressvergabe laufen als Hintergrund-Task (wie DHCP im Netzwerk-Fenster),
 * der Desktop bleibt dabei bedienbar.
 *
 * Das Netzwerk-System kennt nur EINE Standardkarte mit EINER IP-Konfiguration. Deshalb gibt es zwei Knoepfe:
 * "WLAN verwenden" (Adresse ueber WLAN beziehen, dann laufen alle Netzwerkzugriffe darueber) und
 * "Kabel verwenden" (zurueck zur Kabelkarte). Verbinden allein aendert die Standardkarte nicht.
 */
#include "programme.h"
#include "wlan80211.h"
#include "iwlwifi.h"
#include "mt7922.h"
#include "netdev.h"
#include "ip.h"
#include "dhcp.h"
#include "task.h"
#include "smp_lock.h"
#include "wm.h"
#include "framebuffer.h"
#include "font.h"
#include "widgets.h"
#include "cursor.h"
#include "string.h"
#include "timer.h"
#include "config.h"
#include "sprache.h"
#include "vfs.h"

#define WU_W      560
#define WU_H      400
#define WU_H_DET  738
#define WU_ZEILE_B 96

enum { AUFG_NICHTS = 0, AUFG_SUCHEN, AUFG_VERBINDEN, AUFG_WLAN_NUTZEN, AUFG_KABEL_NUTZEN };

static int wu_win = -1;
WM_ID_REG(wu_win)
static int wu_details;
static volatile int wu_aufgabe;          /* laufende Aufgabe, 0 = keine */
static volatile int wu_letzte;           /* Art der zuletzt beendeten Aufgabe */
static volatile int wu_fertig;           /* 1 = Aufgabe beendet, Ergebnis in wu_erg, Meldung wird in wu_tick() gesetzt */
static volatile int wu_erg;
static volatile uint32_t wu_version;
static uint32_t wu_version_alt = 0xFFFFFFFFu;

static struct wlan80211_netzwerk wu_netz[WLAN80211_MAX_NETZE];   /* Ergebnis der letzten Suche */
static int wu_netz_n;
static char wu_zeilen[WLAN80211_MAX_NETZE][WU_ZEILE_B];
static const char* wu_zeiger[WLAN80211_MAX_NETZE];
static struct wg_liste wu_liste;
static char wu_ssid[WLAN80211_MAX_SSID_LEN + 1];   /* gewaehltes Netz fuer Verbinden */
static char wu_pass[72];
static int wu_pass_da;
static int wu_modus_psk_auch;           /* Netz bietet zusaetzlich WPA2-PSK an */
static int wu_modus;                    /* 0 = WPA2/offen, 1 = WPA3 (SAE) */
static int wu_modus_aktuell;            /* Verfahren der bestehenden Verbindung (fuer Details) */
static char wu_fehler[96];              /* Kurztext des letzten Fehlschlags (nur unter Details) */
static char wu_verbunden_ssid[WLAN80211_MAX_SSID_LEN + 1];
static char wu_msg[112];
static int wu_speichern;                 /* Haekchen "Passwort speichern" (bleibt ueber Neustarts erhalten) */
static int wu_speichern_geladen;
static char wu_pass_neu[72];             /* eben eingegebenes Passwort, wird nach erfolgreichem Verbinden gespeichert */
static int wu_aus_speicher;              /* 1 = der laufende Verbindungsversuch nutzt ein gespeichertes Passwort */
static int wu_nutzt_wlan;                /* 1 = Standardkarte ist die WLAN-Karte */

static void app(char* d, const char* s, int max) { int n = (int)strlen(d), i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }
static void app_u(char* d, uint64_t v, int max) {
    char t[24]; int l = 0; if (!v) t[l++] = '0';
    while (v) { t[l++] = (char)('0' + v % 10); v /= 10; }
    char o[24]; int p = 0; while (l) o[p++] = t[--l]; o[p] = 0; app(d, o, max);
}
static void kopie(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void melden(const char* t) { kopie(wu_msg, t, sizeof(wu_msg)); wu_version++; }

static struct wlan80211_karte* karte(void) { return wlan80211_karte_get(0); }


/* ─── Gespeicherte Passwoerter ───
 * C:\WIN95OS\WLAN.CFG (frueher C:\SYSTEM), UNVERSCHLUESSELT (Klartext, wie jede andere .CFG). Schluessel "P"+Hash der SSID, Wert = zweistellige
 * SSID-Laenge + SSID + Passwort (die SSID wird beim Lesen verglichen, Hash-Kollisionen liefern so kein fremdes Passwort). */
#define WU_CFG "C:\\WIN95OS\\SYSTEM\\WLAN.CFG"
#define WU_CFG_ALT "C:\\SYSTEM\\WLAN.CFG"   /* bis 23.10.2026 */

static void wu_schluessel(const char* ssid, char* k) {
    uint32_t h = 2166136261u;
    for (const char* c = ssid; *c; c++) { h ^= (uint8_t)*c; h *= 16777619u; }
    static const char hx[] = "0123456789ABCDEF";
    k[0] = 'P';
    for (int i = 0; i < 8; i++) k[1 + i] = hx[(h >> (28 - 4 * i)) & 15];
    k[9] = 0;
}

static void wu_speichern_laden(void) {
    if (wu_speichern_geladen) return;
    wu_speichern_geladen = 1;
    struct config_datei c;
    if (config_laden_verlegt(WU_CFG, WU_CFG_ALT, &c) != 0) return;
    const char* v = config_wert(&c, "SPEICHERN");
    wu_speichern = v && v[0] == 'J';
}

static int wu_pass_suchen(const char* ssid, char* pass, int max) {
    struct config_datei c;
    if (config_laden_verlegt(WU_CFG, WU_CFG_ALT, &c) != 0) return 0;
    char k[10]; wu_schluessel(ssid, k);
    const char* v = config_wert(&c, k);
    if (!v || v[0] < '0' || v[0] > '9' || v[1] < '0' || v[1] > '9') return 0;
    int n = (v[0] - '0') * 10 + (v[1] - '0');
    if ((int)strlen(v) < 2 + n || n != (int)strlen(ssid)) return 0;
    for (int i = 0; i < n; i++) if (v[2 + i] != ssid[i]) return 0;
    if (!v[2 + n]) return 0;
    kopie(pass, v + 2 + n, max);
    return 1;
}

static void wu_pass_ablegen(const char* ssid, const char* pass) {   /* pass == 0: Eintrag loeschen */
    struct config_datei c;
    config_laden_verlegt(WU_CFG, WU_CFG_ALT, &c);
    char k[10]; wu_schluessel(ssid, k);
    char v[CONFIG_MAX_WERT]; v[0] = 0;
    if (pass) {
        int n = (int)strlen(ssid);
        if (n > 32 || n + (int)strlen(pass) + 3 > CONFIG_MAX_WERT) return;
        v[0] = (char)('0' + n / 10); v[1] = (char)('0' + n % 10); v[2] = 0;
        app(v, ssid, sizeof(v)); app(v, pass, sizeof(v));
    }
    config_setzen(&c, k, v);   /* leerer Wert = geloescht (wu_pass_suchen weist ihn ab) */
    config_speichern_verlegt(WU_CFG, WU_CFG_ALT, &c);
}

static void wu_speichern_ablegen(void) {
    struct config_datei c;
    config_laden_verlegt(WU_CFG, WU_CFG_ALT, &c);
    config_setzen(&c, "SPEICHERN", wu_speichern ? "J" : "N");
    config_speichern_verlegt(WU_CFG, WU_CFG_ALT, &c);
}

/* ─── Hintergrund-Aufgaben ─── */
static void wu_task_entry(void) {
    kernel_lock();
    struct wlan80211_karte* k = karte();
    int erg = 0;
    int aufg = wu_aufgabe;
    mt7922_kooperativ = 1;
    if (!k) {
        erg = 0;
    } else if (aufg == AUFG_SUCHEN) {
        erg = wlan80211_scannen(k, 20);
        wu_netz_n = 0;
        for (int i = 0; i < k->gefundene_anzahl && wu_netz_n < WLAN80211_MAX_NETZE; i++)
            wu_netz[wu_netz_n++] = k->gefundene_netze[i];
    } else if (aufg == AUFG_VERBINDEN) {
        wu_fehler[0] = 0;
        if (wu_pass_da && wu_modus == 1) {
            erg = wlan80211_verbinden_wpa3(k, wu_ssid, wu_pass, 300);
            if (!erg && wu_modus_psk_auch) {   /* gemischtes Netz (WPA2/WPA3): bei Fehlschlag mit WPA2 versuchen */
                kopie(wu_fehler, wlan80211_letzter_fehler(), sizeof(wu_fehler));
                erg = wlan80211_verbinden_wpa2(k, wu_ssid, wu_pass, 300);
                if (erg) wu_modus = 0;
            }
        } else if (wu_pass_da) erg = wlan80211_verbinden_wpa2(k, wu_ssid, wu_pass, 300);
        else erg = wlan80211_verbinden(k, wu_ssid, 300);
        if (!erg && !wu_fehler[0]) kopie(wu_fehler, wlan80211_letzter_fehler(), sizeof(wu_fehler));
        if (erg) wu_modus_aktuell = wu_pass_da ? wu_modus : 0;
        memset(wu_pass, 0, sizeof(wu_pass)); wu_pass_da = 0;
    } else if (aufg == AUFG_WLAN_NUTZEN) {
        extern int dhcp_kooperativ;
        dhcp_kooperativ = 1;
        erg = dhcp_konfigurieren(k->dev, 1400);
        dhcp_kooperativ = 0;
        if (erg) { netdev_standard_waehlen(k->dev); wu_nutzt_wlan = 1; }
    } else if (aufg == AUFG_KABEL_NUTZEN) {
        extern int dhcp_kooperativ;
        netdev_standard_waehlen(0);
        wu_nutzt_wlan = 0;
        struct netdev* d = netdev_default();
        dhcp_kooperativ = 1;
        erg = d ? dhcp_konfigurieren(d, 1400) : 0;
        dhcp_kooperativ = 0;
    }
    mt7922_kooperativ = 0;
    wu_erg = erg;
    wu_letzte = aufg;
    netdev_bg_task_setzen(-1);
    wu_fertig = 1;
    wu_aufgabe = AUFG_NICHTS;
    kernel_unlock();
    task_exit();
}

static int aufgabe_starten(int aufg) {
    if (wu_aufgabe) { melden(tr("Es laeuft noch ein Vorgang.")); return 0; }
    if (netdev_bg_task_belegt()) { melden(tr("Ein anderer Netzwerkvorgang laeuft gerade.")); return 0; }
    wu_aufgabe = aufg; wu_fertig = 0;
    netdev_bg_abbrechen(0);
    int tid = task_create_kernel("wlan_bg", wu_task_entry);
    if (tid < 0) { wu_aufgabe = AUFG_NICHTS; melden(tr("Der Vorgang konnte nicht gestartet werden.")); return 0; }
    netdev_bg_task_setzen(tid);
    wu_version++;
    return 1;
}

/* ─── Aktionen ─── */
static int gewaehlt(void) { return wu_liste.ausgewaehlt >= 0 && wu_liste.ausgewaehlt < wu_netz_n ? wu_liste.ausgewaehlt : -1; }

static void aktion_suchen(void) {
    if (!karte()) { melden(tr("Keine WLAN-Karte gefunden.")); return; }
    melden("Suche laeuft...");
    if (!aufgabe_starten(AUFG_SUCHEN)) return;
}

static void passwort_fertig(const char* text) {
    if (!text || !text[0]) { melden("Verbinden abgebrochen."); wm_mark_dirty(); return; }
    kopie(wu_pass, text, sizeof(wu_pass)); wu_pass_da = 1;
    wu_aus_speicher = 0; kopie(wu_pass_neu, text, sizeof(wu_pass_neu));
    char m[112]; m[0] = 0; app(m, tr("Verbinde mit "), sizeof(m)); app(m, wu_ssid, sizeof(m)); app(m, "...", sizeof(m));
    melden(m);
    if (!aufgabe_starten(AUFG_VERBINDEN)) { memset(wu_pass, 0, sizeof(wu_pass)); wu_pass_da = 0; }
    wm_mark_dirty();
}

static void aktion_verbinden(void) {
    int i = gewaehlt();
    if (!karte()) { melden(tr("Keine WLAN-Karte gefunden.")); return; }
    if (i < 0) { melden(tr("Zuerst ein Netz in der Liste auswaehlen.")); return; }
    const struct wlan80211_netzwerk* n = &wu_netz[i];
    kopie(wu_ssid, n->ssid, sizeof(wu_ssid));
    if (n->verschluesselt) {
        if (!n->rsn_psk && !n->rsn_sae) { melden("Dieses Netz nutzt eine Verschluesselung, die nicht unterstuetzt wird (unterstuetzt: offen, WPA2-Personal, WPA3-Personal)."); return; }
        wu_modus = n->rsn_sae ? 1 : 0; wu_modus_psk_auch = n->rsn_sae && n->rsn_psk;
        char gesp[72];
        if (wu_pass_suchen(n->ssid, gesp, sizeof(gesp))) {
            kopie(wu_pass, gesp, sizeof(wu_pass)); wu_pass_da = 1; wu_aus_speicher = 1; wu_pass_neu[0] = 0;
            memset(gesp, 0, sizeof(gesp));
            char m[112]; m[0] = 0; app(m, tr("Verbinde mit "), sizeof(m)); app(m, wu_ssid, sizeof(m)); app(m, tr(" (gespeichertes Passwort)..."), sizeof(m));
            melden(m);
            if (!aufgabe_starten(AUFG_VERBINDEN)) { memset(wu_pass, 0, sizeof(wu_pass)); wu_pass_da = 0; }
            return;
        }
        char titel[64]; titel[0] = 0; app(titel, tr("Passwort fuer "), sizeof(titel)); app(titel, n->ssid, sizeof(titel)); app(titel, ":", sizeof(titel));
        programm_eingabe_open("WLAN", titel, "", passwort_fertig, 0);
        return;
    }
    wu_pass_da = 0;
    char m[112]; m[0] = 0; app(m, tr("Verbinde mit "), sizeof(m)); app(m, wu_ssid, sizeof(m)); app(m, "...", sizeof(m));
    melden(m);
    aufgabe_starten(AUFG_VERBINDEN);
}

static void aktion_wlan_nutzen(void) {
    struct wlan80211_karte* k = karte();
    if (!k) { melden(tr("Keine WLAN-Karte gefunden.")); return; }
    if (k->status != WLAN80211_VERBUNDEN) { melden(tr("Zuerst mit einem WLAN-Netz verbinden.")); return; }
    melden(tr("Hole Adresse ueber WLAN..."));
    aufgabe_starten(AUFG_WLAN_NUTZEN);
}

static void aktion_kabel_nutzen(void) {
    melden(tr("Hole Adresse ueber das Kabel..."));
    aufgabe_starten(AUFG_KABEL_NUTZEN);
}

/* ─── Liste ─── */
static void liste_bauen(void) {
    for (int i = 0; i < wu_netz_n; i++) {
        const struct wlan80211_netzwerk* n = &wu_netz[i];
        char* z = wu_zeilen[i]; z[0] = 0;
        app(z, n->ssid[0] ? n->ssid : tr("(verborgen)"), WU_ZEILE_B);
        while ((int)strlen(z) < 30) app(z, " ", WU_ZEILE_B);
        app(z, tr("Kanal "), WU_ZEILE_B); app_u(z, n->kanal, WU_ZEILE_B);
        app(z, n->kanal < 10 ? "   " : "  ", WU_ZEILE_B);
        app(z, !n->verschluesselt ? tr("offen") : n->rsn_sae ? (n->rsn_psk ? "WPA2/WPA3" : "WPA3") : n->rsn_psk ? "WPA2" : tr("nicht unterstuetzt"), WU_ZEILE_B);
        if (wu_verbunden_ssid[0] && strcmp(n->ssid, wu_verbunden_ssid) == 0) {
            struct wlan80211_karte* k = karte();
            if (k && k->status == WLAN80211_VERBUNDEN) app(z, "  [verbunden]", WU_ZEILE_B);
        }
        wu_zeiger[i] = z;
    }
    int alt = wu_liste.ausgewaehlt, erster = wu_liste.erster;
    wg_liste_init(&wu_liste, wu_zeiger, wu_netz_n);
    wu_liste.ausgewaehlt = alt < wu_netz_n ? alt : -1;
    wu_liste.erster = erster;
}

/* ─── Zeichnen ─── */
#define LISTE_Y   58
#define LISTE_H   (WG_ZEILE_H * 9 + 4)
#define KNOPF_Y   (LISTE_Y + LISTE_H + 8)
#define KNOPF_B   124

static void wu_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)w; (void)h;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    struct wlan80211_karte* k = karte();
    char z[120];
    int laeuft = wu_aufgabe != 0;
    if (laeuft) wg_zeiger_bereich((int32_t)x, (int32_t)y, (int32_t)w, (int32_t)h, CURSOR_ARBEIT);   /* arbeitet im Hintergrund */

    if (!k) {
        wg_text(x, y, "Keine WLAN-Karte gefunden.", 1);
        if (iwlwifi_anzahl() > 0)
            wg_text(x, y + 18, "Intel-WLAN-Karte erkannt, noch ohne WLAN-Funktion.", 1);
        else
            wg_text(x, y + 18, "Es wurde keine WLAN-Karte mit nutzbarem Treiber erkannt.", 1);
    } else {
        z[0] = 0; app(z, k->status == WLAN80211_VERBUNDEN ? tr("Verbunden mit ") : tr("Nicht verbunden"), sizeof(z));
        if (k->status == WLAN80211_VERBUNDEN) app(z, wu_verbunden_ssid[0] ? wu_verbunden_ssid : tr("(unbekannt)"), sizeof(z));
        wg_text(x, y, z, 0);
        z[0] = 0; app(z, tr("Netzwerkzugriffe laufen ueber: "), sizeof(z)); app(z, wu_nutzt_wlan ? "WLAN" : tr("Kabel/Standardkarte"), sizeof(z));
        wg_text(x, y + 18, z, 1);
    }
    wg_text(x, y + 40, "Netze in Reichweite:", 0);
    liste_bauen();
    wg_liste_zeichnen(&wu_liste, x, y + LISTE_Y - 4, WU_W - 20, LISTE_H);

    int32_t ky = (int32_t)y + KNOPF_Y - 4;
    wg_knopf(x, ky, KNOPF_B, WG_KNOPF_H, "Suchen", 0, k && !laeuft);
    wg_knopf(x + KNOPF_B + 6, ky, KNOPF_B, WG_KNOPF_H, "Verbinden", 0, k && !laeuft && gewaehlt() >= 0);
    wg_knopf(x + 2 * (KNOPF_B + 6), ky, KNOPF_B, WG_KNOPF_H, "WLAN verwenden", 0, k && !laeuft && k->status == WLAN80211_VERBUNDEN && !wu_nutzt_wlan);
    wg_knopf(x + 3 * (KNOPF_B + 6), ky, KNOPF_B, WG_KNOPF_H, "Kabel verwenden", 0, !laeuft && wu_nutzt_wlan);

    if (wu_msg[0]) wg_text(x, ky + WG_KNOPF_H + 10, wu_msg, 0);

    int32_t dy = ky + WG_KNOPF_H + 34;
    wg_knopf(x, dy, 110, WG_KNOPF_H, wu_details ? "<< Details" : "Details >>", 0, 1);
    wu_speichern_laden();
    wg_haekchen(x + 124, dy + 4, "Passwort speichern", wu_speichern, 1);
    if (wu_details) {
        int32_t ty = dy + WG_KNOPF_H + 8;
        if (k) {
            z[0] = 0; app(z, "Karte: ", sizeof(z)); app(z, k->dev ? k->dev->name : "-", sizeof(z));
            app(z, tr("   Status: "), sizeof(z));
            app(z, k->status == WLAN80211_VERBUNDEN ? tr("verbunden") : k->status == WLAN80211_AUTHENTIFIZIERT ? tr("authentifiziert") : tr("getrennt"), sizeof(z));
            wg_text(x, ty, z, 1); ty += 14;
            if (k->status != WLAN80211_GETRENNT) {
                static const char hx[] = "0123456789ABCDEF";
                char b[18]; int p = 0;
                for (int i = 0; i < 6; i++) { b[p++] = hx[k->bssid[i] >> 4]; b[p++] = hx[k->bssid[i] & 15]; if (i < 5) b[p++] = ':'; }
                b[p] = 0;
                z[0] = 0; app(z, tr("Access Point: "), sizeof(z)); app(z, b, sizeof(z));
                app(z, tr("   Verschluesselung: "), sizeof(z)); app(z, k->wpa2_aktiv ? (wu_modus_aktuell == 1 ? "WPA3 (SAE, CCMP)" : tr("WPA2 (CCMP)")) : tr("keine"), sizeof(z));
                wg_text(x, ty, z, 1); ty += 14;
            }
            if (wu_fehler[0]) { z[0] = 0; app(z, "Letzter Fehler: ", sizeof(z)); app(z, wu_fehler, sizeof(z)); wg_text(x, ty, z, 1); ty += 14; }
            z[0] = 0; app(z, tr("Gefundene Netze: "), sizeof(z)); app_u(z, (uint64_t)wu_netz_n, sizeof(z));
            wg_text(x, ty, z, 1); ty += 14;
        }
        for (int n = 0; n < 8; n++) {
            char zl[120];
            if (iwlwifi_zeile(n, zl, sizeof(zl))) { wg_text(x, ty, zl, 1); ty += 14; }
        }
        for (int n = 0; n < 26; n++) {
            char zl[160];
            if (mt7922_zeile(n, zl, sizeof(zl))) { wg_text(x, ty, zl, 1); ty += 14; }
        }
        const struct ip_konfig* ic = ip_konfig_get();
        if (ic->konfiguriert) {
            char ip[16]; ip_zu_string(ic->ip, ip);
            z[0] = 0; app(z, tr("IP-Adresse: "), sizeof(z)); app(z, ip, sizeof(z));
            wg_text(x, ty, z, 1); ty += 14;
        } else { wg_text(x, ty, "IP-Adresse: noch keine", 1); ty += 14; }
        wg_text(x, ty, "Gespeicherte Passwoerter liegen unverschluesselt in C:\\WIN95OS\\SYSTEM\\WLAN.CFG; bei der Eingabe wird das Passwort angezeigt.", 1);
    }
}

static void wu_event(int id, int type, int p1, int p2);

static void wu_fenster_neu(void) {
    if (wu_win >= 0) wm_destroy_window(wu_win);
    wu_win = wm_create_window("WLAN", 120, 30, WU_W, wu_details ? WU_H_DET : WU_H, 0);
    if (wu_win >= 0) {
        wm_set_paint_callback(wu_win, wu_paint);
        wm_set_event_callback(wu_win, wu_event);
    }
    wm_mark_dirty();
}

static void wu_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { wm_destroy_window(id); wu_win = -1; return; }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    liste_bauen();
    int i = wg_liste_klick(&wu_liste, 0, LISTE_Y - 4, WU_W - 20, LISTE_H, rx, ry);
    if (i >= 0 && i < wu_netz_n) { wu_liste.ausgewaehlt = i; wu_msg[0] = 0; wm_mark_dirty(); return; }
    int32_t ky = KNOPF_Y - 4;
    if (wg_knopf_getroffen(0, ky, KNOPF_B, WG_KNOPF_H, rx, ry)) aktion_suchen();
    else if (wg_knopf_getroffen(KNOPF_B + 6, ky, KNOPF_B, WG_KNOPF_H, rx, ry)) aktion_verbinden();
    else if (wg_knopf_getroffen(2 * (KNOPF_B + 6), ky, KNOPF_B, WG_KNOPF_H, rx, ry)) aktion_wlan_nutzen();
    else if (wg_knopf_getroffen(3 * (KNOPF_B + 6), ky, KNOPF_B, WG_KNOPF_H, rx, ry)) aktion_kabel_nutzen();
    else if (wg_haekchen_getroffen(124, ky + WG_KNOPF_H + 38, "Passwort speichern", rx, ry)) { wu_speichern = !wu_speichern; wu_speichern_ablegen(); }
    else if (wg_knopf_getroffen(0, ky + WG_KNOPF_H + 34, 110, WG_KNOPF_H, rx, ry)) { wu_details = !wu_details; wu_fenster_neu(); }
    wm_mark_dirty();
}

void programm_wlan_open(void) {
    if (wu_win >= 0) { wm_focus_window(wu_win); return; }
    wu_details = 0; wu_msg[0] = 0; wu_liste.ausgewaehlt = -1;
    wu_fenster_neu();
}

/* Aus der Hauptschleife: Ergebnis einer Hintergrund-Aufgabe in eine Meldung umsetzen, Fenster auffrischen. */
void wlan_ui_tick(void) {
    if (wu_fertig) {
        wu_fertig = 0;
        char m[112]; m[0] = 0;
        int e = wu_erg;
        switch (wu_letzte) {
        case AUFG_SUCHEN:
            if (e > 0) { app_u(m, (uint64_t)wu_netz_n, sizeof(m)); app(m, wu_netz_n == 1 ? tr(" Netz gefunden.") : tr(" Netze gefunden."), sizeof(m)); }
            else if (mt7922_zustand_text()) app(m, "Die WLAN-Karte ist nicht bereit (Einzelheiten unter Details).", sizeof(m));
            else app(m, tr("Keine Netze gefunden."), sizeof(m));
            break;
        case AUFG_VERBINDEN:
            if (e && wu_pass_neu[0] && wu_speichern) { wu_pass_ablegen(wu_ssid, wu_pass_neu); }
            if (!e && wu_aus_speicher) { wu_pass_ablegen(wu_ssid, 0); app(m, tr("Das gespeicherte Passwort wurde verworfen. "), sizeof(m)); }
            memset(wu_pass_neu, 0, sizeof(wu_pass_neu)); wu_aus_speicher = 0;
            if (e) { kopie(wu_verbunden_ssid, wu_ssid, sizeof(wu_verbunden_ssid)); app(m, tr("Verbunden mit "), sizeof(m)); app(m, wu_verbunden_ssid, sizeof(m)); app(m, ".", sizeof(m)); }
            else { app(m, tr("Verbindung mit "), sizeof(m)); app(m, wu_ssid, sizeof(m)); app(m, tr(" fehlgeschlagen (keine Antwort oder Passwort abgelehnt)."), sizeof(m)); }
            break;
        case AUFG_WLAN_NUTZEN:
            app(m, e ? tr("Netzwerkzugriffe laufen jetzt ueber WLAN.") : tr("Kein DHCP-Server ueber WLAN erreichbar, Standardkarte unveraendert."), sizeof(m));
            break;
        case AUFG_KABEL_NUTZEN:
            app(m, e ? tr("Netzwerkzugriffe laufen wieder ueber die Kabelkarte.") : tr("Kein DHCP-Server ueber das Kabel erreichbar."), sizeof(m));
            break;
        default: break;
        }
        if (m[0]) kopie(wu_msg, m, sizeof(wu_msg));
        wu_version++;
    }
    if (wu_win >= 0 && wu_version != wu_version_alt) { wu_version_alt = wu_version; wm_mark_dirty(); }
}
