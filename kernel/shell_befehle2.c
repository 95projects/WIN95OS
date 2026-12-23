/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "monitore.h"
#include <stdint.h>
#include "string.h"
#include "vfs.h"
#include "rtc.h"
#include "timer.h"
#include "task.h"
#include "pmm.h"
#include "heap.h"
#include "cpuid.h"
#include "smp.h"
#include "konten.h"
#include "version.h"
#include "zeitabgleich.h"
#include "cpu_leistung.h"

/*
 * Weitere Eingabeaufforderungs-Befehle (Nov 2026), angelehnt an die Windows-Namen:
 *   shutdown /s|/r|/l|/h [/t sek] | /a   Herunterfahren, Neustart, Abmelden, Standby; /a bricht ab
 *   date [JJJJ-MM-TT]   time [HH:MM[:SS]] | time /sync
 *   whoami  uptime  mem  systeminfo
 *   tasklist  taskkill <nr|name>
 *   tree [pfad]  find "text" <datei>
 * Nutzt nur, was es schon gibt: die Beenden-Wege aus programme.c (Profil sichern, Klang),
 * rtc_write wie das Uhr-Applet, task_kill wie der Task-Manager (Tasks 0/1 geschuetzt),
 * vfs_opendir/readdir wie "dir". Ausgabe ueber die exportierten Shell-Funktionen.
 */

extern void shell_ausgabe(const char* t);
extern void shell_ausgabe_zeile(const char* t);
extern void shell_pfad_aufloesen(const char* name, char* out);
extern void programm_herunterfahren_jetzt(void);
extern void programm_standby_jetzt(void);
extern void programm_abmelden_jetzt(void);
extern void programm_neustart_jetzt(void);

#define A shell_ausgabe
#define Z shell_ausgabe_zeile

static void zahl(uint64_t v) {
    char r[24]; int n = 0;
    if (!v) r[n++] = '0';
    while (v && n < 23) { r[n++] = (char)('0' + v % 10); v /= 10; }
    char o[24]; int p = 0;
    while (n) o[p++] = r[--n];
    o[p] = 0; A(o);
}
static void zwei(int v) { char o[3] = { (char)('0' + (v / 10) % 10), (char)('0' + v % 10), 0 }; A(o); }
static int ist_ziffer(char c) { return c >= '0' && c <= '9'; }
static int zahl_lesen(const char** s, int stellen) {
    int v = 0, n = 0;
    while (ist_ziffer(**s) && n < stellen) { v = v * 10 + (**s - '0'); (*s)++; n++; }
    return n ? v : -1;
}
static const char* leer_weg(const char* s) { while (s && (*s == ' ' || *s == '\t')) s++; return s; }

/* ─── shutdown ─── */
static int g_sd_aktion = -1;        /* 0 aus, 1 neu, 2 abmelden, 3 standby */
static uint64_t g_sd_zeit = 0;      /* timer-Ticks */
static uint64_t g_sd_letzte_meldung = 0;

static const char* sd_name(int a) {
    return a == 0 ? "heruntergefahren" : a == 1 ? "neu gestartet" : a == 2 ? "abgemeldet" : "in den Standby geschickt";
}
static void sd_ausfuehren(int a) {
    g_sd_aktion = -1;
    if (a == 0) programm_herunterfahren_jetzt();
    else if (a == 1) programm_neustart_jetzt();
    else if (a == 2) programm_abmelden_jetzt();
    else programm_standby_jetzt();
}

static void cmd_shutdown(const char* arg) {
    int aktion = -1, sek = -1, abbruch = 0;
    for (const char* s = leer_weg(arg); s && *s; s = leer_weg(s)) {
        if ((s[0] == '/' || s[0] == '-') && s[1]) {
            char c = s[1]; if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
            s += 2;
            if (c == 's') aktion = 0;
            else if (c == 'r') aktion = 1;
            else if (c == 'l') aktion = 2;
            else if (c == 'h') aktion = 3;
            else if (c == 'a') abbruch = 1;
            else if (c == '?') aktion = -2;
            else if (c == 't') { s = leer_weg(s); sek = zahl_lesen(&s, 5); if (sek < 0) { Z("Nach /t gehoert eine Zahl (Sekunden)."); return; } }
            else { Z("Unbekannte Option. Siehe: shutdown /?"); return; }
        } else { Z("Unbekannte Angabe. Siehe: shutdown /?"); return; }
        while (*s && *s != ' ') s++;
    }
    if (abbruch) {
        if (g_sd_aktion < 0) Z("Es ist nichts geplant.");
        else { g_sd_aktion = -1; Z("Geplantes Herunterfahren/Neustarten abgebrochen."); }
        return;
    }
    if (aktion < 0) {
        Z("shutdown /s [/t sek]   Herunterfahren (ohne /t: sofort)");
        Z("shutdown /r [/t sek]   Neu starten");
        Z("shutdown /l            Abmelden");
        Z("shutdown /h            Standby (Ruhezustand)");
        Z("shutdown /a            Geplantes Herunterfahren abbrechen");
        Z("Ungespeicherte Daten in offenen Programmen gehen verloren.");
        return;
    }
    if (sek <= 0 || aktion >= 2) { sd_ausfuehren(aktion); return; }
    g_sd_aktion = aktion;
    g_sd_zeit = timer_get_ticks() + (uint64_t)sek * 100ULL;
    g_sd_letzte_meldung = timer_get_ticks();
    A("Win95OS wird in "); zahl((uint64_t)sek); A(" Sekunden "); A(sd_name(aktion)); Z(".");
    Z("Abbrechen mit: shutdown /a");
}

