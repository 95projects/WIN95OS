/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "werbeblocker.h"
#include "string.h"
#ifndef WB_HOST_TEST
#include "vfs.h"
#include "heap.h"
#endif

static int g_an = 1;
static unsigned g_zaehler = 0;

/* Host-Endungen: der Host selbst und alle Unterhosts. Bewusst Werbung (keine Seiten, die auch Inhalt liefern). */
static const char* const wb_hosts[] = {
    "doubleclick.net", "googlesyndication.com", "googleadservices.com", "adservice.google.com", "googletagservices.com",
    "adnxs.com", "adsrvr.org", "advertising.com", "taboola.com", "outbrain.com", "criteo.com", "criteo.net",
    "rubiconproject.com", "pubmatic.com", "openx.net", "amazon-adsystem.com", "moatads.com", "adform.net",
    "smartadserver.com", "casalemedia.com", "33across.com", "yieldmo.com", "teads.tv", "media.net", "adcolony.com",
    "adsafeprotected.com", "serving-sys.com", "zedo.com", "yieldlab.net", "ads.youtube.com", "ads.yahoo.com",
    "adtech.de", "adition.com", "ligatus.com", "revcontent.com", "mgid.com", "popads.net", "propellerads.com",
    "exelator.com", "bidswitch.net", "sharethrough.com", "2mdn.net", "innovid.com", "flashtalking.com",
    0
};
/* Teile von Adressen (Gross-/Kleinschreibung egal). Die YouTube-Eintraege sind die Werbe-Aufrufe des Players. */
static const char* const wb_muster[] = {
    "/pagead/", "/pagead2/", "/adview", "/api/stats/ads", "/api/stats/atr", "/ptracking", "/get_midroll_info", "/ads/ga-audiences",
    "/adserver/", "/doubleclick/", "/gampad/ads", "ad_type=", "/securepubads",
    0
};
#define WB_EIGEN_MAX 64
static char g_eigen[WB_EIGEN_MAX][64];
static unsigned char g_eigen_pfad[WB_EIGEN_MAX];   /* 1 = Teil der Adresse, 0 = Host */
static int g_eigen_n = 0;
static int g_geladen = 0;

