/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * JavaScript im Browser: QuickJS (ES2023) + DOM-Anbindung. Schnittstelle nach aussen: js_dom.h (jsd_*).
 *
 * Aufbau: Die C-Seite stellt nur wenige Grundfunktionen bereit (Objekt "D": Baum, Attribute, Formulare, Selektoren ...,
 * siehe O_-Liste unten); die Web-Schnittstellen (Event, Node, Element, Document, window, URL, Storage, Zeitgeber ...) baut
 * kernel/qjs_prelude.js daraus auf. Jeder Knoten hat hoechstens EIN Wrapper-Objekt (Zeiger in dom_node.jsobj); wird ein
 * Teilbaum freigegeben, loest dn_wrapper_frei den Wrapper vom Knoten.
 *
 * Alle Aufrufe in die Engine laufen ueber qg_aufruf (grosser eigener Stack, abort() wird abgefangen). Nach einem abort() ist
 * JavaScript auf dieser Seite beendet (S.tot).
 *
 * Zeichensatz (Nov 2026): der DOM-Baum haelt UTF-8 wie die C-Seite von QuickJS; an der Grenze wird nur noch kopiert.
 * Zeichenketten aus dem System (Latin-1, z. B. Dateinamen) erkennt jstr an ungueltigem UTF-8 und setzt sie um.
 * Positionen in Zeichenketten zaehlt JavaScript in UTF-16-Einheiten, der DOM in Byte: O_sel/O_selset rechnen um.
 */
#include "netdev.h"
#include "quickjs.h"
#include "heap.h"
#include "qjs_glue.h"
#include "js_dn.h"
#include "audiodec.h"
#include "dateizugriff.h"
#include "medienzugriff.h"
#include "cookies.h"
#include "webspeicher.h"
#include "canvas.h"
#include "webgl.h"
#include "wgsl.h"
#include "netstrom.h"
#include "hoeflich.h"
#include "js_dom.h"
#include "utf8.h"
#include "ec_p256.h"
#include "webgeraete.h"
#include "validierung.h"
#include "libregexp.h"
static int muster_pruefen(const char* muster, const char* wert);
struct dom_node* jsd_edit_host; struct dom_node* jsd_edit_knoten; int jsd_edit_byte; int jsd_edit_sel; int jsd_mod;   /* Bearbeitung (contenteditable): Host, Schreibmarke */

struct dom_node;
extern int jsd_erlaubt;
extern const char* (*jsd_skript_lader)(const char* src);
extern const char* (*jsd_skript_grund)(const char* src);
extern const char* (*jsd_modul_holen)(const char* name);
extern void (*jsd_url_aufloesen)(const char* basis, const char* name, char* out, int max);
extern void (*jsd_viewport)(int* w, int* h, int* sx, int* sy);
extern void (*jsd_vp_scrollen)(int x, int y, int sanft);
extern int jsd_maus_pos[4];
/* Seitenzoom (cssval.c): die Seite rechnet in Geraetepixeln, JavaScript sieht CSS-Pixel */
extern int g_css_zoom_pm;
static int zaus(int v) { if (g_css_zoom_pm == 1000) return v; long r = ((long)v * 1000 + (v >= 0 ? g_css_zoom_pm / 2 : -g_css_zoom_pm / 2)) / g_css_zoom_pm; return (int)r; }
static int zein(int v) { if (g_css_zoom_pm == 1000) return v; return (int)(((long)v * g_css_zoom_pm + (v >= 0 ? 500 : -500)) / 1000); }
static char g_seiten_url[600];   /* Adresse der Seite: Namensbasis fuer Module (Netzseiten) */
extern int (*jsd_video_start)(struct dom_node* v);
extern int css_prop_registrieren(const char* name, int nl, const char* syn, int sl, int inh, const char* init, int il);
extern int css_syntax_passt(const char* syn, int sl, const char* v, int vl);
extern int dn_dirty;
extern void render_highlight_loeschen(void);
extern void wm_mark_dirty(void);
extern int render_highlight_add(struct dom_node* t, int von, int bis, const char* bg, const char* fg, int deko);
extern int (*jsd_video_stat)(struct dom_node* v, int* z, unsigned* pos, unsigned* dauer);
extern void (*jsd_video_steuern)(struct dom_node* v, int op, int wert);
/* Media Source (mse.c) + Steuerung des Videoplayers (videoplayer.c) */
void mse_neu_sitzung(void); int mse_puffer_neu(int art); int mse_anhaengen(int id, const void* d, unsigned n);
int mse_bereich(int id, unsigned* von, unsigned* bis); int mse_entfernen(int id, unsigned von_ms, unsigned bis_ms); void mse_ende_setzen(int e); void mse_dauer_setzen(unsigned ms); const char* mse_fehlertext(void);
int programm_videoplayer_mse_start(void); unsigned programm_videoplayer_pos_ms(void); int programm_videoplayer_zustand(void);
void programm_videoplayer_pause_setzen(int p); void programm_videoplayer_springen(unsigned ms); const char* programm_videoplayer_fehler(void);
extern int (*jsd_strom_oeffnen)(int art, const char* methode, const char* url, const char* kopf, const void* body, int body_len, const char* protokolle, int flags, char* fehler, int fmax);
extern int (*jsd_netz_start)(int id, const char* methode, const char* url, const char* kopf, const void* body, int body_len, int flags);
int html_unicode_nach_latin1(unsigned long cp);
int anim_wa_starten(struct dom_node* n, const char* stufen, int dauer_ms, int verzoegerung_ms, int iterationen1000, int richtung, int fuellung, const char* timing, int* id_out);
void anim_wa_steuern(int id, int op, int wert);
int anim_wa_zustand(int id, int* zeit_ms);
void dn_jsobj_reset(void);
JSValue qjs_wasm_op(JSContext* ctx, int argc, JSValueConst* argv); JSValue qjs_cache_op(JSContext* ctx, int argc, JSValueConst* argv); JSValue qjs_sw_page_op(JSContext* ctx, int argc, JSValueConst* argv); void qjs_wasm_ctx_frei(JSContext* ctx); void qjs_wasm_reset(void);
int qjs_deadline_ueberschritten(JSContext* ctx);
void jsd_sw_seite_setzen(const char* url); void jsd_sw_seite_ende(void);
static int w_starten(JSContext* ctx, JSValueConst* argv, int argc);
static JSValue w_senden(JSContext* ctx, int id, JSValueConst v);
static void w_beenden(int id);
static void worker_alle_frei(void);
static JSValue w_holen(JSContext* ctx, int id);

extern const char qjs_prelude_start[], qjs_prelude_ende[];

#define LADE_FRIST_MS   6000
/* Mit grossem Heap (grosse Seiten wie YouTube): Ereignis-/Timer-Aufrufe duerfen laenger rechnen. */
static uint32_t ereignis_frist(void);
#define EREIGNIS_FRIST_MS ereignis_frist()
#define SPEICHER_MAX    (28u << 20)
/* Mit grossem Heap darf die Engine mehr: Haelfte des Heaps (hoechstens 160 MB). */
static uint32_t speicher_limit(void) { uint64_t h = heap_total_bytes() / 2; if (h > (160u << 20)) h = 160u << 20; return h > SPEICHER_MAX ? (uint32_t)h : SPEICHER_MAX; }
static uint32_t ereignis_frist(void) { return speicher_limit() > SPEICHER_MAX ? 10000u : 2500u; }

typedef struct {
    JSRuntime* rt; JSContext* ctx; int aktiv, tot, unterbrochen;
    JSClassID cid, pcid;
    JSValue p_el, p_text, p_doc, p_komm, p_frag, p_tags, p_svg;   /* p_svg: Prototypen fuer Elemente unter <svg> (Tag -> Prototyp, "*" = SVGElement) */
    JSValue f_fire, f_tick, f_fokus, f_feld, f_fehler, f_geladen, f_bereit, f_netz, f_flush, f_strom, f_anim, f_hash, f_msg;
    long long next_due; unsigned long long deadline;
    struct dom_node* fokus_c;
    int nskript, envid;
} QS;
static QS S;
/* Umgebung, in der gerade gerechnet wird: 0 = die Seite, 1..FE_MAX = ein <iframe> mit eigenen Skripten (eigene Laufzeit, eigene Adresse, eigenes Dokument). */
static int g_env = 0;
#define FE_MAX 8
static int fe_id_von_host(struct dom_node* host);
static struct dom_node* fe_host(int id);
static const char* fe_name_von(int id); static int fe_eltern_von(int id); static int fe_popup_von(int id); static int fe_ist_kind_von(int id, int env);
static int fe_post(JSContext* ctx, int ziel, JSValueConst daten, const char* zo, const char* vo);
static void fe_haupt_nav(const char* url);
static uint8_t* w_serialisieren(JSContext* ctx, JSValueConst v, size_t* len);
static void strom_env_merken(int id, int env);
static int env_von_knoten(struct dom_node* n);
static int env_ausfuehren(int eid, void (*fn)(void*), void* a, unsigned frist_ms);
static void frames_beenden(void);
static int frames_tick(unsigned long long ms);
struct dom_node* dn_wurzel_von(struct dom_node* n);
int dn_zust_groesse(void); void dn_zust_sichern(void* p); void dn_zust_laden(const void* p); void dn_zust_neu(void* p, struct dom_node* doc, const char* url);
void dn_zust_nav_setzen(void* p, const char* u); void dn_jsobj_reset_ab(struct dom_node* n);
extern const char* dn_msg_praefix;
int jsd_frames_erlaubt = 1;               /* Ansicht > "Skripte in eingebetteten Seiten": 1 = <iframe> mit eigenen Skripten bekommen eine eigene Laufzeit */
void (*jsd_frame_umgebung)(const char* url) = 0;   /* Browser: Skript-Lader auf die Adresse des Frames einstellen (url) / zuruecksetzen (0) */

/* ───────── Zeichensatz ───────── */
/* JS-Wert -> UTF-8 (malloc, mit free freizugeben); 0 bei Ausnahme. NUL im Inhalt beendet die Zeichenkette (wie bisher). */
static char* lstr(JSContext* ctx, JSValueConst v) {
    size_t len; const char* u = JS_ToCStringLen(ctx, &len, v); if (!u) return 0;
    char* o = (char*)malloc(len + 1); if (o) { memcpy(o, u, len); o[len] = 0; }
    JS_FreeCString(ctx, u); return o;
}
/* UTF-8 (DOM) -> JS-Zeichenkette; ungueltiges UTF-8 gilt als Latin-1 (Zeichenketten aus dem System) */
static JSValue jstr(const char* s) {
    if (!s) return JS_NULL;
    size_t n = strlen(s); int gut = 1;
    for (size_t i = 0; i < n; ) { if ((unsigned char)s[i] < 0x80) { i++; continue; } uint32_t cp; int l = utf8_lesen(s, (int)i, (int)n, &cp); if (cp == 0xFFFD && l == 1) { gut = 0; break; } i += (size_t)l; }
    if (gut) return JS_NewStringLen(S.ctx, s, n);
    size_t j = 0; char* b = (char*)malloc(n * 3 + 1); if (!b) return JS_NewString(S.ctx, "");
    for (size_t i = 0; i < n; i++) { unsigned char c = (unsigned char)s[i]; if (c < 0x80) b[j++] = (char)c; else j += (size_t)utf8_schreiben(c, b + j); }
    JSValue v = JS_NewStringLen(S.ctx, b, j); free(b); return v;
}
/* Skriptquelltext (UTF-8 seit Nov 2026) als malloc-Kopie; ungueltiges UTF-8 (alte Latin-1-Quellen) wird umgesetzt */
static char* skript_utf8(const char* q) {
    size_t n = strlen(q); int gut = 1;
    for (size_t i = 0; i < n; ) { if ((unsigned char)q[i] < 0x80) { i++; continue; } uint32_t cp; int l = utf8_lesen(q, (int)i, (int)n, &cp); if (cp == 0xFFFD && l == 1) { gut = 0; break; } i += (size_t)l; }
    char* u = (char*)malloc(gut ? n + 1 : n * 3 + 1); if (!u) return 0;
    if (gut) { memcpy(u, q, n + 1); return u; }
    size_t j = 0; for (size_t i = 0; i < n; i++) { unsigned char c = (unsigned char)q[i]; if (c < 0x80) u[j++] = (char)c; else j += (size_t)utf8_schreiben(c, u + j); }
    u[j] = 0; return u;
}
/* ohne Latin-1-Umsetzung: Adressen, Cookies, Speicher, Netzdaten sind UTF-8 */
static JSValue rstr(const char* s) { return s ? JS_NewString(S.ctx, s) : JS_NULL; }
static JSValue jstr_frei(char* s) { JSValue v = jstr(s); dn_frei(s); return v; }

/* ───────── Meldungen ───────── */
static void text_ausnahme(JSContext* ctx, JSValueConst e, char* out, size_t max) {
    const char* s = JS_ToCString(ctx, e); size_t n = 0;
    if (s) { for (; s[n] && n < max - 1; n++) out[n] = s[n]; JS_FreeCString(ctx, s); }
    out[n] = 0;
    if (JS_IsObject(e)) {
        JSValue st = JS_GetPropertyStr(ctx, e, "stack");
        if (JS_IsString(st)) {
            const char* t = JS_ToCString(ctx, st);
            if (t) {
                const char* a = t; while (*a) { while (*a == ' ' || *a == '\n') a++; if (a[0] == 'a' && a[1] == 't' && a[2] == ' ') break; while (*a && *a != '\n') a++; }
                if (*a && n + 8 < max) { out[n++] = ' '; out[n++] = ' '; out[n++] = ' '; for (; *a && *a != '\n' && n < max - 1; a++) out[n++] = *a; out[n] = 0; }
                JS_FreeCString(ctx, t);
            }
        }
        JS_FreeValue(ctx, st);
    }
}
static char g_skript_name[96];   /* Skript, das gerade laeuft (fuer die Zeitlimit-Meldung) */
static int g_nutzer_abbruch;   /* 1 = Skript wurde auf Wunsch des Nutzers angehalten (nicht wegen der Frist) */
const char* jsd_skript_name(void) { return g_skript_name; }
/* Stichprobe: alle 5 s Eigenzeit "Funktion@Zeile:Spalte" der gerade laufenden Stelle (Anzeige beim Seitenaufbau + serielle Ausgabe),
 * damit man bei langen Skripten sieht, ob sie weiterkommen (wechselnde Stellen) oder in einer Schleife haengen (immer dieselbe). */
static char g_probe[96]; static long long g_probe_ms;
/* Fortschritts-Verlaengerung: Laeuft ein grosses Hauptskript an der Frist vorbei, aber die Stichproben der letzten 20 s zeigen wechselnde
 * Stellen (es kommt voran, haengt also nicht in einer Schleife), wird die Frist um 60 s verlaengert - hoechstens bis 30 min Gesamtzeit.
 * Zeigen die Stichproben dieselbe Stelle, gilt es als Schleife und das Skript wird abgebrochen. Der Nutzer kann jederzeit abbrechen. */
#define PR_HIST 4
static char g_pr_hist[PR_HIST][96]; static int g_abbruch_s, g_abbruch_art;   /* Zeit bis zum Abbruch (s); 1 = Hauptskript, 2 = Ereignis/Zeitgeber */
static int g_pr_n, g_dehnbar; static long long g_skript_start_ms;
static int pr_fortschritt(void) {
    if (g_pr_n < PR_HIST) return 0;
    int versch = 0;
    for (int i = 0; i < PR_HIST; i++) { int neu = 1; for (int j = 0; j < i; j++) if (!strcmp(g_pr_hist[i], g_pr_hist[j])) neu = 0; versch += neu; }
    return versch >= 3;
}
const char* jsd_skript_probe(void) { return g_probe; }
static void probe_nehmen(void) {
    JSValue e = JS_NewError(S.ctx); if (JS_IsException(e)) { JSValue x = JS_GetException(S.ctx); JS_FreeValue(S.ctx, x); return; }
    JSValue st = JS_GetPropertyStr(S.ctx, e, "stack");
    if (JS_IsString(st)) {
        const char* t = JS_ToCString(S.ctx, st);
        if (t) {
            const char* a = t; while (*a && !(a[0] == 'a' && a[1] == 't' && a[2] == ' ')) a++;
            if (*a) {
                a += 3; char nm[40]; int n = 0; while (*a && *a != ' ' && *a != '\n' && n < 39) nm[n++] = *a++; nm[n] = 0;
                const char* ez = a; while (*ez && *ez != '\n') ez++;          /* Zeilenende; Position steht am Ende vor ')' */
                const char* z = ez; if (z > a && z[-1] == ')') z--;
                const char* p = z; int dp = 0; while (p > a && dp < 2) { p--; if (*p == ':') dp++; }
                char pos[24]; int pn = 0; if (dp == 2) for (const char* c = p + 1; c < z && pn < 23; c++) pos[pn++] = *c; pos[pn] = 0;
                int o = 0; for (int i = 0; nm[i] && o < 60; i++) g_probe[o++] = nm[i];
                if (pn) { g_probe[o++] = '@'; for (int i = 0; pos[i] && o < 94; i++) g_probe[o++] = pos[i]; }
                g_probe[o] = 0;
                { if (g_pr_n == PR_HIST) { for (int i = 0; i < PR_HIST - 1; i++) strcpy(g_pr_hist[i], g_pr_hist[i + 1]); strcpy(g_pr_hist[PR_HIST - 1], g_probe); } else strcpy(g_pr_hist[g_pr_n++], g_probe); }
                char m[160]; int k = 0; const char* pre = "[js] Stichprobe: "; while (*pre) m[k++] = *pre++; for (int i = 0; g_probe[i] && k < 150; i++) m[k++] = g_probe[i]; m[k++] = '\n'; m[k] = 0; serial_debug_print(m);
            }
            JS_FreeCString(S.ctx, t);
        }
    }
    JS_FreeValue(S.ctx, st); JS_FreeValue(S.ctx, e);
}
static void melde_ausnahme(void) {
    JSContext* ctx = S.ctx; JSValue e = JS_GetException(ctx);
    char t[600];
    if (S.unterbrochen) {
        /* Zeitlimit: Skriptname und oberste Stapelzeile mitmelden, damit man den Verursacher findet */
        char m[420]; const char* k = g_nutzer_abbruch ? "Skript angehalten (auf Wunsch)" : "Skript abgebrochen: Zeitlimit ueberschritten (Endlosschleife?)"; int q = 0; int na_ = g_nutzer_abbruch; g_nutzer_abbruch = 0;
        while (*k && q < 120) m[q++] = *k++;
        if (!na_) { char z[40]; int zn = 0; const char* a = g_abbruch_art == 1 ? " [Hauptskript, " : " [Ereignis/Zeitgeber, "; while (*a) z[zn++] = *a++; { char d[12]; int dn = 0, v = g_abbruch_s; if (!v) d[dn++] = '0'; while (v) { d[dn++] = (char)('0' + v % 10); v /= 10; } while (dn) z[zn++] = d[--dn]; } z[zn++] = ' '; z[zn++] = 's'; z[zn++] = ']'; z[zn] = 0; for (int i = 0; z[i]; i++) m[q++] = z[i]; }
        if (g_skript_name[0]) { k = " in "; while (*k) m[q++] = *k++; for (int i = 0; g_skript_name[i] && q < 220; i++) m[q++] = g_skript_name[i]; }
        { JSValue st = JS_GetPropertyStr(ctx, e, "stack");
          if (JS_IsString(st)) { const char* sz = JS_ToCString(ctx, st);
              if (sz) { k = " | "; while (*k) m[q++] = *k++; for (int i = 0, z = 0; sz[i] && q < (int)sizeof m - 2 && z < 2; i++) { if (sz[i] == '\n') { z++; if (z < 2) { m[q++] = ' '; m[q++] = '<'; m[q++] = ' '; } } else m[q++] = sz[i]; } JS_FreeCString(ctx, sz); } }
          JS_FreeValue(ctx, st); }
        m[q] = 0; dn_msg(m); dn_fehler_zaehlen(); JS_FreeValue(ctx, e); return; }
    if (!JS_IsUndefined(S.f_fehler)) {
        JSValue r = JS_Call(ctx, S.f_fehler, JS_UNDEFINED, 1, (JSValueConst*)&e);
        if (JS_IsException(r)) { JSValue e2 = JS_GetException(ctx); JS_FreeValue(ctx, e2); text_ausnahme(ctx, e, t, sizeof t); dn_msg(t); dn_fehler_zaehlen(); }
        JS_FreeValue(ctx, r);
    } else { text_ausnahme(ctx, e, t, sizeof t); dn_msg(t); dn_fehler_zaehlen(); }
    JS_FreeValue(ctx, e);
}
static void rej_melden(void);
static void pump(void) {
    for (int i = 0; i < 200000; i++) {
        JSContext* c2 = 0; int r = JS_ExecutePendingJob(S.rt, &c2);
        if (r == 0) break;
        if (r < 0) melde_ausnahme();
    }
    rej_melden();
}
static long long g_abgabe_ms; static int g_wartezaehler;   /* wartende Hauptschleife: nur jeden 8. Pruefpunkt abgeben (zaehlt Pruefpunkte, nicht Zeit: bei gesperrten Interrupts steht die Uhr) */
static int unterbrechen(JSContext* ctx, void* o) {
    (void)ctx; (void)o;
    long long t = dn_ms();
    if (bg_abbruch_haken && bg_abbruch_haken()) { g_nutzer_abbruch = 1; S.unterbrochen = 1; return 1; }
    if (t > S.deadline) {
        if (g_dehnbar && t - g_skript_start_ms < 1800000 && pr_fortschritt()) { S.deadline = t + 60000; }
        else { g_abbruch_s = (int)((t - g_skript_start_ms) / 1000); g_abbruch_art = g_dehnbar ? 1 : 2; S.unterbrochen = 1; return 1; }
    }
    if (S.ctx && t - g_probe_ms >= 5000) { if (g_probe_ms) probe_nehmen(); g_probe_ms = t; }
    /* Laeuft das Skript in der Hintergrund-Task des Browsers, gibt es regelmaessig die Sperre ab (Oberflaeche bleibt bedienbar);
     * die Zeit, die andere Tasks dabei brauchen, zaehlt nicht gegen die Frist. */
    if (bg_hoeflich_haken && (t - g_abgabe_ms >= 25 || (bg_lock_wartet() && ++g_wartezaehler >= 8))) { bg_hoeflich_haken(); g_wartezaehler = 0; long long n = dn_ms(); S.deadline += n - t; g_abgabe_ms = n; }
    /* In der Hauptschleife (Zeitgeber, Ereignisse, Nachlauf nach dem Laden) gibt es keine Abgabe: dort wenigstens die
     * Netzwerkkarten zwischendurch leeren, sonst laeuft ihr Empfangsring bei langen Skripten ueber (netdev.c). */
    else if (!bg_hoeflich_haken) netdev_poll_zwischendurch();
    return 0;
}
/* Nicht behandelte Promise-Ablehnungen: erst nach dem Leeren der Mikrotask-Warteschlange melden (ein spaeterer
 * catch/await im selben Durchlauf zaehlt noch als behandelt). */
