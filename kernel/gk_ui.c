/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * gk_ui.c — Fenster "Geraeteverschluesselung" (aus Festplatten > Verschluesselung...).
 * Arbeitet an EINER Partition (die in der Festplattenverwaltung gewaehlte). Kern: gkcore.h, Anbindung: geraetekrypto.c.
 * Alles ist freiwillig; jede folgenreiche Aktion fragt in diesem Fenster nach. Technik steht hinter "Details >>".
 */
#include "geraetekrypto.h"
#include "gkcore.h"
#include "sprache.h"
#include "diskpart_backend.h"
#include "programme.h"
#include "wm.h"
#include "framebuffer.h"
#include "font.h"
#include "widgets.h"
#include "string.h"
#include "vfs.h"
#include "tresor.h"

#define GW 560
#define GH 430

enum { P_STATUS, P_EINR, P_WIEDER, P_ENTSP, P_KWAEND, P_ENTSCHL, P_DATEI, P_TRESOR_NEU };
static int g_tr_mb = 256;
enum { R_KW, R_WIEDER, R_DATEI };

static int g_win = -1;
WM_ID_REG(g_win)
static struct dp_platte g_platte;
static uint64_t g_start, g_ende;
static int g_seite, g_details, g_punkt;
static struct wg_textfeld tf1, tf2, tfp;
static int g_aktiv_feld;                 /* 0 tf1, 1 tf2, 2 tfp */
static int g_datei_an, g_gesichert, g_wieder_modus;
static char g_wieder[56];
static char g_msg[120];
static int g_dirty_job;

static void app(char* d, const char* s, int max) { int n = (int)strlen(d), i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }
static void app_u(char* d, uint64_t v, int max) { char t[24]; int l = 0; if (!v) t[l++] = '0'; while (v) { t[l++] = (char)('0' + v % 10); v /= 10; } char o[24]; int p = 0; while (l) o[p++] = t[--l]; o[p] = 0; app(d, o, max); }
static void msg(const char* a) { g_msg[0] = 0; app(g_msg, a, sizeof g_msg); }
static void groesse(char* d, uint64_t sek, int max) { uint64_t mb = sek / 2048; if (mb < 10240) { app_u(d, mb, max); app(d, " MB", max); } else { uint64_t z = mb * 10 / 1024; app_u(d, z / 10, max); app(d, ".", max); app_u(d, z % 10, max); app(d, " GB", max); } }

static char lw_jetzt(void) {
    char l[32]; int n = vfs_laufwerke_auflisten(l, (int)sizeof l);
    for (int i = 0; i < n; i++) if (vfs_laufwerk_ata_drive(l[i]) == g_platte.drive && vfs_laufwerk_partition_lba(l[i]) == (int64_t)g_start) return l[i];
    return 0;
}
static char frei_lw(void) { for (char c = 'D'; c <= 'Z'; c++) if (!vfs_laufwerk_gemountet(c)) return c; return 0; }
static uint64_t g_sek(void) { return g_ende - g_start + 1; }
static struct gk_status status(void) { return gk_k_status(g_platte.drive, (uint32_t)g_start, g_sek()); }

static const char* fehler_text(int r) {
    switch (r) {
        case GK_E_FALSCH: return "Kennwort oder Schluessel stimmt nicht.";
        case GK_E_KEIN_KOPF: return "Auf dieser Partition gibt es keine Verschluesselung.";
        case GK_E_PLATZ: return "Kein freier Platz vor der FAT (FAT32: Sektoren 16-24 sind belegt; exFAT: die FAT beginnt direkt hinter dem Bootbereich).";
        case GK_E_FORMAT: return "Die Partition ist weder FAT32 (mind. 32 reservierte Sektoren) noch exFAT.";
        case GK_E_KLEIN: return "Die Partition ist zu klein.";
        case GK_E_IO: return "Lese-/Schreibfehler auf dem Datentraeger.";
        case GK_E_KOPF_DEFEKT: return "Der Verschluesselungskopf ist beschaedigt.";
        default: return "Nicht moeglich (falscher Zustand).";
    }
}

/* ───────── Dateien ───────── */
static int datei_lesen(const char* pfad, uint8_t* buf, int max) {
    int fd = vfs_open(pfad); if (fd < 0) return -1;
    int n = vfs_read(fd, buf, (size_t)max); vfs_close(fd);
    return n;
}
static int datei_schreiben(const char* pfad, const void* d, int n) {
    vfs_delete(pfad);
    if (vfs_create(pfad) != 0) return -1;
    int fd = vfs_open(pfad); if (fd < 0) return -1;
    int w = vfs_write(fd, d, (size_t)n); vfs_close(fd);
    return w == n ? 0 : -1;
}
static void zufall(uint8_t* b, int n) {            /* Zufallsbytes fuer Schluesseldatei: SHA-Pool aus geraetekrypto.c ueber gk_k_wieder-Aehnliches nicht moeglich -> eigene Quelle */
    gk_zufall_aussen(b, n);
}