static char klein(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static const char* host_von(const char* url, char* out, int max) {
    const char* p = url;
    while (*p && *p != ':' && *p != '/') p++;
    if (p[0] == ':' && p[1] == '/' && p[2] == '/') p += 3; else p = url;
    int n = 0;
    while (p[n] && p[n] != '/' && p[n] != ':' && p[n] != '?' && p[n] != '#' && n < max - 1) { out[n] = klein(p[n]); n++; }
    out[n] = 0;
    return out;
}
static int host_endet(const char* host, const char* d) {
    int hl = (int)strlen(host), dl = (int)strlen(d);
    if (hl < dl) return 0;
    for (int i = 0; i < dl; i++) if (host[hl - dl + i] != d[i]) return 0;
    return hl == dl || host[hl - dl - 1] == '.';
}
static int enthaelt_ci(const char* s, const char* t) {
    int tl = (int)strlen(t);
    for (; *s; s++) { int i = 0; while (i < tl && s[i] && klein(s[i]) == klein(t[i])) i++; if (i == tl) return 1; }
    return 0;
}

#ifndef WB_HOST_TEST
void wb_liste_laden(void) {
    g_geladen = 1; g_eigen_n = 0;
    int fd = vfs_open("C:\\WIN95OS\\WERBEBLOCKER.TXT");
    if (fd < 0) return;
    char* t = (char*)kmalloc(8193);
    if (!t) { vfs_close(fd); return; }
    int g = vfs_read(fd, t, 8192); vfs_close(fd);
    if (g < 0) g = 0;
    t[g] = 0;
    char* p = t;
    while (*p && g_eigen_n < WB_EIGEN_MAX) {
        char* e = p; while (*e && *e != '\n') e++;
        char* a = p; while (a < e && (*a == ' ' || *a == '\t' || *a == '\r')) a++;
        char* b = e; while (b > a && (b[-1] == ' ' || b[-1] == '\t' || b[-1] == '\r')) b--;
        if (b > a && *a != '#') {
            int n = (int)(b - a); if (n > 63) n = 63;
            for (int i = 0; i < n; i++) g_eigen[g_eigen_n][i] = klein(a[i]);
            g_eigen[g_eigen_n][n] = 0;
            g_eigen_pfad[g_eigen_n] = (a[0] == '/') ? 1 : 0;
            g_eigen_n++;
        }
        p = *e ? e + 1 : e;
    }
    kfree(t);
}
#else
void wb_liste_laden(void) { g_geladen = 1; }
#endif

int wb_aktiv(void) { return g_an; }
void wb_setzen(int an) { g_an = an ? 1 : 0; if (g_an) wb_liste_laden(); }
void wb_zaehlen(void) { g_zaehler++; }
unsigned wb_anzahl(void) { return g_zaehler; }
void wb_zaehler_null(void) { g_zaehler = 0; }

int wb_blockiert(const char* url) {
    if (!g_an || !url) return 0;
    if (!g_geladen) wb_liste_laden();
    char host[160]; host_von(url, host, sizeof host);
    for (int i = 0; wb_hosts[i]; i++) if (host_endet(host, wb_hosts[i])) return 1;
    for (int i = 0; wb_muster[i]; i++) if (enthaelt_ci(url, wb_muster[i])) return 1;
    for (int i = 0; i < g_eigen_n; i++) {
        if (g_eigen_pfad[i]) { if (enthaelt_ci(url, g_eigen[i])) return 1; }
        else if (host_endet(host, g_eigen[i])) return 1;
    }
    return 0;
}

const char* wb_css(void) {
    if (!g_an) return "";
    return
        "ins.adsbygoogle,.adsbygoogle,[id^=\"google_ads\"],[id^=\"div-gpt-ad\"],[data-ad-slot],[data-google-query-id],"
        "iframe[src*=\"doubleclick.net\"],iframe[src*=\"googlesyndication.com\"],iframe[src*=\"/ads/\"],"
        ".advertisement,.ad-banner,.ad-container,.ad-slot,.adslot,.advert,.banner-ad,.sponsored-ad,#ad-banner,#advertisement,"
        ".video-ads,.ytp-ad-module,.ytp-ad-overlay-container,#player-ads,#masthead-ad,ytd-ad-slot-renderer,"
        "ytd-display-ad-renderer,ytd-promoted-sparkles-web-renderer,ytd-banner-promo-renderer,ytd-in-feed-ad-layout-renderer,"
        "ytd-companion-slot-renderer,ytd-action-companion-ad-renderer,ytd-statement-banner-renderer "
        "{display:none !important}\n";
}

/* "Name": mit optionalen Leerzeichen vor dem Doppelpunkt. Den zweiten Buchstaben des Namens veraendern (laengengleich). */
static const char* const wb_felder[] = { "adPlacements", "playerAds", "adSlots", "adBreakHeartbeatParams", "adBreakParams", 0 };

static int url_ist_player(const char* url) {
    char host[160]; host_von(url, host, sizeof host);
    if (host_endet(host, "youtube.com") || host_endet(host, "youtube-nocookie.com") || host_endet(host, "youtu.be")) return 1;
    return 0;
}

int wb_antwort_filtern(const char* url, char* buf, unsigned n) {
    if (!g_an || !url || !buf || !url_ist_player(url)) return 0;
    int treffer = 0;
    for (unsigned i = 1; i + 4 < n; i++) {
        if (buf[i - 1] != '"') continue;
        for (int f = 0; wb_felder[f]; f++) {
            const char* name = wb_felder[f]; unsigned l = (unsigned)strlen(name);
            if (i + l + 1 >= n || buf[i] != name[0] || memcmp(buf + i, name, l) != 0 || buf[i + l] != '"') continue;
            unsigned q = i + l + 1; while (q < n && (buf[q] == ' ' || buf[q] == '\t')) q++;
            if (q >= n || buf[q] != ':') continue;
            buf[i + 1] = 'x';       /* "adPlacements" -> "axPlacements": der Player kennt den Namen nicht mehr */
            treffer++; g_zaehler++;
            i += l;
            break;
        }
    }
    return treffer;
}