#define REJ_MAX 16
static struct { JSValue p, grund; int belegt; } REJ[REJ_MAX];
static void rej(JSContext* c, JSValueConst promise, JSValueConst reason, bool is_handled, void* o) {
    (void)o;
    if (is_handled) {
        for (int i = 0; i < REJ_MAX; i++) if (REJ[i].belegt && JS_VALUE_GET_PTR(REJ[i].p) == JS_VALUE_GET_PTR(promise)) { JS_FreeValue(c, REJ[i].p); JS_FreeValue(c, REJ[i].grund); REJ[i].belegt = 0; }
        return;
    }
    for (int i = 0; i < REJ_MAX; i++) if (!REJ[i].belegt) { REJ[i].p = JS_DupValue(c, promise); REJ[i].grund = JS_DupValue(c, reason); REJ[i].belegt = 1; return; }
    { static int einmal; if (S.ctx && !einmal) { einmal = 1; dn_msg("Promise abgelehnt (weitere nicht behandelte Ablehnungen nicht einzeln aufgefuehrt)"); dn_fehler_zaehlen(); } else if (!S.ctx) einmal = 0; }
}
static void rej_melden(void) {
    for (int i = 0; i < REJ_MAX; i++) if (REJ[i].belegt) {
        int fertig = 0;
        { JSValue g = JS_GetGlobalObject(S.ctx); JSValue f = JS_GetPropertyStr(S.ctx, g, "__ablehnung");
          if (JS_IsFunction(S.ctx, f)) { JSValue gr = REJ[i].grund; JSValue r = JS_Call(S.ctx, f, JS_UNDEFINED, 1, (JSValueConst*)&gr); if (JS_IsException(r)) JS_FreeValue(S.ctx, JS_GetException(S.ctx)); else fertig = 1; JS_FreeValue(S.ctx, r); }
          JS_FreeValue(S.ctx, f); JS_FreeValue(S.ctx, g); }
        if (!fertig) { char t[600]; char p[] = "Promise abgelehnt: "; size_t n = sizeof p - 1; memcpy(t, p, n);
        text_ausnahme(S.ctx, REJ[i].grund, t + n, sizeof t - n); dn_msg(t); dn_fehler_zaehlen(); }
        JS_FreeValue(S.ctx, REJ[i].p); JS_FreeValue(S.ctx, REJ[i].grund); REJ[i].belegt = 0;
    }
}
static void rej_leeren(void) { for (int i = 0; i < REJ_MAX; i++) if (REJ[i].belegt) { JS_FreeValue(S.ctx, REJ[i].p); JS_FreeValue(S.ctx, REJ[i].grund); REJ[i].belegt = 0; } }

/* ───────── Wrapper ───────── */
static void wrapper_fin(JSRuntime* rt, JSValue v) {
    (void)rt; struct dom_node* n = (struct dom_node*)JS_GetOpaque(v, S.cid); if (n) dn_jsobj_setzen(n, 0);
}
static void wrapper_frei(struct dom_node* n) {
    void* p = dn_jsobj(n); if (!p || !S.ctx) return;
    JSValue v = JS_MKPTR(JS_TAG_OBJECT, p);
    JS_SetOpaque(v, 0); dn_jsobj_setzen(n, 0); JS_FreeValue(S.ctx, v);
}
static JSValue wrap(struct dom_node* n) {
    JSContext* ctx = S.ctx;
    if (!n) return JS_NULL;
    void* p = dn_jsobj(n);
    if (p) return JS_DupValue(ctx, JS_MKPTR(JS_TAG_OBJECT, p));
    JSValue proto; int t = dn_typ(n);
    switch (t) {
    case 4: case 7: case 10: proto = JS_GetPropertyStr(ctx, S.p_tags, t == 4 ? "#cdata" : t == 7 ? "#pi" : "#dt"); if (!JS_IsObject(proto)) { JS_FreeValue(ctx, proto); proto = JS_DupValue(ctx, S.p_komm); } break;
    case 1:
        if (n->sflag & SF_XML) { proto = JS_GetPropertyStr(ctx, S.p_tags, "#xel"); if (JS_IsObject(proto)) break; JS_FreeValue(ctx, proto); }
        if (JS_IsObject(S.p_svg) && dn_im_svg(n)) {
            proto = JS_GetPropertyStr(ctx, S.p_svg, dn_tag(n));
            if (!JS_IsObject(proto)) { JS_FreeValue(ctx, proto); proto = JS_GetPropertyStr(ctx, S.p_svg, "*"); }
            if (JS_IsObject(proto)) break;
            JS_FreeValue(ctx, proto);
        }
        proto = JS_GetPropertyStr(ctx, S.p_tags, dn_tag(n)); if (!JS_IsObject(proto)) { JS_FreeValue(ctx, proto); proto = JS_DupValue(ctx, S.p_el); } break;
    case 3: proto = JS_DupValue(ctx, S.p_text); break;
    case 8: proto = JS_DupValue(ctx, S.p_komm); break;
    case 11: proto = JS_DupValue(ctx, S.p_frag); break;
    default: proto = JS_DupValue(ctx, S.p_doc); break;
    }
    JSValue o = JS_NewObjectProtoClass(ctx, proto, S.cid); JS_FreeValue(ctx, proto);
    if (JS_IsException(o)) return o;
    JS_SetOpaque(o, n); dn_jsobj_setzen(n, JS_VALUE_GET_PTR(o));
    return JS_DupValue(ctx, o);       /* das Original behaelt der Knoten */
}
static struct dom_node* nd(JSValueConst v) { return (struct dom_node*)JS_GetOpaque(v, S.cid); }
static void pfad_fin(JSRuntime* rt, JSValue v) { (void)rt; void* p = JS_GetOpaque(v, S.pcid); if (p) cv_pfad_frei((struct vg_pfad*)p); }
static struct vg_pfad* pf(JSValueConst v) { return JS_IsObject(v) ? (struct vg_pfad*)JS_GetOpaque(v, S.pcid) : 0; }
static int dvgf(double d) { if (!(d == d)) return 0; if (d > 32767.0) d = 32767.0; if (d < -32767.0) d = -32767.0; return (int)(d * 65536.0 + (d >= 0 ? 0.5 : -0.5)); }
/* D.cv(ziel, op, ...): Zahlen -> 16.16, Zeichenkette -> s, Knoten -> Quelle, Path2D-Handle -> Pfad, ArrayBuffer -> Puffer */
static JSValue cv_aufruf(JSContext* ctx, int argc, JSValueConst* argv) {
    int op = 0; JS_ToInt32(ctx, &op, argv[1]);
    if (op < 0 || op >= CV_ANZ) return JS_UNDEFINED;
    struct dom_node* n = nd(argv[0]); struct vg_pfad* ziel = pf(argv[0]); struct vg_pfad* qpfad = 0;
    int a[64]; int na = 0; char* str = 0; struct dom_node* quelle = 0; const void* buf = 0; size_t blen = 0;
    for (int i = 2; i < argc; i++) {
        JSValueConst v = argv[i];
        if (JS_IsNumber(v)) { double d; if (!JS_ToFloat64(ctx, &d, v) && na < 64) a[na++] = dvgf(d); }
        else if (JS_IsBool(v)) { if (na < 64) a[na++] = JS_ToBool(ctx, v) ? 65536 : 0; }
        else if (JS_IsString(v)) { free(str); str = lstr(ctx, v); }
        else if (JS_IsObject(v)) {
            struct vg_pfad* q = pf(v);
            if (q) { if (!ziel) ziel = q; else qpfad = q; }
            else if (nd(v)) quelle = nd(v);
            else { size_t sz = 0; uint8_t* bp = JS_GetArrayBuffer(ctx, &sz, v); if (bp) { buf = bp; blen = sz; } else JS_FreeValue(ctx, JS_GetException(ctx)); }
        }
    }
    int res[8] = { 0 }; long r = 0; JSValue ret;
    if (op == CV_png) {
        free(str); uint32_t pl = 0; uint8_t* pd = n ? cv_png(n, &pl) : 0;
        if (!pd) return JS_NULL;
        ret = JS_NewArrayBufferCopy(ctx, pd, pl); cv_frei(pd); return ret;
    }
    if (op == CV_pnew) {
        struct vg_pfad* p = cv_pfad_neu();
        if (!p) { free(str); return JS_NULL; }
        if (str) cv_op(0, p, CV_svgpfad, 0, 0, str, 0, 0, 0, 0, 0, res);
        else if (ziel) { int m[6] = { 65536, 0, 0, 65536, 0, 0 }; cv_op(0, p, CV_addpfad, m, 6, 0, 0, ziel, 0, 0, 0, res); }
        free(str);
        JSValue o = JS_NewObjectClass(ctx, (int)S.pcid); if (JS_IsException(o)) { cv_pfad_frei(p); return o; }
        JS_SetOpaque(o, p); return o;
    }
    if (op == CV_addpfad) buf = qpfad;
    void* aus = 0; unsigned auslen = 0;
    if (op == CV_getimg && na >= 4) {
        long w = (a[2] + 32768) >> 16, h = (a[3] + 32768) >> 16;
        if (w > 0 && h > 0 && w * h <= 4L * 1024 * 1024) { auslen = (unsigned)(w * h * 4); aus = calloc(1, auslen); }
        if (!aus) { free(str); return JS_NULL; }
    }
    r = cv_op(n, ziel, op, a, na, str, quelle, buf, (unsigned)blen, aus, auslen, res);
    free(str);
    switch (op) {
    case CV_gettransform: { ret = JS_NewArray(ctx); for (int i = 0; i < 6; i++) JS_SetPropertyUint32(ctx, ret, (uint32_t)i, JS_NewFloat64(ctx, res[i] / 65536.0)); return r ? ret : (JS_FreeValue(ctx, ret), JS_NULL); }
    case CV_farbe: return r ? JS_NewFloat64(ctx, (double)(unsigned)res[0]) : JS_NewFloat64(ctx, -1);
    case CV_messen: return r ? JS_NewFloat64(ctx, res[0] / 65536.0) : JS_NewFloat64(ctx, 0);
    case CV_groesse: { if (!r) return JS_NULL; ret = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, ret, 0, JS_NewInt32(ctx, res[0])); JS_SetPropertyUint32(ctx, ret, 1, JS_NewInt32(ctx, res[1])); return ret; }
    case CV_getimg: { if (!r) { free(aus); return JS_NULL; } ret = JS_NewArrayBufferCopy(ctx, (const uint8_t*)aus, auslen); free(aus); return ret; }
    }
    return JS_NewBool(ctx, r != 0);
}

/* D.gl(knoten, op, ...): Zahlen -> double, Zeichenkette -> s, ArrayBuffer -> Puffer. Rueckgabe: undefined = nicht moeglich, true, Zahl, Zeichenkette, Feld, ArrayBuffer */
static JSValue gl_aufruf(JSContext* ctx, int argc, JSValueConst* argv) {
    int op = 0; JS_ToInt32(ctx, &op, argv[1]);
    if (op < 0 || op >= GLO_ANZ) return JS_UNDEFINED;
    struct dom_node* n = nd(argv[0]); if (!n) return JS_UNDEFINED;
    double a[64]; int na = 0; char* str = 0; const void* buf = 0; size_t blen = 0;
    for (int i = 2; i < argc; i++) {
        JSValueConst v = argv[i];
        if (JS_IsNumber(v)) { double d; if (!JS_ToFloat64(ctx, &d, v) && na < 64) a[na++] = d; }
        else if (JS_IsBool(v)) { if (na < 64) a[na++] = JS_ToBool(ctx, v) ? 1 : 0; }
        else if (JS_IsString(v)) { free(str); str = lstr(ctx, v); }
        else if (JS_IsObject(v)) { size_t sz = 0; uint8_t* bp = JS_GetArrayBuffer(ctx, &sz, v); if (bp || sz == 0) { buf = bp ? bp : (const void*)a; blen = sz; if (!bp) { JS_FreeValue(ctx, JS_GetException(ctx)); buf = 0; } } else JS_FreeValue(ctx, JS_GetException(ctx)); }
    }
    struct gl_ret* r = (struct gl_ret*)calloc(1, sizeof *r); if (!r) { free(str); return JS_UNDEFINED; }
    int ok = gl_op(n, op, a, na, str, buf, (unsigned)blen, r);
    free(str);
    JSValue ret;
    if (!ok) ret = JS_UNDEFINED;
    else if (r->bytes) { ret = JS_NewArrayBufferCopy(ctx, (const uint8_t*)r->bytes, r->nbytes); free(r->bytes); }
    else if (r->has_str && r->nv == 0) ret = JS_NewString(ctx, r->str);
    else if (r->has_str || r->nv > 1) {
        ret = JS_NewArray(ctx); uint32_t k = 0;
        if (r->has_str) JS_SetPropertyUint32(ctx, ret, k++, JS_NewString(ctx, r->str));
        for (int i = 0; i < r->nv; i++) JS_SetPropertyUint32(ctx, ret, k++, JS_NewFloat64(ctx, r->v[i]));
    }
    else if (r->nv == 1) ret = JS_NewFloat64(ctx, r->v[0]);
    else ret = JS_TRUE;
    free(r); return ret;
}


/* D.wg(op, ...): WebGPU-Compute (wgsl.c). Zahlen -> a[], Zeichenketten -> s[0..1], ArrayBuffer -> bufs[].
 * 0 = uebersetzen (s0 = Quelltext, s1 = "name=wert;..." Overrides; Zahl 1 = lenient), 1 = Info, 2 = Dispatch, 3 = freigeben */