/* ───────── Seiten wechseln ───────── */
static void felder_leeren(void) {
    wg_textfeld_init(&tf1, ""); wg_textfeld_init(&tf2, ""); wg_textfeld_init(&tfp, "");
    tf1.maskiert = 0; tf2.maskiert = 0;
    g_aktiv_feld = 0; tf1.aktiv = 1; tf2.aktiv = 0; tfp.aktiv = 0;
}
static void zu_seite(int s) { g_seite = s; felder_leeren(); g_msg[0] = 0; g_gesichert = 0; wm_mark_dirty(); }
static void fokus(int f) { g_aktiv_feld = f; tf1.aktiv = f == 0; tf2.aktiv = f == 1; tfp.aktiv = f == 2; }

/* ───────── Aktionen ───────── */
static void nach_entsperren(const char* kopf) {
    char lw = lw_jetzt();
    struct gk_status st = status();
    msg(kopf);
    if (st.code == GK_ST_VERSCHL_UNTERBR || st.code == GK_ST_ENTSCHL_UNTERBR) {
        int r = st.code == GK_ST_VERSCHL_UNTERBR ? gk_k_job_starten(g_platte.drive, (uint32_t)g_start) : gk_k_entschluesseln(g_platte.drive, (uint32_t)g_start);
        if (r == 0) msg(st.code == GK_ST_VERSCHL_UNTERBR ? "Verschluesselung wird fortgesetzt." : "Entschluesselung wird fortgesetzt.");
        else msg(fehler_text(r));
        return;
    }
    if (!lw) {
        char c = frei_lw(); char m[100];
        if (c && dpb_assign(&g_platte, g_start, c, m, sizeof m)) { g_msg[0] = 0; app(g_msg, "Entsperrt und als Laufwerk ", sizeof g_msg); char t[3] = { c, ':', 0 }; app(g_msg, t, sizeof g_msg); app(g_msg, " eingehaengt.", sizeof g_msg); }
        else { g_msg[0] = 0; app(g_msg, "Entsperrt. Einhaengen: ", sizeof g_msg); app(g_msg, c ? m : "kein freier Buchstabe", sizeof g_msg); }
    }
}

static void tun_entsperren(void) {
    int r;
    if (g_punkt == R_KW) r = gk_k_entsperren_kennwort(g_platte.drive, (uint32_t)g_start, g_sek(), tf1.text);
    else if (g_punkt == R_WIEDER) r = gk_k_entsperren_wieder(g_platte.drive, (uint32_t)g_start, g_sek(), tf1.text);
    else {
        static uint8_t buf[4096];
        int n = datei_lesen(tf1.text, buf, sizeof buf);
        if (n <= 0) { msg("Die Schluesseldatei laesst sich nicht lesen."); wm_mark_dirty(); return; }
        r = gk_k_entsperren_datei(g_platte.drive, (uint32_t)g_start, g_sek(), buf, (uint32_t)n);
    }
    if (r != 0) { msg(fehler_text(r)); wm_mark_dirty(); return; }
    int seite = g_seite; (void)seite;
    zu_seite(P_STATUS);
    nach_entsperren("Entsperrt.");
    wm_mark_dirty();
}

static int kennwort_ok(void) {
    if (tf1.laenge < 6) { msg("Das Kennwort braucht mindestens 6 Zeichen."); return 0; }
    if (strcmp(tf1.text, tf2.text) != 0) { msg("Die beiden Eingaben sind nicht gleich."); return 0; }
    return 1;
}

static void tun_einrichten(void) {
    if (!kennwort_ok()) { wm_mark_dirty(); return; }
    uint8_t geh[32]; const uint8_t* gp = 0;
    if (g_datei_an) {
        if (!tfp.laenge) { msg("Bitte einen Pfad fuer die Schluesseldatei eingeben."); wm_mark_dirty(); return; }
        uint8_t k[64]; zufall(k, 64);
        if (datei_schreiben(tfp.text, k, 64) != 0) { msg("Die Schluesseldatei laesst sich dort nicht speichern."); wm_mark_dirty(); return; }
        gk_datei_hash(k, 64, geh); gp = geh;
    }
    int r = gk_k_einrichten(g_platte.drive, (uint32_t)g_start, g_sek(), tf1.text, gp, g_wieder);
    if (r != 0) { msg(fehler_text(r)); wm_mark_dirty(); return; }
    g_wieder_modus = 0;
    zu_seite(P_WIEDER);
    wg_textfeld_init(&tfp, "C:\\WIEDERHERSTELLUNG.TXT");
}

static void tun_wieder_speichern(void) {
    char t[256]; t[0] = 0;
    app(t, "Win95OS Wiederherstellungsschluessel\r\nPartition: Platte ", sizeof t); app_u(t, (uint64_t)(g_platte.drive < 0 ? 0 : g_platte.drive), sizeof t);
    app(t, ", ab Sektor ", sizeof t); app_u(t, g_start, sizeof t); app(t, "\r\nSchluessel: ", sizeof t); app(t, g_wieder, sizeof t); app(t, "\r\n", sizeof t);
    if (datei_schreiben(tfp.text, t, (int)strlen(t)) == 0) { g_msg[0] = 0; app(g_msg, "Gespeichert: ", sizeof g_msg); app(g_msg, tfp.text, sizeof g_msg); }
    else msg("Speichern fehlgeschlagen.");
}

