/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * squirrel.c — Setup-Assistent fuer Squirrel.Windows-Installer (z. B. Claude-Setup-x64.exe, Teams classic).
 *
 * Ein Squirrel-"Setup.exe" ist ein kleines .NET-Framework-Setup: Es traegt als Ressource "DATA" ein ZIP mit RELEASES,
 * Update.exe (ein .NET-Programm) und der eigentlichen Anwendung als <Name>-<Version>-full.nupkg (wieder ein ZIP, Dateien unter
 * lib/net45/). Win95OS hat keine .NET-Laufzeit; Update.exe laesst sich deshalb nicht ausfuehren. Dieses Programm tut selbst, was
 * Update.exe beim Installieren tut — nur den Kern: das Paket entpacken. Der Explorer startet es statt des Setups (Argument: Pfad
 * der Setup-.EXE).
 *
 * Ergebnis: ein Programm unter \PROGRAMME(Ix64)\<Titel>\ (Laufzeit=Windows) mit allen Dateien aus lib/net45 und einer PROGRAMM.INF,
 * damit es in der Programmliste steht und per Doppelklick startet. NICHT nachgebildet: Squirrels Selbstaktualisierung (Update.exe),
 * seine Verknuepfungen und der Erststart-Aufruf (--squirrel-firstrun); ein Programm, das davon abhaengt, merkt es erst beim Start.
 * Jede Taste hat einen Knopf: Enter = Installieren/Starten, Esc = Abbrechen/Schliessen.
 */
#include "w95lib.h"
#include "archiv.h"

#define B 560
#define H 300
#define MAXE 20000

static int win;
static int zu;
static struct ar A1, A2;                   /* aeussere ZIP (Ressource DATA) und die .nupkg */
static struct ar_eintrag E1[64];
static struct ar_eintrag* E2;               /* ueber sys_alloc: MSIX-Pakete haben tausende Eintraege (Teams ~7800) */
static uint8_t* sel2;

static char setup_pfad[260];
static int  fd1 = -1, fd2 = -1;
static int  msix, pre = 10;                /* msix: .msix/.appx direkt (alle Dateien, kein lib/net45/-Praefix) */
static uint64_t res_off, res_gr;           /* Lage der Ressource DATA in der Setup-Datei */

static char id[64], titel[64], version[32], hersteller[64], beschr[96];
static char ziel[200], tmpdat[240], exename[100];
static uint64_t gesamt_b, fertig_b;
static int stufe;                          /* 0 Info, 1 Entpacken, 2 fertig, 3 Fehler */
static int details, abbr, voll, desk = 1;
static char fehler[160], aktuell[100];
static int ordner_n;
static uint64_t pump_t;

static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void scpy(char* d, const char* s, int max) { ar_scopy(d, s, max); }
static void sapp(char* d, const char* s, int max) { ar_sapp(d, s, max); }

/* ───── Lesen aus der Setup-Datei (Ausschnitt) und aus der Zwischendatei ───── */
static int lies1(void* u, uint64_t off, void* buf, uint32_t n) {
    (void)u;
    if (off >= res_gr) return 0;
    if (off + n > res_gr) n = (uint32_t)(res_gr - off);
    if (file_seek64(fd1, (int64_t)(res_off + off), 0) < 0) return -1;
    return file_read(fd1, buf, n);
}
static int lies2(void* u, uint64_t off, void* buf, uint32_t n) {
    (void)u; if (file_seek64(fd2, (int64_t)off, 0) < 0) return -1; return file_read(fd2, buf, n);
}
static int rd_roh(uint64_t off, void* buf, uint32_t n) {
    if (file_seek64(fd1, (int64_t)off, 0) < 0) return 0; return file_read(fd1, buf, n) == (int)n;
}