#define WG_MAXMOD 512
static struct wg_mod* wg_tab[WG_MAXMOD + 1];
static void wg_alle_frei(void) { for (int i = 1; i <= WG_MAXMOD; i++) if (wg_tab[i]) { wg_free(wg_tab[i]); wg_tab[i] = 0; } wp_pipe_all_free(); }
static int wg_hat(const char* s, const char* p) { while (*p) if (*s++ != *p++) return 0; return 1; }
static double wg_zahl(const char* s, const char** end) {
    double v = 0; int neg = 0; if (*s == '-') { neg = 1; s++; } else if (*s == '+') s++;
    if (wg_hat(s, "true")) { *end = s + 4; return 1; } if (wg_hat(s, "false")) { *end = s + 5; return 0; }
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    if (*s == '.') { s++; double f = 0.1; while (*s >= '0' && *s <= '9') { v += (*s++ - '0') * f; f *= 0.1; } }
    if (*s == 'e' || *s == 'E') { s++; int en = 0, es = 1; if (*s == '-') { es = -1; s++; } else if (*s == '+') s++; while (*s >= '0' && *s <= '9') en = en * 10 + (*s++ - '0'); double p = 1; for (int i = 0; i < en && i < 330; i++) p *= 10; v = es < 0 ? v / p : v * p; }
    *end = s; return neg ? -v : v;
}
/* ---- Ressourcen (Texturen/Sampler/Puffer) aus Zahlenlisten ---- */
struct wgres { struct wg_data d[32]; struct wg_tex tx[32]; struct wg_samp sm[32]; int nd; };
static const char* wg_view(const double* a, int na, int* p, uint8_t** bp, size_t* bsz, int nb, struct wg_tex* t) {
    if (*p + 14 > na) return "bad texture arguments";
    const double* v = a + *p; *p += 14; memset(t, 0, sizeof *t);
    int bi = (int)v[0]; if (bi < 0 || bi >= nb || !bp[bi]) return "texture memory missing";
    t->fmt = (int)v[1]; t->dim = (int)v[2]; t->w = (int)v[3]; t->h = (int)v[4]; t->d = (int)v[5]; t->levels = (int)v[6]; t->samples = (int)v[7];
    t->base_level = (int)v[8]; t->nlevels = (int)v[9]; t->base_layer = (int)v[10]; t->nlayers = (int)v[11]; t->vdim = (int)v[12]; t->aspect = (int)v[13];
    size_t tot = wp_tex_prep(t); if (!tot || tot > bsz[bi]) return "texture memory too small";
    t->data = bp[bi]; return 0;
}
/* Block: nbind, nbind * (k0,k1,k2), ntex, ntex*14, nsmp, nsmp*10. k0>=0 Puffer(bufIdx,off,size), -1 frei, -2 Textur k1, -3 Sampler k1 */
static const char* wg_res(const double* a, int na, int* p, uint8_t** bp, size_t* bsz, int nb, struct wgres* R) {
    if (*p >= na) return "bad resource arguments";
    int nbind = (int)a[(*p)++]; if (nbind < 0 || nbind > 32 || *p + 3 * nbind > na) return "bad resource arguments";
    const double* tr = a + *p; *p += 3 * nbind;
    if (*p >= na) return "bad resource arguments";
    int ntex = (int)a[(*p)++]; if (ntex < 0 || ntex > 32) return "too many textures";
    for (int i = 0; i < ntex; i++) { const char* e = wg_view(a, na, p, bp, bsz, nb, &R->tx[i]); if (e) return e; }
    if (*p >= na) return "bad resource arguments";
    int nsm = (int)a[(*p)++]; if (nsm < 0 || nsm > 32 || *p + 10 * nsm > na) return "too many samplers";
    for (int i = 0; i < nsm; i++) {
        const double* v = a + *p; *p += 10; struct wg_samp* s = &R->sm[i]; memset(s, 0, sizeof *s);
        s->addr[0] = (uint8_t)v[0]; s->addr[1] = (uint8_t)v[1]; s->addr[2] = (uint8_t)v[2]; s->mag = (uint8_t)v[3]; s->min = (uint8_t)v[4]; s->mip = (uint8_t)v[5]; s->cmp = (uint8_t)v[6];
        s->lmin = (float)v[7]; s->lmax = (float)v[8]; s->aniso = (int)v[9];
    }
    R->nd = nbind;
    for (int i = 0; i < nbind; i++) {
        int k0 = (int)tr[3 * i]; double k1 = tr[3 * i + 1], k2 = tr[3 * i + 2];
        if (k0 >= 0) {
            if (k0 >= nb || !bp[k0]) continue;
            if (k1 < 0 || k2 < 0 || k1 + k2 > (double)bsz[k0]) return "binding out of range";
            R->d[i].data = bp[k0] + (size_t)k1; R->d[i].size = (unsigned)k2;
        } else if (k0 == -2) { if ((int)k1 < 0 || (int)k1 >= ntex) return "bad texture binding"; R->d[i].tex = &R->tx[(int)k1]; }
        else if (k0 == -3) { if ((int)k1 < 0 || (int)k1 >= nsm) return "bad sampler binding"; R->d[i].smp = &R->sm[(int)k1]; }
    }
    return 0;
}
static int wg_ovparse(char* ov, const char** ovn, double* ovv, int nov, int max) {
    for (char* p = ov; p && *p && nov < max;) {
        char* eq = strchr(p, '='); if (!eq) break; *eq = 0; const char* en; double val = wg_zahl(eq + 1, &en); ovn[nov] = p; ovv[nov++] = val;
        p = (char*)en; while (*p && *p != ';') p++; if (*p == ';') { *p = 0; p++; }
    }
    return nov;
}
static JSValue wg_err2(JSContext* ctx, const char* m) { JSValue r = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, r, 0, JS_NewInt32(ctx, 0)); JS_SetPropertyUint32(ctx, r, 1, JS_NewString(ctx, m)); return r; }
static void wg_clearcol(const struct wp_fmt* f, const double* v, uint32_t o[4]) {
    for (int i = 0; i < 4; i++) { if (f->cls == 0) { float x = (float)v[i]; memcpy(&o[i], &x, 4); } else if (f->cls == 1) o[i] = (uint32_t)(int32_t)v[i]; else o[i] = (uint32_t)(int64_t)v[i]; }
}
static JSValue wg_aufruf(JSContext* ctx, int argc, JSValueConst* argv) {
    int op = 0; JS_ToInt32(ctx, &op, argv[0]);
    enum { MAXA = 2600, MAXB = 160 };
    double* a = (double*)malloc(sizeof(double) * MAXA); uint8_t** bp = (uint8_t**)malloc(sizeof(void*) * MAXB); size_t* bsz = (size_t*)malloc(sizeof(size_t) * MAXB);
    int na = 0; char* str[4] = { 0, 0, 0, 0 }; int ns = 0; int nb = 0; JSValue ret = JS_UNDEFINED; struct wgres* RS = 0; struct wgres* RF = 0;
    if (!a || !bp || !bsz) goto ende;
    for (int i = 1; i < argc; i++) {
        JSValueConst v = argv[i];
        if (JS_IsNumber(v)) { double d; if (!JS_ToFloat64(ctx, &d, v) && na < MAXA) a[na++] = d; }
        else if (JS_IsBool(v)) { if (na < MAXA) a[na++] = JS_ToBool(ctx, v) ? 1 : 0; }
        else if (JS_IsString(v)) { if (ns < 4) str[ns++] = lstr(ctx, v); }
        else if (JS_IsObject(v)) { size_t sz = 0; uint8_t* p = JS_GetArrayBuffer(ctx, &sz, v); if (p && nb < MAXB) { bp[nb] = p; bsz[nb] = sz; nb++; } else if (!p) { JS_FreeValue(ctx, JS_GetException(ctx)); if (nb < MAXB) { bp[nb] = 0; bsz[nb] = 0; nb++; } } }
    }
    if (op == 0) {
        if (!str[0]) goto ende;
        const char* ovn[64]; double ovv[64]; int nov = 0; int lenient = na > 0 && a[0] != 0;
        static const char len_name[] = "\x01lenient";
        if (lenient) { ovn[nov] = len_name; ovv[nov++] = 1; }
        nov = wg_ovparse(str[1], ovn, ovv, nov, 63);
        int id = 0; for (int i = 1; i <= WG_MAXMOD; i++) if (!wg_tab[i]) { id = i; break; }
        char err[300]; int line = 0, col = 0; struct wg_mod* m = id ? wg_compile(str[0], ovn, ovv, nov, err, sizeof err, &line, &col) : 0;
        if (m) { wg_tab[id] = m; ret = JS_NewInt32(ctx, id); }
        else {
            ret = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, ret, 0, JS_NewInt32(ctx, 0));
            JS_SetPropertyUint32(ctx, ret, 1, JS_NewString(ctx, id ? err : "too many shader modules")); JS_SetPropertyUint32(ctx, ret, 2, JS_NewInt32(ctx, line)); JS_SetPropertyUint32(ctx, ret, 3, JS_NewInt32(ctx, col));
        }
    } else if (op == 1 && na >= 1) {
        int id = (int)a[0]; if (id < 1 || id > WG_MAXMOD || !wg_tab[id]) goto ende; struct wg_mod* m = wg_tab[id];
        ret = JS_NewObject(ctx); JSValue en = JS_NewArray(ctx), bd = JS_NewArray(ctx);
        for (int i = 0; i < wg_nentry(m); i++) {
            const struct wg_entryinfo* e = wg_entry(m, i); JSValue o = JS_NewObject(ctx);
            JS_SetPropertyStr(ctx, o, "name", JS_NewString(ctx, e->name)); JS_SetPropertyStr(ctx, o, "stage", JS_NewInt32(ctx, e->stage)); JS_SetPropertyStr(ctx, o, "wx", JS_NewInt32(ctx, e->wx)); JS_SetPropertyStr(ctx, o, "wy", JS_NewInt32(ctx, e->wy)); JS_SetPropertyStr(ctx, o, "wz", JS_NewInt32(ctx, e->wz));
            JS_SetPropertyStr(ctx, o, "mask", JS_NewFloat64(ctx, (double)(uint32_t)e->bindmask)); JS_SetPropertyUint32(ctx, en, (uint32_t)i, o);
        }
        for (int i = 0; i < wg_nbind(m); i++) {
            const struct wg_bindinfo* b = wg_bind(m, i); JSValue o = JS_NewObject(ctx);
            JS_SetPropertyStr(ctx, o, "group", JS_NewInt32(ctx, b->group)); JS_SetPropertyStr(ctx, o, "binding", JS_NewInt32(ctx, b->binding)); JS_SetPropertyStr(ctx, o, "space", JS_NewInt32(ctx, b->space));
            JS_SetPropertyStr(ctx, o, "access", JS_NewInt32(ctx, b->access)); JS_SetPropertyStr(ctx, o, "min", JS_NewFloat64(ctx, b->minsize)); JS_SetPropertyStr(ctx, o, "name", JS_NewString(ctx, b->name));
            JS_SetPropertyStr(ctx, o, "tk", JS_NewInt32(ctx, b->tk)); JS_SetPropertyStr(ctx, o, "stype", JS_NewInt32(ctx, b->stype)); JS_SetPropertyStr(ctx, o, "sfmt", JS_NewInt32(ctx, b->sfmt));
            JS_SetPropertyUint32(ctx, bd, (uint32_t)i, o);
        }
        JS_SetPropertyStr(ctx, ret, "entries", en); JS_SetPropertyStr(ctx, ret, "binds", bd); JS_SetPropertyStr(ctx, ret, "wgbytes", JS_NewFloat64(ctx, wg_wgbytes(m)));
    } else if (op == 2 && na >= 6) {
        int id = (int)a[0]; if (id < 1 || id > WG_MAXMOD || !wg_tab[id]) { ret = JS_NewString(ctx, "invalid shader module"); goto ende; }
        RS = (struct wgres*)calloc(1, sizeof *RS); if (!RS) goto ende;
        int p = 5; const char* e = wg_res(a, na, &p, bp, bsz, nb, RS); if (e) { ret = JS_NewString(ctx, e); goto ende; }
        char err[200]; err[0] = 0;
        int ok = wg_dispatch(wg_tab[id], (int)a[1], RS->d, RS->nd, (unsigned)a[2], (unsigned)a[3], (unsigned)a[4], err, sizeof err);
        ret = ok ? JS_TRUE : JS_NewString(ctx, err);
    } else if (op == 3 && na >= 1) {
        int id = (int)a[0]; if (id >= 1 && id <= WG_MAXMOD && wg_tab[id]) { wg_free(wg_tab[id]); wg_tab[id] = 0; } ret = JS_TRUE;
    } else if (op == 30 && na >= 2 && str[0]) {            /* Render-Pipeline: s0 VS-Code, s1 VS-Overrides, s2 FS-Code, s3 FS-Overrides; a0 VS-Eintritt, a1 FS-Eintritt (-1 keiner), Rest = Beschreibung */
        const char* ovn[64]; double ovv[64]; char err[300]; int line, col; err[0] = 0;
        int nov = wg_ovparse(str[1] ? str[1] : (char*)"", ovn, ovv, 0, 63);
        struct wg_mod* vm = wg_compile(str[0], ovn, ovv, nov, err, sizeof err, &line, &col); struct wg_mod* fm = 0;
        if (!vm) { ret = wg_err2(ctx, err); goto ende; }
        if ((int)a[1] >= 0) {
            if (!str[2]) { wg_free(vm); goto ende; }
            const char* on2[64]; double ov2[64]; int n2 = wg_ovparse(str[3] ? str[3] : (char*)"", on2, ov2, 0, 63);
            fm = wg_compile(str[2], on2, ov2, n2, err, sizeof err, &line, &col); if (!fm) { wg_free(vm); ret = wg_err2(ctx, err); goto ende; }
        }
        int id = wp_pipe_create(vm, (int)a[0], fm, (int)a[1], a + 2, na - 2, err, sizeof err);
        if (id) ret = JS_NewInt32(ctx, id); else { wg_free(vm); if (fm) wg_free(fm); ret = wg_err2(ctx, err); }
    } else if (op == 31 && na >= 1) { wp_pipe_destroy((int)a[0]); ret = JS_TRUE;
    } else if (op == 32 && na >= 30) {                      /* Zeichnen */
        struct wp_drawcmd* D = (struct wp_drawcmd*)calloc(1, sizeof *D); RS = (struct wgres*)calloc(1, sizeof *RS); RF = (struct wgres*)calloc(1, sizeof *RF);
        if (!D || !RS || !RF) { free(D); ret = JS_NewString(ctx, "out of memory"); goto ende; }
        const char* e = 0; int p = 0;
        D->pipe = (int)a[0]; D->indexed = (int)a[1]; D->count = (unsigned)a[2]; D->ninst = (unsigned)a[3]; D->first = (unsigned)a[4]; D->firstinst = (unsigned)a[5]; D->basevtx = (int)a[6]; D->ifmt32 = (int)a[7]; D->dro = (int)a[8]; D->sro = ((int)a[9]) & 1; unsigned occn = 0; if (((int)a[9]) & 2) D->occ = &occn;
        for (int i = 0; i < 6; i++) D->vp[i] = (float)a[10 + i]; for (int i = 0; i < 4; i++) { D->sc[i] = (int)a[16 + i]; D->blendc[i] = (float)a[20 + i]; } D->sref = (unsigned)a[24];
        int nvb = (int)a[25]; p = 26; if (nvb < 0 || nvb > MAXVB || p + 3 * nvb + 4 > na) { e = "bad draw arguments"; goto draw_end; }
        for (int i = 0; i < nvb; i++, p += 3) { int bi = (int)a[p]; if (bi < 0 || bi >= nb || !bp[bi]) continue; double off = a[p + 1], sz = a[p + 2]; if (off < 0 || sz < 0 || off + sz > (double)bsz[bi]) { e = "vertex buffer out of range"; goto draw_end; } D->vb[i] = bp[bi] + (size_t)off; D->vbsize[i] = (size_t)sz; }
        { int bi = (int)a[p]; double off = a[p + 1], sz = a[p + 2]; p += 3; if (bi >= 0 && bi < nb && bp[bi]) { if (off < 0 || sz < 0 || off + sz > (double)bsz[bi]) { e = "index buffer out of range"; goto draw_end; } D->ib = bp[bi] + (size_t)off; D->ibsize = (size_t)sz; } }
        D->ncolor = (int)a[p++]; if (D->ncolor < 0 || D->ncolor > MAXRT) { e = "bad draw arguments"; goto draw_end; }
        for (int i = 0; i < D->ncolor; i++) { if (p < na && a[p] < 0) { memset(&D->color[i], 0, sizeof D->color[i]); p += 14; continue; } e = wg_view(a, na, &p, bp, bsz, nb, &D->color[i]); if (e) goto draw_end; }
        if (p >= na) { e = "bad draw arguments"; goto draw_end; }
        D->has_depth = (int)a[p++]; if (D->has_depth) { e = wg_view(a, na, &p, bp, bsz, nb, &D->depth); if (e) goto draw_end; }
        e = wg_res(a, na, &p, bp, bsz, nb, RS); if (e) goto draw_end;
        e = wg_res(a, na, &p, bp, bsz, nb, RF); if (e) goto draw_end;
        D->vbind = RS->d; D->nvbind = RS->nd; D->fbind = RF->d; D->nfbind = RF->nd;
        { char err[200]; err[0] = 0; int okd = wp_draw(D, err, sizeof err); int hasocc = D->occ != 0; ret = okd ? (hasocc ? JS_NewFloat64(ctx, (double)occn) : JS_TRUE) : JS_NewString(ctx, err); free(D); goto ende; }
    draw_end:
        free(D); ret = JS_NewString(ctx, e ? e : "bad draw arguments");
    } else if (op == 33 && na >= 14 + 8) {                  /* Ansicht fuellen */
        struct wg_tex t; int p = 0; const char* e = wg_view(a, na, &p, bp, bsz, nb, &t); if (e) { ret = JS_NewString(ctx, e); goto ende; }
        const struct wp_fmt* f = wp_fmt(t.fmt); uint32_t c[4]; wg_clearcol(f, a + p, c); p += 4;
        wp_clear_view(&t, c, (float)a[p], (uint32_t)a[p + 1], (int)a[p + 2], (int)a[p + 3], (int)a[p + 4]); ret = JS_TRUE;
    } else if (op == 34 && na >= 29) {                      /* Aufloesen: src-Ansicht, Schicht, dst-Ansicht, Level, Schicht */
        struct wg_tex s, d; int p = 0; const char* e = wg_view(a, na, &p, bp, bsz, nb, &s); if (e) { ret = JS_NewString(ctx, e); goto ende; }
        int sl = (int)a[p++]; e = wg_view(a, na, &p, bp, bsz, nb, &d); if (e) { ret = JS_NewString(ctx, e); goto ende; }
        wp_resolve(&s, sl, &d, d.base_level, d.base_layer); ret = JS_TRUE;
    } else if ((op == 40 || op == 41 || op == 43) && na >= 14 + 11) {   /* Kopie Puffer<->Textur, writeTexture */
        struct wg_tex t; int p = 0; const char* e = wg_view(a, na, &p, bp, bsz, nb, &t); if (e) { ret = JS_NewString(ctx, e); goto ende; }
        int ox = (int)a[p], oy = (int)a[p + 1], oz = (int)a[p + 2], w = (int)a[p + 3], h = (int)a[p + 4], d = (int)a[p + 5], asp = (int)a[p + 6]; int bi = (int)a[p + 7]; double boff = a[p + 8], bpr = a[p + 9], rpi = a[p + 10];
        if (bi < 0 || bi >= nb || !bp[bi] || boff < 0) { ret = JS_NewString(ctx, "buffer missing"); goto ende; }
        int ok = op == 41 ? wp_tex_to_buf(&t, t.base_level, ox, oy, oz, w, h, d, asp, bp[bi], bsz[bi], (size_t)boff, (size_t)bpr, (size_t)rpi)
                          : wp_buf_to_tex(&t, t.base_level, ox, oy, oz, w, h, d, asp, bp[bi], bsz[bi], (size_t)boff, (size_t)bpr, (size_t)rpi);
        ret = ok ? JS_TRUE : JS_NewString(ctx, "texture copy out of range");
    } else if (op == 42 && na >= 28 + 10) {                 /* Textur -> Textur */
        struct wg_tex s, d; int p = 0; const char* e = wg_view(a, na, &p, bp, bsz, nb, &s); if (e) { ret = JS_NewString(ctx, e); goto ende; } e = wg_view(a, na, &p, bp, bsz, nb, &d); if (e) { ret = JS_NewString(ctx, e); goto ende; }
        int ok = wp_tex_to_tex(&s, s.base_level, (int)a[p], (int)a[p + 1], (int)a[p + 2], &d, d.base_level, (int)a[p + 3], (int)a[p + 4], (int)a[p + 5], (int)a[p + 6], (int)a[p + 7], (int)a[p + 8], (int)a[p + 9]);
        ret = ok ? JS_TRUE : JS_NewString(ctx, "texture copy out of range");
    } else if (op == 44 && na >= 14 + 8) {                  /* externes Bild (RGBA8) -> Textur */
        struct wg_tex t; int p = 0; const char* e = wg_view(a, na, &p, bp, bsz, nb, &t); if (e) { ret = JS_NewString(ctx, e); goto ende; }
        int ox = (int)a[p], oy = (int)a[p + 1], oz = (int)a[p + 2], w = (int)a[p + 3], h = (int)a[p + 4], flip = (int)a[p + 5], pre = (int)a[p + 6], bi = (int)a[p + 7];
        if (bi < 0 || bi >= nb || !bp[bi] || bsz[bi] < (size_t)w * (size_t)h * 4) { ret = JS_NewString(ctx, "image data missing"); goto ende; }
        ret = wp_rgba8_to_tex(&t, t.base_level, ox, oy, oz, w, h, bp[bi], flip, pre) ? JS_TRUE : JS_NewString(ctx, "unsupported destination format for image copy");
    } else if (op == 50 && na >= 15) {                      /* Textur -> RGBA8 (Leinwand), a[14] = 1 vormultipliziert */
        struct wg_tex t; int p = 0; const char* e = wg_view(a, na, &p, bp, bsz, nb, &t); if (e) { ret = JS_NewString(ctx, e); goto ende; }
        int W = wp_lvw(&t, t.base_level), H = wp_lvh(&t, t.base_level); int prem = (int)a[p]; const struct wp_fmt* f = wp_fmt(t.fmt);
        uint8_t* out = (uint8_t*)malloc((size_t)W * H * 4); if (!out) goto ende;
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
            uint32_t r[4]; wp_fetch(&t, t.base_level, t.base_layer, x, y, 0, r); float c[4]; uint8_t* o = out + ((size_t)y * W + x) * 4;
            for (int i = 0; i < 4; i++) { memcpy(&c[i], &r[i], 4); if (f->cls != 0) c[i] = (float)(int32_t)r[i] / 255.0f; if (!(c[i] > 0)) c[i] = 0; if (c[i] > 1) c[i] = 1; }
            if (f->nch < 4) c[3] = 1;
            if (!prem) c[3] = 1; else if (c[3] > 0) { for (int i = 0; i < 3; i++) { c[i] /= c[3]; if (c[i] > 1) c[i] = 1; } }
            for (int i = 0; i < 4; i++) o[i] = (uint8_t)(c[i] * 255.0f + 0.5f);
        }
        ret = JS_NewArrayBufferCopy(ctx, out, (size_t)W * H * 4); free(out);
    } else if (op == 60) {                                  /* Textur-Formate */
        ret = JS_NewArray(ctx);
        for (int i = 1; i < wp_nfmt(); i++) {
            const struct wp_fmt* f = wp_fmt(i); JSValue o = JS_NewArray(ctx);
            JS_SetPropertyUint32(ctx, o, 0, JS_NewString(ctx, f->name)); JS_SetPropertyUint32(ctx, o, 1, JS_NewInt32(ctx, f->bpt)); JS_SetPropertyUint32(ctx, o, 2, JS_NewInt32(ctx, f->nch)); JS_SetPropertyUint32(ctx, o, 3, JS_NewInt32(ctx, f->cls));
            JS_SetPropertyUint32(ctx, o, 4, JS_NewInt32(ctx, f->depth)); JS_SetPropertyUint32(ctx, o, 5, JS_NewInt32(ctx, f->stencil)); JS_SetPropertyUint32(ctx, o, 6, JS_NewInt32(ctx, (int)f->flags)); JS_SetPropertyUint32(ctx, o, 7, JS_NewInt32(ctx, f->srgb));
            JS_SetPropertyUint32(ctx, ret, (uint32_t)(i - 1), o);
        }
    } else if (op == 61 && na >= 7) {                       /* Speicherbedarf einer Textur */
        struct wg_tex t; memset(&t, 0, sizeof t); t.fmt = (int)a[0]; t.dim = (int)a[1]; t.w = (int)a[2]; t.h = (int)a[3]; t.d = (int)a[4]; t.levels = (int)a[5]; t.samples = (int)a[6];
        ret = JS_NewFloat64(ctx, (double)wp_tex_prep(&t));
    } else if (op == 62) {                                  /* Vertexformate */
        ret = JS_NewArray(ctx);
        for (int i = 1; i < wp_nvfmt(); i++) { int n, c, z; const char* nm = wp_vfmt_name(i, &n, &c, &z); JSValue o = JS_NewArray(ctx);
            JS_SetPropertyUint32(ctx, o, 0, JS_NewString(ctx, nm)); JS_SetPropertyUint32(ctx, o, 1, JS_NewInt32(ctx, n)); JS_SetPropertyUint32(ctx, o, 2, JS_NewInt32(ctx, c)); JS_SetPropertyUint32(ctx, o, 3, JS_NewInt32(ctx, z)); JS_SetPropertyUint32(ctx, ret, (uint32_t)(i - 1), o); }
    }
ende:
    free(RS); free(RF); free(a); free(bp); free(bsz);
    for (int i = 0; i < 4; i++) free(str[i]); return ret;
}

static JSValue wrap_dok(struct dom_node* n);
/* ───────── Grundfunktionen (Objekt D) ───────── */
#define OPLIST(X) \
    X(typ,1) X(tag,1) X(eltern,1) X(erstes,1) X(letztes,1) X(naechstes,1) X(vorheriges,1) \
    X(attr,2) X(attrset,3) X(attrdel,2) X(attrnr,2) \
    X(anhaengen,2) X(vor,3) X(loesen,1) X(vorfahr,2) X(klon,2) X(neuel,1) X(neutext,1) X(neukomm,1) X(neudok,2) X(xneu,3) X(attrsetx,3) \
    X(text,1) X(textset,2) X(data,1) X(dataset,2) X(html,1) X(outer,1) X(htmlset,2) X(htmlein,3) X(schreiben,1) \
    X(passt,2) X(suche,3) X(id,2) X(dokfinden,1) \
    X(gueltig,1) X(edfokus,1) X(edcaret,2) X(edausw,4) X(edzeile,3) X(wert,1) X(wertset,2) X(haken,1) X(hakenset,2) X(sel,1) X(selset,2) X(istfeld,1) X(iststeuer,1) X(fokus,0) X(fokusset,1) X(reset,1) X(klick,1) X(submit,1) \
    X(nav,1) X(tab,1) X(aufl,2) X(lokaltext,1) X(anker,2) X(schrift,3) X(medien,4) X(cstil,2) X(geom,1) X(scrget,1) X(scrset,4) X(scrview,1) X(maus,0) X(vpset,3) X(viewport,0) X(msg,1) X(fehler,1) X(now,0) X(mod,0) X(wall,0) X(setnext,1) X(setprotos,1) X(svgprotos,1) X(url,0) \
    X(cookie,0) X(cookieset,1) X(lsget,2) X(lsset,3) X(netz,6) X(strom,4) X(anim,5) X(schatten,3) X(worker,5) X(utf8,1) X(video,1) X(vstat,1) X(vsteu,3) X(mse,4) X(cv,2) X(gl,2) X(wg,1) X(quelle,3) X(evalbenannt,2) X(zwlesen,0) X(zwsetzen,1) X(wa,3) X(dekod,1) X(ec,4) X(geraet,4) X(fsdlg,3) X(fsstand,0) X(fsa,4) X(wasm,3) X(cache,3) X(sw,3) X(fenv,1) X(fname,0) X(fhost,1) X(fpost,4) X(fnav,1) X(hl,6) X(preg,4)
enum {
#define X(n, a) O_##n,
    OPLIST(X)
#undef X
    O_ANZ
};
static const struct { const char* name; int argc; } OPN[O_ANZ] = {
#define X(n, a) { #n, a },
    OPLIST(X)
#undef X
};

static const char* idx_cstr(JSContext* ctx, JSValueConst a, uint32_t i) { JSValue v = JS_GetPropertyUint32(ctx, a, i); const char* c = JS_ToCString(ctx, v); JS_FreeValue(ctx, v); return c; }
#define STR(v, i) char* v = lstr(ctx, argv[i]); if (!v) return JS_EXCEPTION;
static JSValue knoten_liste(JSContext* ctx, int anz) {
    JSValue a = JS_NewArray(ctx);
    for (int i = 0; i < anz; i++) JS_SetPropertyUint32(ctx, a, (uint32_t)i, wrap(dn_treffer[i]));
    return a;
}
/* Quelltext-Spuren: die letzten Skripte (je bis 3 MB, zusammen bis 8 MB) bleiben bis zum Seitenwechsel im Speicher, damit eine Fehlermeldung
   mit Skriptname, Zeile und Spalte den Code an dieser Stelle zeigen kann (D.quelle). */