static void tun_datei_anlegen(void) {
    if (!tfp.laenge) { msg("Bitte einen Pfad eingeben."); return; }
    uint8_t k[64], h[32]; zufall(k, 64);
    if (datei_schreiben(tfp.text, k, 64) != 0) { msg("Die Schluesseldatei laesst sich dort nicht speichern."); return; }
    gk_datei_hash(k, 64, h);
    int r = gk_k_datei_setzen(g_platte.drive, (uint32_t)g_start, h);
    if (r == 0) msg("Schluesseldatei angelegt (eine fruehere ist damit ungueltig)."); else msg(fehler_text(r));
}

/* ───────── Zeichnen ───────── */
static void status_text(struct gk_status st, char* z, int max) {
    z[0] = 0;
    switch (st.code) {
        case GK_ST_NORMAL: app(z, "Nicht verschluesselt.", max); break;
        case GK_ST_GESPERRT: app(z, "Verschluesselt - gesperrt.", max); break;
        case GK_ST_OFFEN: app(z, "Verschluesselt - entsperrt.", max); break;
        case GK_ST_LAEUFT: { int p = 0, v = 1; gk_job_fortschritt(&p, &v); app(z, v ? "Verschluesselung laeuft: " : "Entschluesselung laeuft: ", max); app_u(z, (uint64_t)p, max); app(z, " %", max); break; }
        case GK_ST_VERSCHL_UNTERBR: app(z, "Verschluesselung unterbrochen bei ", max); app_u(z, (uint64_t)st.prozent, max); app(z, " % (zum Fortsetzen entsperren).", max); break;
        case GK_ST_ENTSCHL_UNTERBR: app(z, "Entschluesselung unterbrochen bei ", max); app_u(z, (uint64_t)st.prozent, max); app(z, " % (zum Fortsetzen entsperren).", max); break;
    }
}

#define BTN_H WG_KNOPF_H