/* ───── PE: Ressource "DATA" finden (PE32 und PE32+) ───── */
static int pe_daten_ressource(void) {
    uint8_t b[64]; if (!rd_roh(0, b, 64) || b[0] != 'M' || b[1] != 'Z') return 0;
    uint32_t nt = ar_u32(b + 60); uint8_t h[24 + 240]; if (nt > 4096 || !rd_roh(nt, h, sizeof h)) return 0;
    if (h[0] != 'P' || h[1] != 'E') return 0;
    uint32_t ns = ar_u16(h + 6), osz = ar_u16(h + 20), magic = ar_u16(h + 24);
    uint32_t dd = 24 + (magic == 0x20B ? 112 : 96) + 2 * 8;               /* Datenverzeichnis 2 = Ressourcen */
    uint32_t rva = ar_u32(h + dd); if (!rva || ns == 0 || ns > 24) return 0;
    uint32_t base = 0; int ok = 0;
    for (uint32_t i = 0; i < ns; i++) {
        uint8_t s[40]; if (!rd_roh(nt + 24 + osz + i * 40, s, 40)) return 0;
        uint32_t vs = ar_u32(s + 8), va = ar_u32(s + 12), rs = ar_u32(s + 16), ro = ar_u32(s + 20);
        if (rva >= va && rva < va + (vs > rs ? vs : rs)) { base = ro + (rva - va); ok = 1; }
    }
    if (!ok) return 0;
    uint8_t d[16]; if (!rd_roh(base, d, 16)) return 0;
    uint32_t nn = ar_u16(d + 12), ni = ar_u16(d + 14), typ = 0, gef = 0;
    for (uint32_t k = 0; k < nn && k < 64; k++) {                      /* benannte Typen: "DATA" */
        uint8_t e[8]; if (!rd_roh(base + 16 + k * 8, e, 8)) return 0;
        uint32_t no = ar_u32(e); if (!(no & 0x80000000u)) continue;
        uint8_t nm[2 + 8]; if (!rd_roh(base + (no & 0x7FFFFFFFu), nm, 10)) return 0;
        if (ar_u16(nm) == 4 && nm[2] == 'D' && nm[4] == 'A' && nm[6] == 'T' && nm[8] == 'A') { typ = ar_u32(e + 4); gef = 1; break; }
    }
    (void)ni;
    if (!gef || !(typ & 0x80000000u)) return 0;
    uint32_t t2 = typ & 0x7FFFFFFFu; if (!rd_roh(base + t2, d, 16)) return 0;
    uint8_t e[8]; if (!rd_roh(base + t2 + 16, e, 8)) return 0;
    uint32_t n2 = ar_u32(e + 4); if (!(n2 & 0x80000000u)) return 0;
    n2 &= 0x7FFFFFFFu; if (!rd_roh(base + n2 + 16, e, 8)) return 0;
    uint32_t de = ar_u32(e + 4); if (de & 0x80000000u) return 0;
    uint8_t dt[16]; if (!rd_roh(base + de, dt, 16)) return 0;
    uint32_t drva = ar_u32(dt), dsz = ar_u32(dt + 4);
    for (uint32_t i = 0; i < ns; i++) {
        uint8_t s[40]; if (!rd_roh(nt + 24 + osz + i * 40, s, 40)) return 0;
        uint32_t vs = ar_u32(s + 8), va = ar_u32(s + 12), rs = ar_u32(s + 16), ro = ar_u32(s + 20);
        if (drva >= va && drva < va + (vs > rs ? vs : rs)) { res_off = ro + (drva - va); res_gr = dsz; return 1; }
    }
    return 0;
}

/* ───── kleine XML-Hilfe: <tag>text</tag> ───── */
static void xml_feld(const char* x, int n, const char* tag, char* out, int max) {
    char o[40], c[40]; o[0] = '<'; o[1] = 0; sapp(o, tag, sizeof o); sapp(o, ">", sizeof o);
    c[0] = '<'; c[1] = '/'; c[2] = 0; sapp(c, tag, sizeof c); sapp(c, ">", sizeof c);
    int lo = slen(o), lc = slen(c); out[0] = 0;
    for (int i = 0; i + lo < n; i++) {
        int k = 0; while (k < lo && x[i + k] == o[k]) k++;
        if (k < lo) continue;
        int s = i + lo, e = s;
        while (e + lc <= n) { int q = 0; while (q < lc && x[e + q] == c[q]) q++; if (q == lc) break; e++; }
        if (e + lc > n) return;
        int m = 0; while (s < e && m < max - 1) { unsigned char ch = (unsigned char)x[s++]; if (ch >= 32 && ch < 127) out[m++] = (char)ch; else if (ch == 0xC2 || ch == 0xA9) { } else out[m++] = ' '; }
        out[m] = 0; return;
    }
}
static void attr_feld(const char* x, int n, const char* tag, const char* attr, char* out, int max) {   /* erstes <tag ... attr="..."> */
    char o[40]; o[0] = '<'; o[1] = 0; sapp(o, tag, sizeof o); int lo = slen(o), la = slen(attr); out[0] = 0;
    for (int i = 0; i + lo < n; i++) {
        int k = 0; while (k < lo && x[i + k] == o[k]) k++;
        if (k < lo || (x[i + lo] != ' ' && x[i + lo] != '\n' && x[i + lo] != '\t')) continue;
        for (int j = i + lo; j < n && x[j] != '>'; j++) {
            if (x[j] == ' ' || x[j] == '\n' || x[j] == '\t') {
                int q = 0; while (q < la && j + 1 + q < n && x[j + 1 + q] == attr[q]) q++;
                if (q == la && x[j + 1 + la] == '=' && x[j + 2 + la] == '"') {
                    int s2 = j + 3 + la, m = 0; while (s2 < n && x[s2] != '"' && m < max - 1) out[m++] = x[s2++]; out[m] = 0; return;
                }
            }
        }
    }
}
struct puf { uint8_t* d; uint32_t n, cap; };
static int puf_schreib(void* u, const uint8_t* d, uint32_t n) { struct puf* p = (struct puf*)u; uint32_t k = p->cap - p->n; if (k > n) k = n; ar_cpy(p->d + p->n, d, k); p->n += k; return 0; }