static struct { char name[120]; char* code; size_t n; } g_qs[160]; static int g_qs_n; static size_t g_qs_sum;
static void qs_frei(void) { for (int i = 0; i < g_qs_n; i++) { free(g_qs[i].code); g_qs[i].code = 0; } g_qs_n = 0; g_qs_sum = 0; }
static void qs_merken(const char* name, const char* code) {
    size_t n = strlen(code); if (!name || g_qs_n >= 160 || n > (3u << 20) || g_qs_sum + n > (20u << 20)) return;
    char* c = (char*)malloc(n + 1); if (!c) return; memcpy(c, code, n + 1);
    int i = 0; for (; name[i] && i < 119; i++) g_qs[g_qs_n].name[i] = name[i]; g_qs[g_qs_n].name[i] = 0; g_qs[g_qs_n].code = c; g_qs[g_qs_n].n = n; g_qs_n++; g_qs_sum += n;
}
static JSValue d_op(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic) {
    (void)this_val;
    struct dom_node* n = argc > 0 ? nd(argv[0]) : 0;
    switch (magic) {
    case O_typ: return n ? JS_NewInt32(ctx, dn_typ(n)) : JS_UNDEFINED;
    case O_tag: return n ? jstr(dn_tag(n)) : JS_UNDEFINED;
    case O_eltern: return n ? wrap(dn_eltern(n)) : JS_NULL;
    case O_erstes: return n ? wrap(dn_erstes(n)) : JS_NULL;
    case O_letztes: return n ? wrap(dn_letztes(n)) : JS_NULL;
    case O_naechstes: return n ? wrap(dn_naechstes(n)) : JS_NULL;
    case O_vorheriges: return n ? wrap(dn_vorheriges(n)) : JS_NULL;
    case O_attr: { if (!n) return JS_NULL; STR(a, 1) const char* v = dn_attr(n, a); free(a); return v ? jstr(v) : JS_NULL; }
    case O_attrset: { if (!n) return JS_UNDEFINED; STR(a, 1) STR(v, 2) dn_attr_set(n, a, v); free(a); free(v); return JS_UNDEFINED; }
    case O_attrdel: { if (!n) return JS_UNDEFINED; STR(a, 1) dn_attr_del(n, a); free(a); return JS_UNDEFINED; }
    case O_attrnr: {
        const char *an, *av; int i; if (!n || JS_ToInt32(ctx, &i, argv[1])) return JS_NULL;
        if (!dn_attr_nr(n, i, &an, &av)) return JS_NULL;
        JSValue a = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, a, 0, jstr(an)); JS_SetPropertyUint32(ctx, a, 1, jstr(av)); return a;
    }
    case O_anhaengen: return JS_NewBool(ctx, n && nd(argv[1]) && dn_anhaengen(n, nd(argv[1])));
    case O_vor: return JS_NewBool(ctx, n && nd(argv[1]) && dn_vor(n, nd(argv[1]), nd(argv[2])));
    case O_loesen: if (n) dn_loesen(n); return JS_UNDEFINED;
    case O_vorfahr: return JS_NewBool(ctx, n && nd(argv[1]) && dn_vorfahr(n, nd(argv[1])));
    case O_klon: return n ? wrap(dn_klon(n, JS_ToBool(ctx, argv[1]))) : JS_NULL;
    case O_neuel: { STR(t, 0) struct dom_node* k = dn_neu_el(t); free(t); return wrap(k); }
    case O_neutext: { STR(t, 0) struct dom_node* k = dn_neu_text(t); free(t); return wrap(k); }
    case O_neukomm: { STR(t, 0) struct dom_node* k = dn_neu_komm(t); free(t); return wrap(k); }
    case O_xneu: { int kd = 0; JS_ToInt32(ctx, &kd, argv[0]); STR(nm, 1) STR(dt, 2) struct dom_node* k = dn_neu_xml(kd, nm, dt); free(nm); free(dt); return kd == 5 ? (k ? wrap_dok(k) : JS_NULL) : wrap(k); }
    case O_attrsetx: { if (!n) return JS_UNDEFINED; STR(a, 1) STR(v, 2) dn_attr_set_roh(n, a, v); free(a); free(v); return JS_UNDEFINED; }
    case O_neudok: { STR(t, 0) struct dom_node* k = dn_neu_dok(t, JS_ToBool(ctx, argv[1])); free(t); return k ? wrap_dok(k) : JS_NULL; }
    case O_text: return n ? jstr_frei(dn_textcontent(n)) : jstr("");
    case O_textset: { if (!n) return JS_UNDEFINED; STR(t, 1) dn_textcontent_set(n, t); free(t); return JS_UNDEFINED; }
    case O_data: return n ? jstr(dn_data(n)) : jstr("");
    case O_dataset: { if (!n) return JS_UNDEFINED; STR(t, 1) dn_data_set(n, t); free(t); return JS_UNDEFINED; }
    case O_html: return n ? jstr_frei(dn_innerhtml(n)) : jstr("");
    case O_outer: return n ? jstr_frei(dn_outerhtml(n)) : jstr("");
    case O_htmlset: { if (!n) return JS_UNDEFINED; STR(t, 1) dn_innerhtml_set(n, t); free(t); return JS_UNDEFINED; }
    case O_htmlein: { if (!n) return JS_UNDEFINED; STR(t, 2) dn_html_einfuegen(n, nd(argv[1]), t); free(t); return JS_UNDEFINED; }
    case O_schreiben: { STR(t, 0) dn_schreiben(t); free(t); return JS_UNDEFINED; }
    case O_passt: { if (!n) return JS_FALSE; STR(s, 1) int r = dn_passt(n, s); free(s); return JS_NewBool(ctx, r); }
    case O_suche: {
        if (!n) return JS_NewArray(ctx);
        STR(s, 1) int anz = dn_suche(n, s, JS_ToBool(ctx, argv[2])); free(s); return knoten_liste(ctx, anz);
    }
    case O_id: { if (!n) return JS_NULL; STR(s, 1) struct dom_node* k = dn_id(n, s); free(s); return wrap(k); }
    case O_dokfinden: { STR(s, 0) struct dom_node* k = dn_dok_finden(s); free(s); return wrap(k); }
    case O_gueltig: {   /* Constraint Validation: [Flags, Meldung, willValidate] */
        if (!n) return JS_NULL;
        char m[512]; unsigned fl = val_flags(n, m, sizeof m);
        JSValue a = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, (int)fl)); JS_SetPropertyUint32(ctx, a, 1, jstr(m)); JS_SetPropertyUint32(ctx, a, 2, JS_NewBool(ctx, val_pruefbar(n)));
        return a;
    }
    case O_edfokus: { jsd_edit_host = n; if (n) dn_fokus_set(0); return JS_UNDEFINED; }
    case O_edcaret: {   /* Schreibmarke zum Zeichnen: Knoten + UTF-16-Position */
        int u = 0; JS_ToInt32(ctx, &u, argv[1]); jsd_edit_knoten = n;
        const char* tx = n ? dn_data(n) : 0; jsd_edit_byte = (tx && u > 0) ? utf8_byte_von_u16(tx, u) : u; return JS_UNDEFINED;
    }
    case O_edausw: {   /* sichtbare Auswahl (Knoten + UTF-16-Positionen); Anker 0 = loeschen */
        struct dom_node* fn = (JS_IsNull(argv[2]) || JS_IsUndefined(argv[2])) ? 0 : nd(argv[2]); int au = 0, fu = 0; JS_ToInt32(ctx, &au, argv[1]); JS_ToInt32(ctx, &fu, argv[3]);
        const char* t1 = n ? dn_data(n) : 0; const char* t2 = fn ? dn_data(fn) : 0;
        jsd_edit_sel = n != 0; dn_edit_auswahl(n, (t1 && au > 0) ? utf8_byte_von_u16(t1, au) : au, fn, (t2 && fu > 0) ? utf8_byte_von_u16(t2, fu) : fu); return JS_UNDEFINED;
    }
    case O_edzeile: {   /* [Knoten, UTF-16-Position] eine Zeile weiter oder null */
        int u = 0, art = 0; JS_ToInt32(ctx, &u, argv[1]); JS_ToInt32(ctx, &art, argv[2]); if (!n) return JS_NULL;
        const char* tx = dn_data(n); struct dom_node* zn = 0; int zb = 0;
        if (!dn_edit_zeile(n, (tx && u > 0) ? utf8_byte_von_u16(tx, u) : u, art, &zn, &zb) || !zn) return JS_NULL;
        const char* zt = dn_data(zn); JSValue a = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, a, 0, wrap(zn)); JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, (zt && zb > 0) ? utf8_u16_laenge(zt, zb) : zb)); return a;
    }
    case O_wert: { if (!n) return JS_NULL; const char* v = dn_wert(n); return v ? jstr(v) : JS_NULL; }
    case O_wertset: { if (!n) return JS_FALSE; STR(s, 1) int r = dn_wert_set(n, s); free(s); return JS_NewBool(ctx, r); }
    case O_haken: return JS_NewBool(ctx, n && dn_ist_feld(n) && dn_haken(n));
    case O_hakenset: if (n && dn_ist_feld(n)) dn_haken_set(n, JS_ToBool(ctx, argv[1])); return JS_UNDEFINED;
    case O_sel: {   /* Cursor im Feld: DOM zaehlt Byte, JavaScript UTF-16-Einheiten */
        if (!n || !dn_ist_feld(n)) return JS_NewInt32(ctx, -1);
        int b = dn_sel(n); const char* w = dn_wert(n);
        return JS_NewInt32(ctx, (b >= 0 && w) ? utf8_u16_laenge(w, b) : b);
    }
    case O_selset: { int i; if (n && dn_ist_feld(n) && !JS_ToInt32(ctx, &i, argv[1])) { const char* w = dn_wert(n); dn_sel_set(n, (w && i > 0) ? utf8_byte_von_u16(w, i) : i); } return JS_UNDEFINED; }
    case O_istfeld: return JS_NewBool(ctx, n && dn_ist_feld(n));
    case O_iststeuer: return JS_NewBool(ctx, n && dn_ist_steuer(n));
    case O_fokus: return wrap(dn_fokus());
    case O_fokusset: dn_fokus_set(n); return JS_UNDEFINED;
    case O_reset: if (n) dn_formular_reset(n); return JS_UNDEFINED;
    case O_klick: return JS_NewBool(ctx, n && dn_klick_std(n));
    case O_submit: if (n) dn_submit(n); return JS_UNDEFINED;
    case O_nav: { STR(s, 0) dn_nav(s); free(s); return JS_UNDEFINED; }
    case O_tab: { STR(s, 0) dn_tab(s); free(s); return JS_UNDEFINED; }
    case O_aufl: { STR(b, 0) STR(n2, 1) char out[800]; out[0] = 0; if (jsd_url_aufloesen) jsd_url_aufloesen(b, n2, out, sizeof out); free(b); free(n2); return out[0] ? jstr(out) : JS_UNDEFINED; }
    case O_lokaltext: { STR(nm, 0) const char* t = jsd_modul_holen ? jsd_modul_holen(nm) : 0; free(nm); return t ? jstr(t) : JS_UNDEFINED; }
    case O_schrift: { STR(nm, 0) int stil; JS_ToInt32(ctx, &stil, argv[1]); size_t sz = 0; uint8_t* bp = JS_IsObject(argv[2]) ? JS_GetArrayBuffer(ctx, &sz, argv[2]) : 0; if (!bp) JS_FreeValue(ctx, JS_GetException(ctx)); int r = bp ? dn_schrift(nm, stil, bp, (uint32_t)sz) : 0; free(nm); return JS_NewInt32(ctx, r); }
    case O_anker: { STR(s, 0) STR(t, 1) dn_anker(s, t); free(s); free(t); return JS_UNDEFINED; }
    case O_cstil: { STR(s, 1) char buf[600]; int ok = n ? dn_cstil(n, s, buf, sizeof buf) : 0; free(s); return ok ? jstr(buf) : JS_UNDEFINED; }
    case O_geom: {
        int x = 0, y = 0, w = 0, h = 0; if (n) dn_geom(n, &x, &y, &w, &h);
        JSValue a = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, zaus(x))); JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, zaus(y)));
        JS_SetPropertyUint32(ctx, a, 2, JS_NewInt32(ctx, zaus(w))); JS_SetPropertyUint32(ctx, a, 3, JS_NewInt32(ctx, zaus(h))); return a;
    }
    case O_scrget: {
        int v[7]; JSValue a = JS_NewArray(ctx);
        if (!dn_scroll_get(n, v)) return a;
        for (int i = 0; i < 7; i++) JS_SetPropertyUint32(ctx, a, (uint32_t)i, JS_NewInt32(ctx, i < 6 ? zaus(v[i]) : v[i]));
        return a;
    }
    case O_scrset: { int32_t x = 0, y = 0, sm = 0; JS_ToInt32(ctx, &x, argv[1]); JS_ToInt32(ctx, &y, argv[2]); JS_ToInt32(ctx, &sm, argv[3]); if (n) dn_scroll_set(n, zein(x), zein(y), sm); return JS_UNDEFINED; }
    case O_maus: { JSValue a = JS_NewArray(ctx); for (int i = 0; i < 4; i++) JS_SetPropertyUint32(ctx, a, (uint32_t)i, JS_NewInt32(ctx, zaus(jsd_maus_pos[i]))); return a; }
    case O_vpset: { int32_t x = 0, y = 0, sm = 0; JS_ToInt32(ctx, &x, argv[0]); JS_ToInt32(ctx, &y, argv[1]); JS_ToInt32(ctx, &sm, argv[2]); if (jsd_vp_scrollen) jsd_vp_scrollen(zein(x), zein(y), sm); return JS_UNDEFINED; }
    case O_scrview: if (n) dn_scroll_sichtbar(n); return JS_UNDEFINED;
    case O_viewport: {
        int w = 640, h = 400, sx = 0, sy = 0; if (jsd_viewport) jsd_viewport(&w, &h, &sx, &sy);
        JSValue a = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, zaus(w))); JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, zaus(h)));
        JS_SetPropertyUint32(ctx, a, 2, JS_NewInt32(ctx, zaus(sx))); JS_SetPropertyUint32(ctx, a, 3, JS_NewInt32(ctx, zaus(sy))); JS_SetPropertyUint32(ctx, a, 4, JS_NewInt32(ctx, g_css_zoom_pm)); return a;
    }
    case O_msg: { STR(s, 0) dn_msg(s); free(s); return JS_UNDEFINED; }
    case O_fehler: { STR(s, 0) dn_msg(s); dn_fehler_zaehlen(); free(s); return JS_UNDEFINED; }
    case O_mod: return JS_NewInt32(ctx, jsd_mod);
    case O_now: return JS_NewFloat64(ctx, (double)dn_ms());
    case O_wall: return JS_NewFloat64(ctx, (double)dn_wall_ms());
    case O_setnext: { double d; if (!JS_ToFloat64(ctx, &d, argv[0])) S.next_due = d < 0 ? -1 : (long long)d; return JS_UNDEFINED; }
    case O_url: return jstr(dn_url());
    case O_cookie: { static char c[8400]; cookies_js_lesen(dn_url(), c, sizeof c); return rstr(c); }
    case O_cookieset: { const char* z = JS_ToCString(ctx, argv[0]); if (!z) return JS_EXCEPTION; cookies_js_setzen(dn_url(), z); JS_FreeCString(ctx, z); return JS_UNDEFINED; }
    case O_lsget: {
        int dauer = JS_ToBool(ctx, argv[0]); const char* h = JS_ToCString(ctx, argv[1]); if (!h) return JS_EXCEPTION;
        int l = ws_laenge(dauer, h); JSValue r = JS_NULL;
        if (l >= 0) { char* b = (char*)malloc((size_t)l + 1); if (b) { if (ws_lesen(dauer, h, b, l + 1) >= 0) r = JS_NewStringLen(ctx, b, (size_t)l); free(b); } }
        JS_FreeCString(ctx, h); return r;
    }
    case O_lsset: {
        int dauer = JS_ToBool(ctx, argv[0]); const char* h = JS_ToCString(ctx, argv[1]); if (!h) return JS_EXCEPTION;
        const char* j = JS_ToCString(ctx, argv[2]); if (!j) { JS_FreeCString(ctx, h); return JS_EXCEPTION; }
        int ok = ws_schreiben(dauer, h, j); JS_FreeCString(ctx, h); JS_FreeCString(ctx, j); return JS_NewBool(ctx, ok);
    }
    case O_netz: {
        int id = 0, fl = 0; if (JS_ToInt32(ctx, &id, argv[0]) || JS_ToInt32(ctx, &fl, argv[5])) return JS_EXCEPTION;
        const char* m = JS_ToCString(ctx, argv[1]); const char* u = JS_ToCString(ctx, argv[2]); const char* k = JS_ToCString(ctx, argv[3]);
        const void* body = 0; int bl = 0;
        if (JS_IsObject(argv[4])) { size_t sz = 0; uint8_t* bp = JS_GetArrayBuffer(ctx, &sz, argv[4]); if (bp) { body = bp; bl = (int)sz; } else JS_FreeValue(ctx, JS_GetException(ctx)); }
        int r = (m && u && k && jsd_netz_start) ? jsd_netz_start(g_env ? (id | (g_env << 24)) : id, m, u, k, body, bl, fl) : 0;
        if (m) JS_FreeCString(ctx, m); if (u) JS_FreeCString(ctx, u); if (k) JS_FreeCString(ctx, k);
        return JS_NewBool(ctx, r);
    }
    case O_strom: {
        int sub = 0, id = 0; JS_ToInt32(ctx, &sub, argv[0]); if (argc > 1) JS_ToInt32(ctx, &id, argv[1]);
        switch (sub) {
        case 0: {   /* oeffnen(0, art, [methode,url,kopf,protokolle], body, flags) */
            int art = id, fl = 0; if (argc > 4) JS_ToInt32(ctx, &fl, argv[4]);
            const char* m = idx_cstr(ctx, argv[2], 0); const char* u = idx_cstr(ctx, argv[2], 1);
            const char* k = idx_cstr(ctx, argv[2], 2); const char* pr = idx_cstr(ctx, argv[2], 3);
            const void* body = 0; int bl = 0;
            if (argc > 3 && JS_IsObject(argv[3])) { size_t sz = 0; uint8_t* bp = JS_GetArrayBuffer(ctx, &sz, argv[3]); if (bp) { body = bp; bl = (int)sz; } else JS_FreeValue(ctx, JS_GetException(ctx)); }
            char fe[200]; fe[0] = 0; int r = 0;
            if (m && u && k && pr && jsd_strom_oeffnen) r = jsd_strom_oeffnen(art, m, u, k, body, bl, pr, fl, fe, sizeof fe); else strcpy(fe, "Netzdienst nicht verfuegbar");
            if (m) JS_FreeCString(ctx, m); if (u) JS_FreeCString(ctx, u); if (k) JS_FreeCString(ctx, k); if (pr) JS_FreeCString(ctx, pr);
            if (r > 0) { strom_env_merken(r, g_env); return JS_NewInt32(ctx, r); }
            return JS_NewString(ctx, fe[0] ? fe : "Verbindung nicht moeglich");
        }
        case 1: {   /* info -> [zustand,status,close,wartend,kopf,fehler,protokoll,url] */
            int z, st, cc, w; if (!ns_info(id, &z, &st, &cc, &w)) return JS_NULL;
            JSValue a = JS_NewArray(ctx);
            JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, z)); JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, st)); JS_SetPropertyUint32(ctx, a, 2, JS_NewInt32(ctx, cc)); JS_SetPropertyUint32(ctx, a, 3, JS_NewInt32(ctx, w));
            JS_SetPropertyUint32(ctx, a, 4, rstr(ns_kopf(id))); JS_SetPropertyUint32(ctx, a, 5, rstr(ns_fehler(id))); JS_SetPropertyUint32(ctx, a, 6, rstr(ns_protokoll(id))); JS_SetPropertyUint32(ctx, a, 7, rstr(ns_url(id)));
            return a;
        }
        case 2: {   /* holen -> [typ, ArrayBuffer] */
            int typ; uint8_t* d; uint32_t l; if (!ns_holen(id, &typ, &d, &l)) return JS_NULL;
            JSValue a = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, typ));
            JS_SetPropertyUint32(ctx, a, 1, JS_NewArrayBufferCopy(ctx, d ? d : (const uint8_t*)"", l)); if (d) kfree(d); return a;
        }
        case 3: {   /* senden(id, daten, text) */
            int text = argc > 3 ? JS_ToBool(ctx, argv[3]) : 0; size_t sz = 0; uint8_t* bp = (argc > 2 && JS_IsObject(argv[2])) ? JS_GetArrayBuffer(ctx, &sz, argv[2]) : 0;
            if (!bp) { JS_FreeValue(ctx, JS_GetException(ctx)); return JS_FALSE; }
            return JS_NewBool(ctx, ns_senden(id, bp, (uint32_t)sz, text));
        }
        case 4: { int code = 0; const char* g = 0; if (argc > 2) JS_ToInt32(ctx, &code, argv[2]); if (argc > 3) g = JS_ToCString(ctx, argv[3]); ns_schliessen(id, code, g ? g : ""); if (g) JS_FreeCString(ctx, g); return JS_UNDEFINED; }
        case 5: ns_freigeben(id); return JS_UNDEFINED;
        }
        return JS_UNDEFINED;
    }
    case O_schatten: {   /* (Knoten, sub, text) sub 0: Schattenwurzel anlegen, 1: Wurzel des Hosts, 2: Host der Wurzel, 3: adoptedStyleSheets-Text */
        int sub = 0; if (argc > 1) JS_ToInt32(ctx, &sub, argv[1]);
        if (!n) return JS_NULL;
        if (sub == 0) return wrap(dn_schatten_neu(n));
        if (sub == 1) return wrap(dn_schatten_wurzel(n));
        if (sub == 2) return wrap(dn_schatten_host(n));
        { const char* t = argc > 2 ? JS_ToCString(ctx, argv[2]) : 0; dn_schatten_adopt(n, t ? t : ""); if (t) JS_FreeCString(ctx, t); return JS_UNDEFINED; }
    }
    case O_worker: {   /* (null, sub, ...) 0: starten (code, name, adresse, [[adr,quelle]...], modul) -> id; 1: senden (id, wert); 2: beenden (id); 3: holen (id) -> [art, wert] | null */
        int sub = 0; if (argc > 1) JS_ToInt32(ctx, &sub, argv[1]);
        if (sub == 0) return JS_NewInt32(ctx, w_starten(ctx, argv, argc));   /* Web Worker der Seite und ihrer Frames (w->env = Besitzer) */
        int id = 0; if (argc > 2) JS_ToInt32(ctx, &id, argv[2]);
        if (sub == 1) return w_senden(ctx, id, argv[3]);
        if (sub == 2) { w_beenden(id); return JS_UNDEFINED; }
        return w_holen(ctx, id);
    }
    case O_anim: {   /* (Knoten, sub, ...) sub 0: starten (stufen, [dauer,verz,iter1000,richtung,fuellung], timing) -> id; 1: steuern (id, op, wert); 2: zustand (id) -> [zustand, zeit] */
        int sub = 0; if (argc > 1) JS_ToInt32(ctx, &sub, argv[1]);
        if (sub == 0) {
            const char* st = JS_ToCString(ctx, argv[2]); const char* tm = argc > 4 ? JS_ToCString(ctx, argv[4]) : 0; int v[5] = {0, 0, 1000, 0, 0};
            for (int i = 0; i < 5; i++) { JSValue x = JS_GetPropertyUint32(ctx, argv[3], (uint32_t)i); int q; if (!JS_ToInt32(ctx, &q, x)) v[i] = q; JS_FreeValue(ctx, x); }
            int id = 0; int ok = (n && st) ? anim_wa_starten(n, st, v[0], v[1], v[2], v[3], v[4], tm ? tm : "linear", &id) : 0;
            if (st) JS_FreeCString(ctx, st); if (tm) JS_FreeCString(ctx, tm);
            return JS_NewInt32(ctx, ok ? id : 0);
        }
        if (sub == 1) { int id = 0, o = 0, w = 0; JS_ToInt32(ctx, &id, argv[2]); JS_ToInt32(ctx, &o, argv[3]); if (argc > 4) JS_ToInt32(ctx, &w, argv[4]); anim_wa_steuern(id, o, w); return JS_UNDEFINED; }
        { int id = 0, z = 0; JS_ToInt32(ctx, &id, argv[2]); int s2 = anim_wa_zustand(id, &z);
          JSValue a = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, s2)); JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, z)); return a; }
    }
    case O_fname: { const char* nm = fe_name_von(g_env); return JS_NewString(ctx, nm ? nm : ""); }
    case O_fenv: return JS_NewInt32(ctx, !n ? 0 : fe_id_von_host(n));
    case O_fhost: { int id = 0; if (JS_ToInt32(ctx, &id, argv[0])) return JS_NULL; return fe_ist_kind_von(id, g_env) ? wrap(fe_host(id)) : JS_NULL; }
    case O_fpost: {   /* (ziel, daten, zielherkunft, absenderherkunft) -> 1 zugestellt/vorgemerkt, 0 verworfen, -1 nicht kopierbar */
        int ziel = 0; if (JS_ToInt32(ctx, &ziel, argv[0])) return JS_EXCEPTION;
        const char* zo = JS_ToCString(ctx, argv[2]); const char* vo = JS_ToCString(ctx, argv[3]);
        int r = (zo && vo) ? fe_post(ctx, ziel, argv[1], zo, vo) : 0;
        if (zo) JS_FreeCString(ctx, zo); if (vo) JS_FreeCString(ctx, vo);
        return JS_NewInt32(ctx, r);
    }
    case O_fnav: { STR(u, 0) if (g_env) fe_haupt_nav(u); free(u); return JS_UNDEFINED; }
    case O_wasm: return qjs_wasm_op(ctx, argc, argv);
    case O_cache: return qjs_cache_op(ctx, argc, argv);
    case O_sw: return qjs_sw_page_op(ctx, argc, argv);
    case O_mse: {
        int sub = 0, a = 0; JS_ToInt32(ctx, &sub, argv[0]); if (argc > 1) JS_ToInt32(ctx, &a, argv[1]);
        switch (sub) {
        case 0: mse_neu_sitzung(); return JS_UNDEFINED;
        case 1: return JS_NewInt32(ctx, mse_puffer_neu(a));
        case 2: { size_t sz = 0; uint8_t* bp = (argc > 2 && JS_IsObject(argv[2])) ? JS_GetArrayBuffer(ctx, &sz, argv[2]) : 0;
                  if (!bp) { JS_FreeValue(ctx, JS_GetException(ctx)); return JS_NewInt32(ctx, -3); }
                  return JS_NewInt32(ctx, mse_anhaengen(a, bp, (unsigned)sz)); }
        case 3: { unsigned von = 0, bis = 0; if (!mse_bereich(a, &von, &bis)) return JS_NULL;
                  JSValue r = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, r, 0, JS_NewInt64(ctx, von)); JS_SetPropertyUint32(ctx, r, 1, JS_NewInt64(ctx, bis)); return r; }
        case 4: mse_ende_setzen(a); return JS_UNDEFINED;
        case 5: mse_dauer_setzen((unsigned)a); return JS_UNDEFINED;
        case 6: return JS_NewBool(ctx, programm_videoplayer_mse_start());
        case 7: { JSValue r = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, r, 0, JS_NewInt32(ctx, programm_videoplayer_zustand())); JS_SetPropertyUint32(ctx, r, 1, JS_NewInt64(ctx, programm_videoplayer_pos_ms())); return r; }
        case 8: programm_videoplayer_pause_setzen(a); return JS_UNDEFINED;
        case 9: programm_videoplayer_springen((unsigned)a); return JS_UNDEFINED;
        case 11: { double v = 0, b = 0; if (argc > 2) JS_ToFloat64(ctx, &v, argv[2]); if (argc > 3) JS_ToFloat64(ctx, &b, argv[3]);
                   unsigned uv = v <= 0 ? 0 : v >= 4294967295.0 ? 0xFFFFFFFFu : (unsigned)v, ub = b <= 0 ? 0 : b >= 4294967295.0 ? 0xFFFFFFFFu : (unsigned)b;
                   return JS_NewInt32(ctx, mse_entfernen(a, uv, ub)); }
        case 10: { const char* t = programm_videoplayer_fehler(); if (!t[0]) t = mse_fehlertext(); return t[0] ? JS_NewString(ctx, t) : JS_NULL; }
        }
        return JS_UNDEFINED;
    }
    case O_cv: if (argc < 2) return JS_UNDEFINED; return cv_aufruf(ctx, argc, argv);
    case O_gl: if (argc < 2) return JS_UNDEFINED; return gl_aufruf(ctx, argc, argv);
    case O_wa: {   /* Web Audio-Ausgang: (0,rate) oeffnen | (1,frames,ArrayBuffer mit Float32 L/R-verschraenkt) schreiben | (2) schliessen | (3) Fuellstand */
        int cmd; JS_ToInt32(ctx, &cmd, argv[0]);
        if (cmd == 0) { int r; JS_ToInt32(ctx, &r, argv[1]); return JS_NewInt32(ctx, dn_wa_oeffnen((unsigned)r)); }
        if (cmd == 1) {
            int n; JS_ToInt32(ctx, &n, argv[1]); size_t sz = 0; uint8_t* bp = (argc > 2 && JS_IsObject(argv[2])) ? JS_GetArrayBuffer(ctx, &sz, argv[2]) : 0;
            if (!bp) { JS_FreeValue(ctx, JS_GetException(ctx)); return JS_NewInt32(ctx, 0); }
            if (n < 0) n = 0; if ((size_t)n * 8 > sz) n = (int)(sz / 8); if (n > 4096) n = 4096;
            static short pcm[4096 * 2]; const float* f = (const float*)bp;
            for (int k = 0; k < n * 2; k++) { float v = f[k]; if (!(v == v)) v = 0; v = v > 1.f ? 1.f : (v < -1.f ? -1.f : v); pcm[k] = (short)(v * 32767.f + (v >= 0 ? 0.5f : -0.5f)); }
            unsigned r = dn_wa_schreiben(pcm, (unsigned)n); return JS_NewInt32(ctx, r == 0xFFFFFFFFu ? -1 : (int)r);
        }
        if (cmd == 2) { dn_wa_schliessen(); return JS_UNDEFINED; }
        return JS_NewInt32(ctx, (int)dn_wa_gefuellt());
    }
    case O_dekod: {   /* D.dekod(ArrayBuffer): Audiodatei decodieren -> [rate, kanaele, frames, ArrayBuffer(Float32, je Kanal hintereinander)] oder Fehlertext */
        size_t sz = 0; uint8_t* bp = JS_IsObject(argv[0]) ? JS_GetArrayBuffer(ctx, &sz, argv[0]) : 0;
        if (!bp) { JS_FreeValue(ctx, JS_GetException(ctx)); return JS_NewString(ctx, "kein ArrayBuffer"); }
        int16_t* pcm = 0; uint32_t fr = 0; int kan = 0, rate = 0; const char* fe = "";
        if (audiodec_dekodieren(bp, sz, &pcm, &fr, &kan, &rate, &fe) != 0) return JS_NewString(ctx, fe);
        size_t bytes = (size_t)fr * (size_t)kan * 4u; float* f = (float*)malloc(bytes);
        if (!f) { audiodec_frei(pcm); return JS_NewString(ctx, "zu wenig Arbeitsspeicher"); }
        for (int c = 0; c < kan; c++) for (uint32_t i = 0; i < fr; i++) f[(size_t)c * fr + i] = (float)pcm[(size_t)i * (size_t)kan + (size_t)c] * (1.0f / 32768.0f);
        audiodec_frei(pcm);
        JSValue ab = JS_NewArrayBufferCopy(ctx, (const uint8_t*)f, bytes); free(f);
        JSValue arr = JS_NewArray(ctx);
        JS_SetPropertyUint32(ctx, arr, 0, JS_NewInt32(ctx, rate)); JS_SetPropertyUint32(ctx, arr, 1, JS_NewInt32(ctx, kan));
        JS_SetPropertyUint32(ctx, arr, 2, JS_NewInt32(ctx, (int)fr)); JS_SetPropertyUint32(ctx, arr, 3, ab);
        return arr;
    }
    case O_medien: {   /* D.medien(art, a, b, puffer): 0 info -> "maske|kamera|mikro" | 1 fragen(a = Maske, b = Host) | 2 stand | 3 kamera auf(a,b = Wunschgroesse) | 4 kamerabild(puffer RGBA) | 5 kamera zu | 6 mikro auf(a = Rate) | 7 mikro lesen(puffer) | 8 mikro zu */
        int art, a = 0; JS_ToInt32(ctx, &art, argv[0]); JS_ToInt32(ctx, &a, argv[1]);
        size_t sz = 0; uint8_t* bp = (JS_IsObject(argv[3])) ? JS_GetArrayBuffer(ctx, &sz, argv[3]) : 0; if (JS_IsObject(argv[3]) && !bp) JS_FreeValue(ctx, JS_GetException(ctx));
        switch (art) {
        case 0: { char t[200]; snprintf(t, sizeof t, "%d|%s|%s", mz_verfuegbar(), mz_kamera_name(), mz_mikro_name()); return JS_NewString(ctx, t); }
        case 1: { STR(h, 2) int r = mz_fragen(a, h); free(h); return JS_NewInt32(ctx, r); }
        case 2: return JS_NewInt32(ctx, mz_stand());
        case 3: { int b2 = 0; JS_ToInt32(ctx, &b2, argv[2]); return JS_NewInt32(ctx, mz_kam_oeffnen(a, b2)); }
        case 4: { if (!bp) return JS_NewInt32(ctx, -1); int w = 0, h = 0; int r = mz_kam_bild(bp, (uint32_t)(sz / 4), &w, &h); return JS_NewInt32(ctx, r == 1 ? (w << 16) | h : r); }
        case 5: mz_kam_schliessen(); return JS_NewInt32(ctx, 0);
        case 6: return JS_NewInt32(ctx, mz_mik_oeffnen((uint32_t)a));
        case 7: return JS_NewInt32(ctx, bp ? mz_mik_lesen(bp, (uint32_t)(sz > 65536 ? 65536 : sz)) : -1);
        case 8: mz_mik_schliessen(); return JS_NewInt32(ctx, 0);
        }
        return JS_NewInt32(ctx, -9);
    }
    case O_fsdlg: {   /* D.fsdlg(modus, endung, vorschlag): Dateidialog starten (0 Datei, 1 Speichern, 2 Ordner); 0 = gestartet, -1 = belegt */
        int m; JS_ToInt32(ctx, &m, argv[0]); STR(e, 1) STR(v, 2)
        int r = dn_fsa_dialog(m, e[0] ? e : 0, v[0] ? v : 0); free(e); free(v); return JS_NewInt32(ctx, r);
    }
    case O_fsstand: {   /* null = Dialog offen, 0 = abgebrochen, [Wurzelnummer, Name] = gewaehlt */
        int id = 0; char nm[260]; int st = dn_fsa_stand(&id, nm, sizeof nm);
        if (st < 0) return JS_NULL; if (st == 0) return JS_NewInt32(ctx, 0);
        JSValue a = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, id)); JS_SetPropertyUint32(ctx, a, 1, JS_NewString(ctx, nm)); return a;
    }
    case O_fsa: {   /* D.fsa(op, wurzel, relativ, arg): 0 stat -> [ordner, groesse, mtime] | 1 liste -> Text | 2 lesen -> ArrayBuffer | 3 schreiben(arg = ArrayBuffer) | 4 neu(arg: 1 Ordner) | 5 loeschen(arg: 1 rekursiv); Fehler = negative Zahl */
        int op, id; JS_ToInt32(ctx, &op, argv[0]); JS_ToInt32(ctx, &id, argv[1]); STR(rel, 2)
        JSValue res = JS_UNDEFINED;
        if (op == 0) {
            uint32_t g = 0; int o = 0; unsigned long long mt = 0; int r = dn_fsa_stat(id, rel, &g, &o, &mt);
            if (r < 0) res = JS_NewInt32(ctx, r);
            else { res = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, res, 0, JS_NewInt32(ctx, o)); JS_SetPropertyUint32(ctx, res, 1, JS_NewFloat64(ctx, (double)g)); JS_SetPropertyUint32(ctx, res, 2, JS_NewFloat64(ctx, (double)mt)); }
        } else if (op == 1) {
            char* t = dn_fsa_liste(id, rel); if (!t) res = JS_NewInt32(ctx, -2); else { res = JS_NewString(ctx, t); dn_frei(t); }
        } else if (op == 2) {
            uint8_t* d = 0; uint32_t n = 0; int r = dn_fsa_lesen(id, rel, &d, &n);
            if (r < 0) res = JS_NewInt32(ctx, r); else { res = JS_NewArrayBufferCopy(ctx, d, n); dn_frei((char*)d); }
        } else if (op == 3) {
            size_t sz = 0; uint8_t* bp = (argc > 3 && JS_IsObject(argv[3])) ? JS_GetArrayBuffer(ctx, &sz, argv[3]) : 0;
            if (!bp) { JS_FreeValue(ctx, JS_GetException(ctx)); res = JS_NewInt32(ctx, -1); } else res = JS_NewInt32(ctx, dn_fsa_schreiben(id, rel, bp, (uint32_t)sz));
        } else if (op == 4 || op == 5) {
            int a = 0; if (argc > 3) JS_ToInt32(ctx, &a, argv[3]);
            res = JS_NewInt32(ctx, op == 4 ? dn_fsa_neu(id, rel, a) : dn_fsa_loeschen(id, rel, a));
        }
        free(rel); return res;
    }
    case O_zwlesen: { const char* t = dn_zw_lesen(); return t ? JS_NewString(ctx, t) : JS_NULL; }   /* Text der System-Zwischenablage (oder null) */
    case O_zwsetzen: { STR(s, 0) dn_zw_setzen(s); free(s); return JS_UNDEFINED; }
    case O_evalbenannt: {   /* D.evalbenannt(code, name): nachgeladenes Skript im globalen Bereich ausfuehren, mit Dateinamen (Stapelspur, Quelltext-Spur) */
        const char* cd = argc > 0 ? JS_ToCString(ctx, argv[0]) : 0; const char* nm = argc > 1 ? JS_ToCString(ctx, argv[1]) : 0;
        if (!cd) { if (nm) JS_FreeCString(ctx, nm); return JS_EXCEPTION; }
        qs_merken(nm ? nm : "Skript", cd);
        JSValue v = JS_Eval(ctx, cd, strlen(cd), nm ? nm : "Skript", JS_EVAL_TYPE_GLOBAL);
        JS_FreeCString(ctx, cd); if (nm) JS_FreeCString(ctx, nm);
        if (JS_IsException(v)) return v; JS_FreeValue(ctx, v); return JS_UNDEFINED; }
    case O_quelle: {   /* D.quelle(namensende, zeile, spalte) -> Textausschnitt um die Stelle */
        const char* nm = argc > 0 ? JS_ToCString(ctx, argv[0]) : 0; int32_t ln = 0, co = 0; if (argc > 2) { JS_ToInt32(ctx, &ln, argv[1]); JS_ToInt32(ctx, &co, argv[2]); }
        JSValue r = JS_NewString(ctx, "");
        if (nm && ln > 0 && co > 0) {
            size_t nl = strlen(nm);
            for (int i = g_qs_n - 1; i >= 0; i--) {
                size_t l2 = strlen(g_qs[i].name); if (l2 < nl || strcmp(g_qs[i].name + l2 - nl, nm)) continue;
                const char* c = g_qs[i].code; size_t off = 0; int z = 1; while (z < ln && off < g_qs[i].n) { if (c[off] == '\n') z++; off++; }
                if (z != ln) break;
                size_t pos = off + (size_t)(co - 1); if (pos > g_qs[i].n) pos = g_qs[i].n;
                size_t a0 = pos > 70 ? pos - 70 : 0; if (a0 < off) a0 = off; size_t a1 = pos + 50; if (a1 > g_qs[i].n) a1 = g_qs[i].n;
                char t[130]; size_t k = 0; for (size_t j = a0; j < a1 && k < 125; j++) { if (j == pos) t[k++] = '>'; t[k++] = (c[j] == '\n' || c[j] == '\r' || c[j] == '\t') ? ' ' : c[j]; }
                t[k] = 0; JS_FreeValue(ctx, r); r = JS_NewString(ctx, t); break;
            }
        }
        if (nm) JS_FreeCString(ctx, nm); return r; }
    case O_wg: if (argc < 1) return JS_UNDEFINED; return wg_aufruf(ctx, argc, argv);
    case O_preg: {   /* (name, syntax, inherits, initial|null) -> 1 ok, 2 Vorgabewert passt nicht zur Syntax, 0 Fehler (CSS.registerProperty) */
        const char* nm = JS_ToCString(ctx, argv[0]); const char* sy = JS_ToCString(ctx, argv[1]); const char* in = JS_IsString(argv[3]) ? JS_ToCString(ctx, argv[3]) : 0;
        int inh = JS_ToBool(ctx, argv[2]), r = 0;
        if (nm && sy) {
            int sl = (int)strlen(sy), il = in ? (int)strlen(in) : 0;
            if (in && !css_syntax_passt(sy, sl, in, il)) r = 2;
            else { r = css_prop_registrieren(nm, (int)strlen(nm), sy, sl, inh, in ? in : "", il); dn_dirty = 1; }
        }
        if (nm) JS_FreeCString(ctx, nm); if (sy) JS_FreeCString(ctx, sy); if (in) JS_FreeCString(ctx, in);
        return JS_NewInt32(ctx, r); }
    case O_hl: {   /* (textknoten|null, von, bis, bg, fg, deko): CSS Custom Highlight API; null = alle loeschen. Offsets in Bytes (UTF-8) */
        if (!n) { render_highlight_loeschen(); wm_mark_dirty(); return JS_UNDEFINED; }
        int von = 0, bis = 0, dk = 0; JS_ToInt32(ctx, &von, argv[1]); JS_ToInt32(ctx, &bis, argv[2]); JS_ToInt32(ctx, &dk, argv[5]);
        const char* bg = JS_IsString(argv[3]) ? JS_ToCString(ctx, argv[3]) : 0; const char* fg = JS_IsString(argv[4]) ? JS_ToCString(ctx, argv[4]) : 0;
        render_highlight_add(n, von, bis, bg, fg, dk);
        if (bg) JS_FreeCString(ctx, bg); if (fg) JS_FreeCString(ctx, fg);
        return JS_UNDEFINED; }
    case O_video: return JS_NewBool(ctx, (n && jsd_video_start) ? jsd_video_start(n) : 0);
    case O_vstat: {   /* (video) -> [zustand, pos_ms, dauer_ms] oder null (dieses Video spielt nicht im Seitenfenster) */
        int z = 0; unsigned p = 0, d = 0;
        if (!n || !jsd_video_stat || !jsd_video_stat(n, &z, &p, &d)) return JS_NULL;
        JSValue a = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, z)); JS_SetPropertyUint32(ctx, a, 1, JS_NewUint32(ctx, p)); JS_SetPropertyUint32(ctx, a, 2, JS_NewUint32(ctx, d)); return a;
    }
    case O_vsteu: { int op = 0, w = 0; JS_ToInt32(ctx, &op, argv[1]); JS_ToInt32(ctx, &w, argv[2]); if (n && jsd_video_steuern) jsd_video_steuern(n, op, w); return JS_UNDEFINED; }
    case O_geraet: {   /* D.geraet(op, a, b, ArrayBuffer|null) -> [ergebnis, ArrayBuffer|null]; siehe webgeraete.h */
        int64_t o = 0, pa = 0, pb = 0; JS_ToInt64(ctx, &o, argv[0]); JS_ToInt64(ctx, &pa, argv[1]); JS_ToInt64(ctx, &pb, argv[2]);
        size_t isz = 0; uint8_t* ib = JS_IsObject(argv[3]) ? JS_GetArrayBuffer(ctx, &isz, argv[3]) : 0; if (JS_IsObject(argv[3]) && !ib) JS_FreeValue(ctx, JS_GetException(ctx));
        uint32_t omax = (o == 72 || o == 76 || o == 78 || o == 150) ? 33554432u : 65536; uint8_t* ob = (uint8_t*)malloc(omax); if (!ob) return JS_NULL;
        int r = wgw_aufruf((int)o, (int)pa, (int)pb, ib, (uint32_t)isz, ob, omax);
        JSValue arr = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, arr, 0, JS_NewInt32(ctx, r));
        int hat = (o == WGW_USB_LISTE || o == WGW_SER_LISTE || o == WGW_USB_KONFIG || o == WGW_SER_LESEN || o == WGW_USB_INTR || o == WGW_USB_IN_ERG || o == WGW_BT_LISTE || o == WGW_BT_ATT || o >= 50 || (o == WGW_USB_STEUER && pb));
        JS_SetPropertyUint32(ctx, arr, 1, (hat && r > 0) ? JS_NewArrayBufferCopy(ctx, ob, (size_t)r) : JS_NULL);
        free(ob); return arr;
    }
    case O_ec: {   /* D.ec(op, a, b, c): P-256. 0 neu -> priv32||pub65; 1 signieren(priv, hash) -> r||s; 2 pruefen(pub, hash, sig) -> 1/0; 3 ecdh(priv, pub) -> 32 Byte; 4 Zufall(n) */
        int64_t o = 0; JS_ToInt64(ctx, &o, argv[0]); size_t sz[3] = { 0, 0, 0 }; uint8_t* b[3] = { 0, 0, 0 };
        for (int i = 0; i < 3; i++) { if (JS_IsObject(argv[1 + i])) { b[i] = JS_GetArrayBuffer(ctx, &sz[i], argv[1 + i]); if (!b[i]) JS_FreeValue(ctx, JS_GetException(ctx)); } }
        uint8_t u[97];
        if (o == 0) { if (ec_p256_neu(u, u + 32)) return JS_NULL; return JS_NewArrayBufferCopy(ctx, u, 97); }
        if (o == 1) { if (!b[0] || sz[0] != 32 || !b[1] || sz[1] != 32 || ec_p256_signieren(b[0], b[1], u)) return JS_NULL; return JS_NewArrayBufferCopy(ctx, u, 64); }
        if (o == 2) { int ok = b[0] && sz[0] == 65 && b[1] && sz[1] == 32 && b[2] && sz[2] == 64 && ec_p256_pruefen(b[0], b[1], b[2]) == 0; return JS_NewInt32(ctx, ok); }
        if (o == 3) { if (!b[0] || sz[0] != 32 || !b[1] || sz[1] != 65 || ec_p256_ecdh(b[0], b[1], u)) return JS_NULL; return JS_NewArrayBufferCopy(ctx, u, 32); }
        if (o == 4) { int64_t n = 0; JS_ToInt64(ctx, &n, argv[1]); if (n < 1 || n > 65536) return JS_NULL; uint8_t* z = (uint8_t*)malloc((size_t)n); if (!z) return JS_NULL; JSValue r = JS_NULL; if (!ec_p256_zufall(z, (int)n)) r = JS_NewArrayBufferCopy(ctx, z, (size_t)n); free(z); return r; }
        return JS_NULL;
    }
    case O_utf8: { size_t sz = 0; uint8_t* bp = JS_IsObject(argv[0]) ? JS_GetArrayBuffer(ctx, &sz, argv[0]) : 0; if (!bp) { JS_FreeValue(ctx, JS_GetException(ctx)); return JS_NewString(ctx, ""); } return JS_NewStringLen(ctx, (const char*)bp, sz); }
    case O_svgprotos: { JS_FreeValue(ctx, S.p_svg); S.p_svg = JS_DupValue(ctx, argv[0]); return JS_UNDEFINED; }
    case O_setprotos: {
        JSValueConst o = argv[0];
        JS_FreeValue(ctx, S.p_el); JS_FreeValue(ctx, S.p_text); JS_FreeValue(ctx, S.p_doc); JS_FreeValue(ctx, S.p_komm); JS_FreeValue(ctx, S.p_frag); JS_FreeValue(ctx, S.p_tags);
        S.p_el = JS_GetPropertyStr(ctx, o, "el"); S.p_text = JS_GetPropertyStr(ctx, o, "text"); S.p_doc = JS_GetPropertyStr(ctx, o, "doc");
        S.p_komm = JS_GetPropertyStr(ctx, o, "komm"); S.p_frag = JS_GetPropertyStr(ctx, o, "frag"); S.p_tags = JS_GetPropertyStr(ctx, o, "tags");
        return JS_UNDEFINED;
    }
    }
    return JS_UNDEFINED;
}