static void p_status(int32_t X, int32_t Y, uint32_t w) {
    struct gk_status st = status();
    char z[120]; z[0] = 0;
    if (g_platte.drive == TRESOR_DRIVE) app(z, "Tresor (C:\\TRESOR.W95)", sizeof z);
    else { app(z, "Platte ", sizeof z); app(z, g_platte.name, sizeof z); } app(z, ", ", sizeof z); groesse(z, g_sek(), sizeof z);
    char lw = lw_jetzt();
    if (lw) { app(z, tr(", Laufwerk "), sizeof z); char c[3] = { lw, ':', 0 }; app(z, c, sizeof z); } else app(z, tr(", kein Laufwerksbuchstabe"), sizeof z);
    wg_gruppe(X + 8, Y + 8, w - 16, 112, "Laufwerk");
    wg_text(X + 20, Y + 30, z, 0);
    status_text(st, z, sizeof z);
    wg_text(X + 20, Y + 52, z, 0);
    if (st.code == GK_ST_LAEUFT) {
        int p = 0; gk_job_fortschritt(&p, 0);
        fb_fill_rect(X + 20, Y + 76, w - 40, 18, 0x00FFFFFF); fb_draw_rect(X + 20, Y + 76, w - 40, 18, 0x00404040);
        fb_fill_rect(X + 22, Y + 78, (w - 44) * (uint32_t)p / 100, 14, 0x00000080);
        wg_text(X + 20, Y + 98, "Das Laufwerk ist waehrend der Umwandlung nicht benutzbar. Der Rechner darf nicht ausgeschaltet werden.", 1);
    } else if (st.code == GK_ST_NORMAL) {
        wg_text(X + 20, Y + 76, "Inhalt ist lesbar fuer jeden, der den Datentraeger anschliesst.", 1);
    } else if (st.code == GK_ST_GESPERRT || st.code == GK_ST_OFFEN) {
        wg_text(X + 20, Y + 76, "AES-256-XTS. Ohne Kennwort, Schluessel oder Wiederherstellungsschluessel sind die Daten nicht erreichbar.", 1);
    }
    int32_t by = Y + 132;
    char lwc = lw;
    switch (st.code) {
    case GK_ST_NORMAL: {
        int ok = !lwc && g_platte.sektorgroesse == 512 && g_start <= 0xFFFFFFFFull && !gk_job_aktiv();
        wg_knopf(X + 20, by, 230, BTN_H, "Verschluesselung einschalten...", 0, ok);
        if (lwc) wg_text(X + 20, by + 32, "Zuerst in der Festplattenverwaltung \"Laufwerk entfernen\" (das Laufwerk ist eingehaengt).", 1);
        break; }
    case GK_ST_GESPERRT: wg_knopf(X + 20, by, 150, BTN_H, "Entsperren...", 0, 1); break;
    case GK_ST_VERSCHL_UNTERBR: case GK_ST_ENTSCHL_UNTERBR: wg_knopf(X + 20, by, 150, BTN_H, "Fortsetzen...", 0, 1); break;
    case GK_ST_OFFEN:
        wg_knopf(X + 20, by, 150, BTN_H, "Sperren", 0, 1);
        wg_knopf(X + 180, by, 150, BTN_H, "Kennwort aendern...", 0, 1);
        wg_knopf(X + 340, by, 190, BTN_H, "Schluesseldatei...", 0, 1);
        wg_knopf(X + 20, by + 32, 310, BTN_H, "Neuer Wiederherstellungsschluessel", 0, 1);
        wg_knopf(X + 340, by + 32, 190, BTN_H, "Entschluesseln...", 0, 1);
        break;
    case GK_ST_LAEUFT: wg_knopf(X + 20, by, 150, BTN_H, "Anhalten", 0, 1); break;
    }
}
static void p_einr(int32_t X, int32_t Y, uint32_t w) {
    wg_gruppe(X + 8, Y + 8, w - 16, 300, "Verschluesselung einschalten");
    wg_text(X + 20, Y + 30, "Alle Daten der Partition werden an Ort und Stelle verschluesselt.", 0);
    wg_text(X + 20, Y + 48, "Das dauert (grob 1 Minute je GB) und darf nicht unterbrochen werden. Gehen Kennwort", 1);
    wg_text(X + 20, Y + 64, "und Wiederherstellungsschluessel verloren, sind die Daten unwiederbringlich weg.", 1);
    wg_text(X + 20, Y + 92, "Kennwort (mind. 6 Zeichen):", 0);
    tf1.maskiert = 1; tf2.maskiert = 1;
    wg_textfeld_zeichnen(&tf1, X + 20, Y + 110, 280);
    wg_text(X + 20, Y + 140, "Kennwort wiederholen:", 0);
    wg_textfeld_zeichnen(&tf2, X + 20, Y + 158, 280);
    wg_haekchen(X + 20, Y + 192, "Zusaetzlich eine Schluesseldatei anlegen (Pfad, z.B. auf einem Stick):", g_datei_an, 1);
    if (g_datei_an) wg_textfeld_zeichnen(&tfp, X + 20, Y + 212, 360);
    wg_knopf(X + 20, Y + 262, 120, BTN_H, "Weiter", 0, 1);
    wg_knopf(X + 150, Y + 262, 120, BTN_H, "Abbrechen", 0, 1);
}
static void p_wieder(int32_t X, int32_t Y, uint32_t w) {
    wg_gruppe(X + 8, Y + 8, w - 16, 300, "Wiederherstellungsschluessel");
    wg_text(X + 20, Y + 30, "Mit diesem Schluessel (statt Kennwort) lassen sich die Daten entsperren:", 0);
    char a[32], b[32]; int n = 0;
    for (int i = 0; i < 27; i++) { a[i] = g_wieder[i]; }
    a[27] = 0;
    for (int i = 28; g_wieder[i] && n < 30; i++) { b[n++] = g_wieder[i]; }
    b[n] = 0;
    wg_text(X + 40, Y + 58, a, 0); wg_text(X + 40, Y + 76, b, 0);
    wg_text(X + 20, Y + 104, "Aufschreiben oder als Datei sichern. Er wird nur jetzt angezeigt. Auf dem", 1);
    wg_text(X + 20, Y + 120, "selben Laufwerk gespeichert hilft er nicht, wenn das Laufwerk nicht lesbar ist.", 1);
    wg_text(X + 20, Y + 146, "Speichern unter:", 0);
    wg_textfeld_zeichnen(&tfp, X + 20, Y + 164, 360);
    wg_knopf(X + 390, Y + 162, 140, BTN_H, "Als Datei speichern", 0, 1);
    wg_haekchen(X + 20, Y + 200, "Ich habe den Wiederherstellungsschluessel gesichert", g_gesichert, 1);
    if (g_wieder_modus == 0) {
        wg_knopf(X + 20, Y + 262, 200, BTN_H, "Verschluesseln starten", 0, g_gesichert);
        wg_knopf(X + 230, Y + 262, 120, BTN_H, "Abbrechen", 0, 1);
    } else {
        wg_knopf(X + 20, Y + 262, 120, BTN_H, "Fertig", 0, g_gesichert);
    }
}
static void p_entsp(int32_t X, int32_t Y, uint32_t w) {
    wg_gruppe(X + 8, Y + 8, w - 16, 260, "Entsperren");
    wg_punkt(X + 20, Y + 32, "Kennwort", g_punkt == R_KW, 1);
    wg_punkt(X + 150, Y + 32, "Wiederherstellungsschluessel", g_punkt == R_WIEDER, 1);
    wg_punkt(X + 370, Y + 32, "Schluesseldatei", g_punkt == R_DATEI, 1);
    wg_text(X + 20, Y + 66, g_punkt == R_KW ? "Kennwort:" : (g_punkt == R_WIEDER ? "Schluessel (48 Ziffern):" : "Pfad der Schluesseldatei:"), 0);
    tf1.maskiert = g_punkt == R_KW;
    wg_textfeld_zeichnen(&tf1, X + 20, Y + 84, 400);
    wg_knopf(X + 20, Y + 126, 120, BTN_H, "Entsperren", 0, 1);
    wg_knopf(X + 150, Y + 126, 120, BTN_H, "Abbrechen", 0, 1);
}
static void p_kwaend(int32_t X, int32_t Y, uint32_t w) {
    wg_gruppe(X + 8, Y + 8, w - 16, 260, "Kennwort aendern");
    wg_text(X + 20, Y + 34, "Neues Kennwort (mind. 6 Zeichen):", 0);
    tf1.maskiert = 1; tf2.maskiert = 1;
    wg_textfeld_zeichnen(&tf1, X + 20, Y + 52, 280);
    wg_text(X + 20, Y + 82, "Wiederholen:", 0);
    wg_textfeld_zeichnen(&tf2, X + 20, Y + 100, 280);
    wg_knopf(X + 20, Y + 142, 120, BTN_H, "Aendern", 0, 1);
    wg_knopf(X + 150, Y + 142, 120, BTN_H, "Abbrechen", 0, 1);
}
static void p_entschl(int32_t X, int32_t Y, uint32_t w) {
    wg_gruppe(X + 8, Y + 8, w - 16, 200, "Entschluesseln");
    wg_text(X + 20, Y + 34, "Die Verschluesselung wird entfernt, alle Daten werden wieder im Klartext gespeichert.", 0);
    wg_text(X + 20, Y + 52, "Das dauert so lange wie das Verschluesseln und darf nicht unterbrochen werden.", 1);
    wg_text(X + 20, Y + 70, "Das Laufwerk ist in dieser Zeit nicht benutzbar.", 1);
    wg_knopf(X + 20, Y + 110, 200, BTN_H, "Ja, entschluesseln", 0, 1);
    wg_knopf(X + 230, Y + 110, 120, BTN_H, "Abbrechen", 0, 1);
}
static void p_datei(int32_t X, int32_t Y, uint32_t w) {
    wg_gruppe(X + 8, Y + 8, w - 16, 220, "Schluesseldatei");
    wg_text(X + 20, Y + 34, "Eine Schluesseldatei entsperrt das Laufwerk wie ein Kennwort (z.B. auf einem Stick).", 0);
    wg_text(X + 20, Y + 52, "Jede neue Datei ersetzt die bisherige. Sie kann auf einem anderen Laufwerk liegen.", 1);
    wg_text(X + 20, Y + 78, "Speichern unter:", 0);
    wg_textfeld_zeichnen(&tfp, X + 20, Y + 96, 360);
    wg_knopf(X + 20, Y + 136, 150, BTN_H, "Anlegen/ersetzen", 0, 1);
    wg_knopf(X + 180, Y + 136, 150, BTN_H, "Entfernen", 0, 1);
    wg_knopf(X + 340, Y + 136, 120, BTN_H, "Zurueck", 0, 1);
}