/* ───── Oberflaeche ───── */
static int dirty = 1;
static void knopf(int x, int y, int w, const char* t, int aktiv) {
    gfx_fill_rect(win, x, y, w, 24, COLOR_GREY); gfx_draw_bevel(win, x, y, w, 24, 0);
    gfx_draw_text(win, x + (w - 8 * slen(t)) / 2, y + 4, t, aktiv ? COLOR_BLACK : COLOR_DARK_GREY);
}
static void groesse_text(uint64_t v, char* o, int max) {
    o[0] = 0; uint64_t mb = v >> 20; if (mb < 10) { ar_zahl(o, v >> 10, max); sapp(o, " KB", max); } else { ar_zahl(o, mb, max); sapp(o, " MB", max); }
}
static void kurz(char* d, const char* s, int maxz) { int n = slen(s); if (n <= maxz) { scpy(d, s, maxz + 1); return; } d[0] = '.'; d[1] = '.'; d[2] = '.'; scpy(d + 3, s + n - (maxz - 3), maxz - 2); }
static void zeichnen(void) {
    char t[300], g[24], g2[24];
    gfx_fill_rect(win, 0, 0, B, H, COLOR_GREY);
    gfx_draw_text(win, 12, 10, msix ? "Setup-Assistent (MSIX-Paket)" : "Setup-Assistent (Squirrel-Paket)", COLOR_BLACK);
    gfx_draw_bevel(win, 8, 30, B - 16, 2, 0);
    if (stufe == 0 || stufe == 1 || stufe == 2) {
        scpy(t, "Programm:  ", sizeof t); sapp(t, titel, sizeof t); if (version[0]) { sapp(t, "  ", sizeof t); sapp(t, version, sizeof t); } gfx_draw_text(win, 16, 44, t, COLOR_BLACK);
        scpy(t, "Hersteller: ", sizeof t); sapp(t, hersteller[0] ? hersteller : "(unbekannt)", sizeof t); gfx_draw_text(win, 16, 62, t, COLOR_BLACK);
        if (beschr[0]) { kurz(t, beschr, 66); gfx_draw_text(win, 16, 80, t, COLOR_DARK_GREY); }
        groesse_text(gesamt_b, g, 24); scpy(t, msix ? "Groesse entpackt: " : "Paket: ", sizeof t); sapp(t, g, sizeof t); if (!msix) sapp(t, ", entpackt etwa 3x so gross", sizeof t); gfx_draw_text(win, 16, 102, t, COLOR_BLACK);
        scpy(t, "Ziel: ", sizeof t); sapp(t, ziel, sizeof t); kurz(t, t, 66); gfx_draw_text(win, 16, 120, t, COLOR_BLACK);
    }
    if (stufe == 0) {
        gfx_draw_text(win, 16, 164, msix ? "Win95OS hat keinen Windows-Paketmanager (MSIX)." : "Dieses Setup braucht das .NET Framework, das Win95OS nicht hat.", COLOR_BLACK);
        gfx_draw_text(win, 16, 180, "Dieser Assistent entpackt das Programm selbst.", COLOR_BLACK);
        gfx_draw_bevel(win, 16, 142, 14, 14, 1); if (desk) gfx_draw_text(win, 19, 142, "x", COLOR_BLACK);
        gfx_draw_text(win, 38, 142, "Verknuepfung auf dem Desktop anlegen", COLOR_BLACK);
        gfx_draw_text(win, 16, 200, details ? "Details <<" : "Details >>", COLOR_NAVY);
        if (details) {
            gfx_draw_text(win, 24, 218, "Nicht nachgebildet: Selbstaktualisierung (Update.exe),", COLOR_DARK_GREY);
            gfx_draw_text(win, 24, 234, "Erststart-Aufruf. Ob das Programm laeuft, zeigt erst der Start.", COLOR_DARK_GREY);
        }
        knopf(16, H - 40, 120, "Installieren", 1); knopf(148, H - 40, 100, "Abbrechen", 1);
    } else if (stufe == 1) {
        gfx_draw_text(win, 16, 148, abbr ? "Wird abgebrochen ..." : "Entpacke ...  (Esc bricht ab)", COLOR_BLACK);
        kurz(t, aktuell, 66); gfx_draw_text(win, 16, 166, t, COLOR_DARK_GREY);
        int bw = B - 32, f = gesamt_b ? (int)(fertig_b * (uint64_t)bw / gesamt_b) : 0; if (f > bw) f = bw;
        gfx_draw_bevel(win, 16, 188, bw, 20, 0); gfx_fill_rect(win, 18, 190, f > 4 ? f - 4 : 0, 16, COLOR_NAVY);
        groesse_text(fertig_b, g, 24); groesse_text(gesamt_b, g2, 24); scpy(t, g, sizeof t); sapp(t, " von ", sizeof t); sapp(t, g2, sizeof t); gfx_draw_text(win, 16, 214, t, COLOR_BLACK);
        knopf(16, H - 40, 100, "Abbrechen", 1);
    } else if (stufe == 2) {
        gfx_draw_text(win, 16, 150, "Fertig. Das Programm steht in der Programmliste.", COLOR_BLACK);
        gfx_draw_text(win, 16, 168, "Squirrels Update.exe wurde nicht ausgefuehrt (.NET).", COLOR_DARK_GREY);
        knopf(16, H - 40, 100, "Starten", 1); knopf(128, H - 40, 100, "Schliessen", 1);
    } else {
        gfx_draw_text(win, 16, 50, "Die Installation ist nicht gelungen.", COLOR_RED);
        kurz(t, fehler, 66); gfx_draw_text(win, 16, 74, t, COLOR_BLACK);
        knopf(16, H - 40, 100, "Schliessen", 1);
    }
    gfx_flush();
}
static void pumpe(int erzwingen) {
    uint64_t t = sys_get_ticks(); if (!erzwingen && t - pump_t < 25) return; pump_t = t;
    struct event e;
    while (evt_poll(&e)) { if (e.type == EVT_CLOSE || (e.type == EVT_KEY && e.param1 == 27)) abbr = 1; else if (e.type == EVT_CLICK && e.param1 >= 16 && e.param1 < 116 && e.param2 >= H - 40 && e.param2 < H - 16) abbr = 1; }
    zeichnen();
}