/* ───────── Skripte ───────── */
static void meta_url_setzen(JSContext* ctx, JSModuleDef* m, const char* name) {   /* import.meta.url */
    JSValue meta = JS_GetImportMeta(ctx, m);
    if (!JS_IsException(meta)) JS_DefinePropertyValueStr(ctx, meta, "url", JS_NewString(ctx, name), JS_PROP_C_W_E);
    JS_FreeValue(ctx, meta);
}
static int eval_skript(const char* code, const char* name, int modul) {
    JSContext* ctx = S.ctx; qs_merken(name, code);
    { size_t gr = strlen(code); S.deadline = dn_ms() + LADE_FRIST_MS + (long long)(gr >> 6); g_probe_ms = 0; g_probe[0] = 0; g_pr_n = 0; g_dehnbar = 1; g_skript_start_ms = dn_ms(); }   /* grosse Skripte: +1 ms je 64 Byte (11 MB = ca. 170 s; der Nutzer kann jederzeit abbrechen) */
    S.unterbrochen = 0;
    { int i = 0; for (; name && name[i] && i < (int)sizeof g_skript_name - 1; i++) g_skript_name[i] = name[i]; g_skript_name[i] = 0; }
    JSValue v;
    long long t_a = dn_ms(), t_b;
    /* Uebersetzen und Ausfuehren getrennt messen: zeigt, ob ein langsames Skript am Parsen/Uebersetzen oder am Ausfuehren haengt. */
    v = JS_Eval(ctx, code, strlen(code), name, (modul ? JS_EVAL_TYPE_MODULE : JS_EVAL_TYPE_GLOBAL) | JS_EVAL_FLAG_COMPILE_ONLY);
    t_b = dn_ms();
    if (!JS_IsException(v)) {
        if (modul) meta_url_setzen(ctx, (JSModuleDef*)JS_VALUE_GET_PTR(v), name);   /* import.meta.url */
        v = JS_EvalFunction(ctx, v);   /* Modul: gibt ein Promise zurueck */
    }
    {   long long t_c = dn_ms();
        if (t_c - t_a >= 300) {   /* nur Spuren fuer spuerbar langsame Skripte */
            extern void serial_debug_print(const char*);
            char z[160]; int q = 0; const char* m = "[js] "; while (*m) z[q++] = *m++;
            for (int i = 0; name[i] && i < 60; i++) z[q++] = name[i];
            m = ": Uebersetzen "; while (*m) z[q++] = *m++;
            { long long x = t_b - t_a; char d[24]; int n = 0; if (!x) d[n++] = '0'; while (x > 0) { d[n++] = (char)('0' + x % 10); x /= 10; } while (n) z[q++] = d[--n]; }
            m = " ms, Ausfuehren "; while (*m) z[q++] = *m++;
            { long long x = t_c - t_b; char d[24]; int n = 0; if (!x) d[n++] = '0'; while (x > 0) { d[n++] = (char)('0' + x % 10); x /= 10; } while (n) z[q++] = d[--n]; }
            m = " ms, Groesse KB "; while (*m) z[q++] = *m++;
            { long long x = (long long)(strlen(code) >> 10); char d[24]; int n = 0; if (!x) d[n++] = '0'; while (x > 0) { d[n++] = (char)('0' + x % 10); x /= 10; } while (n) z[q++] = d[--n]; }
            z[q++] = '\n'; z[q] = 0; serial_debug_print(z);
        }
    }
    int ok = 1;
    if (JS_IsException(v)) { melde_ausnahme(); ok = 0; }
    JS_FreeValue(ctx, v);
    pump();
    g_skript_name[0] = 0;
    return ok;
}
static char ci_(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
static int gleich_ci(const char* a, const char* b) { while (*a && *b) { if (ci_(*a) != ci_(*b)) return 0; a++; b++; } return *a == *b; }
static void skripte_ausfuehren(struct dom_node* n, int modul_lauf) {
    for (struct dom_node* k = dn_erstes(n); k; k = dn_naechstes(k)) {
        int t = dn_typ(k);
        if (t != 1) { if (t == 9) skripte_ausfuehren(k, modul_lauf); continue; }
        const char* tag = dn_tag(k);
        if (gleich_ci(tag, "noscript")) { if (!modul_lauf) dn_attr_set(k, "style", "display:none"); continue; }
        if (gleich_ci(tag, "script")) {
            const char* typ = dn_attr(k, "type"); const char* src = dn_attr(k, "src");
            int modul = typ && gleich_ci(typ, "module");
            if (dn_attr(k, "data-w95dyn")) continue;   /* per createElement erzeugt: laedt/fuehrt der Vorspann selbst aus */
            if (dn_attr(k, "nomodule")) continue;   /* Rueckfall fuer Browser ohne Module -- wir fuehren Module aus */
            int klassisch = !typ || !typ[0] || gleich_ci(typ, "text/javascript") || gleich_ci(typ, "application/javascript") || gleich_ci(typ, "text/ecmascript") || gleich_ci(typ, "application/ecmascript") || gleich_ci(typ, "text/jscript");
            if ((!klassisch && !modul) || (modul != modul_lauf)) continue;
            char name[64]; int nl = 0; const char* pre = "Skript "; while (*pre) name[nl++] = *pre++;
            int nr = ++S.nskript; char z[12]; int zl = 0; do { z[zl++] = (char)('0' + nr % 10); nr /= 10; } while (nr); while (zl) name[nl++] = z[--zl]; name[nl] = 0;
            JSValue cs = wrap(k); JSValue g = JS_GetGlobalObject(S.ctx); JS_SetPropertyStr(S.ctx, g, "__cs", cs);
            char modul_name[700]; modul_name[0] = 0;
            if (modul && jsd_url_aufloesen) {   /* Netzseite: Module heissen wie ihre absolute Adresse; Inline-Module bekommen die Seitenadresse als Basis */
                if (src && src[0]) jsd_url_aufloesen(g_seiten_url, src, modul_name, sizeof modul_name);
                else { size_t l = strlen(g_seiten_url); if (l > 560) l = 560; memcpy(modul_name, g_seiten_url, l); const char* sfx = "#modul-"; size_t j = l; for (int c = 0; sfx[c]; c++) modul_name[j++] = sfx[c]; modul_name[j++] = (char)('0' + (S.nskript % 10)); modul_name[j] = 0; }
            }
            if (src && src[0]) {
                const char* q = (modul && modul_name[0] && jsd_modul_holen) ? jsd_modul_holen(modul_name) : 0;
                if (!q) q = jsd_skript_lader ? jsd_skript_lader(src) : 0;
                if (!q) {   /* Grund ZUERST (die Zeile wird rechts abgeschnitten), danach die Adresse */
                    char m[420]; size_t l = 0;
                    const char* pre2 = "Skript nicht geladen: "; while (*pre2) m[l++] = *pre2++;
                    { size_t sl = strlen(src); const char* sp = src; if (sl > 64) { m[l++] = '.'; m[l++] = '.'; m[l++] = '.'; sp = src + sl - 64; sl = 64; } memcpy(m + l, sp, sl); l += sl; }   /* Ende der Adresse zuerst: dort steht, was die Dateien unterscheidet */
                    if (jsd_skript_grund) { const char* g = jsd_skript_grund(src); m[l++] = ' '; m[l++] = '('; size_t gl = strlen(g); if (gl > 120) gl = 120; memcpy(m + l, g, gl); l += gl; m[l++] = ')'; }
                    m[l] = 0;
                    dn_msg(m); dn_fehler_zaehlen(); }
                else if (q[0]) { char* u = skript_utf8(q); if (u) { eval_skript(u, modul_name[0] ? modul_name : src, modul); free(u); } }
            } else {
                char* tx = dn_textcontent(k);
                if (tx && tx[0]) { char* u = skript_utf8(tx); if (u) { eval_skript(u, modul_name[0] ? modul_name : name, modul); free(u); } }
                dn_frei(tx);
            }
            JS_SetPropertyStr(S.ctx, g, "__cs", JS_NULL); JS_FreeValue(S.ctx, g);
            continue;
        }
        skripte_ausfuehren(k, modul_lauf);
    }
}
static char* modul_utf8(const char* q) { return skript_utf8(q); }
static JSModuleDef* modul_lader(JSContext* ctx, const char* name, void* o) {
    (void)o;
    const char* q = jsd_modul_holen ? jsd_modul_holen(name) : 0;
    if (!q) q = jsd_skript_lader ? jsd_skript_lader(name) : 0;
    if (!q) { JS_ThrowReferenceError(ctx, "Modul nicht geladen: %s (nur Module, die beim Seitenaufbau vorab gefunden wurden: Adressen in Anfuehrungszeichen ab ./ ../ / oder http)", name); return 0; }
    char* u = modul_utf8(q); if (!u) { JS_ThrowOutOfMemory(ctx); return 0; }
    qs_merken(name, u);
    JSValue v = JS_Eval(ctx, u, strlen(u), name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    free(u);
    if (JS_IsException(v)) return 0;
    JSModuleDef* m = (JSModuleDef*)JS_VALUE_GET_PTR(v); JS_FreeValue(ctx, v);
    meta_url_setzen(ctx, m, name);
    return m;
}
/* Modulnamen aufloesen: Netzseiten ueber die Browser-Adressaufloesung (./x, ../x, /x, absolut), lokale Dateien wie QuickJS' Standardverfahren. */
static char* modul_normalisieren(JSContext* ctx, const char* basis, const char* name, void* o) {
    (void)o;
    if (jsd_url_aufloesen && basis && basis[0]) {
        if (name[0] == '.' || name[0] == '/' || (name[0] == 'h' && name[1] == 't' && name[2] == 't' && name[3] == 'p')) {
            char out[700]; jsd_url_aufloesen(basis, name, out, sizeof out);
            return js_strdup(ctx, out);
        }
        return js_strdup(ctx, name);
    }
    if (name[0] != '.') return js_strdup(ctx, name);
    char* f = js_strdup(ctx, basis ? basis : ""); if (!f) return 0;
    char* p = strrchr(f, '/'); if (p) p[1] = 0; else f[0] = 0;   /* bis einschliesslich des letzten '/' */
    size_t fl = strlen(f); char* r = (char*)js_malloc(ctx, fl + strlen(name) + 1); if (!r) { js_free(ctx, f); return 0; }
    memcpy(r, f, fl); strcpy(r + fl, name); js_free(ctx, f);
    /* "./" und "../" aufloesen */
    char* w = r; const char* rd = r;
    while (*rd) {
        if (rd[0] == '.' && rd[1] == '/' && (rd == r || rd[-1] == '/')) { rd += 2; continue; }
        if (rd[0] == '.' && rd[1] == '.' && rd[2] == '/' && (rd == r || rd[-1] == '/')) {
            char* b = w; if (b > r) b--; while (b > r && b[-1] != '/') b--;
            if (b > r || (w > r && w[-1] == '/')) { w = b; rd += 3; continue; }
        }
        *w++ = *rd++;
    }
    *w = 0; return r;
}

/* ───────── Start / Ende ───────── */
static struct { struct dom_node* doc; int ok; int frame; } START;
/* Dokument-Objekt ueber einem beliebigen Wurzelknoten (Frame: Schattenwurzel) */
static JSValue wrap_dok(struct dom_node* n) {
    JSContext* ctx = S.ctx; JSValue proto = JS_DupValue(ctx, S.p_doc);
    JSValue o = JS_NewObjectProtoClass(ctx, proto, S.cid); JS_FreeValue(ctx, proto);
    if (JS_IsException(o)) return o;
    JS_SetOpaque(o, n); dn_jsobj_setzen(n, JS_VALUE_GET_PTR(o));
    return JS_DupValue(ctx, o);
}
static void start_fn(void* p) {
    (void)p;
    S.rt = JS_NewRuntime(); if (!S.rt) { dn_msg("JavaScript: Laufzeit nicht erzeugt"); return; }
    JS_SetMemoryLimit(S.rt, START.frame ? (32u << 20) : speicher_limit()); JS_SetMaxStackSize(S.rt, qg_stack_groesse() - 96 * 1024);
    JS_SetInterruptHandler(S.rt, unterbrechen, 0); JS_SetHostPromiseRejectionTracker(S.rt, rej, 0);
    JS_SetModuleLoaderFunc(S.rt, modul_normalisieren, modul_lader, 0);
    S.envid = g_env;
    S.ctx = JS_NewContext(S.rt); if (!S.ctx) { dn_msg("JavaScript: Kontext nicht erzeugt"); JS_FreeRuntime(S.rt); S.rt = 0; return; }
    JSContext* ctx = S.ctx;
    S.p_el = S.p_text = S.p_doc = S.p_komm = S.p_frag = S.p_tags = S.p_svg = JS_UNDEFINED;
    S.f_fire = S.f_tick = S.f_fokus = S.f_feld = S.f_fehler = S.f_geladen = S.f_bereit = S.f_netz = S.f_flush = S.f_strom = S.f_anim = S.f_hash = S.f_msg = JS_UNDEFINED;
    JS_NewClassID(S.rt, &S.cid);
    JSClassDef cd = { "Node", wrapper_fin, 0, 0, 0 };
    JS_NewClass(S.rt, S.cid, &cd);
    JS_NewClassID(S.rt, &S.pcid);
    JSClassDef pd = { "Path2DHandle", pfad_fin, 0, 0, 0 };
    JS_NewClass(S.rt, S.pcid, &pd);
    dn_wrapper_frei = wrapper_frei;
    S.deadline = dn_ms() + LADE_FRIST_MS; g_dehnbar = 0; g_skript_start_ms = dn_ms();

    JSValue d = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, d, "frame", JS_NewInt32(ctx, START.frame ? g_env : 0));
    JS_SetPropertyStr(ctx, d, "fframes", JS_NewInt32(ctx, jsd_frames_erlaubt));
    JS_SetPropertyStr(ctx, d, "feltern", JS_NewInt32(ctx, START.frame && g_env > 0 ? fe_eltern_von(g_env) : 0));
    JS_SetPropertyStr(ctx, d, "fpopup", JS_NewInt32(ctx, START.frame && g_env > 0 ? fe_popup_von(g_env) : 0));
    val_muster_fn = muster_pruefen;
    for (int i = 0; i < O_ANZ; i++) JS_SetPropertyStr(ctx, d, OPN[i].name, JS_NewCFunctionMagic(ctx, d_op, OPN[i].name, OPN[i].argc, JS_CFUNC_generic_magic, i));
    { JSValue co = JS_NewObject(ctx);
#define X(nm) JS_SetPropertyStr(ctx, co, #nm, JS_NewInt32(ctx, CV_##nm));
      CV_OPLIST(X)
#undef X
      JS_SetPropertyStr(ctx, d, "cvop", co); }
    { JSValue go = JS_NewObject(ctx);
#define X(nm) JS_SetPropertyStr(ctx, go, #nm, JS_NewInt32(ctx, GLO_##nm));
      GL_OPLIST(X)
#undef X
      JS_SetPropertyStr(ctx, d, "glop", go); }
    JSValue g = JS_GetGlobalObject(ctx);
    JSValue fn = JS_Eval(ctx, qjs_prelude_start, (size_t)(qjs_prelude_ende - qjs_prelude_start), "Vorspann", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(fn)) { melde_ausnahme(); JS_FreeValue(ctx, d); JS_FreeValue(ctx, g); S.tot = 1; return; }
    JSValue args[2] = { d, g };
    JSValue r = JS_Call(ctx, fn, JS_UNDEFINED, 2, args);
    JS_FreeValue(ctx, fn); JS_FreeValue(ctx, d);
    if (JS_IsException(r)) { melde_ausnahme(); JS_FreeValue(ctx, g); S.tot = 1; return; }
    JS_FreeValue(ctx, r);
    S.f_fire = JS_GetPropertyStr(ctx, g, "__fire"); S.f_tick = JS_GetPropertyStr(ctx, g, "__tick"); S.f_fokus = JS_GetPropertyStr(ctx, g, "__fokus");
    S.f_feld = JS_GetPropertyStr(ctx, g, "__feld"); S.f_fehler = JS_GetPropertyStr(ctx, g, "__fehler"); S.f_geladen = JS_GetPropertyStr(ctx, g, "__geladen");
    S.f_bereit = JS_GetPropertyStr(ctx, g, "__bereit"); S.f_netz = JS_GetPropertyStr(ctx, g, "__netz"); S.f_flush = JS_GetPropertyStr(ctx, g, "__flush"); S.f_strom = JS_GetPropertyStr(ctx, g, "__strom"); S.f_anim = JS_GetPropertyStr(ctx, g, "__anim"); S.f_hash = JS_GetPropertyStr(ctx, g, "__hashnav"); S.f_msg = JS_GetPropertyStr(ctx, g, "__fmsg");
    JS_SetPropertyStr(ctx, g, "document", START.frame ? wrap_dok(START.doc) : wrap(START.doc));
    JS_FreeValue(ctx, g);
    S.aktiv = 1;
    skripte_ausfuehren(START.doc, 0);
    skripte_ausfuehren(START.doc, 1);
    S.deadline = dn_ms() + LADE_FRIST_MS; S.unterbrochen = 0; g_dehnbar = 0; g_skript_start_ms = dn_ms();
    JSValue rr = JS_Call(ctx, S.f_geladen, JS_UNDEFINED, 0, 0);
    if (JS_IsException(rr)) melde_ausnahme();
    JS_FreeValue(ctx, rr);
    pump();
    START.ok = 1;
}
static void ende_fn(void* p) {
    (void)p;
    JSContext* ctx = S.ctx;
    if (ctx) {
        rej_leeren();
        S.deadline = dn_ms() + 3000; S.unterbrochen = 0;
        if (!JS_IsUndefined(S.f_flush)) { JSValue r = JS_Call(ctx, S.f_flush, JS_UNDEFINED, 0, 0); if (JS_IsException(r)) JS_FreeValue(ctx, JS_GetException(ctx)); JS_FreeValue(ctx, r); }
        JSValue* alle[] = { &S.p_el, &S.p_text, &S.p_doc, &S.p_komm, &S.p_frag, &S.p_tags, &S.p_svg, &S.f_fire, &S.f_tick, &S.f_fokus, &S.f_feld, &S.f_fehler, &S.f_geladen, &S.f_bereit, &S.f_netz, &S.f_flush, &S.f_strom, &S.f_anim, &S.f_hash, &S.f_msg };
        for (unsigned i = 0; i < sizeof alle / sizeof alle[0]; i++) { JS_FreeValue(ctx, *alle[i]); *alle[i] = JS_UNDEFINED; }
        S.deadline = dn_ms() + 10000;
        qjs_wasm_ctx_frei(ctx);
        if (!g_env) { wg_alle_frei(); qs_frei(); dn_wa_schliessen(); dn_fsa_frei(); mz_seitenende(); }   /* seitenweite Aufraeumer: nur mit der Seite, nicht mit einem Frame */
        JS_FreeContext(ctx); S.ctx = 0;
    }
    if (S.rt) { if (!g_env) dn_wrapper_frei = 0; JS_FreeRuntime(S.rt); S.rt = 0; }
}
void jsd_ende(void) {
    jsd_edit_host = jsd_edit_knoten = 0; jsd_edit_byte = 0; jsd_edit_sel = 0;
    frames_beenden();
    jsd_sw_seite_ende();
    worker_alle_frei();
    if (S.rt && !S.tot) { qg_aufruf(ende_fn, 0); }
    dn_wrapper_frei = 0;
    dn_jsobj_reset();
    qjs_wasm_reset();
    qg_alles_freigeben();
    dn_ende();
    memset(&S, 0, sizeof S); memset(REJ, 0, sizeof REJ);
}
int jsd_aktiv(void) { return S.aktiv && S.ctx != 0; }

void jsd_start(struct dom_node* dokument, const char* url) {
    jsd_ende();
    if (!jsd_erlaubt || !dokument) return;
    { size_t l = url ? strlen(url) : 0; if (l > sizeof g_seiten_url - 1) l = sizeof g_seiten_url - 1; if (l) memcpy(g_seiten_url, url, l); g_seiten_url[l] = 0; }
    jsd_sw_seite_setzen(g_seiten_url);
    dn_start(dokument, url);
    qg_init(); S.next_due = -1;
    START.doc = dokument; START.ok = 0;
    if (!qg_aufruf(start_fn, 0)) {
        S.tot = 1; dn_msg("Die JavaScript-Engine ist abgestuerzt (abort); JavaScript auf dieser Seite beendet."); dn_fehler_zaehlen();
    }
}

/* ───────── Aufrufe von aussen ───────── */
/* --- Frames mit eigenen Skripten (Teil 1: Umgebungen, Wechsel) ---
 * Ein <iframe> mit eigenen <script> bekommt eine eigene QuickJS-Laufzeit samt Vorspann. Sein Inhalt ist der Schattenbaum des <iframe> (browser.c br_frame_bauen);
 * "document" ist ein Dokument-Objekt ueber dessen Wurzel. Alles, was die Engine an Zustand haelt (S, Adresse, Dokument, Promise-Liste), wird beim Wechsel der
 * Umgebung getauscht (env_ein/env_aus); gerechnet wird immer nur in EINER Umgebung. Frames sehen die Seite nicht: nur postMessage (Herkunft wird geprueft). */
#define FE_ADR 600
struct fenv {
    int belegt, id, tot, strikes;
    int eltern;       /* Umgebung des einbettenden Dokuments: 0 = Seite, 1.. = Frame, -1 = Frame ohne Skripte */
    int popup;        /* Popup-Fenster (window.open): top/parent sind das Fenster selbst, window.opener ist die einbettende Seite */
    struct dom_node *host, *wurzel;
    QS s; char* dz; char url[FE_ADR]; char praefix[100];
    char nav[FE_ADR]; int nav_da; struct dom_node* absenden;
    struct { JSValue p, grund; int belegt; } rej[REJ_MAX];
};
static struct fenv FE[FE_MAX];
static QS g_haupt_s; static char* g_haupt_dz; static char g_haupt_url[FE_ADR];
static struct { JSValue p, grund; int belegt; } g_haupt_rej[REJ_MAX];
static int fe_lebt(int id) { return id >= 1 && id <= FE_MAX && FE[id - 1].belegt && !FE[id - 1].tot && FE[id - 1].wurzel; }
static void env_ein(struct fenv* f) {
    g_haupt_s = S; dn_zust_sichern(g_haupt_dz); memcpy(g_haupt_rej, REJ, sizeof REJ); { size_t l = strlen(g_seiten_url); if (l > FE_ADR - 1) l = FE_ADR - 1; memcpy(g_haupt_url, g_seiten_url, l); g_haupt_url[l] = 0; }
    S = f->s; dn_zust_laden(f->dz); memcpy(REJ, f->rej, sizeof REJ);
    { size_t l = strlen(f->url); if (l > sizeof g_seiten_url - 1) l = sizeof g_seiten_url - 1; memcpy(g_seiten_url, f->url, l); g_seiten_url[l] = 0; }
    g_env = f->id; dn_msg_praefix = f->praefix;
}
static void env_aus(struct fenv* f) {
    f->s = S; memcpy(f->rej, REJ, sizeof REJ);
    /* Anforderungen des Frames an den Browser (Navigation im Frame, Absenden) merken: der Browser holt sie mit jsd_frame_*() ab */
    { const char* nv = jsd_navigation(); if (nv && nv[0]) { size_t l = strlen(nv); if (l > FE_ADR - 1) l = FE_ADR - 1; memcpy(f->nav, nv, l); f->nav[l] = 0; f->nav_da = 1; }
      struct dom_node* ab = jsd_absenden(); if (ab) f->absenden = ab; }
    dn_zust_sichern(f->dz);
    S = g_haupt_s; dn_zust_laden(g_haupt_dz); memcpy(REJ, g_haupt_rej, sizeof REJ);
    { size_t l = strlen(g_haupt_url); if (l > sizeof g_seiten_url - 1) l = sizeof g_seiten_url - 1; memcpy(g_seiten_url, g_haupt_url, l); g_seiten_url[l] = 0; }
    g_env = 0; dn_msg_praefix = 0;
    f->tot = f->s.tot;
}
static int fe_id_von_host(struct dom_node* host) { for (int i = 0; i < FE_MAX; i++) if (FE[i].belegt && !FE[i].tot && FE[i].wurzel && FE[i].host == host) return i + 1; return 0; }
static struct dom_node* fe_host(int id) { return fe_lebt(id) ? FE[id - 1].host : 0; }
static const char* fe_name_von(int id) { return fe_lebt(id) && FE[id - 1].host ? dn_attr(FE[id - 1].host, "name") : 0; }
static int fe_eltern_von(int id) { return id >= 1 && id <= FE_MAX ? FE[id - 1].eltern : 0; }
static int fe_popup_von(int id) { return id >= 1 && id <= FE_MAX ? FE[id - 1].popup : 0; }
static int fe_ist_kind_von(int id, int env) { return fe_lebt(id) && FE[id - 1].eltern == env; }
static void fe_haupt_nav(const char* url) { if (g_haupt_dz) dn_zust_nav_setzen(g_haupt_dz, url); }
/* In welcher Umgebung liegt der Knoten? 0 = Seite (oder ein Schattenbaum ohne eigene Laufzeit), 1.. = Frame, -1 = Frame, dessen Laufzeit beendet ist */
static int env_von_knoten(struct dom_node* n) {
    if (!n || g_env) return g_env;
    int benutzt = 0; for (int i = 0; i < FE_MAX; i++) if (FE[i].belegt) { benutzt = 1; break; }
    if (!benutzt) return 0;
    struct dom_node* w = dn_wurzel_von(n); if (!w) return 0;
    for (int i = 0; i < FE_MAX; i++) if (FE[i].belegt && FE[i].wurzel == w) return FE[i].tot ? -1 : i + 1;
    return 0;
}

static int ausfuehren(void (*fn)(void*), void* a, unsigned frist_ms) {
    if (!S.aktiv || !S.ctx || S.tot) return 0;
    S.deadline = dn_ms() + frist_ms; S.unterbrochen = 0;
    int ok = qg_aufruf(fn, a);
    if (!ok) { S.tot = 1; dn_msg("Die JavaScript-Engine ist abgestuerzt (abort); JavaScript auf dieser Seite beendet."); dn_fehler_zaehlen(); }
    return ok;
}
typedef struct { struct dom_node* n; const char* typ; int taste; int ergebnis; unsigned long long ms; } Arg;
static void ruf(JSValue f, int argc, JSValue* argv, Arg* a) {
    JSValue r = JS_Call(S.ctx, f, JS_UNDEFINED, argc, argv);
    if (JS_IsException(r)) melde_ausnahme(); else if (a) a->ergebnis = JS_ToBool(S.ctx, r);
    JS_FreeValue(S.ctx, r);
    pump();
}
static const char* g_ev_daten;   /* Text fuer composition-/beforeinput-/input-Ereignisse (IME), sonst 0 */
/* pattern-Attribut: ^(?:muster)$ mit dem 'v'-Flag gegen den Wert (UTF-16) */
static int muster_pruefen(const char* muster, const char* wert) {
    if (!S.ctx) return -1;
    size_t ml = strlen(muster); char* src = (char*)malloc(ml + 8); if (!src) return -1;
    memcpy(src, "^(?:", 4); memcpy(src + 4, muster, ml); memcpy(src + 4 + ml, ")$", 3);
    char err[64]; int blen = 0;
    JS_SetMaxStackSize(S.rt, 0);   /* wir laufen auf dem Stapel des Kerns, nicht auf dem der Skripte: Pruefung der Stapelgrenze ausschalten */
    uint8_t* bc = lre_compile(&blen, err, sizeof err, src, strlen(src), LRE_FLAG_UNICODE | LRE_FLAG_UNICODE_SETS, S.ctx);
    free(src);
    if (!bc) { JS_SetMaxStackSize(S.rt, qg_stack_groesse() - 96 * 1024); return -1; }
    int wl = (int)strlen(wert); uint16_t* u = (uint16_t*)malloc(((size_t)wl + 1) * 2); if (!u) { lre_realloc(S.ctx, bc, 0); JS_SetMaxStackSize(S.rt, qg_stack_groesse() - 96 * 1024); return -1; }
    int un = 0; for (int i = 0; i < wl; ) { uint32_t cp; i += utf8_lesen(wert, i, wl, &cp); if (cp >= 0x10000) { cp -= 0x10000; u[un++] = (uint16_t)(0xD800 + (cp >> 10)); u[un++] = (uint16_t)(0xDC00 + (cp & 1023)); } else u[un++] = (uint16_t)cp; }
    int nc = lre_get_capture_count(bc); uint8_t** cap = (uint8_t**)calloc((size_t)nc * 2 + 2, sizeof(uint8_t*));
    int r = cap ? lre_exec(cap, bc, (const uint8_t*)u, 0, un, 2, S.ctx) : -1;
    free(cap); free(u); lre_realloc(S.ctx, bc, 0);
    JS_SetMaxStackSize(S.rt, qg_stack_groesse() - 96 * 1024);
    return r < 0 ? -1 : r == 1;
}
static void ev_fn(void* p) {
    Arg* a = (Arg*)p; JSValue args[4] = { wrap(a->n), jstr(a->typ), JS_NewInt32(S.ctx, a->taste), g_ev_daten ? jstr(g_ev_daten) : JS_UNDEFINED };
    ruf(S.f_fire, 4, args, a);
    for (int i = 0; i < 4; i++) JS_FreeValue(S.ctx, args[i]);
}
int jsd_ereignis(struct dom_node* el, const char* typ, int taste) {
    if (!el) return 0; Arg a = { el, typ, taste, 0, 0 };
    int e = env_von_knoten(el); if (e < 0) return 0;
    env_ausfuehren(e, ev_fn, &a, EREIGNIS_FRIST_MS); return a.ergebnis;
}
/* Ereignis mit Text (data): compositionstart/-update/-end, beforeinput, input. composing = 1: isComposing / insertCompositionText */
int jsd_ereignis_text(struct dom_node* el, const char* typ, const char* daten, int composing) {
    g_ev_daten = daten ? daten : ""; int r = jsd_ereignis(el, typ, composing ? 1 : 0); g_ev_daten = 0; return r;
}
static void tick_fn(void* p) {
    Arg* a = (Arg*)p; JSValue args[1] = { JS_NewFloat64(S.ctx, (double)a->ms) };
    ruf(S.f_tick, 1, args, a);
}
int jsd_tick(unsigned long long ms) {
    int lief = S.aktiv && !S.tot ? frames_tick(ms) : 0;
    if (!S.aktiv || S.tot || S.next_due < 0 || (long long)ms < S.next_due) return lief;
    Arg a = { 0, 0, 0, 0, ms };
    ausfuehren(tick_fn, &a, EREIGNIS_FRIST_MS); return a.ergebnis || lief;
}
/* Bearbeitung (contenteditable): Aufrufe der JS-Funktionen __edtaste/__edbefehl/__edklick/__edtext/__edende */
typedef struct { int art; int i[4]; const char* s; struct dom_node *n, *h; int ergebnis; } EdArg;
static void ed_fn(void* p) {
    EdArg* a = (EdArg*)p; JSContext* ctx = S.ctx;
    static const char* const NAMEN[] = { "__edtaste", "__edbefehl", "__edklick", "__edtext", "__edende" };
    JSValue g = JS_GetGlobalObject(ctx), f = JS_GetPropertyStr(ctx, g, NAMEN[a->art]); JS_FreeValue(ctx, g);
    JSValue args[5]; int n = 0;
    switch (a->art) {
    case 0: for (int k = 0; k < 4; k++) args[n++] = JS_NewInt32(ctx, a->i[k]); break;
    case 1: args[n++] = jstr(a->s); break;
    case 2: { const char* tx = (a->n && a->n->typ == DOM_TEXT) ? dn_data(a->n) : 0; int u = (tx && a->i[0] > 0) ? utf8_u16_laenge(tx, a->i[0]) : a->i[0];
              args[n++] = wrap(a->n); args[n++] = JS_NewInt32(ctx, u); args[n++] = wrap(a->h); args[n++] = JS_NewBool(ctx, a->i[1]); args[n++] = JS_NewBool(ctx, a->i[2]); break; }
    case 3: args[n++] = jstr(a->s); args[n++] = JS_NewBool(ctx, a->i[0]); break;
    default: break;
    }
    JSValue r = JS_IsFunction(ctx, f) ? JS_Call(ctx, f, JS_UNDEFINED, n, args) : JS_UNDEFINED;
    if (JS_IsException(r)) melde_ausnahme(); else a->ergebnis = JS_ToBool(ctx, r);
    JS_FreeValue(ctx, r); JS_FreeValue(ctx, f); for (int k = 0; k < n; k++) JS_FreeValue(ctx, args[k]);
    pump();
}
static int ed_ruf(EdArg* a, struct dom_node* env_knoten) {
    int e = env_von_knoten(env_knoten); if (e < 0) return 0;
    env_ausfuehren(e, ed_fn, a, EREIGNIS_FRIST_MS); return a->ergebnis;
}
int jsd_edit_taste(int taste, int strg, int umsch, int alt) {
    if (!jsd_edit_host) return 0; EdArg a = { 0, { taste, strg, umsch, alt }, 0, 0, 0, 0 }; return ed_ruf(&a, jsd_edit_host);
}
int jsd_edit_befehl(const char* name) {
    if (!jsd_edit_host || !name) return 0; EdArg a = { 1, { 0 }, name, 0, 0, 0 }; return ed_ruf(&a, jsd_edit_host);
}
int jsd_edit_text(const char* text, int komposition) {
    if (!jsd_edit_host || !text) return 0; EdArg a = { 3, { komposition }, text, 0, 0, 0 }; return ed_ruf(&a, jsd_edit_host);
}
void jsd_edit_klick(struct dom_node* tn, int byte, struct dom_node* host, int umsch, int ziehen) {
    if (!tn || !host) return; EdArg a = { 2, { byte, umsch, ziehen }, 0, tn, host, 0 }; ed_ruf(&a, host);
}
void jsd_edit_ende(void) {
    if (!jsd_edit_host) return; EdArg a = { 4, { 0 }, 0, 0, 0, 0 }; ed_ruf(&a, jsd_edit_host);
}
typedef struct { const char* url; int ersetzen; } HashArg;
static void hash_fn(void* p) {
    HashArg* a = (HashArg*)p; if (JS_IsUndefined(S.f_hash)) return;
    JSValue args[2] = { rstr(a->url), rstr(a->ersetzen ? "replace" : "push") };
    Arg r = { 0, 0, 0, 0, 0 }; ruf(S.f_hash, 2, args, &r); a->ersetzen = r.ergebnis;
    JS_FreeValue(S.ctx, args[0]); JS_FreeValue(S.ctx, args[1]);
}
int jsd_hash_nav(const char* url, int ersetzen) {
    HashArg a = { url, ersetzen }; ausfuehren(hash_fn, &a, EREIGNIS_FRIST_MS); return a.ersetzen;
}
typedef struct { int id, status, len; const char *url, *kopf, *fehler; const void* body; } NetzArg;
static void netz_fn(void* p) {
    NetzArg* a = (NetzArg*)p; JSContext* ctx = S.ctx;
    if (JS_IsUndefined(S.f_netz)) return;
    JSValue args[6] = { JS_NewInt32(ctx, a->id), JS_NewInt32(ctx, a->status), rstr(a->url ? a->url : ""), rstr(a->kopf ? a->kopf : ""),
                        JS_NewArrayBufferCopy(ctx, a->body ? (const uint8_t*)a->body : (const uint8_t*)"", a->body ? (size_t)a->len : 0), a->fehler && a->fehler[0] ? rstr(a->fehler) : JS_NULL };
    ruf(S.f_netz, 6, args, 0);
    for (int i = 0; i < 6; i++) JS_FreeValue(ctx, args[i]);
}
void jsd_netz_fertig(int id, int status, const char* url, const char* kopf, const void* body, int len, const char* fehler) {
    int e = (id >> 24) & 255; id &= 0xFFFFFF;   /* Frames kennzeichnen ihre Anfragen in den oberen Bits */
    NetzArg a = { id, status, len, url, kopf, fehler, body };
    env_ausfuehren(e, netz_fn, &a, EREIGNIS_FRIST_MS);
}
static void strom_fn(void* p) {
    NetzArg* a = (NetzArg*)p; JSValue args[1] = { JS_NewInt32(S.ctx, a->id) };
    if (JS_IsUndefined(S.f_strom)) return;
    ruf(S.f_strom, 1, args, 0); JS_FreeValue(S.ctx, args[0]);
}
static struct { int id, env; } SE[64]; static int se_n;
static void strom_env_merken(int id, int env) { for (int i = 0; i < 64; i++) if (SE[i].id == id) { SE[i].env = env; return; } SE[se_n & 63].id = id; SE[se_n & 63].env = env; se_n++; }
void jsd_strom_ereignis(int id) {
    if (!S.aktiv || S.tot) return;
    int e = 0; for (int i = 0; i < 64; i++) if (SE[i].id == id) { e = SE[i].env; break; }
    NetzArg a = { id, 0, 0, 0, 0, 0, 0 }; env_ausfuehren(e, strom_fn, &a, EREIGNIS_FRIST_MS);
}
typedef struct { struct dom_node* n; const char *typ, *name; int ms; } AnimArg;
static void anim_fn(void* p) {
    AnimArg* a = (AnimArg*)p; if (JS_IsUndefined(S.f_anim)) return;
    JSValue args[4] = { wrap(a->n), jstr(a->typ), jstr(a->name ? a->name : ""), JS_NewInt32(S.ctx, a->ms) };
    ruf(S.f_anim, 4, args, 0);
    for (int i = 0; i < 4; i++) JS_FreeValue(S.ctx, args[i]);
}
void jsd_anim_ereignis(struct dom_node* el, const char* typ, const char* name, int ms) {
    if (!S.aktiv || S.tot || !el) return;
    int e = env_von_knoten(el); if (e < 0) return;
    AnimArg a = { el, typ, name, ms }; env_ausfuehren(e, anim_fn, &a, EREIGNIS_FRIST_MS);
}
static void fokus_fn(void* p) { Arg* a = (Arg*)p; JSValue args[1] = { wrap(a->n) }; ruf(S.f_fokus, 1, args, 0); JS_FreeValue(S.ctx, args[0]); }
void jsd_fokus_pruefen(struct dom_node* fokus) {
    if (!jsd_aktiv()) return;
    int e = fokus ? env_von_knoten(fokus) : 0; if (e < 0) { e = 0; fokus = 0; }
    for (int k = 0; k <= FE_MAX; k++) {   /* die Umgebung, in der der Fokus liegt, bekommt ihn; die anderen verlieren ihn */
        struct dom_node* soll = (k == e) ? fokus : 0;
        struct dom_node** fc;
        if (k == 0) fc = &S.fokus_c; else { if (!fe_lebt(k)) continue; fc = &FE[k - 1].s.fokus_c; }
        if (*fc == soll) continue;
        *fc = soll; Arg a = { soll, 0, 0, 0, 0 };
        env_ausfuehren(k, fokus_fn, &a, EREIGNIS_FRIST_MS);
    }
}
static void feld_fn(void* p) { Arg* a = (Arg*)p; JSValue args[1] = { wrap(a->n) }; ruf(S.f_feld, 1, args, 0); JS_FreeValue(S.ctx, args[0]); }
void jsd_feld_geaendert(struct dom_node* f) {
    if (!jsd_aktiv() || !f) return;
    const char* tag = dn_tag(f); const char* t = dn_attr(f, "type");
    int ok = gleich_ci(tag, "select") || (gleich_ci(tag, "input") && t && (gleich_ci(t, "checkbox") || gleich_ci(t, "radio")));
    if (!ok) return;
    int e = env_von_knoten(f); if (e < 0) return;
    Arg a = { f, 0, 0, 0, 0 }; env_ausfuehren(e, feld_fn, &a, EREIGNIS_FRIST_MS);
}


/* --- Frames mit eigenen Skripten (Teil 2: Aufrufe, Nachrichten, Start, Ende) --- */
static int env_ausfuehren(int eid, void (*fn)(void*), void* a, unsigned frist_ms) {
    if (eid <= 0) return ausfuehren(fn, a, frist_ms);
    if (!fe_lebt(eid)) return 0;
    struct fenv* f = &FE[eid - 1];
    env_ein(f);
    int ok = ausfuehren(fn, a, frist_ms);
    if (S.unterbrochen && !S.tot && ++f->strikes >= 3) { S.tot = 1; dn_msg("Skripte dieses Frames mehrmals abgebrochen (Zeitlimit): JavaScript in diesem Frame beendet."); dn_fehler_zaehlen(); }
    env_aus(f);
    return ok;
}
/* Nachrichten zwischen Seite (Ziel 0) und Frames (1..): serialisiert (wie bei Web Workern), Zustellung im Takt der Hauptschleife */
#define FM_MAX 32
static struct fmsg { int ziel, von; uint8_t* d; size_t len; char zo[200], vo[200]; } FM[FM_MAX]; static int fm_n;
static int fe_post(JSContext* ctx, int ziel, JSValueConst daten, const char* zo, const char* vo) {
    if (ziel < 0 || ziel > FE_MAX || ziel == g_env) return 0;
    if (ziel && !fe_lebt(ziel)) return 0;
    if (fm_n >= FM_MAX) return 0;
    size_t len = 0; uint8_t* b = w_serialisieren(ctx, daten, &len);
    if (!b) { JS_FreeValue(ctx, JS_GetException(ctx)); return -1; }
    struct fmsg* m = &FM[fm_n++]; m->ziel = ziel; m->von = g_env; m->d = b; m->len = len;
    strncpy(m->zo, zo, sizeof m->zo - 1); m->zo[sizeof m->zo - 1] = 0; strncpy(m->vo, vo, sizeof m->vo - 1); m->vo[sizeof m->vo - 1] = 0;
    return 1;
}
typedef struct { int von; uint8_t* d; size_t len; const char *zo, *vo; } MsgArg;
static void msg_fn(void* p) {
    MsgArg* a = (MsgArg*)p; if (JS_IsUndefined(S.f_msg)) return;
    JSValue v = JS_ReadObject(S.ctx, a->d, a->len, JS_READ_OBJ_REFERENCE);
    if (JS_IsException(v)) { JS_FreeValue(S.ctx, JS_GetException(S.ctx)); return; }
    JSValue args[4] = { JS_NewInt32(S.ctx, a->von), v, rstr(a->zo), rstr(a->vo) };
    ruf(S.f_msg, 4, args, 0);
    for (int i = 0; i < 4; i++) JS_FreeValue(S.ctx, args[i]);
}
static void nachrichten_zustellen(int ziel) {
    for (int i = 0; i < fm_n; ) {
        if (FM[i].ziel != ziel) { i++; continue; }
        struct fmsg m = FM[i]; for (int k = i; k + 1 < fm_n; k++) FM[k] = FM[k + 1]; fm_n--;
        MsgArg a = { m.von, m.d, m.len, m.zo, m.vo };
        env_ausfuehren(ziel, msg_fn, &a, EREIGNIS_FRIST_MS);
        free(m.d);
    }
}
static int frames_tick(unsigned long long ms) {
    int lief = 0;
    if (fm_n) { nachrichten_zustellen(0); lief = 1; }
    for (int i = 0; i < FE_MAX; i++) {
        struct fenv* f = &FE[i]; if (!f->belegt || f->tot || !f->wurzel) continue;
        if (fm_n) nachrichten_zustellen(i + 1);
        if (f->s.next_due >= 0 && (long long)ms >= f->s.next_due) { Arg a = { 0, 0, 0, 0, ms }; env_ausfuehren(i + 1, tick_fn, &a, EREIGNIS_FRIST_MS); lief |= a.ergebnis; }
    }
    return lief;
}
/* Anforderungen aus Frames (Navigation im Frame, Absenden eines Formulars im Frame) fuer den Browser */
const char* jsd_frame_navigation(struct dom_node** host) {
    for (int i = 0; i < FE_MAX; i++) if (FE[i].belegt && !FE[i].tot && FE[i].nav_da) { FE[i].nav_da = 0; if (host) *host = FE[i].host; return FE[i].nav; }
    return 0;
}
struct dom_node* jsd_frame_absenden(struct dom_node** host) {
    for (int i = 0; i < FE_MAX; i++) if (FE[i].belegt && !FE[i].tot && FE[i].absenden) { struct dom_node* n = FE[i].absenden; FE[i].absenden = 0; if (host) *host = FE[i].host; return n; }
    return 0;
}
int jsd_frame_aktiv(struct dom_node* host) { return fe_id_von_host(host) != 0; }
static int hat_skript_rek(struct dom_node* n, int rek) {
    if (rek > 400) return 0;
    for (struct dom_node* k = dn_erstes(n); k; k = dn_naechstes(k)) {
        if (dn_typ(k) != 1) continue;
        if (gleich_ci(dn_tag(k), "script") && !dn_attr(k, "data-w95dyn")) return 1;
        if (hat_skript_rek(k, rek + 1)) return 1;
    }
    return 0;
}
static int hat_wort(const char* t, const char* w) {
    size_t wl = strlen(w); for (; *t; t++) { size_t i = 0; while (i < wl && t[i] && ci_(t[i]) == w[i]) i++; if (i == wl) return 1; }
    return 0;
}
static void frame_pruefen(struct dom_node* host) {
    struct dom_node* root = dn_schatten_wurzel(host); const char* url = dn_attr(host, "data-w95frame");
    if (!root || !url || !url[0] || !hat_skript_rek(root, 0)) return;
    const char* sb = dn_attr(host, "sandbox");
    if (sb && !hat_wort(sb, "allow-scripts")) { dn_msg("Frame mit sandbox ohne allow-scripts: seine Skripte laufen nicht"); return; }
    int slot = -1; for (int i = 0; i < FE_MAX; i++) if (!FE[i].belegt) { slot = i; break; }
    if (slot < 0) { dn_msg("Mehr als 4 eingebettete Seiten mit Skripten: die weiteren laufen ohne Skripte"); return; }
    struct fenv* f = &FE[slot]; memset(f, 0, sizeof *f);
    f->dz = (char*)kmalloc((size_t)dn_zust_groesse()); if (!f->dz) return;
    f->belegt = 1; f->id = slot + 1; f->host = host; f->wurzel = root;
    f->popup = dn_attr(host, "data-w95popup") != 0;
    { struct dom_node* hw = dn_wurzel_von(host); f->eltern = 0;
      if (hw) { f->eltern = -1; for (int i = 0; i < FE_MAX; i++) if (FE[i].belegt && !FE[i].tot && FE[i].wurzel == hw) { f->eltern = i + 1; break; } } }
    { size_t l = strlen(url); if (l > FE_ADR - 1) l = FE_ADR - 1; memcpy(f->url, url, l); f->url[l] = 0;
      const char* pre = "[Frame "; size_t q = 0; while (*pre) f->praefix[q++] = *pre++;
      size_t sl = strlen(f->url); const char* sp = f->url; if (sl > 60) { f->praefix[q++] = '.'; f->praefix[q++] = '.'; f->praefix[q++] = '.'; sp += sl - 60; }
      while (*sp && q < sizeof f->praefix - 3) f->praefix[q++] = *sp++;
      f->praefix[q++] = ']'; f->praefix[q++] = ' '; f->praefix[q] = 0; }
    dn_zust_neu(f->dz, root, f->url);
    memset(&f->s, 0, sizeof f->s); f->s.next_due = -1;
    env_ein(f);
    START.doc = root; START.ok = 0; START.frame = 1;
    if (jsd_frame_umgebung) jsd_frame_umgebung(f->url);
    int ok = qg_aufruf(start_fn, 0);
    if (jsd_frame_umgebung) jsd_frame_umgebung(0);
    START.frame = 0;
    if (!ok) { S.tot = 1; dn_msg("Die JavaScript-Engine ist im Frame abgestuerzt (abort); JavaScript in diesem Frame beendet."); dn_fehler_zaehlen(); }
    else if (S.tot) { dn_msg("JavaScript im Frame konnte nicht gestartet werden"); }
    else dn_msg("Skripte im eingebetteten Frame gestartet");
    env_aus(f);
}
static void frames_suchen(struct dom_node* n, int rek) {
    if (rek > 300) return;
    for (struct dom_node* k = dn_erstes(n); k; k = dn_naechstes(k)) {
        int t = dn_typ(k);
        if (t != 1) { if (t == 9) frames_suchen(k, rek + 1); continue; }
        if (gleich_ci(dn_tag(k), "iframe")) { frame_pruefen(k); struct dom_node* sr = dn_schatten_wurzel(k); if (sr) frames_suchen(sr, rek + 1); continue; }
        frames_suchen(k, rek + 1);
    }
}
/* Nach jsd_start der Seite: alle <iframe> mit Skripten bekommen ihre Laufzeit. Ruft jsd_frame_umgebung auf, damit der Browser die Skript-Adressen gegen den Frame aufloest. */
void jsd_frames_starten(struct dom_node* haupt) {
    if (!jsd_frames_erlaubt || !jsd_erlaubt || !haupt || g_env || !S.aktiv || S.tot) return;
    if (!g_haupt_dz) { g_haupt_dz = (char*)kmalloc((size_t)dn_zust_groesse()); if (!g_haupt_dz) return; }
    html_schatten_haken = jsd_schatten_frei;
    frames_suchen(haupt, 0);
}
static void wrapper_rek(struct dom_node* n, int rek) {
    if (rek > 2000) return;
    wrapper_frei(n);
    for (struct dom_node* k = dn_erstes(n); k; k = dn_naechstes(k)) wrapper_rek(k, rek + 1);
}
/* html.c: ein Host mit Schattenbaum wird freigegeben (z.B. Skript entfernt das <iframe>) -> die Laufzeit des Frames darf den Baum nicht mehr anfassen */
void jsd_schatten_frei(struct dom_node* r) {
    for (int i = 0; i < FE_MAX; i++) {
        struct fenv* f = &FE[i]; if (!f->belegt || f->wurzel != r) continue;
        if (!f->tot && f->s.ctx && !g_env) { env_ein(f); wrapper_rek(r, 0); env_aus(f); }
        else dn_jsobj_reset_ab(r);
        f->wurzel = 0; f->host = 0; f->tot = 1;
    }
}
static void w_env_frei(int env);
static void frame_abbauen(struct fenv* f) {
    w_env_frei(f->id);
    if (f->wurzel && !g_env) {
        if (!f->tot && f->s.rt) { env_ein(f); qg_aufruf(ende_fn, 0); env_aus(f); }
        dn_jsobj_reset_ab(f->wurzel);
    }
    for (int i = 0; i < fm_n; ) {   /* Nachrichten an diesen und von diesem Frame verwerfen */
        if (FM[i].ziel != f->id && FM[i].von != f->id) { i++; continue; }
        free(FM[i].d); for (int k = i; k + 1 < fm_n; k++) FM[k] = FM[k + 1]; fm_n--;
    }
    if (f->dz) kfree(f->dz);
    memset(f, 0, sizeof *f);
}
/* Browser: der Inhalt des Frames wird ersetzt (Navigation im Frame) -> Laufzeit beenden; danach jsd_frame_neu_starten */
void jsd_frame_beenden(struct dom_node* host) {
    if (g_env) return;
    for (int i = 0; i < FE_MAX; i++) if (FE[i].belegt && FE[i].host == host) frame_abbauen(&FE[i]);
}
void jsd_frame_neu_starten(struct dom_node* host) {
    if (!jsd_frames_erlaubt || !jsd_erlaubt || !host || g_env || !S.aktiv || S.tot) return;
    if (!g_haupt_dz) { g_haupt_dz = (char*)kmalloc((size_t)dn_zust_groesse()); if (!g_haupt_dz) return; }
    html_schatten_haken = jsd_schatten_frei;
    frame_pruefen(host);
    { struct dom_node* sr = dn_schatten_wurzel(host); if (sr) frames_suchen(sr, 0); }   /* Frames in diesem Frame */
}
static void frames_beenden(void) {
    for (int i = 0; i < FE_MAX; i++) { struct fenv* f = &FE[i]; if (f->belegt) frame_abbauen(f); }
    for (int i = 0; i < fm_n; i++) free(FM[i].d);
    fm_n = 0;
    html_schatten_haken = 0;
    if (g_haupt_dz) { kfree(g_haupt_dz); g_haupt_dz = 0; }
    for (int i = 0; i < 64; i++) SE[i].id = SE[i].env = 0;
}


/* ───────── Web Worker ─────────
 * Jeder Worker hat eine eigene QuickJS-Laufzeit. Sie laufen kooperativ im Takt der Seite (jsd_worker_tick, aus der Hauptschleife des Browsers): je Takt
 * werden eingegangene Nachrichten zugestellt, faellige Zeitgeber ausgefuehrt und Mikroaufgaben abgearbeitet. Ein langer Rechenlauf im Worker haelt die Seite
 * also auf (bis zur Zeitgrenze, dann wird der Worker beendet). Nachrichten werden mit der Serialisierung von QuickJS (JS_WriteObject) kopiert. */
extern const char qjs_worker_prelude_start[], qjs_worker_prelude_ende[];
#define W_MAX 8
#define W_FRIST_MS 4000
#define W_SPEICHER (64u << 20)
struct wnach { struct wnach* next; uint8_t* d; size_t len; int art; };
struct wimp { char* url; char* src; };
struct worker {
    int env, belegt, id, tot, schliessen, modul, gestartet, geschlossen_gemeldet, unterbrochen;
    JSRuntime* rt; JSContext* ctx; JSValue f_nachricht, f_tick, f_fehler;
    long long next_due; unsigned long long deadline;
    struct wnach *ein_k, *ein_e, *aus_k, *aus_e;
    char *code, *name, *url; struct wimp* imp; int nimp;
};
static struct worker W[W_MAX]; static int g_wid = 1;

int qjs_deadline_ueberschritten(JSContext* ctx) {
    if (ctx == S.ctx) { if (dn_ms() > S.deadline) { S.unterbrochen = 1; return 1; } return 0; }
    for (int i = 0; i < W_MAX; i++) if (W[i].belegt && W[i].ctx == ctx) { if (dn_ms() > W[i].deadline) { W[i].unterbrochen = 1; return 1; } return 0; }
    return 0;
}
static struct worker* w_von_id(int id) { for (int i = 0; i < W_MAX; i++) if (W[i].belegt && W[i].id == id) return &W[i]; return 0; }
static void w_nach_anhaengen(struct wnach** k, struct wnach** e, int art, uint8_t* d, size_t len) {
    struct wnach* m = (struct wnach*)malloc(sizeof *m); if (!m) { free(d); return; }
    m->next = 0; m->d = d; m->len = len; m->art = art;
    if (*e) (*e)->next = m; else *k = m; *e = m;
}
static void w_liste_frei(struct wnach** k, struct wnach** e) { struct wnach* m = *k; while (m) { struct wnach* n = m->next; free(m->d); free(m); m = n; } *k = *e = 0; }
static uint8_t* w_serialisieren(JSContext* ctx, JSValueConst v, size_t* len) {
    uint8_t* b = JS_WriteObject(ctx, len, v, JS_WRITE_OBJ_REFERENCE); if (!b) return 0;
    uint8_t* c = (uint8_t*)malloc(*len ? *len : 1); if (c) memcpy(c, b, *len);
    js_free(ctx, b); return c;
}
static void w_fehler_melden(struct worker* w, const char* t) { size_t n = strlen(t); uint8_t* d = (uint8_t*)malloc(n + 1); if (!d) return; memcpy(d, t, n + 1); w_nach_anhaengen(&w->aus_k, &w->aus_e, 1, d, n); }
static void w_ausnahme(struct worker* w) {
    JSContext* ctx = w->ctx; JSValue e = JS_GetException(ctx); char t[600];
    if (w->unterbrochen) { w_fehler_melden(w, "Zeitgrenze ueberschritten (Endlosschleife?): Worker wird beendet"); w->tot = 1; JS_FreeValue(ctx, e); return; }
    if (!JS_IsUndefined(w->f_fehler)) {
        JSValue r = JS_Call(ctx, w->f_fehler, JS_UNDEFINED, 1, (JSValueConst*)&e);
        if (JS_IsException(r)) { JSValue e2 = JS_GetException(ctx); JS_FreeValue(ctx, e2); text_ausnahme(ctx, e, t, sizeof t); w_fehler_melden(w, t); }
        JS_FreeValue(ctx, r);
    } else { text_ausnahme(ctx, e, t, sizeof t); w_fehler_melden(w, t); }
    JS_FreeValue(ctx, e);
}
static int w_unterbrechen(JSContext* ctx, void* o) { struct worker* w = (struct worker*)o; if (dn_ms() > w->deadline) { w->unterbrochen = 1; return 1; } return 0; }

/* Worker-Operationen (Objekt D im Worker) */
enum { WO_msg, WO_fehler, WO_now, WO_wall, WO_utf8, WO_setnext, WO_post, WO_close, WO_importe, WO_winfo, WO_wasm, WO_cache, WO_ANZ };
static const struct { const char* name; int argc; } WON[WO_ANZ] = { {"msg", 1}, {"fehler", 1}, {"now", 0}, {"wall", 0}, {"utf8", 1}, {"setnext", 1}, {"post", 1}, {"close", 0}, {"importe", 1}, {"winfo", 0}, {"wasm", 3}, {"cache", 3} };
static JSValue w_d_op(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic) {
    struct worker* w = (struct worker*)JS_GetContextOpaque(ctx);
    switch (magic) {
    case WO_msg: { const char* t = JS_ToCString(ctx, argv[0]); if (t) { char z[400]; size_t n = 0; const char* p = "Worker: "; while (*p) z[n++] = *p++; for (size_t i = 0; t[i] && n < sizeof z - 1; i++) z[n++] = t[i]; z[n] = 0; dn_msg(z); JS_FreeCString(ctx, t); } return JS_UNDEFINED; }
    case WO_fehler: { const char* t = JS_ToCString(ctx, argv[0]); if (t) { w_fehler_melden(w, t); JS_FreeCString(ctx, t); } return JS_UNDEFINED; }
    case WO_now: return JS_NewFloat64(ctx, (double)dn_ms());
    case WO_wall: return JS_NewFloat64(ctx, (double)dn_wall_ms());
    case WO_utf8: { size_t sz = 0; uint8_t* bp = JS_IsObject(argv[0]) ? JS_GetArrayBuffer(ctx, &sz, argv[0]) : 0; if (!bp) { JS_FreeValue(ctx, JS_GetException(ctx)); return JS_NewString(ctx, ""); } return JS_NewStringLen(ctx, (const char*)bp, sz); }
    case WO_setnext: { double d; if (!JS_ToFloat64(ctx, &d, argv[0])) w->next_due = d < 0 ? -1 : (long long)d; return JS_UNDEFINED; }
    case WO_post: {
        size_t len = 0; uint8_t* b = w_serialisieren(ctx, argv[0], &len); if (!b) return JS_EXCEPTION;
        w_nach_anhaengen(&w->aus_k, &w->aus_e, 0, b, len); return JS_UNDEFINED; }
    case WO_close: w->schliessen = 1; return JS_UNDEFINED;
    case WO_wasm: return qjs_wasm_op(ctx, argc, argv);
    case WO_cache: return qjs_cache_op(ctx, argc, argv);
    case WO_importe: {
        const char* u = JS_ToCString(ctx, argv[0]); if (!u) return JS_EXCEPTION; JSValue r = JS_NULL;
        for (int i = 0; i < w->nimp; i++) if (!strcmp(w->imp[i].url, u)) { r = JS_NewString(ctx, w->imp[i].src); break; }
        JS_FreeCString(ctx, u); return r; }
    case WO_winfo: { JSValue a = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, a, 0, JS_NewString(ctx, w->url ? w->url : "")); JS_SetPropertyUint32(ctx, a, 1, JS_NewString(ctx, w->name ? w->name : "")); JS_SetPropertyUint32(ctx, a, 2, JS_NewInt32(ctx, w->modul)); return a; }
    }
    return JS_UNDEFINED;
}