static void p_details(int32_t X, int32_t Y, uint32_t w) {
    wg_gruppe(X + 8, Y + 330, w - 16, 60, "Details");
    char z[110]; z[0] = 0;
    app(z, "Laufwerk-Nr. ", sizeof z); app_u(z, (uint64_t)(g_platte.drive < 0 ? 0 : g_platte.drive), sizeof z);
    app(z, ", Start ", sizeof z); app_u(z, g_start, sizeof z); app(z, ", Sektoren ", sizeof z); app_u(z, g_sek(), sizeof z);
    wg_text(X + 18, Y + 348, z, 0);
    wg_text(X + 18, Y + 364, "AES-256-XTS, Schluesselableitung PBKDF2-HMAC-SHA256, Kopf in Sektor 16-24, Umwandeln in 448-KB-Stuecken mit Journal.", 1);
}

static void p_tresor_neu(int32_t X, int32_t Y, uint32_t w) {
    wg_gruppe(X + 8, Y + 8, w - 16, 250, "Tresor anlegen");
    wg_text(X + 20, Y + 30, "Ein Tresor ist eine verschluesselte Datei (C:\\TRESOR.W95), die als eigenes Laufwerk erscheint.", 0);
    wg_text(X + 20, Y + 48, "C: selbst bleibt unverschluesselt, weil die Firmware den Start von dort lesen muss.", 1);
    wg_text(X + 20, Y + 64, "Der Platz wird sofort belegt. Beim Start fragt Win95OS nach dem Kennwort; Abbrechen ist immer moeglich.", 1);
    wg_text(X + 20, Y + 92, "Groesse:", 0);
    wg_punkt(X + 20, Y + 112, "64 MB", g_tr_mb == 64, 1);
    wg_punkt(X + 20, Y + 134, "256 MB", g_tr_mb == 256, 1);
    wg_punkt(X + 20, Y + 156, "1024 MB", g_tr_mb == 1024, 1);
    wg_knopf(X + 20, Y + 200, 120, BTN_H, "Anlegen", 0, 1);
    wg_knopf(X + 150, Y + 200, 120, BTN_H, "Abbrechen", 0, 1);
}

static void g_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)h;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    int32_t X = (int32_t)x, Y = (int32_t)y;
    switch (g_seite) {
        case P_STATUS: p_status(X, Y, w); break;
        case P_EINR: p_einr(X, Y, w); break;
        case P_WIEDER: p_wieder(X, Y, w); break;
        case P_ENTSP: p_entsp(X, Y, w); break;
        case P_KWAEND: p_kwaend(X, Y, w); break;
        case P_ENTSCHL: p_entschl(X, Y, w); break;
        case P_DATEI: p_datei(X, Y, w); break;
        case P_TRESOR_NEU: p_tresor_neu(X, Y, w); break;
    }
    wg_text(X + 10, Y + 306, g_msg, 0);
    wg_knopf(X + (int32_t)w - 108, Y + 396, 100, BTN_H, g_details ? "<< Details" : "Details >>", 0, 1);
    if (g_details) p_details(X, Y, w);
}