/* ───── Dateisystem ───── */
static void ordner_kette(const char* pfad) {         /* alle Ordner bis zum letzten '\' anlegen (ab "X:\") */
    char t[260]; scpy(t, pfad, sizeof t);
    for (int i = 1; t[i]; i++) if (t[i] == '\\') { t[i] = 0; dir_create(t); t[i] = '\\'; }
}
static int ist_unter(const char* name, const char* pre) { int i = 0; while (pre[i]) { if (name[i] != pre[i]) return 0; i++; } return 1; }

/* ───── Entpacken ───── */
static int ex_fd = -1;
static char lastdir[260]; static int lastdir_n = -1;
static int cb_daten(void* u, const uint8_t* d, uint32_t n) {
    (void)u;
    if (ex_fd >= 0 && n) { if (file_write(ex_fd, d, n) != (int)n) { voll = 1; abbr = 1; return 1; } }
    fertig_b += n; pumpe(0); return abbr;
}
static void cb_ende(void* u, int i, int ok) { (void)u; (void)i; (void)ok; if (ex_fd >= 0) { file_close(ex_fd); ex_fd = -1; } }

static int zielpfad(const char* name, char* out, int max) {      // lib/net45/x/y -> <ziel>\x\y
    const char* r = name + pre; scpy(out, ziel, max); sapp(out, "\\", max);
    int n = slen(out);
    for (; *r && n < max - 1; r++) {
        char c = *r;
        if (c == '%' && r[1] && r[2]) { int h = 0, ok = 1; for (int k = 1; k <= 2; k++) { char d = r[k]; int v = (d >= '0' && d <= '9') ? d - '0' : (d >= 'a' && d <= 'f') ? d - 'a' + 10 : (d >= 'A' && d <= 'F') ? d - 'A' + 10 : -1; if (v < 0) ok = 0; h = h * 16 + (v < 0 ? 0 : v); } if (ok) { c = (char)h; r += 2; } }
        out[n++] = (c == '/') ? '\\' : c;
    }
    out[n] = 0;
    return n < max - 1;
}
static int cb_beginn2(void* u, int i) {
    (void)u; struct ar_eintrag* e = &A2.e[i]; char p[260];
    scpy(aktuell, e->name + pre, sizeof aktuell);
    if (!zielpfad(e->name, p, sizeof p)) return 1;
    if (e->ordner) { ordner_kette(p); dir_create(p); return 1; }
    { int ld = 0, k = 0; for (; p[k]; k++) if (p[k] == '\\') ld = k;       /* Ordner nur anlegen, wenn er sich geaendert hat (Tausende Dateien je Ordner) */
      int gleich = (ld == lastdir_n); for (k = 0; gleich && k < ld; k++) if (p[k] != lastdir[k]) gleich = 0;
      if (!gleich) { ordner_kette(p); for (k = 0; k < ld && k < (int)sizeof lastdir - 1; k++) lastdir[k] = p[k]; lastdir[k] = 0; lastdir_n = ld; } }
    int cr = file_create(p);
    if (cr != 0) { file_delete(p); cr = file_create(p); }         /* gibt es sie schon (erneute Installation): ersetzen */
    if (cr != 0) { scpy(fehler, "Nicht anlegbar: ", sizeof fehler); sapp(fehler, p, sizeof fehler); abbr = 1; return -1; }
    ex_fd = file_open(p); if (ex_fd < 0) { scpy(fehler, "Nicht zu oeffnen: ", sizeof fehler); sapp(fehler, p, sizeof fehler); abbr = 1; return -1; }
    return 0;
}
static void loeschen_alles(void) {                // halb installiert gilt nicht: erst PROGRAMM.INF, dann Dateien
    char p[260]; scpy(p, ziel, sizeof p); sapp(p, "\\PROGRAMM.INF", sizeof p); file_delete(p);
    for (int i = 0; i < A2.n; i++) if (sel2[i] && !A2.e[i].ordner && zielpfad(A2.e[i].name, p, sizeof p)) file_delete(p);
}