/* Aus der Hauptschleife (kernel.c). */
void shell_befehle_tick(void) {
    if (g_sd_aktion < 0) return;
    uint64_t jetzt = timer_get_ticks();
    if (jetzt >= g_sd_zeit) { sd_ausfuehren(g_sd_aktion); return; }
    uint64_t rest = (g_sd_zeit - jetzt + 99) / 100;
    if ((rest == 10 || rest == 3) && jetzt - g_sd_letzte_meldung > 150) {
        g_sd_letzte_meldung = jetzt;
        A("Noch "); zahl(rest); A(" Sekunden, dann wird Win95OS "); A(sd_name(g_sd_aktion)); Z(". (shutdown /a)");
    }
}

/* ─── date / time ─── */
static void datum_zeigen(const struct rtc_time* t) { zahl(t->year); A("-"); zwei(t->month); A("-"); zwei(t->day); }
static void zeit_zeigen(const struct rtc_time* t) { zwei(t->hours); A(":"); zwei(t->minutes); A(":"); zwei(t->seconds); }

static void cmd_date(const char* arg) {
    struct rtc_time t; rtc_read(&t);
    arg = leer_weg(arg);
    if (!arg || !*arg) { A("Datum: "); datum_zeigen(&t); Z(""); Z("Neues Datum setzen: date JJJJ-MM-TT"); return; }
    const char* s = arg;
    int j = zahl_lesen(&s, 4); if (*s == '-') s++;
    int m = zahl_lesen(&s, 2); if (*s == '-') s++;
    int d = zahl_lesen(&s, 2);
    if (j < 2000 || m < 1 || d < 1 || *leer_weg(s)) { Z("Format: date JJJJ-MM-TT  (z.B. date 2026-11-15)"); return; }
    t.year = (uint16_t)j; t.month = (uint8_t)m; t.day = (uint8_t)d;
    if (rtc_write(&t) != 0) { Z("Datum unplausibel - nicht uebernommen."); return; }
    rtc_read(&t); A("Datum jetzt: "); datum_zeigen(&t); Z("");
    if (zeitabgleich_an()) Z("Hinweis: Der automatische Zeitabgleich stellt die Uhr beim naechsten Abgleich zurueck.");
}

static void cmd_time(const char* arg) {
    struct rtc_time t; rtc_read(&t);
    arg = leer_weg(arg);
    if (!arg || !*arg) {
        A("Uhrzeit: "); zeit_zeigen(&t); Z("");
        A("Automatischer Abgleich: "); Z(zeitabgleich_an() ? "an" : "aus (Uhr-Applet oder: time /sync)");
        if (zeitabgleich_an() && zeitabgleich_status()[0]) Z(zeitabgleich_status());
        Z("Neue Uhrzeit setzen: time HH:MM[:SS]");
        return;
    }
    if ((arg[0] == '/' || arg[0] == '-') && (arg[1] == 's' || arg[1] == 'S')) {
        if (!zeitabgleich_an()) { zeitabgleich_setzen(1); Z("Automatischer Abgleich eingeschaltet, Abgleich laeuft (Status: time)."); }
        else { zeitabgleich_setzen(1); Z("Abgleich laeuft (Status: time)."); }
        return;
    }
    const char* s = arg;
    int h = zahl_lesen(&s, 2); if (*s == ':') s++;
    int mi = zahl_lesen(&s, 2); int se = 0;
    if (*s == ':') { s++; se = zahl_lesen(&s, 2); }
    if (h < 0 || mi < 0 || se < 0 || *leer_weg(s)) { Z("Format: time HH:MM[:SS]  (z.B. time 14:30)"); return; }
    t.hours = (uint8_t)h; t.minutes = (uint8_t)mi; t.seconds = (uint8_t)se;
    if (rtc_write(&t) != 0) { Z("Uhrzeit unplausibel - nicht uebernommen."); return; }
    rtc_read(&t); A("Uhrzeit jetzt: "); zeit_zeigen(&t); Z("");
    if (zeitabgleich_an()) Z("Hinweis: Der automatische Zeitabgleich stellt die Uhr beim naechsten Abgleich zurueck.");
}