/* ───────── Eingaben ───────── */
static void g_klick_status(int rx, int ry) {
    struct gk_status st = status();
    int by = 132;
    if (st.code == GK_ST_NORMAL) {
        if (wg_knopf_getroffen(20, by, 230, BTN_H, rx, ry)) {
            if (lw_jetzt()) { msg("Zuerst in der Festplattenverwaltung \"Laufwerk entfernen\"."); return; }
            if (g_platte.sektorgroesse != 512 || g_start > 0xFFFFFFFFull) { msg("Diese Platte wird nicht unterstuetzt."); return; }
            g_datei_an = 0; zu_seite(P_EINR);
        }
    } else if (st.code == GK_ST_GESPERRT || st.code == GK_ST_VERSCHL_UNTERBR || st.code == GK_ST_ENTSCHL_UNTERBR) {
        if (wg_knopf_getroffen(20, by, 150, BTN_H, rx, ry)) { g_punkt = R_KW; zu_seite(P_ENTSP); }
    } else if (st.code == GK_ST_OFFEN) {
        if (wg_knopf_getroffen(20, by, 150, BTN_H, rx, ry)) {
            char lw = lw_jetzt(); char m[100];
            if (lw && !dpb_remove(lw, m, sizeof m)) { g_msg[0] = 0; app(g_msg, "Sperren nicht moeglich: ", sizeof g_msg); app(g_msg, m, sizeof g_msg); return; }
            if (lw_jetzt()) { msg("Das Laufwerk laesst sich nicht aushaengen."); return; }
            gk_k_sperren(g_platte.drive, (uint32_t)g_start);
            msg("Gesperrt. Der Schluessel ist aus dem Speicher geloescht.");
        } else if (wg_knopf_getroffen(180, by, 150, BTN_H, rx, ry)) zu_seite(P_KWAEND);
        else if (wg_knopf_getroffen(340, by, 190, BTN_H, rx, ry)) { zu_seite(P_DATEI); wg_textfeld_init(&tfp, "D:\\SCHLUESSEL.W95K"); fokus(2); }
        else if (wg_knopf_getroffen(20, by + 32, 310, BTN_H, rx, ry)) {
            int r = gk_k_wieder_neu(g_platte.drive, (uint32_t)g_start, g_wieder);
            if (r == 0) { g_wieder_modus = 1; zu_seite(P_WIEDER); wg_textfeld_init(&tfp, "C:\\WIEDERHERSTELLUNG.TXT"); } else msg(fehler_text(r));
        } else if (wg_knopf_getroffen(340, by + 32, 190, BTN_H, rx, ry)) {
            /* Entschluesseln geht nur ausgehaengt; der Schluessel bleibt dabei bekannt (Sperren wuerde ihn loeschen) */
            char lw = lw_jetzt(); char m[100];
            if (lw && !dpb_remove(lw, m, sizeof m)) { g_msg[0] = 0; app(g_msg, "Entschluesseln nicht moeglich: ", sizeof g_msg); app(g_msg, m, sizeof g_msg); return; }
            if (lw_jetzt()) { msg("Das Laufwerk laesst sich nicht aushaengen."); return; }
            zu_seite(P_ENTSCHL);
            if (lw) { char t[3] = { lw, ':', 0 }; g_msg[0] = 0; app(g_msg, "Laufwerk ", sizeof g_msg); app(g_msg, t, sizeof g_msg); app(g_msg, " ausgehaengt (zum Entschluesseln).", sizeof g_msg); }
        }
    } else if (st.code == GK_ST_LAEUFT) {
        if (wg_knopf_getroffen(20, by, 150, BTN_H, rx, ry)) { gk_job_anhalten(); msg("Angehalten. Zum Fortsetzen entsperren."); }
    }
}