static void zeichen_name(char* d, const char* s, int max) {   // nur Buchstaben, Ziffern, Leerzeichen, - _ .
    int n = 0; for (int i = 0; s[i] && n < max - 1; i++) { char c = s[i]; if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '-' || c == '_' || c == '.' || c == ' ') d[n++] = c; }
    d[n] = 0;
}

/* Setup-Datei oeffnen und das Paket lesen; Rueckgabe 1 = bereit zum Installieren, sonst fehler[] gesetzt */
static int msix_vorbereiten(void) {
    fd2 = file_open(setup_pfad); if (fd2 < 0) { scpy(fehler, "Die Paketdatei liess sich nicht oeffnen.", sizeof fehler); return 0; }
    int64_t g = file_groesse64(fd2); if (g <= 0) { scpy(fehler, "Die Paketdatei ist leer.", sizeof fehler); return 0; }
    if (ar_oeffnen(&A2, lies2, 0, (uint64_t)g, E2, MAXE, "x.zip") <= 0 || A2.art != AR_ZIP) { scpy(fehler, "Die Paketdatei ist kein gueltiges ZIP (.msix/.appx).", sizeof fehler); return 0; }
    pre = 0; msix = 1;
    int mi = -1; for (int i = 0; i < A2.n; i++) if (!w95_strcmp(A2.e[i].name, "AppxManifest.xml")) mi = i;
    if (mi < 0) { scpy(fehler, "AppxManifest.xml fehlt im Paket.", sizeof fehler); return 0; }
    static uint8_t x[65536]; struct puf p = { x, 0, sizeof x - 1 };
    if (ar_lesen(&A2, mi, puf_schreib, &p, 0, ~0ull) != 0) { scpy(fehler, "AppxManifest.xml nicht lesbar.", sizeof fehler); return 0; }
    x[p.n] = 0; char t[64];
    attr_feld((char*)x, (int)p.n, "Identity", "Name", id, sizeof id);
    attr_feld((char*)x, (int)p.n, "Identity", "Version", version, sizeof version);
    attr_feld((char*)x, (int)p.n, "Application", "Executable", exename, sizeof exename);
    xml_feld((char*)x, (int)p.n, "PublisherDisplayName", hersteller, sizeof hersteller);
    xml_feld((char*)x, (int)p.n, "DisplayName", t, sizeof t);
    xml_feld((char*)x, (int)p.n, "Description", beschr, sizeof beschr);
    for (int i = 0; exename[i]; i++) if (exename[i] == '/') exename[i] = '\\';
    if (!id[0]) scpy(id, "Paket", sizeof id);
    zeichen_name(id, id, sizeof id);
    scpy(titel, (t[0] && !(t[0] == 'm' && t[1] == 's' && t[2] == '-')) ? t : id, sizeof titel);
    if (!exename[0]) { scpy(fehler, "Das Paket enthaelt kein Programm (Application Executable).", sizeof fehler); return 0; }
    scpy(ziel, "C:\\PROGRAMME(Ix64)\\", sizeof ziel); sapp(ziel, id, sizeof ziel);
    uint64_t summe = 0;
    for (int i = 0; i < A2.n; i++) {
        const char* nm = A2.e[i].name; sel2[i] = 1;
        if (ist_unter(nm, "AppxMetadata/") || !w95_strcmp(nm, "[Content_Types].xml") || !w95_strcmp(nm, "AppxBlockMap.xml") || !w95_strcmp(nm, "AppxSignature.p7x")) sel2[i] = 0;
        if (sel2[i] && !A2.e[i].ordner) summe += A2.e[i].groesse;
    }
    gesamt_b = summe;
    return 1;
}

