/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "richtlinien.h"
#include "registry.h"
#include "string.h"
#include "konten.h"
#include "timer.h"
#include "rtc.h"

extern void programm_hinweis_open(const char* titel, const char* z1, const char* z2, const char* z3);
extern void programm_abmelden_jetzt(void);

#define RL_HKLM "HKLM\\SOFTWARE\\Policies\\Win95OS\\System"
#define RL_HKCU "HKCU\\Software\\Policies\\Win95OS\\System"
#define RB_HKLM "HKLM\\SOFTWARE\\Policies\\Win95OS\\Browser"
#define RB_HKCU "HKCU\\Software\\Policies\\Win95OS\\Browser"
#define ZEIT_KEY "HKCU\\Software\\Win95OS\\Bildschirmzeit"

static int dword_wert(const char* pfad, const char* name, uint32_t* v) {
    uint32_t typ = 0, len = 0, w = 0;
    if (reg_wert_lesen(pfad, name, &typ, &w, sizeof w, &len) != REG_OK) return 0;
    if (typ != REG_DWORD || len != 4) return 0;
    *v = w; return 1;
}
static int dword_an(const char* pfad, const char* name) {
    uint32_t v = 0;
    return dword_wert(pfad, name, &v) && v != 0;
}

/* Ebenen einer Richtlinie: 0 = HKLM (alle Konten), 1 = HKCU (angemeldetes Konto, nur Administrator aendert),
 * 2 = nur dieses Konto: HKLM\SOFTWARE\Policies\Win95OS\Konten\<Kontoname>\System bzw. \Browser (nur Administrator aendert).
 * Eine Richtlinie gilt, wenn sie auf einer der Ebenen gesetzt ist. bereich 0 = System, 1 = Browser. */
static const char* ebene_pfad(int bereich, int e) {
    static char kp[2][200];
    if (e == 0) return bereich ? RB_HKLM : RL_HKLM;
    if (e == 1) return bereich ? RB_HKCU : RL_HKCU;
    const char* w = konten_aktueller_benutzer();
    if (!w || !w[0] || strlen(w) > 40) return 0;
    char* d = kp[bereich ? 1 : 0]; int n = 0;
    const char* b = "HKLM\\SOFTWARE\\Policies\\Win95OS\\Konten\\";
    while (*b) d[n++] = *b++;
    while (*w) d[n++] = *w++;
    d[n++] = '\\';
    b = bereich ? "Browser" : "System";
    while (*b) d[n++] = *b++;
    d[n] = 0;
    return d;
}
static int an_ebenen(int bereich, const char* name) {
    for (int e = 0; e < 3; e++) { const char* p = ebene_pfad(bereich, e); if (p && dword_an(p, name)) return 1; }
    return 0;
}

int richtlinie_gesetzt(const char* name) {
    return an_ebenen(0, name);
}

int richtlinie_erlaubt(const char* name) {
    if (!richtlinie_gesetzt(name)) return 1;
    programm_hinweis_open("Richtlinie", "Das ist durch eine Richtlinie gesperrt.",
                          "Ein Administrator kann das im", "Gruppenrichtlinien-Editor aendern.");
    return 0;
}

int richtlinie_browser_erlaubt(const char* name) {
    if (!an_ebenen(1, name)) return 1;
    programm_hinweis_open("Richtlinie", "Das ist durch eine Richtlinie gesperrt.",
                          "Ein Administrator kann das im", "Gruppenrichtlinien-Editor aendern.");
    return 0;
}