static void g_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { wm_destroy_window(id); g_win = -1; return; }
    if (type == WM_EVENT_KEY) {
        char c = (char)p1;
        if (c == '\t') { int n = g_seite == P_EINR ? (g_datei_an ? 3 : 2) : ((g_seite == P_KWAEND) ? 2 : 1); fokus((g_aktiv_feld + 1) % n); wm_mark_dirty(); return; }
        struct wg_textfeld* f = g_aktiv_feld == 0 ? &tf1 : (g_aktiv_feld == 1 ? &tf2 : &tfp);
        int r = wg_textfeld_taste(f, c);
        if (r == 2 && g_seite == P_ENTSP) tun_entsperren();
        if (r) { g_msg[0] = 0; wm_mark_dirty(); }
        return;
    }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch); (void)cx; (void)cy; (void)ch;
    if (wg_knopf_getroffen((int32_t)cw - 108, 396, 100, BTN_H, rx, ry)) { g_details = !g_details; wm_mark_dirty(); return; }
    switch (g_seite) {
    case P_STATUS: g_klick_status(rx, ry); break;
    case P_EINR:
        if (wg_textfeld_getroffen(20, 110, 280, rx, ry)) fokus(0);
        else if (wg_textfeld_getroffen(20, 158, 280, rx, ry)) fokus(1);
        else if (g_datei_an && wg_textfeld_getroffen(20, 212, 360, rx, ry)) fokus(2);
        else if (wg_haekchen_getroffen(20, 192, "Zusaetzlich eine Schluesseldatei anlegen (Pfad, z.B. auf einem Stick):", rx, ry)) { g_datei_an = !g_datei_an; if (g_datei_an && !tfp.laenge) wg_textfeld_init(&tfp, "D:\\SCHLUESSEL.W95K"); }
        else if (wg_knopf_getroffen(20, 262, 120, BTN_H, rx, ry)) { tun_einrichten(); return; }
        else if (wg_knopf_getroffen(150, 262, 120, BTN_H, rx, ry)) { zu_seite(P_STATUS); msg("Abgebrochen - nichts veraendert."); return; }
        break;
    case P_WIEDER:
        if (wg_textfeld_getroffen(20, 164, 360, rx, ry)) fokus(2);
        else if (wg_knopf_getroffen(390, 162, 140, BTN_H, rx, ry)) tun_wieder_speichern();
        else if (wg_haekchen_getroffen(20, 200, "Ich habe den Wiederherstellungsschluessel gesichert", rx, ry)) g_gesichert = !g_gesichert;
        else if (g_wieder_modus == 0 && g_gesichert && wg_knopf_getroffen(20, 262, 200, BTN_H, rx, ry)) {
            int r = gk_k_job_starten(g_platte.drive, (uint32_t)g_start);
            for (int i = 0; i < 56; i++) g_wieder[i] = 0;
            if (r == 0) { zu_seite(P_STATUS); msg("Verschluesselung gestartet."); return; }
            msg(fehler_text(r));
        }
        else if (g_wieder_modus == 0 && wg_knopf_getroffen(230, 262, 120, BTN_H, rx, ry)) {
            gk_k_abbrechen_einrichten(g_platte.drive, (uint32_t)g_start);
            for (int i = 0; i < 56; i++) g_wieder[i] = 0;
            zu_seite(P_STATUS); msg("Abgebrochen - das Laufwerk wurde nicht veraendert."); return;
        }
        else if (g_wieder_modus == 1 && g_gesichert && wg_knopf_getroffen(20, 262, 120, BTN_H, rx, ry)) { for (int i = 0; i < 56; i++) g_wieder[i] = 0; zu_seite(P_STATUS); msg("Neuer Wiederherstellungsschluessel gilt, der alte nicht mehr."); return; }
        break;
    case P_ENTSP:
        if (wg_punkt_getroffen(20, 32, "Kennwort", rx, ry)) { g_punkt = R_KW; wg_textfeld_init(&tf1, ""); tf1.aktiv = 1; }
        else if (wg_punkt_getroffen(150, 32, "Wiederherstellungsschluessel", rx, ry)) { g_punkt = R_WIEDER; wg_textfeld_init(&tf1, ""); tf1.aktiv = 1; }
        else if (wg_punkt_getroffen(370, 32, "Schluesseldatei", rx, ry)) { g_punkt = R_DATEI; wg_textfeld_init(&tf1, "D:\\SCHLUESSEL.W95K"); tf1.aktiv = 1; }
        else if (wg_textfeld_getroffen(20, 84, 400, rx, ry)) fokus(0);
        else if (wg_knopf_getroffen(20, 126, 120, BTN_H, rx, ry)) { tun_entsperren(); return; }
        else if (wg_knopf_getroffen(150, 126, 120, BTN_H, rx, ry)) { zu_seite(P_STATUS); return; }
        break;
    case P_KWAEND:
        if (wg_textfeld_getroffen(20, 52, 280, rx, ry)) fokus(0);
        else if (wg_textfeld_getroffen(20, 100, 280, rx, ry)) fokus(1);
        else if (wg_knopf_getroffen(20, 142, 120, BTN_H, rx, ry)) {
            if (!kennwort_ok()) break;
            int r = gk_k_kennwort_aendern(g_platte.drive, (uint32_t)g_start, tf1.text);
            if (r == 0) { zu_seite(P_STATUS); msg("Kennwort geaendert."); return; }
            msg(fehler_text(r));
        } else if (wg_knopf_getroffen(150, 142, 120, BTN_H, rx, ry)) { zu_seite(P_STATUS); return; }
        break;
    case P_ENTSCHL:
        if (wg_knopf_getroffen(20, 110, 200, BTN_H, rx, ry)) {
            int r = gk_k_entschluesseln(g_platte.drive, (uint32_t)g_start);
            if (r == 0) { zu_seite(P_STATUS); msg("Entschluesselung gestartet."); return; }
            msg(fehler_text(r));
        } else if (wg_knopf_getroffen(230, 110, 120, BTN_H, rx, ry)) { zu_seite(P_STATUS); return; }
        break;
    case P_TRESOR_NEU:
        if (wg_punkt_getroffen(20, 112, "64 MB", rx, ry)) g_tr_mb = 64;
        else if (wg_punkt_getroffen(20, 134, "256 MB", rx, ry)) g_tr_mb = 256;
        else if (wg_punkt_getroffen(20, 156, "1024 MB", rx, ry)) g_tr_mb = 1024;
        else if (wg_knopf_getroffen(20, 200, 120, BTN_H, rx, ry)) {
            msg("Tresor wird angelegt - das kann einen Moment dauern..."); 
            int r = tresor_anlegen((uint32_t)g_tr_mb);
            if (r != TR_OK) { msg(tresor_fehler(r)); break; }
            uint64_t sek = tresor_sektoren();
            struct dp_platte pl; memset(&pl, 0, sizeof pl);
            pl.drive = TRESOR_DRIVE; pl.sektoren = sek; pl.sektorgroesse = 512; app(pl.name, "Tresor", (int)sizeof pl.name);
            gk_ui_open(&pl, 0, sek - 1);
            zu_seite(P_EINR);
            return;
        }
        else if (wg_knopf_getroffen(150, 200, 120, BTN_H, rx, ry)) { wm_destroy_window(id); g_win = -1; return; }
        break;
    case P_DATEI:
        if (wg_textfeld_getroffen(20, 96, 360, rx, ry)) fokus(2);
        else if (wg_knopf_getroffen(20, 136, 150, BTN_H, rx, ry)) tun_datei_anlegen();
        else if (wg_knopf_getroffen(180, 136, 150, BTN_H, rx, ry)) { int r = gk_k_datei_setzen(g_platte.drive, (uint32_t)g_start, 0); msg(r == 0 ? "Schluesseldatei entfernt." : fehler_text(r)); }
        else if (wg_knopf_getroffen(340, 136, 120, BTN_H, rx, ry)) { zu_seite(P_STATUS); return; }
        break;
    }
    wm_mark_dirty();
}