/* ─── whoami / uptime / mem / systeminfo ─── */
static void laufzeit(void) {
    uint64_t s = timer_get_ticks() / 100ULL;
    uint64_t tage = s / 86400; s %= 86400;
    if (tage) { zahl(tage); A(tage == 1 ? " Tag, " : " Tage, "); }
    zwei((int)(s / 3600)); A(":"); zwei((int)((s / 60) % 60)); A(":"); zwei((int)(s % 60));
}
static void speicher(void) {
    uint64_t ges = pmm_ram_pages() * 4096ULL, frei = pmm_free_pages() * 4096ULL;
    A("Arbeitsspeicher: "); zahl(ges >> 20); A(" MB, frei "); zahl(frei >> 20); Z(" MB");
    A("Kernel-Heap: "); zahl(heap_total_bytes() >> 20); A(" MB, frei "); zahl(heap_free_bytes() >> 20); Z(" MB");
}

static void cmd_systeminfo(void) {
    A("Betriebssystem: Win95OS "); Z(WIN95OS_VERSION);
    A("Angemeldet: "); { const char* w = konten_aktueller_benutzer(); Z(w[0] ? w : "(niemand)"); }
    A("Prozessor: "); A(cpuid_hersteller()); A(" "); Z(cpuid_modell());
    A("Kerne: "); zahl(cpuid_kerne()); A(" laut CPUID, von Win95OS genutzt: "); zahl((uint64_t)smp_kern_anzahl()); Z("");
    { char tz[128]; cpu_leistung_details(tz, sizeof tz); Z(tz); }
    A("Umgebung: "); Z(cpuid_umgebung_text());
    speicher();
    struct rtc_time t; rtc_read(&t);
    A("Datum/Uhrzeit: "); datum_zeigen(&t); A(" "); zeit_zeigen(&t);
    A(zeitabgleich_an() ? " (automatischer Abgleich an)" : " (automatischer Abgleich aus)"); Z("");
    A("Laufzeit seit dem Start: "); laufzeit(); Z("");
}

/* ─── tasklist / taskkill ─── */
static const char* zustand(int s) {
    switch (s) {
    case TASK_STATE_READY: return "bereit";
    case TASK_STATE_RUNNING: return "laeuft";
    case TASK_STATE_BLOCKED: return "wartet";
    case TASK_STATE_ZOMBIE: return "beendet";
    }
    return "?";
}
static void cmd_tasklist(void) {
    Z("Nr   Name                            Zustand");
    Z("---- ------------------------------- -------");
    int n = 0;
    for (int i = 0; i < TASK_MAX; i++) {
        struct task* t = task_get_by_index(i);
        if (!t || t->state == TASK_STATE_FREE) continue;
        char z[80]; int p = 0;
        char r[8]; int k = 0; int v = i; if (!v) r[k++] = '0'; while (v) { r[k++] = (char)('0' + v % 10); v /= 10; }
        while (k) z[p++] = r[--k];
        while (p < 5) z[p++] = ' ';
        for (int j = 0; t->name[j] && j < 31; j++) z[p++] = t->name[j];
        while (p < 37) z[p++] = ' ';
        const char* zu = t->ist_idle ? "Leerlauf" : zustand(t->state);
        while (*zu) z[p++] = *zu++;
        z[p] = 0; Z(z);
        n++;
    }
    zahl((uint64_t)n); Z(" Tasks. Beenden: taskkill <Nr> oder taskkill <Name>");
}