static int vorbereiten(void) {
    if (msix) return msix_vorbereiten();
    fd1 = file_open(setup_pfad); if (fd1 < 0) { scpy(fehler, "Die Setup-Datei liess sich nicht oeffnen.", sizeof fehler); return 0; }
    if (!pe_daten_ressource()) { scpy(fehler, "Kein Squirrel-Setup (Ressource DATA fehlt).", sizeof fehler); return 0; }
    if (ar_oeffnen(&A1, lies1, 0, res_gr, E1, 64, "x.zip") <= 0 || A1.art != AR_ZIP) { scpy(fehler, "Das Paket in der Setup-Datei ist kein ZIP.", sizeof fehler); return 0; }
    int ni = -1; for (int i = 0; i < A1.n; i++) { int n = slen(A1.e[i].name); if (n > 6 && !w95_strcmp(A1.e[i].name + n - 6, ".nupkg")) ni = i; }
    if (ni < 0) { scpy(fehler, "Keine .nupkg im Setup gefunden.", sizeof fehler); return 0; }
    /* Zwischendatei im Ziel (nicht in TEMP: dort ist nicht sicher genug Platz) */
    scpy(id, A1.e[ni].name, sizeof id); { int q = 0; while (id[q] && id[q] != '-') q++; id[q] = 0; }
    scpy(titel, id, sizeof titel);
    scpy(ziel, "C:\\PROGRAMME(Ix64)\\", sizeof ziel);
    {   /* Name und Version aus dem Dateinamen vorab, genauer aus der .nuspec nach dem Entpacken */
        scpy(version, "", sizeof version);
    }
    scpy(ziel, "C:\\PROGRAMME(Ix64)\\", sizeof ziel); sapp(ziel, id, sizeof ziel);
    scpy(tmpdat, ziel, sizeof tmpdat); sapp(tmpdat, "\\paket.tmp", sizeof tmpdat);
    gesamt_b = A1.e[ni].groesse;
    return ni + 1;
}

static void nuspec_lesen(void) {
    for (int i = 0; i < A2.n; i++) {
        int n = slen(A2.e[i].name); if (n < 7 || w95_strcmp(A2.e[i].name + n - 7, ".nuspec")) continue;
        static uint8_t x[8192]; struct puf p = { x, 0, sizeof x - 1 }; struct ar_ev dummy; (void)dummy;
        if (ar_lesen(&A2, i, puf_schreib, &p, 0, ~0ull) != 0) return;
        x[p.n] = 0; char t[64];
        xml_feld((char*)x, (int)p.n, "title", t, sizeof t); if (t[0]) zeichen_name(titel, t, sizeof titel);
        xml_feld((char*)x, (int)p.n, "version", version, sizeof version);
        xml_feld((char*)x, (int)p.n, "authors", hersteller, sizeof hersteller);
        xml_feld((char*)x, (int)p.n, "description", beschr, sizeof beschr);
        return;
    }
}

/* ar_lesen kennt kein beginn/ende: Zwischendatei selbst anlegen */
static int nupkg_entpacken(int idx) {
    file_delete(tmpdat); if (file_create(tmpdat) != 0) { scpy(fehler, "Zwischendatei nicht anlegbar (Platz oder Berechtigung).", sizeof fehler); return 0; }
    ex_fd = file_open(tmpdat); if (ex_fd < 0) { scpy(fehler, "Zwischendatei nicht zu oeffnen.", sizeof fehler); return 0; }
    scpy(aktuell, A1.e[idx].name, sizeof aktuell);
    int r = ar_lesen(&A1, idx, cb_daten, 0, 0, ~0ull);
    file_close(ex_fd); ex_fd = -1;
    if (voll) { scpy(fehler, "Der Datentraeger ist voll.", sizeof fehler); return 0; }
    if (abbr) { scpy(fehler, "Abgebrochen.", sizeof fehler); return 0; }
    if (r != 0) { scpy(fehler, A1.fehler[0] ? A1.fehler : "Die Paketdatei liess sich nicht entpacken.", sizeof fehler); return 0; }
    return 1;
}