/* Aus der Festplattenverwaltung: Partition [start, ende] der Platte p */
void gk_ui_open(const struct dp_platte* p, uint64_t start, uint64_t ende) {
    g_platte = *p; g_start = start; g_ende = ende;
    g_details = 0; g_punkt = R_KW; g_seite = P_STATUS; g_msg[0] = 0; g_datei_an = 0; g_gesichert = 0;
    felder_leeren();
    if (g_win >= 0) { wm_focus_window(g_win); wm_mark_dirty(); return; }
    g_win = wm_create_window("Geraeteverschluesselung", 90, 40, GW, GH, 0);
    if (g_win >= 0) { wm_set_paint_callback(g_win, g_paint); wm_set_event_callback(g_win, g_event); }
}

/* Aus der Hauptschleife: Fenster waehrend eines Auftrags aktuell halten */
void gk_ui_tick(void) {
    static int zaehler;
    if (g_win < 0 || !gk_job_aktiv()) {
        if (g_dirty_job) {
            g_dirty_job = 0;
            if (g_win >= 0) {
                if (gk_job_fehler()) { g_msg[0] = 0; app(g_msg, "Fehler beim Umwandeln: ", sizeof g_msg); app(g_msg, fehler_text(gk_job_fehler()), sizeof g_msg); }
                else if (status().code == GK_ST_OFFEN) nach_entsperren("Verschluesselung abgeschlossen.");
                else if (status().code == GK_ST_NORMAL) msg("Entschluesselung abgeschlossen.");
            }
            wm_mark_dirty();
        }
        return;
    }
    g_dirty_job = 1;
    if (++zaehler % 4 == 0) wm_mark_dirty();
}

/* Festplatten > Tresor...: vorhanden -> Fenster fuer diesen Container (entsperren/sperren/...), sonst Anlegen-Seite */
void gk_ui_tresor(void) {
    if (tresor_vorhanden()) {
        int r = tresor_bereit() ? TR_OK : tresor_binden(0);
        if (r != TR_OK) {
            g_platte.drive = -1; g_start = 0; g_ende = 0;
            if (g_win < 0) { g_win = wm_create_window("Geraeteverschluesselung", 90, 40, GW, GH, 0); if (g_win >= 0) { wm_set_paint_callback(g_win, g_paint); wm_set_event_callback(g_win, g_event); } }
            g_seite = P_TRESOR_NEU; msg(tresor_fehler(r)); wm_mark_dirty();
            return;
        }
        uint64_t sek = tresor_sektoren();
        struct dp_platte pl; memset(&pl, 0, sizeof pl);
        pl.drive = TRESOR_DRIVE; pl.sektoren = sek; pl.sektorgroesse = 512; app(pl.name, "Tresor", (int)sizeof pl.name);
        gk_ui_open(&pl, 0, sek - 1);
        return;
    }
    g_platte.drive = -1; g_start = 0; g_ende = 0;
    if (g_win >= 0) { wm_focus_window(g_win); }
    else { g_win = wm_create_window("Geraeteverschluesselung", 90, 40, GW, GH, 0); if (g_win >= 0) { wm_set_paint_callback(g_win, g_paint); wm_set_event_callback(g_win, g_event); } }
    g_details = 0; felder_leeren(); g_seite = P_TRESOR_NEU; g_msg[0] = 0; wm_mark_dirty();
}

void gk_ui_tresor_start(void) {
    static int n, fertig;
    if (fertig || ++n < 200) return;
    fertig = 1;
    if (tresor_vorhanden()) gk_ui_tresor();
}