static void cmd_taskkill(const char* arg) {
    arg = leer_weg(arg);
    if (!arg || !*arg) { Z("Syntax: taskkill <Nr> | taskkill <Name>   (Liste: tasklist)"); return; }
    int nr = -1;
    if (ist_ziffer(arg[0])) { const char* s = arg; nr = zahl_lesen(&s, 3); if (*leer_weg(s)) nr = -1; }
    if (nr < 0) {
        for (int i = 0; i < TASK_MAX; i++) {
            struct task* t = task_get_by_index(i);
            if (!t || t->state == TASK_STATE_FREE) continue;
            const char* a = t->name; const char* b = arg; int gleich = 1;
            for (; *a || *b; a++, b++) {
                char x = *a, y = *b;
                if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
                if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
                if (x != y) { gleich = 0; break; }
            }
            if (gleich) { nr = i; break; }
        }
        if (nr < 0) { A("Keine Task mit dem Namen \""); A(arg); Z("\" (Liste: tasklist)."); return; }
    }
    struct task* t = task_get_by_index(nr);
    if (!t || t->state == TASK_STATE_FREE) { Z("Diese Nummer ist nicht belegt (Liste: tasklist)."); return; }
    if (nr <= 1 || t->ist_idle) { Z("Diese Task gehoert zum Kern des Systems und laesst sich nicht beenden."); return; }
    if (nr == task_current_id()) { Z("Die Eingabeaufforderung kann sich nicht selbst beenden (dafuer: exit)."); return; }
    char name[32]; memcpy(name, t->name, sizeof name); name[31] = 0;
    task_kill(nr);
    t = task_get_by_index(nr);
    if (t && t->state != TASK_STATE_FREE && t->state != TASK_STATE_ZOMBIE) {
        A("Task "); zahl((uint64_t)nr); A(" ("); A(name); Z(") laeuft gerade auf einem anderen Kern und wurde nicht beendet. Bitte erneut versuchen.");
    } else { A("Task "); zahl((uint64_t)nr); A(" ("); A(name); Z(") beendet."); }
}

/* ─── tree ─── */
static int g_tree_n;
static void tree_ebene(const char* pfad, char* einr, int tiefe) {
    if (tiefe > 12 || g_tree_n > 2000) return;
    int dh = vfs_opendir(pfad);
    if (dh < 0) return;
    struct vfs_dirent e;
    /* Unterordner merken (das Verzeichnis darf waehrend der Rekursion nicht offen bleiben) */
    char liste[32][64]; int n = 0;
    while (vfs_readdir(dh, &e) == 0) {
        if (!(e.attributes & VFS_ATTR_DIRECTORY)) continue;
        if (e.name[0] == '.' && (!e.name[1] || (e.name[1] == '.' && !e.name[2]))) continue;
        if (n < 32) { int i = 0; while (e.name[i] && i < 63) { liste[n][i] = e.name[i]; i++; } liste[n][i] = 0; n++; }
    }
    vfs_closedir(dh);
    int el = (int)strlen(einr);
    for (int i = 0; i < n; i++) {
        int letzter = i == n - 1;
        A(einr); A(letzter ? "\\---" : "+---"); Z(liste[i]);
        g_tree_n++;
        char unter[260]; int pl = (int)strlen(pfad), ll = (int)strlen(liste[i]);
        if (pl + ll + 2 >= (int)sizeof unter) continue;
        memcpy(unter, pfad, (size_t)pl);
        if (pl && unter[pl - 1] != '\\') unter[pl++] = '\\';
        memcpy(unter + pl, liste[i], (size_t)ll + 1);
        if (el + 5 < 120) {
            memcpy(einr + el, letzter ? "    " : "|   ", 5);
            tree_ebene(unter, einr, tiefe + 1);
            einr[el] = 0;
        }
    }
}
static void cmd_tree(const char* arg) {
    char pfad[260];
    arg = leer_weg(arg);
    shell_pfad_aufloesen(arg && *arg ? arg : "", pfad);
    { int l = (int)strlen(pfad); while (l > 3 && pfad[l - 1] == '\\') pfad[--l] = 0; }
    int dh = vfs_opendir(pfad);
    if (dh < 0) { A("Ordner nicht gefunden: "); Z(pfad); return; }
    vfs_closedir(dh);
    Z(pfad);
    char einr[128] = "";
    g_tree_n = 0;
    tree_ebene(pfad, einr, 0);
    if (g_tree_n == 0) Z("(keine Unterordner)");
    else if (g_tree_n > 2000) Z("... (abgekuerzt)");
}