static char upper(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

/* Gilt die Einschraenkung fuer dieses Konto? Administratoren (und "Ohne Anmeldung") sind ausgenommen:
 * sonst koennten sie die Werkzeuge nicht mehr starten, mit denen sich eine Richtlinie zuruecknehmen laesst. */
static int nur_standard(void) {
    static uint64_t t = 0; static int v = 0;
    uint64_t j = timer_get_ticks();
    if (t == 0 || j - t > 100) { v = (konten_aktuelle_art() != KONTOART_ADMINISTRATOR); t = j ? j : 1; }
    return v;
}

/* Programmnamen vergleichen: Gross-/Kleinschreibung egal, ".ELF" am Ende egal */
static int prog_gleich(const char* a, const char* b) {
    int la = (int)strlen(a), lb = (int)strlen(b);
    if (la > 4 && upper(a[la - 4]) == '.' && upper(a[la - 3]) == 'E' && upper(a[la - 2]) == 'L' && upper(a[la - 1]) == 'F') la -= 4;
    if (lb > 4 && upper(b[lb - 4]) == '.' && upper(b[lb - 3]) == 'E' && upper(b[lb - 2]) == 'L' && upper(b[lb - 1]) == 'F') lb -= 4;
    if (la != lb) return 0;
    for (int i = 0; i < la; i++) if (upper(a[i]) != upper(b[i])) return 0;
    return 1;
}

/* Listenwert (REG_MULTI_SZ) lesen; liefert Zeiger auf statischen Puffer oder 0 */
static const char* liste_lesen(const char* pfad, const char* name) {
    static char puf[2048];
    uint32_t typ = 0, len = 0;
    if (reg_wert_lesen(pfad, name, &typ, puf, sizeof puf - 2, &len) != REG_OK) return 0;
    if (typ != REG_MULTI_SZ && typ != REG_SZ) return 0;
    puf[len] = 0; puf[len + 1] = 0;
    return puf;
}
static int prog_liste_enthaelt(const char* pfad, const char* name, const char* elf) {
    const char* l = liste_lesen(pfad, name);
    if (!l) return 0;
    for (const char* z = l; *z; z += strlen(z) + 1) if (prog_gleich(z, elf)) return 1;
    return 0;
}

static int prog_in_ebenen(const char* listenname, const char* elf) {
    for (int e = 0; e < 3; e++) { const char* p = ebene_pfad(0, e); if (p && prog_liste_enthaelt(p, listenname, elf)) return 1; }
    return 0;
}

static int hat_anzeige_hinweis;
static int prog_gesperrt_intern(const char* gross) {
    if (prog_in_ebenen("GesperrteProgramme", gross)) { hat_anzeige_hinweis = 0; return 1; }
    if (nur_standard() && richtlinie_gesetzt(RL_NUR_ERLAUBTE_PROGRAMME)) {
        if (!prog_in_ebenen("ErlaubteProgramme", gross)) { hat_anzeige_hinweis = 1; return 1; }
    }
    return 0;
}

/* Die mitgelieferten Spiele (Dateinamen ohne .ELF) */
static int ist_spiel(const char* gross) {
    static const char* const s[] = { "2048", "AMEISEN", "BLOCKDASH", "BREAKOUT", "FAHRZEUG", "FREECELL", "HERZ", "KOMMANDANT", "MINESWEEPER", "SCHACH", "SNAKE", "SOLITAIRE", "SUDOKU", "TETRIS" };
    for (unsigned i = 0; i < sizeof s / sizeof s[0]; i++) if (prog_gleich(gross, s[i])) return 1;
    return 0;
}

int richtlinie_programm_gesperrt(const char* name_oder_pfad) {
    if (!name_oder_pfad) return 0;
    const char* n = name_oder_pfad;
    for (const char* p = name_oder_pfad; *p; p++) if (*p == '\\' || *p == '/') n = p + 1;
    char gross[40]; int i = 0;
    for (; n[i] && i < 39; i++) gross[i] = upper(n[i]);
    gross[i] = 0;
    if (strcmp(gross, "GPEDIT.ELF") == 0) return 0;               /* nie sperren: sonst gaebe es keinen Weg zurueck */
    if (strcmp(gross, "REGEDIT.ELF") == 0 && richtlinie_gesetzt(RL_KEIN_REGEDIT)) return 1;
    if (richtlinie_gesetzt(RL_KEINE_SPIELE) && ist_spiel(gross)) { hat_anzeige_hinweis = 0; return 1; }
    return prog_gesperrt_intern(gross);
}

int richtlinie_programm_erlaubt(const char* anzeigename) {
    if (!anzeigename || !anzeigename[0]) return 1;
    if (!prog_gesperrt_intern(anzeigename)) return 1;
    if (hat_anzeige_hinweis)
        programm_hinweis_open("Richtlinie", "Dieses Programm ist fuer dieses Konto nicht freigegeben.",
                              "Ein Administrator kann das im", "Gruppenrichtlinien-Editor aendern.");
    else
        programm_hinweis_open("Richtlinie", "Das ist durch eine Richtlinie gesperrt.",
                              "Ein Administrator kann das im", "Gruppenrichtlinien-Editor aendern.");
    return 0;
}

int richtlinie_einfacher_desktop(void) {
    static uint64_t t = 0; static int v = 0;
    uint64_t j = timer_get_ticks();
    if (t == 0 || j - t > 100) { v = nur_standard() && richtlinie_gesetzt(RL_EINFACHER_DESKTOP); t = j ? j : 1; }
    return v;
}

/* ───────── Webadressen ───────── */
/* Rechnername (klein geschrieben) aus einer http(s)-Adresse; 0 = keine Netzadresse */
static int host_aus_url(const char* u, char* h, int max) {
    const char* p = u; int n = 0;
    if (!((upper(p[0]) == 'H') && upper(p[1]) == 'T' && upper(p[2]) == 'T' && upper(p[3]) == 'P')) return 0;
    p += 4; if (upper(*p) == 'S') p++;
    if (p[0] != ':' || p[1] != '/' || p[2] != '/') return 0;
    p += 3;
    const char* at = 0;
    for (const char* q = p; *q && *q != '/' && *q != '?' && *q != '#'; q++) if (*q == '@') at = q;
    if (at) p = at + 1;
    while (*p && *p != '/' && *p != '?' && *p != '#' && *p != ':' && n < max - 1) h[n++] = lower(*p++);
    while (n > 0 && h[n - 1] == '.') n--;
    h[n] = 0;
    return n > 0;
}
/* Eintrag der Liste auf einen Rechnernamen verkuerzen (Schema, Pfad, Port weg) und klein schreiben */
static void eintrag_host(const char* e, char* h, int max) {
    char t[160]; int n = 0;
    while (*e == ' ') e++;
    for (; e[n] && n < 159; n++) t[n] = e[n];
    t[n] = 0;
    char url[200]; int k = 0;
    int hat_schema = 0; for (int i = 0; t[i]; i++) if (t[i] == ':' && t[i + 1] == '/' && t[i + 2] == '/') hat_schema = 1;
    if (!hat_schema) { const char* s = "http://"; while (*s) url[k++] = *s++; }
    for (int i = 0; t[i] && k < 190; i++) url[k++] = t[i];
    url[k] = 0;
    if (!host_aus_url(url, h, max)) h[0] = 0;
}
static int host_passt(const char* host, const char* eintrag) {
    int lh = (int)strlen(host), le = (int)strlen(eintrag);
    if (le == 0 || lh < le) return 0;
    if (strcmp(host + (lh - le), eintrag) != 0) return 0;
    return lh == le || host[lh - le - 1] == '.';
}
static int web_liste_passt(const char* name, const char* host) {
    for (int ebene = 0; ebene < 3; ebene++) {
        const char* p = ebene_pfad(1, ebene); if (!p) continue;
        const char* l = liste_lesen(p, name);
        if (!l) continue;
        for (const char* z = l; *z; z += strlen(z) + 1) { char e[128]; eintrag_host(z, e, sizeof e); if (e[0] && host_passt(host, e)) return 1; }
    }
    return 0;
}

int richtlinie_webseite_erlaubt(const char* url, int zeige_hinweis) {
    char host[128];
    if (!url || !host_aus_url(url, host, sizeof host)) return 1;   /* lokale Seiten und Dateien sind nicht betroffen */
    int ok = 1;
    if (web_liste_passt("GesperrteWebseiten", host)) ok = 0;
    else if (an_ebenen(1, RL_NUR_ERLAUBTE_WEBSEITEN)) {
        if (!web_liste_passt("ErlaubteWebseiten", host)) ok = 0;
    }
    if (!ok && zeige_hinweis)
        programm_hinweis_open("Richtlinie", "Diese Webseite ist durch eine Richtlinie nicht freigegeben.",
                              "Ein Administrator kann das im", "Gruppenrichtlinien-Editor aendern.");
    return ok;
}

/* ───────── Bildschirmzeit ─────────
 * Pro Konto (HKCU\Software\Win95OS\Bildschirmzeit: Datum, Sekunden). Gezaehlt wird die Zeit der angemeldeten Sitzung
 * dieses Kontos, solange eine Grenze gesetzt ist. 5 Minuten vor Ablauf und bei Ablauf erscheint ein Hinweis; nach Ablauf
 * wird nach 10 Sekunden abgemeldet. Ein Administrator ist ausgenommen und kann die Grenze im Gruppenrichtlinien-Editor aendern. */
static uint64_t z_letzt = 0; static uint32_t z_sek = 0; static uint32_t z_datum = 0; static uint32_t z_gespeichert = 0;
static int z_warn5 = 0, z_aus = 0; static uint64_t z_abmelden_um = 0; static char z_konto[48];

static uint32_t heute_datum(void) { struct rtc_time r; rtc_read(&r); return (uint32_t)r.year * 10000u + (uint32_t)r.month * 100u + r.day; }
static void zeit_speichern(void) {
    reg_key_erstellen("HKCU\\Software\\Win95OS"); reg_key_erstellen(ZEIT_KEY);
    reg_wert_setzen(ZEIT_KEY, "Datum", REG_DWORD, &z_datum, 4);
    reg_wert_setzen(ZEIT_KEY, "Sekunden", REG_DWORD, &z_sek, 4);
    z_gespeichert = z_sek;
}
/* ───────── Nutzungszeit (NutzungBisUhr) ─────────
 * Ab der eingestellten Stunde (12..23) bis 6 Uhr morgens ist die Nutzung fuer Standard-/Gastkonten gesperrt:
 * 5 Minuten vorher ein Hinweis, dann Hinweis und nach 10 Sekunden Abmeldung. Wer sich in der Sperrzeit anmeldet,
 * wird nach dem Hinweis ebenso wieder abgemeldet. Die genaueste Ebene gewinnt (Konto, Benutzer, Computer). */
static int n_warn = 0, n_aus = 0; static uint64_t n_abmelden_um = 0;
static void nutzungszeit_pruefen(uint64_t jetzt) {
    const char* wer = konten_aktueller_benutzer();
    if (!wer[0] || !nur_standard()) { n_aus = 0; n_warn = 0; return; }
    uint32_t grenze = 0;
    for (int e = 2; e >= 0 && grenze == 0; e--) { const char* p = ebene_pfad(0, e); uint32_t v = 0; if (p && dword_wert(p, RL_NUTZUNG_BIS_UHR, &v)) grenze = v; }
    if (grenze < 12 || grenze > 23) { n_aus = 0; n_warn = 0; return; }
    struct rtc_time t; rtc_read(&t);
    int sperre = ((uint32_t)t.hours >= grenze || t.hours < 6);
    if (sperre) {
        if (!n_aus) {
            n_aus = 1; n_abmelden_um = jetzt + 1000;
            programm_hinweis_open("Nutzungszeit", "Die erlaubte Nutzungszeit ist vorbei.",
                                  "Das Konto wird in 10 Sekunden abgemeldet.", "Ein Administrator kann die Zeit aendern.");
        } else if (n_abmelden_um && jetzt >= n_abmelden_um) { n_abmelden_um = 0; n_aus = 0; n_warn = 0; programm_abmelden_jetzt(); }
    } else {
        n_aus = 0;
        if ((uint32_t)t.hours + 1 == grenze && t.minutes >= 55) {
            if (!n_warn) { n_warn = 1; programm_hinweis_open("Nutzungszeit", "In 5 Minuten endet die erlaubte Nutzungszeit.", "", ""); }
        } else n_warn = 0;
    }
}

void bildschirmzeit_tick(void) {
    uint64_t jetzt = timer_get_ticks();
    if (z_letzt == 0) { z_letzt = jetzt ? jetzt : 1; return; }
    if (jetzt - z_letzt < 100) return;                           /* hoechstens einmal pro Sekunde */
    uint32_t vergangen = (uint32_t)((jetzt - z_letzt) / 100); z_letzt += (uint64_t)vergangen * 100;
    if (vergangen > 5) vergangen = 5;                            /* Zeit, in der das System schlief, nicht anrechnen */
    nutzungszeit_pruefen(jetzt);

    const char* wer = konten_aktueller_benutzer();
    if (!wer[0] || !nur_standard()) { z_konto[0] = 0; return; }
    uint32_t grenze = 0;   /* die genaueste Ebene gewinnt: Konto, dann Benutzer, dann Computer */
    for (int e = 2; e >= 0 && grenze == 0; e--) { const char* p = ebene_pfad(0, e); uint32_t v = 0; if (p && dword_wert(p, RL_BILDSCHIRMZEIT, &v)) grenze = v; }
    if (grenze == 0) { z_konto[0] = 0; return; }

    if (strcmp(z_konto, wer) != 0) {                             /* neue Sitzung: gespeicherten Stand laden */
        int i = 0; while (wer[i] && i < 47) { z_konto[i] = wer[i]; i++; } z_konto[i] = 0;
        uint32_t d = 0, s = 0; dword_wert(ZEIT_KEY, "Datum", &d); dword_wert(ZEIT_KEY, "Sekunden", &s);
        z_datum = heute_datum(); z_sek = (d == z_datum) ? s : 0; z_gespeichert = z_sek; z_warn5 = 0; z_aus = 0; z_abmelden_um = 0;
    }
    uint32_t heute = heute_datum();
    if (heute != z_datum) { z_datum = heute; z_sek = 0; z_warn5 = 0; z_aus = 0; z_abmelden_um = 0; zeit_speichern(); }
    z_sek += vergangen;
    if (z_sek >= z_gespeichert + 60 || (z_aus == 0 && z_sek >= grenze * 60u)) zeit_speichern();

    uint32_t rest = (z_sek >= grenze * 60u) ? 0 : grenze * 60u - z_sek;
    if (rest == 0) {
        if (!z_aus) {
            z_aus = 1; z_abmelden_um = jetzt + 1000;
            programm_hinweis_open("Bildschirmzeit", "Die Bildschirmzeit fuer heute ist aufgebraucht.",
                                  "Das Konto wird in 10 Sekunden abgemeldet.", "Ein Administrator kann die Grenze aendern.");
        } else if (z_abmelden_um && jetzt >= z_abmelden_um) { z_abmelden_um = 0; z_aus = 0; zeit_speichern(); programm_abmelden_jetzt(); z_konto[0] = 0; }
    } else if (rest <= 300 && !z_warn5) {
        z_warn5 = 1;
        programm_hinweis_open("Bildschirmzeit", "Noch etwa 5 Minuten Bildschirmzeit fuer heute.", "", "");
    }
}