static void inf_schreiben(void) {
    char t[900]; t[0] = 0;
    sapp(t, "# Installiert vom Setup-Assistenten\nName=", sizeof t); sapp(t, id, sizeof t);
    sapp(t, "\nVersion=", sizeof t); sapp(t, version, sizeof t);
    sapp(t, "\nHersteller=", sizeof t); sapp(t, hersteller, sizeof t);
    sapp(t, "\nBeschreibung=", sizeof t); sapp(t, beschr[0] ? beschr : titel, sizeof t);
    sapp(t, "\nLaufzeit=Windows\nProgramm=", sizeof t); sapp(t, exename, sizeof t); sapp(t, "|", sizeof t); sapp(t, titel, sizeof t);
    sapp(t, "\nRechte=Dateien, Netzwerk\nDaten=Ja\n", sizeof t);
    char p[260]; scpy(p, ziel, sizeof p); sapp(p, "\\PROGRAMM.INF", sizeof p);
    file_delete(p); if (file_create(p) != 0) return; int fd = file_open(p); if (fd < 0) return;
    file_write(fd, t, (size_t)slen(t)); file_close(fd);
}

static int los(int ni) {
    stufe = 1; abbr = voll = 0; fertig_b = 0; fehler[0] = 0; pumpe(1);
    ordner_kette(ziel); dir_create(ziel);
    uint64_t g_alt = gesamt_b;
    if (msix) goto msix_los;
    gesamt_b = A1.e[ni].groesse;
    int ok = nupkg_entpacken(ni);
    if (!ok) { file_delete(tmpdat); return 0; }
    fd2 = file_open(tmpdat); struct dir_eintrag de;
    if (fd2 < 0 || file_stat(tmpdat, &de) != 0) { scpy(fehler, "Zwischendatei nicht lesbar.", sizeof fehler); return 0; }
    uint64_t gr2 = de.groesse; if (gr2 == 0xFFFFFFFFu) { int64_t g = file_groesse64(fd2); if (g > 0) gr2 = (uint64_t)g; }
    if (ar_oeffnen(&A2, lies2, 0, gr2, E2, MAXE, "x.zip") <= 0 || A2.art != AR_ZIP) { scpy(fehler, "Das Anwendungspaket (.nupkg) ist kein gueltiges ZIP.", sizeof fehler); file_close(fd2); file_delete(tmpdat); return 0; }
    nuspec_lesen();
    /* Auswahl: alles unter lib/net45/ ; Hauptprogramm = groesste .exe direkt darin (ohne "_ExecutionStub") */
    uint64_t summe = 0, best = 0; int bi = -1;
    for (int i = 0; i < A2.n; i++) {
        sel2[i] = 0; const char* nm = A2.e[i].name; if (!ist_unter(nm, "lib/net45/") || slen(nm) <= 10) continue;
        sel2[i] = 1; if (!A2.e[i].ordner) summe += A2.e[i].groesse;
        const char* r = nm + 10; int hat = 0, n = slen(r); for (int q = 0; q < n; q++) if (r[q] == '/') hat = 1;
        if (!hat && n > 4 && !w95_strcmp(r + n - 4, ".exe") && A2.e[i].groesse > best) { int stub = 0; for (int q = 0; q + 13 < n; q++) if (r[q] == '_' && r[q + 1] == 'E' && r[q + 2] == 'x') stub = 1; if (!stub) { best = A2.e[i].groesse; bi = i; } }
    }
    if (bi < 0) { scpy(fehler, "Im Paket steht keine .exe unter lib/net45.", sizeof fehler); file_close(fd2); file_delete(tmpdat); return 0; }
    scpy(exename, A2.e[bi].name + 10, sizeof exename);
    gesamt_b = summe; fertig_b = 0; (void)g_alt;
msix_los:
    if (msix) fertig_b = 0;
    struct ar_ev ev = { cb_beginn2, cb_daten, cb_ende, 0 };
    A2.fehler[0] = 0; int r = ar_alle(&A2, sel2, &ev);
    if (ex_fd >= 0) { file_close(ex_fd); ex_fd = -1; }
    file_close(fd2); fd2 = -1; if (!msix) file_delete(tmpdat);
    if (voll) { scpy(fehler, "Der Datentraeger ist voll oder nicht beschreibbar.", sizeof fehler); loeschen_alles(); return 0; }
    if (r == -2 || abbr) { if (!fehler[0]) scpy(fehler, "Abgebrochen.", sizeof fehler); loeschen_alles(); return 0; }
    if (A2.nfehler) { scpy(fehler, A2.fehler[0] ? A2.fehler : "Einzelne Dateien liessen sich nicht entpacken.", sizeof fehler); loeschen_alles(); return 0; }
    inf_schreiben();
    if (desk) { char p[260]; scpy(p, ziel, sizeof p); sapp(p, "\\", sizeof p); sapp(p, exename, sizeof p); desktop_verknuepfung(p, titel); }
    return 1;
}