/* ─── find "text" datei ─── */
static void cmd_find(const char* arg) {
    arg = leer_weg(arg);
    if (!arg || *arg != '"') { Z("Syntax: find \"text\" <datei>   (Gross-/Kleinschreibung egal)"); return; }
    const char* e = arg + 1; while (*e && *e != '"') e++;
    if (!*e) { Z("Der Suchtext braucht ein schliessendes \"."); return; }
    char such[96]; int sl = (int)(e - arg - 1); if (sl > 95) sl = 95; memcpy(such, arg + 1, (size_t)sl); such[sl] = 0;
    for (int i = 0; i < sl; i++) if (such[i] >= 'A' && such[i] <= 'Z') such[i] = (char)(such[i] + 32);
    const char* dn = leer_weg(e + 1);
    if (!*dn || !sl) { Z("Syntax: find \"text\" <datei>"); return; }
    char pfad[260]; shell_pfad_aufloesen(dn, pfad);
    int fd = vfs_open(pfad);
    if (fd < 0) { A("Datei nicht gefunden: "); Z(dn); return; }
    A("---------- "); Z(pfad);
    static char zeile[512]; int zl = 0, treffer = 0, nr = 1;
    char buf[512]; int n;
    int ende = 0;
    while (!ende) {
        n = vfs_read(fd, buf, sizeof buf);
        if (n <= 0) { ende = 1; n = 0; }
        for (int i = 0; i <= n; i++) {
            int zeilenende = (i == n) ? ende : (buf[i] == '\n');
            if (i == n && !ende) break;
            if (!zeilenende) { if (buf[i] != '\r' && zl < (int)sizeof zeile - 1) zeile[zl++] = buf[i]; continue; }
            zeile[zl] = 0;
            /* ohne Gross/Klein suchen */
            for (int a = 0; a + sl <= zl; a++) {
                int g = 1;
                for (int b = 0; b < sl; b++) { char c = zeile[a + b]; if (c >= 'A' && c <= 'Z') c = (char)(c + 32); if (c != such[b]) { g = 0; break; } }
                if (g) { A("["); zahl((uint64_t)nr); A("] "); Z(zeile); treffer++; break; }
            }
            zl = 0; nr++;
            if (treffer >= 500) { ende = 1; break; }
        }
    }
    vfs_close(fd);
    zahl((uint64_t)treffer); Z(treffer == 1 ? " Zeile gefunden." : " Zeilen gefunden.");
}

/* 1 = Befehl gehoerte hierher. */
int shell_befehle2(const char* cmd, const char* arg) {
    if (strcmp(cmd, "shutdown") == 0) { cmd_shutdown(arg); return 1; }
    if (strcmp(cmd, "date") == 0) { cmd_date(arg); return 1; }
    if (strcmp(cmd, "time") == 0) { cmd_time(arg); return 1; }
    if (strcmp(cmd, "whoami") == 0) { const char* w = konten_aktueller_benutzer(); Z(w[0] ? w : "(niemand angemeldet)"); return 1; }
    if (strcmp(cmd, "uptime") == 0) { A("Laufzeit seit dem Start: "); laufzeit(); Z(""); return 1; }
    if (strcmp(cmd, "mem") == 0) { speicher(); return 1; }
    if (strcmp(cmd, "bildschirme") == 0) {
        int n = monitore_zahl();
        if (arg && arg[0] == 'h' && arg[1] == 'a' && arg[2] == 'u' && arg[3] == 'p' && arg[4] == 't') {      /* bildschirme haupt <Nummer>: wirkt nach dem Neustart */
            const char* a = arg + 5; while (*a == ' ') a++;
            int nr = 0; while (*a >= '0' && *a <= '9') nr = nr * 10 + (*a++ - '0');
            if (nr < 1 || nr > n) { Z("Verwendung: bildschirme haupt <Nummer> (Nummern wie in der Liste)"); return 1; }
            if (monitore_haupt_speichern(monitor_platz_nummer(nr - 1)) == 0) Z("Gespeichert. Gilt nach dem Neustart."); else Z("Speichern fehlgeschlagen.");
            return 1;
        }
        zahl((uint64_t)n); Z(n == 1 ? " Bildschirm" : " Bildschirme (erweiterter Desktop)");
        for (int i = 0; i < n; i++) {
            const struct monitor* m = monitor_hole(i);
            A("  "); zahl((uint64_t)(i + 1)); A(i == 0 ? " (Haupt): " : ": ");
            zahl(m->breite); A("x"); zahl(m->hoehe); A(" bei "); zahl((uint64_t)m->x); A(","); zahl((uint64_t)m->y); Z("");
        }
        return 1;
    }
    if (strcmp(cmd, "systeminfo") == 0) { cmd_systeminfo(); return 1; }
    if (strcmp(cmd, "tasklist") == 0) { cmd_tasklist(); return 1; }
    if (strcmp(cmd, "taskkill") == 0) { cmd_taskkill(arg); return 1; }
    if (strcmp(cmd, "tree") == 0) { cmd_tree(arg); return 1; }
    if (strcmp(cmd, "find") == 0 || strcmp(cmd, "findstr") == 0) { cmd_find(arg); return 1; }
    return 0;
}