/* Module im Worker: nur vorab geladene (Registry w->imp) */
static char* w_normalisieren(JSContext* ctx, const char* basis, const char* name, void* o) {
    if (!(name[0] == '.' || name[0] == '/')) return js_strdup(ctx, name);
    char* f = js_strdup(ctx, basis ? basis : ""); if (!f) return 0;
    if (name[0] == '/') {   /* Ursprung der Basis */
        char* sl = strstr(f, "://"); if (sl) { char* p = strchr(sl + 3, '/'); if (p) *p = 0; }
        size_t fl = strlen(f); char* r = (char*)js_malloc(ctx, fl + strlen(name) + 1); if (!r) { js_free(ctx, f); return 0; }
        memcpy(r, f, fl); strcpy(r + fl, name); js_free(ctx, f); return r;
    }
    char* p = strrchr(f, '/'); if (p) p[1] = 0; else f[0] = 0;
    size_t fl = strlen(f); char* r = (char*)js_malloc(ctx, fl + strlen(name) + 1); if (!r) { js_free(ctx, f); return 0; }
    memcpy(r, f, fl); strcpy(r + fl, name); js_free(ctx, f);
    char* wr = r; const char* rd = r; const char* start = strstr(r, "://"); start = start ? strchr(start + 3, '/') : r; if (!start) start = r;
    while (*rd) {
        if (rd >= start && rd[0] == '.' && rd[1] == '/' && rd[-1] == '/') { rd += 2; continue; }
        if (rd >= start && rd[0] == '.' && rd[1] == '.' && rd[2] == '/' && rd[-1] == '/') {
            char* b = wr; if (b > start + 1) b--; while (b > start + 1 && b[-1] != '/') b--;
            wr = b; rd += 3; continue;
        }
        *wr++ = *rd++;
    }
    *wr = 0; return r;
}
static JSModuleDef* w_modul_lader(JSContext* ctx, const char* name, void* o) {
    struct worker* w = (struct worker*)o; const char* q = 0;
    for (int i = 0; i < w->nimp; i++) if (!strcmp(w->imp[i].url, name)) { q = w->imp[i].src; break; }
    if (!q) { JS_ThrowReferenceError(ctx, "Modul nicht geladen: %s (nur Module, die beim Start vorab gefunden wurden: Adressen in Anfuehrungszeichen)", name); return 0; }
    JSValue v = JS_Eval(ctx, q, strlen(q), name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    if (JS_IsException(v)) return 0;
    JSModuleDef* m = (JSModuleDef*)JS_VALUE_GET_PTR(v); JS_FreeValue(ctx, v);
    JSValue meta = JS_GetImportMeta(ctx, m); if (!JS_IsException(meta)) { JS_SetPropertyStr(ctx, meta, "url", JS_NewString(ctx, name)); } JS_FreeValue(ctx, meta);
    return m;
}

static void w_pump(struct worker* w) {
    for (int i = 0; i < 100000; i++) {
        JSContext* c2 = 0; int r = JS_ExecutePendingJob(w->rt, &c2);
        if (r == 0) break;
        if (r < 0) { w_ausnahme(w); if (w->tot) break; }
    }
}
static void w_start_fn(void* p) {
    struct worker* w = (struct worker*)p;
    w->rt = JS_NewRuntime(); if (!w->rt) { w_fehler_melden(w, "Laufzeit nicht erzeugt"); w->tot = 1; return; }
    JS_SetMemoryLimit(w->rt, W_SPEICHER); JS_SetMaxStackSize(w->rt, qg_stack_groesse() - 96 * 1024);
    JS_SetInterruptHandler(w->rt, w_unterbrechen, w);
    JS_SetModuleLoaderFunc(w->rt, w_normalisieren, w_modul_lader, w);
    w->ctx = JS_NewContext(w->rt); if (!w->ctx) { w_fehler_melden(w, "Kontext nicht erzeugt"); w->tot = 1; return; }
    JSContext* ctx = w->ctx; JS_SetContextOpaque(ctx, w);
    w->f_nachricht = w->f_tick = w->f_fehler = JS_UNDEFINED;
    w->deadline = dn_ms() + W_FRIST_MS; w->unterbrochen = 0;
    JSValue d = JS_NewObject(ctx);
    for (int i = 0; i < WO_ANZ; i++) JS_SetPropertyStr(ctx, d, WON[i].name, JS_NewCFunctionMagic(ctx, w_d_op, WON[i].name, WON[i].argc, JS_CFUNC_generic_magic, i));
    JSValue g = JS_GetGlobalObject(ctx);
    JSValue fn = JS_Eval(ctx, qjs_worker_prelude_start, (size_t)(qjs_worker_prelude_ende - qjs_worker_prelude_start), "WorkerVorspann", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(fn)) { w_ausnahme(w); JS_FreeValue(ctx, d); JS_FreeValue(ctx, g); w->tot = 1; return; }
    JSValue args[2] = { d, g };
    JSValue r = JS_Call(ctx, fn, JS_UNDEFINED, 2, args);
    JS_FreeValue(ctx, fn); JS_FreeValue(ctx, d);
    if (JS_IsException(r)) { w_ausnahme(w); JS_FreeValue(ctx, g); w->tot = 1; return; }
    JS_FreeValue(ctx, r);
    w->f_nachricht = JS_GetPropertyStr(ctx, g, "__nachricht"); w->f_tick = JS_GetPropertyStr(ctx, g, "__tick"); w->f_fehler = JS_GetPropertyStr(ctx, g, "__fehler");
    JS_FreeValue(ctx, g);
    /* Benutzercode */
    const char* name = w->url && w->url[0] ? w->url : "worker.js";
    JSValue v;
    if (w->modul) {
        v = JS_Eval(ctx, w->code, strlen(w->code), name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        if (!JS_IsException(v)) {
            JSModuleDef* m = (JSModuleDef*)JS_VALUE_GET_PTR(v);
            JSValue meta = JS_GetImportMeta(ctx, m); if (!JS_IsException(meta)) JS_SetPropertyStr(ctx, meta, "url", JS_NewString(ctx, name)); JS_FreeValue(ctx, meta);
            v = JS_EvalFunction(ctx, v);
        }
    } else v = JS_Eval(ctx, w->code, strlen(w->code), name, JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) w_ausnahme(w);
    JS_FreeValue(ctx, v);
    w_pump(w);
}
static void w_lauf_fn(void* p) {
    struct worker* w = (struct worker*)p; JSContext* ctx = w->ctx;
    w->deadline = dn_ms() + W_FRIST_MS; w->unterbrochen = 0;
    int n = 0;
    while (w->ein_k && n++ < 64 && !w->tot) {
        struct wnach* m = w->ein_k; w->ein_k = m->next; if (!w->ein_k) w->ein_e = 0;
        JSValue v = JS_ReadObject(ctx, m->d, m->len, JS_READ_OBJ_REFERENCE);
        free(m->d); free(m);
        if (JS_IsException(v)) { w_ausnahme(w); continue; }
        JSValue r = JS_Call(ctx, w->f_nachricht, JS_UNDEFINED, 1, &v);
        if (JS_IsException(r)) w_ausnahme(w);
        JS_FreeValue(ctx, r); JS_FreeValue(ctx, v);
        w_pump(w);
    }
    if (!w->tot && w->next_due >= 0 && (long long)dn_ms() >= w->next_due && !JS_IsUndefined(w->f_tick)) {
        JSValue a = JS_NewFloat64(ctx, (double)dn_ms());
        JSValue r = JS_Call(ctx, w->f_tick, JS_UNDEFINED, 1, &a);
        if (JS_IsException(r)) w_ausnahme(w);
        JS_FreeValue(ctx, r); JS_FreeValue(ctx, a);
    }
    if (!w->tot) w_pump(w);
}
static void w_ende_fn(void* p) {
    struct worker* w = (struct worker*)p;
    if (w->ctx) {
        JS_FreeValue(w->ctx, w->f_nachricht); JS_FreeValue(w->ctx, w->f_tick); JS_FreeValue(w->ctx, w->f_fehler);
        w->deadline = dn_ms() + 5000; qjs_wasm_ctx_frei(w->ctx); JS_FreeContext(w->ctx); w->ctx = 0;
    }
    if (w->rt) { JS_FreeRuntime(w->rt); w->rt = 0; }
}
static void w_freigeben(struct worker* w) {
    if (w->rt) qg_aufruf(w_ende_fn, w);
    w_liste_frei(&w->ein_k, &w->ein_e); w_liste_frei(&w->aus_k, &w->aus_e);
    for (int i = 0; i < w->nimp; i++) { free(w->imp[i].url); free(w->imp[i].src); }
    free(w->imp); free(w->code); free(w->name); free(w->url);
    memset(w, 0, sizeof *w);
}
static char* w_str(JSContext* ctx, JSValueConst v) { const char* s = JS_ToCString(ctx, v); if (!s) return 0; char* r = (char*)malloc(strlen(s) + 1); if (r) strcpy(r, s); JS_FreeCString(ctx, s); return r; }
static int w_starten(JSContext* ctx, JSValueConst* argv, int argc) {
    if (argc < 7) return 0;
    struct worker* w = 0; for (int i = 0; i < W_MAX; i++) if (!W[i].belegt) { w = &W[i]; break; }
    if (!w) return 0;
    memset(w, 0, sizeof *w); w->belegt = 1; w->env = g_env; w->id = g_wid++; w->next_due = -1;
    w->code = w_str(ctx, argv[2]); w->name = w_str(ctx, argv[3]); w->url = w_str(ctx, argv[4]);
    int mod = 0; JS_ToInt32(ctx, &mod, argv[6]); w->modul = mod;
    JSValue lg = JS_GetPropertyStr(ctx, argv[5], "length"); int n = 0; JS_ToInt32(ctx, &n, lg); JS_FreeValue(ctx, lg);
    if (n > 64) n = 64;
    if (n > 0) w->imp = (struct wimp*)calloc((size_t)n, sizeof(struct wimp));
    for (int i = 0; w->imp && i < n; i++) {
        JSValue e = JS_GetPropertyUint32(ctx, argv[5], (uint32_t)i);
        JSValue a = JS_GetPropertyUint32(ctx, e, 0), b = JS_GetPropertyUint32(ctx, e, 1);
        w->imp[i].url = w_str(ctx, a); w->imp[i].src = w_str(ctx, b); if (w->imp[i].url && w->imp[i].src) w->nimp = i + 1;
        JS_FreeValue(ctx, a); JS_FreeValue(ctx, b); JS_FreeValue(ctx, e);
    }
    if (!w->code) { int id = w->id; w_freigeben(w); (void)id; return 0; }
    return w->id;
}
static JSValue w_senden(JSContext* ctx, int id, JSValueConst v) {
    struct worker* w = w_von_id(id); if (!w || w->tot || w->schliessen) return JS_FALSE;
    size_t len = 0; uint8_t* b = w_serialisieren(ctx, v, &len); if (!b) return JS_EXCEPTION;
    w_nach_anhaengen(&w->ein_k, &w->ein_e, 0, b, len); return JS_TRUE;
}
static void w_env_frei(int env) { for (int i = 0; i < W_MAX; i++) if (W[i].belegt && W[i].env == env) w_freigeben(&W[i]); }
static void w_beenden(int id) { struct worker* w = w_von_id(id); if (w) { w->tot = 1; w->schliessen = 1; w->geschlossen_gemeldet = 1; w_freigeben(w); } }
static JSValue w_holen(JSContext* ctx, int id) {
    struct worker* w = w_von_id(id); if (!w) return JS_NULL;
    struct wnach* m = w->aus_k;
    if (!m) { if ((w->tot || w->schliessen) && !w->geschlossen_gemeldet) { w->geschlossen_gemeldet = 1; JSValue a = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, 2)); JS_SetPropertyUint32(ctx, a, 1, JS_NULL); return a; } return JS_NULL; }
    w->aus_k = m->next; if (!w->aus_k) w->aus_e = 0;
    JSValue a = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, m->art));
    if (m->art == 0) { JSValue v = JS_ReadObject(ctx, m->d, m->len, JS_READ_OBJ_REFERENCE); if (JS_IsException(v)) { JS_FreeValue(ctx, JS_GetException(ctx)); v = JS_UNDEFINED; } JS_SetPropertyUint32(ctx, a, 1, v); }
    else JS_SetPropertyUint32(ctx, a, 1, JS_NewString(ctx, (const char*)m->d));
    free(m->d); free(m); return a;
}
static JSValue g_worker_cb = JS_UNDEFINED;
static void worker_melden_fn(void* p) {
    int id = (int)(intptr_t)p; JSValue gl = JS_GetGlobalObject(S.ctx); JSValue f = JS_GetPropertyStr(S.ctx, gl, "__worker"); JS_FreeValue(S.ctx, gl);
    if (JS_IsFunction(S.ctx, f)) { JSValue a = JS_NewInt32(S.ctx, id); JSValue r = JS_Call(S.ctx, f, JS_UNDEFINED, 1, &a); if (JS_IsException(r)) melde_ausnahme(); JS_FreeValue(S.ctx, r); pump(); }
    JS_FreeValue(S.ctx, f);
}
/* Hauptschleife des Browsers: Worker bedienen, Nachrichten an die Seite melden */
void jsd_worker_tick(void) {
    unsigned long long jetzt = dn_ms();
    for (int i = 0; i < W_MAX; i++) {
        struct worker* w = &W[i]; if (!w->belegt) continue;
        if (!w->tot) {
            if (!w->gestartet) { w->gestartet = 1; qg_aufruf(w_start_fn, w); }
            else if (w->ein_k || (w->next_due >= 0 && (long long)jetzt >= w->next_due) || (w->rt && JS_IsJobPending(w->rt))) qg_aufruf(w_lauf_fn, w);
            if (w->schliessen && !w->ein_k) w->tot = 1;
        }
        if (w->tot && w->rt) { w_liste_frei(&w->ein_k, &w->ein_e); qg_aufruf(w_ende_fn, w); }
        if ((w->aus_k || (w->tot && !w->geschlossen_gemeldet)) && (w->env ? fe_lebt(w->env) : (S.aktiv && !S.tot))) { int id = w->id; env_ausfuehren(w->env, worker_melden_fn, (void*)(intptr_t)id, EREIGNIS_FRIST_MS); }
    }
}
int jsd_worker_aktiv(void) { for (int i = 0; i < W_MAX; i++) if (W[i].belegt && !(W[i].tot && W[i].geschlossen_gemeldet)) return 1; return 0; }
static void worker_alle_frei(void) { for (int i = 0; i < W_MAX; i++) if (W[i].belegt) w_freigeben(&W[i]); }
#include "qjs_sw.inc"