void _start(void) {
    win = win_create("Setup-Assistent", 60, 60, B + 6, H + 24);
    if (win < 0) sys_exit();
    { uint64_t gr = (uint64_t)MAXE * (sizeof(struct ar_eintrag) + 1); void* m = sys_alloc((gr + 4095) / 4096);
      if (m) { E2 = (struct ar_eintrag*)m; sel2 = (uint8_t*)m + (uint64_t)MAXE * sizeof(struct ar_eintrag); } }
    if (!E2) { scpy(fehler, "Kein Speicher fuer die Dateiliste.", sizeof fehler); stufe = 3; }
    if (stufe == 0 && start_arg(setup_pfad, 260) <= 0) { scpy(fehler, "Kein Setup angegeben.", sizeof fehler); stufe = 3; }
    int ni = 0;
    { int n = slen(setup_pfad); if (n > 5) { const char* e = setup_pfad + n - 5; if (!w95_strcmp(e, ".msix") || !w95_strcmp(e, ".MSIX") || !w95_strcmp(e, ".appx") || !w95_strcmp(e, ".APPX")) msix = 1; } }
    if (stufe == 0) { ni = vorbereiten(); if (!ni) stufe = 3; else ni--; }
    /* Titel/Version/Hersteller stehen erst nach dem Entpacken der .nuspec fest; vorab genuegt der Name aus dem Dateinamen */
    if (stufe == 0 && !msix) {
        const char* p = A1.e[ni].name; int q = 0; while (p[q] && p[q] != '-') q++; if (p[q] == '-') { int k = 0; q++; while (p[q] && p[q] != '-' && k < 31) version[k++] = p[q++]; version[k] = 0; }
        scpy(hersteller, "", sizeof hersteller); scpy(beschr, "Paket aus der Setup-Datei", sizeof beschr);
    }
    struct event e;
    while (!zu) {
        if (dirty) { zeichnen(); dirty = 0; }
        if (!evt_wait(&e)) break;
        do {
            if (e.type == EVT_CLOSE) zu = 1;
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) {
                if (e.param1 == 27) { if (stufe != 1) zu = 1; }
                else if ((e.param1 == '\n' || e.param1 == '\r') && stufe == 0) { if (los(ni)) stufe = 2; else stufe = 3; dirty = 1; }
                else if ((e.param1 == '\n' || e.param1 == '\r') && stufe == 2) { char p[260]; scpy(p, ziel, sizeof p); sapp(p, "\\", sizeof p); sapp(p, exename, sizeof p); datei_mit_programm_oeffnen(p); zu = 1; }
            } else if (e.type == EVT_CLICK) {
                int x = e.param1, y = e.param2; dirty = 1;
                if (stufe == 0) {
                    if (y >= H - 40 && y < H - 16 && x >= 16 && x < 136) { if (los(ni)) stufe = 2; else stufe = 3; }
                    else if (y >= H - 40 && y < H - 16 && x >= 148 && x < 248) zu = 1;
                    else if (y >= 200 && y < 216 && x >= 16 && x < 120) details = !details;
                    else if (y >= 142 && y < 158 && x >= 16 && x < 330) desk = !desk;
                } else if (stufe == 2) {
                    if (y >= H - 40 && y < H - 16 && x >= 16 && x < 116) { char p[260]; scpy(p, ziel, sizeof p); sapp(p, "\\", sizeof p); sapp(p, exename, sizeof p); datei_mit_programm_oeffnen(p); zu = 1; }
                    else if (y >= H - 40 && y < H - 16 && x >= 128 && x < 228) zu = 1;
                } else if (stufe == 3) { if (y >= H - 40 && y < H - 16 && x >= 16 && x < 116) zu = 1; }
            }
        } while (!zu && evt_poll(&e));
        dirty = 1;
    }
    if (fd1 >= 0) file_close(fd1);
    win_destroy(win);
    sys_exit();
}
