/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* ───────── Service Worker ─────────
 * (wird von qjs_dom.c eingebunden; benutzt dessen Worker-Hilfen)
 *
 * Registrierungen und Versionen liegen im Kernel-Heap und ueberdauern Seitenwechsel (bis zum Abschalten). Jede Version laeuft in einer eigenen
 * QuickJS-Laufzeit mit eigener Speicher-Arena (qjs_glue.c: Arena 1..8), die den Seitenwechsel ueberlebt; nach SW_LEERLAUF_MS ohne Ereignis wird die
 * Laufzeit beendet und bei Bedarf neu gestartet (globale Variablen gehen dabei verloren, wie in Browsern). Alle Aufrufe in eine SW-Laufzeit gehen ueber
 * qg_aufruf_arena. Anfragen an den Service Worker laufen ueber "Tickets": Anfrage (aus der Seite oder vom Lader) -> FetchEvent -> Antwort (oder
 * "nicht behandelt": dann geht die Anfrage normal ins Netz).
 * Grenzen: nur ein Fenster (die Seite ist der einzige Client), keine Ports/Transfer in Nachrichten, kein Push/Sync/Navigation Preload, nur klassische
 * Skripte (kein type: module), kein Neustart-fester Speicher. */
extern const char qjs_sw_prelude_start[], qjs_sw_prelude_ende[];
#define SWV_MAX 8
#define SWR_MAX 6
#define SWT_MAX 24
#define SW_SPEICHER (48u << 20)
#define SW_FRIST_MS 6000
#define SW_LEERLAUF_MS 120000
#define SW_TICKET_MS 30000
enum { SWS_PARSED, SWS_INSTALLING, SWS_INSTALLED, SWS_ACTIVATING, SWS_ACTIVATED, SWS_REDUNDANT };
static const char* const SWS_NAME[] = { "parsed", "installing", "installed", "activating", "activated", "redundant" };
struct swmsg { struct swmsg* next; uint8_t* d; size_t len; char client_url[300]; };
struct swver {
    int belegt, id, reg, state;
    char* code; struct wimp* imp; int nimp;                 /* Kernel-Heap */
    struct worker w;                                         /* Laufzeit (eigene Arena) */
    JSValue f_ereignis, f_netres;
    int laeuft, tot, install_gesendet, aktivieren_gesendet, aktivieren_fertig, install_fertig, install_ok, skip;
    unsigned long long aktiv_zeit;
    struct swmsg *msg_k, *msg_e;
};
static struct swver SWV[SWV_MAX]; static int g_swvid = 1000;
#define SWA(v) (1 + (int)((v) - SWV))
struct swreg { int belegt, id, loeschen; char scope[512], script[512]; int aktiv, warten; };   /* aktiv/warten: Index in SWV oder -1 */
static struct swreg SWR[SWR_MAX]; static int g_swrid = 1;
struct swticket {
    int belegt, id, reg, quelle, zustand, ergebnis, js_id;       /* quelle 0 = Lader (C), 1 = Seiten-JS; zustand 0 neu, 1 gesendet, 2 fertig; ergebnis 0 nicht behandelt, 1 Antwort, 2 Fehler */
    unsigned long long start;
    char* url; char methode[12]; char* kopf; uint8_t* body; uint32_t body_len; char mode[16], dest[24], cred[16], cache[16], redirect[16], referrer[300];
    int status; char* status_text; char* res_kopf; uint8_t* res_body; uint32_t res_len; char* res_url; char res_typ[16]; int redirected;
};
static struct swticket SWT[SWT_MAX]; static int g_swtid = 1;
struct swlog { struct swlog* next; int art, a, b; uint8_t* d; size_t len; };   /* 1 Zustand (a = Version, b = Zustand), 2 Nachricht, 3 Controller gewechselt, 4 updatefound (a = Reg, b = Version), 5 Ticket fertig (a) */
static struct swlog *g_swlog_k, *g_swlog_e;
static int g_sw_seite_reg = 0, g_sw_seite_ver = 0;           /* steuert die aktuelle Seite (0 = keiner) */
static char g_sw_seite_url[600];

static char* sw_dup(const char* s) { if (!s) s = ""; size_t n = strlen(s); char* d = (char*)kmalloc(n + 1); if (d) memcpy(d, s, n + 1); return d; }
static uint8_t* sw_dupb(const void* b, size_t n) { uint8_t* d = (uint8_t*)kmalloc(n ? n : 1); if (d && n) memcpy(d, b, n); return d; }
static struct swver* sw_ver_von_id(int id) { for (int i = 0; i < SWV_MAX; i++) if (SWV[i].belegt && SWV[i].id == id) return &SWV[i]; return 0; }
static struct swreg* sw_reg_von_id(int id) { for (int i = 0; i < SWR_MAX; i++) if (SWR[i].belegt && SWR[i].id == id) return &SWR[i]; return 0; }
static struct swver* sw_ver_von_worker(struct worker* w) { return (struct swver*)((char*)w - offsetof(struct swver, w)); }
static void sw_log(int art, int a, int b, uint8_t* d, size_t len) {
    struct swlog* l = (struct swlog*)kmalloc(sizeof *l); if (!l) { if (d) kfree(d); return; }
    l->next = 0; l->art = art; l->a = a; l->b = b; l->d = d; l->len = len;
    if (g_swlog_e) g_swlog_e->next = l; else g_swlog_k = l; g_swlog_e = l;
}
static void sw_zustand(struct swver* v, int st) { v->state = st; sw_log(1, v->id, st, 0, 0); }

/* ── Laufzeit ── */
static void sw_ausnahme(struct swver* v) {
    JSContext* ctx = v->w.ctx; JSValue e = JS_GetException(ctx); char t[600], z[640];
    if (v->w.unterbrochen) { dn_msg("ServiceWorker: Zeitgrenze ueberschritten - Laufzeit wird beendet"); v->tot = 1; JS_FreeValue(ctx, e); return; }
    text_ausnahme(ctx, e, t, sizeof t); size_t n = 0; const char* p = "ServiceWorker: "; while (*p) z[n++] = *p++; for (size_t i = 0; t[i] && n < sizeof z - 1; i++) z[n++] = t[i]; z[n] = 0; dn_msg(z);
    JS_FreeValue(ctx, e);
}
static JSValue sw_d_op(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic);
enum { SO_swinfo, SO_net, SO_swausl, SO_ANZ };
static void sw_w_pump(struct swver* v) {
    for (int i = 0; i < 100000; i++) {
        JSContext* c2 = 0; int r = JS_ExecutePendingJob(v->w.rt, &c2);
        if (r == 0) break;
        if (r < 0) { sw_ausnahme(v); if (v->tot) break; }
    }
}
static void sw_start_fn(void* p) {
    struct swver* v = (struct swver*)p; struct worker* w = &v->w;
    w->rt = JS_NewRuntime(); if (!w->rt) { v->tot = 1; return; }
    JS_SetMemoryLimit(w->rt, SW_SPEICHER); JS_SetMaxStackSize(w->rt, qg_stack_groesse() - 96 * 1024);
    JS_SetInterruptHandler(w->rt, w_unterbrechen, w);
    JS_SetModuleLoaderFunc(w->rt, w_normalisieren, w_modul_lader, w);
    w->ctx = JS_NewContext(w->rt); if (!w->ctx) { v->tot = 1; return; }
    JSContext* ctx = w->ctx; JS_SetContextOpaque(ctx, w);
    w->f_nachricht = w->f_tick = w->f_fehler = JS_UNDEFINED; v->f_ereignis = v->f_netres = JS_UNDEFINED;
    w->deadline = dn_ms() + SW_FRIST_MS; w->unterbrochen = 0;
    JSValue d = JS_NewObject(ctx);
    for (int i = 0; i < WO_ANZ; i++) {
        if (i == WO_post || i == WO_close || i == WO_wasm) continue;
        JS_SetPropertyStr(ctx, d, WON[i].name, JS_NewCFunctionMagic(ctx, w_d_op, WON[i].name, WON[i].argc, JS_CFUNC_generic_magic, i));
    }
    static const char* const SON[SO_ANZ] = { "swinfo", "net", "swausl" }; static const int SOA[SO_ANZ] = { 0, 6, 3 };
    for (int i = 0; i < SO_ANZ; i++) JS_SetPropertyStr(ctx, d, SON[i], JS_NewCFunctionMagic(ctx, sw_d_op, SON[i], SOA[i], JS_CFUNC_generic_magic, i));
    JSValue g = JS_GetGlobalObject(ctx);
    JSValue fn = JS_Eval(ctx, qjs_sw_prelude_start, (size_t)(qjs_sw_prelude_ende - qjs_sw_prelude_start), "SWVorspann", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(fn)) { sw_ausnahme(v); JS_FreeValue(ctx, d); JS_FreeValue(ctx, g); v->tot = 1; return; }
    JSValue args[2] = { d, g };
    JSValue r = JS_Call(ctx, fn, JS_UNDEFINED, 2, args);
    JS_FreeValue(ctx, fn); JS_FreeValue(ctx, d);
    if (JS_IsException(r)) { sw_ausnahme(v); JS_FreeValue(ctx, g); v->tot = 1; return; }
    JS_FreeValue(ctx, r);
    v->f_ereignis = JS_GetPropertyStr(ctx, g, "__sw"); v->f_netres = JS_GetPropertyStr(ctx, g, "__netres");
    w->f_tick = JS_GetPropertyStr(ctx, g, "__tick"); w->f_fehler = JS_GetPropertyStr(ctx, g, "__fehler");
    JS_FreeValue(ctx, g);
    JSValue e = JS_Eval(ctx, v->code, strlen(v->code), w->url, JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(e)) sw_ausnahme(v);
    JS_FreeValue(ctx, e);
    sw_w_pump(v);
    v->laeuft = 1;
}
static void sw_ende_fn(void* p) {
    struct swver* v = (struct swver*)p; struct worker* w = &v->w;
    if (w->ctx) {
        JS_FreeValue(w->ctx, v->f_ereignis); JS_FreeValue(w->ctx, v->f_netres); JS_FreeValue(w->ctx, w->f_tick); JS_FreeValue(w->ctx, w->f_fehler);
        w->deadline = dn_ms() + 5000; JS_FreeContext(w->ctx); w->ctx = 0;
    }
    if (w->rt) { JS_FreeRuntime(w->rt); w->rt = 0; }
}
static void sw_laufzeit_beenden(struct swver* v) {
    if (v->w.rt || v->w.ctx) qg_aufruf_arena(SWA(v), sw_ende_fn, v);
    qg_arena_freigeben(SWA(v));                         /* Reste (und nach abort() alles) zurueckgeben */
    v->w.rt = 0; v->w.ctx = 0; v->w.next_due = -1; v->w.unterbrochen = 0; v->laeuft = 0; v->tot = 0;
    /* Ereignisse, die nur die laufende Instanz kennt, muessen nach einem Neustart neu gesendet werden */
    if (v->state == SWS_INSTALLING && !v->install_fertig) v->install_gesendet = 0;
    if (v->state == SWS_ACTIVATING && !v->aktivieren_fertig) v->aktivieren_gesendet = 0;
}
static void sw_laufzeit_starten(struct swver* v) {
    v->w.next_due = -1; v->w.tot = 0; v->w.unterbrochen = 0; v->aktiv_zeit = dn_ms();
    if (!qg_aufruf_arena(SWA(v), sw_start_fn, v)) { v->tot = 1; }
}
static void sw_ver_frei(struct swver* v) {
    sw_laufzeit_beenden(v);
    for (struct swmsg* m = v->msg_k; m; ) { struct swmsg* n = m->next; kfree(m->d); kfree(m); m = n; }
    for (int i = 0; i < v->nimp; i++) { kfree(v->imp[i].url); kfree(v->imp[i].src); }
    kfree(v->imp); kfree(v->code); kfree(v->w.url); kfree(v->w.name);
    memset(v, 0, sizeof *v);
}
static int sw_ver_neu(struct swreg* r, const char* code, JSContext* ctx, JSValueConst imports) {
    int idx = -1; for (int i = 0; i < SWV_MAX; i++) if (!SWV[i].belegt) { idx = i; break; }
    if (idx < 0) return -1;
    struct swver* v = &SWV[idx]; memset(v, 0, sizeof *v);
    v->belegt = 1; v->id = g_swvid++; v->reg = r->id; v->state = SWS_INSTALLING; v->w.next_due = -1;
    v->code = sw_dup(code); v->w.url = sw_dup(r->script); v->w.name = sw_dup("");
    if (!v->code || !v->w.url || !v->w.name) { sw_ver_frei(v); return -1; }
    if (!JS_IsUndefined(imports) && !JS_IsNull(imports)) {
        JSValue lg = JS_GetPropertyStr(ctx, imports, "length"); int n = 0; JS_ToInt32(ctx, &n, lg); JS_FreeValue(ctx, lg);
        if (n > 32) n = 32;
        if (n > 0) v->imp = (struct wimp*)kmalloc((size_t)n * sizeof(struct wimp));
        if (v->imp) memset(v->imp, 0, (size_t)n * sizeof(struct wimp));
        for (int i = 0; v->imp && i < n; i++) {
            JSValue e = JS_GetPropertyUint32(ctx, imports, (uint32_t)i); JSValue a = JS_GetPropertyUint32(ctx, e, 0), b = JS_GetPropertyUint32(ctx, e, 1);
            const char* us = JS_ToCString(ctx, a); const char* ss = JS_ToCString(ctx, b);
            if (us && ss) { v->imp[i].url = sw_dup(us); v->imp[i].src = sw_dup(ss); if (v->imp[i].url && v->imp[i].src) v->nimp = i + 1; }
            if (us) JS_FreeCString(ctx, us); if (ss) JS_FreeCString(ctx, ss);
            JS_FreeValue(ctx, a); JS_FreeValue(ctx, b); JS_FreeValue(ctx, e);
        }
    }
    v->w.imp = v->imp; v->w.nimp = v->nimp;
    return idx;
}

/* ── Anfrage-Tickets ── */
static void sw_ticket_frei(struct swticket* t) {
    kfree(t->url); kfree(t->kopf); kfree(t->body); kfree(t->status_text); kfree(t->res_kopf); kfree(t->res_body); kfree(t->res_url);
    memset(t, 0, sizeof *t);
}
static struct swticket* sw_ticket_von_id(int id) { for (int i = 0; i < SWT_MAX; i++) if (SWT[i].belegt && SWT[i].id == id) return &SWT[i]; return 0; }

/* ── Seite und Gueltigkeitsbereich ── */
static int sw_url_in_scope(const char* url, const char* scope) {
    size_t n = strlen(scope); if (strncmp(url, scope, n)) return 0;
    return 1;
}
/* Registrierung mit aktiver (aktivierter) Version, deren Scope die Adresse am laengsten umfasst; 0 = keine */
static struct swreg* sw_reg_fuer_url(const char* url) {
    struct swreg* best = 0; size_t bl = 0;
    for (int i = 0; i < SWR_MAX; i++) {
        struct swreg* r = &SWR[i]; if (!r->belegt || r->aktiv < 0) continue;
        if (SWV[r->aktiv].state != SWS_ACTIVATED) continue;
        if (!sw_url_in_scope(url, r->scope)) continue;
        size_t l = strlen(r->scope); if (l > bl) { bl = l; best = r; }
    }
    return best;
}
void jsd_sw_seite_setzen(const char* url) {
    g_sw_seite_reg = g_sw_seite_ver = 0; g_sw_seite_url[0] = 0;
    if (!url) return;
    size_t l = strlen(url); if (l > sizeof g_sw_seite_url - 1) l = sizeof g_sw_seite_url - 1; memcpy(g_sw_seite_url, url, l); g_sw_seite_url[l] = 0;
    struct swreg* r = sw_reg_fuer_url(url);
    if (r) { g_sw_seite_reg = r->id; g_sw_seite_ver = SWV[r->aktiv].id; }
}
static void sw_seite_steuern(struct swreg* r, struct swver* v) {
    if (g_sw_seite_reg == r->id && g_sw_seite_ver == v->id) return;
    g_sw_seite_reg = r->id; g_sw_seite_ver = v->id; sw_log(3, r->id, v->id, 0, 0);
}
void jsd_sw_seite_ende(void) {
    g_sw_seite_reg = g_sw_seite_ver = 0; g_sw_seite_url[0] = 0;
    for (int i = 0; i < SWT_MAX; i++) if (SWT[i].belegt && SWT[i].quelle == 1) sw_ticket_frei(&SWT[i]);
    for (struct swlog* l = g_swlog_k; l; ) { struct swlog* n = l->next; kfree(l->d); kfree(l); l = n; }
    g_swlog_k = g_swlog_e = 0;
}

/* ── SW-Operationen (Objekt D im Service Worker) ── */
extern int (*jsd_sw_netz_start)(int id, const char* origin, const char* methode, const char* url, const char* kopf, const void* body, int body_len, int flags);
int (*jsd_sw_netz_start)(int id, const char* origin, const char* methode, const char* url, const char* kopf, const void* body, int body_len, int flags) = 0;
static JSValue sw_d_op(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic) {
    struct swver* v = sw_ver_von_worker((struct worker*)JS_GetContextOpaque(ctx));
    struct swreg* r = sw_reg_von_id(v->reg);
#define SARG(i) ((i) < argc ? argv[i] : JS_UNDEFINED)
    switch (magic) {
    case SO_swinfo: {
        JSValue o = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, o, "regId", JS_NewInt32(ctx, v->reg)); JS_SetPropertyStr(ctx, o, "verId", JS_NewInt32(ctx, v->id));
        JS_SetPropertyStr(ctx, o, "scope", JS_NewString(ctx, r ? r->scope : "")); JS_SetPropertyStr(ctx, o, "scriptURL", JS_NewString(ctx, r ? r->script : ""));
        JS_SetPropertyStr(ctx, o, "state", JS_NewString(ctx, SWS_NAME[v->state])); return o; }
    case SO_net: {   /* (id, methode, url, kopf, body, flags) -> 1 = angenommen */
        int id = 0, fl = 0; JS_ToInt32(ctx, &id, SARG(0)); JS_ToInt32(ctx, &fl, SARG(5));
        const char* m = JS_ToCString(ctx, SARG(1)); const char* u = JS_ToCString(ctx, SARG(2)); const char* k = JS_ToCString(ctx, SARG(3));
        size_t bl = 0; uint8_t* bp = JS_IsObject(SARG(4)) ? JS_GetArrayBuffer(ctx, &bl, SARG(4)) : 0; if (!bp) JS_FreeValue(ctx, JS_GetException(ctx));
        char org[300]; { const char* sc = r ? r->script : ""; const char* p = strstr(sc, "://"); size_t n = 0; if (p) { const char* q = strchr(p + 3, '/'); n = q ? (size_t)(q - sc) : strlen(sc); } if (n > sizeof org - 1) n = sizeof org - 1; memcpy(org, sc, n); org[n] = 0; }
        int ok = (m && u && k && jsd_sw_netz_start) ? jsd_sw_netz_start(((int)(v - SWV) + 1) * 0x100000 + (id & 0xFFFFF), org, m, u, k, bp, (int)bl, fl) : 0;
        if (m) JS_FreeCString(ctx, m); if (u) JS_FreeCString(ctx, u); if (k) JS_FreeCString(ctx, k);
        return JS_NewInt32(ctx, ok); }
    case SO_swausl: {
        int sub = 0; JS_ToInt32(ctx, &sub, SARG(0));
        switch (sub) {
        case 0: if (r) r->loeschen = 1; return JS_TRUE;
        case 1: {   /* Nachricht an die Seite */
            size_t len = 0; uint8_t* b = JS_WriteObject(ctx, &len, SARG(1), JS_WRITE_OBJ_REFERENCE); if (!b) return JS_EXCEPTION;
            uint8_t* c = sw_dupb(b, len); js_free(ctx, b);
            if (g_sw_seite_reg == v->reg) sw_log(2, v->id, 0, c, len); else if (c) kfree(c);
            return JS_UNDEFINED; }
        case 2: {   /* Clients */
            JSValue a = JS_NewArray(ctx);
            if (g_sw_seite_url[0] && r && sw_url_in_scope(g_sw_seite_url, r->scope)) {
                JSValue o = JS_NewObject(ctx);
                JS_SetPropertyStr(ctx, o, "id", JS_NewString(ctx, "client-1")); JS_SetPropertyStr(ctx, o, "url", JS_NewString(ctx, g_sw_seite_url));
                JS_SetPropertyStr(ctx, o, "controlled", JS_NewBool(ctx, g_sw_seite_reg == v->reg && g_sw_seite_ver == v->id));
                JS_SetPropertyUint32(ctx, a, 0, o);
            }
            return a; }
        case 3: if (r && v->state >= SWS_ACTIVATING && v->state <= SWS_ACTIVATED && g_sw_seite_url[0] && sw_url_in_scope(g_sw_seite_url, r->scope)) sw_seite_steuern(r, v); return JS_UNDEFINED;
        case 4: v->skip = 1; return JS_UNDEFINED;
        case 5: {   /* Lebenszyklus-Ereignis erledigt */
            const char* art = JS_ToCString(ctx, SARG(1)); int ok = JS_ToBool(ctx, SARG(2));
            if (art) { if (!strcmp(art, "install")) { v->install_fertig = 1; v->install_ok = ok; } else if (!strcmp(art, "activate")) { v->aktivieren_fertig = 1; } JS_FreeCString(ctx, art); }
            return JS_UNDEFINED; }
        case 6: {   /* Ergebnis einer Anfrage: (6, ticket, art, status, text, kopf, body, url, typ, redirected) */
            int tid = 0, art = 0, st = 0; JS_ToInt32(ctx, &tid, SARG(1)); JS_ToInt32(ctx, &art, SARG(2));
            struct swticket* t = sw_ticket_von_id(tid); if (!t || t->zustand != 1) return JS_UNDEFINED;
            t->ergebnis = art;
            if (art == 1) {
                JS_ToInt32(ctx, &st, SARG(3)); t->status = st;
                const char* s1 = JS_ToCString(ctx, SARG(4)); const char* s2 = JS_ToCString(ctx, SARG(5)); const char* s3 = JS_ToCString(ctx, SARG(7)); const char* s4 = JS_ToCString(ctx, SARG(8));
                t->status_text = sw_dup(s1); t->res_kopf = sw_dup(s2); t->res_url = sw_dup(s3);
                if (s4) { size_t n = strlen(s4); if (n > sizeof t->res_typ - 1) n = sizeof t->res_typ - 1; memcpy(t->res_typ, s4, n); t->res_typ[n] = 0; }
                if (s1) JS_FreeCString(ctx, s1); if (s2) JS_FreeCString(ctx, s2); if (s3) JS_FreeCString(ctx, s3); if (s4) JS_FreeCString(ctx, s4);
                size_t bl = 0; uint8_t* bp = JS_IsObject(SARG(6)) ? JS_GetArrayBuffer(ctx, &bl, SARG(6)) : 0; if (!bp) JS_FreeValue(ctx, JS_GetException(ctx));
                if (bp && bl) { t->res_body = sw_dupb(bp, bl); t->res_len = t->res_body ? (uint32_t)bl : 0; }
                t->redirected = JS_ToBool(ctx, SARG(9));
            }
            t->zustand = 2; if (t->quelle == 1) sw_log(5, t->id, t->ergebnis, 0, 0);
            return JS_UNDEFINED; }
        }
        return JS_UNDEFINED; }
    }
    return JS_UNDEFINED;
}

/* ── Aufrufe in die Laufzeit ── */
struct swauf { struct swver* v; int art; struct swticket* t; struct swmsg* m; const char* s; int id; int status; const char* url; const char* kopf; const void* body; size_t body_len; const char* fehler; };
static void sw_auf_fn(void* p) {
    struct swauf* a = (struct swauf*)p; struct swver* v = a->v; JSContext* ctx = v->w.ctx; if (!ctx || v->tot) return;
    v->w.deadline = dn_ms() + SW_FRIST_MS; v->w.unterbrochen = 0; v->aktiv_zeit = dn_ms();
    JSValue r = JS_UNDEFINED;
    switch (a->art) {
    case 1: { JSValue args[1] = { JS_NewString(ctx, a->s) }; r = JS_Call(ctx, v->f_ereignis, JS_UNDEFINED, 1, args); JS_FreeValue(ctx, args[0]); break; }   /* install / activate / state */
    case 2: {   /* Zustand */
        JSValue args[2] = { JS_NewString(ctx, "state"), JS_NewString(ctx, a->s) }; r = JS_Call(ctx, v->f_ereignis, JS_UNDEFINED, 2, args); JS_FreeValue(ctx, args[0]); JS_FreeValue(ctx, args[1]); break; }
    case 3: {   /* Nachricht */
        JSValue data = JS_ReadObject(ctx, a->m->d, a->m->len, JS_READ_OBJ_REFERENCE); if (JS_IsException(data)) { sw_ausnahme(v); data = JS_UNDEFINED; }
        JSValue info = JS_NewObject(ctx); JS_SetPropertyStr(ctx, info, "id", JS_NewString(ctx, "client-1")); JS_SetPropertyStr(ctx, info, "url", JS_NewString(ctx, a->m->client_url));
        char org[300]; { const char* sc = a->m->client_url; const char* q = strstr(sc, "://"); size_t n = 0; if (q) { const char* e = strchr(q + 3, '/'); n = e ? (size_t)(e - sc) : strlen(sc); } if (n > sizeof org - 1) n = sizeof org - 1; memcpy(org, sc, n); org[n] = 0; }
        JS_SetPropertyStr(ctx, info, "origin", JS_NewString(ctx, org));
        JSValue args[3] = { JS_NewString(ctx, "message"), data, info }; r = JS_Call(ctx, v->f_ereignis, JS_UNDEFINED, 3, args);
        for (int i = 0; i < 3; i++) JS_FreeValue(ctx, args[i]); break; }
    case 4: {   /* FetchEvent */
        struct swticket* t = a->t; JSValue o = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, o, "url", JS_NewString(ctx, t->url)); JS_SetPropertyStr(ctx, o, "method", JS_NewString(ctx, t->methode)); JS_SetPropertyStr(ctx, o, "headers", JS_NewString(ctx, t->kopf ? t->kopf : ""));
        JS_SetPropertyStr(ctx, o, "body", t->body_len ? JS_NewArrayBufferCopy(ctx, t->body, t->body_len) : JS_NULL);
        JS_SetPropertyStr(ctx, o, "mode", JS_NewString(ctx, t->mode)); JS_SetPropertyStr(ctx, o, "destination", JS_NewString(ctx, t->dest)); JS_SetPropertyStr(ctx, o, "credentials", JS_NewString(ctx, t->cred));
        JS_SetPropertyStr(ctx, o, "cache", JS_NewString(ctx, t->cache)); JS_SetPropertyStr(ctx, o, "redirect", JS_NewString(ctx, t->redirect)); JS_SetPropertyStr(ctx, o, "referrer", JS_NewString(ctx, t->referrer));
        JS_SetPropertyStr(ctx, o, "clientId", JS_NewString(ctx, t->quelle == 1 ? "client-1" : "")); JS_SetPropertyStr(ctx, o, "resultingClientId", JS_NewString(ctx, t->quelle == 0 && !strcmp(t->mode, "navigate") ? "client-1" : ""));
        JSValue args[3] = { JS_NewString(ctx, "fetch"), JS_NewInt32(ctx, t->id), o }; r = JS_Call(ctx, v->f_ereignis, JS_UNDEFINED, 3, args);
        for (int i = 0; i < 3; i++) JS_FreeValue(ctx, args[i]); break; }
    case 5: {   /* Netz-Ergebnis */
        JSValue args[6] = { JS_NewInt32(ctx, a->id), JS_NewInt32(ctx, a->status), JS_NewString(ctx, a->url ? a->url : ""), JS_NewString(ctx, a->kopf ? a->kopf : ""),
                            JS_NewArrayBufferCopy(ctx, a->body ? (const uint8_t*)a->body : (const uint8_t*)"", a->body ? a->body_len : 0), JS_NewString(ctx, a->fehler ? a->fehler : "") };
        r = JS_Call(ctx, v->f_netres, JS_UNDEFINED, 6, args); for (int i = 0; i < 6; i++) JS_FreeValue(ctx, args[i]); break; }
    case 6: {   /* Zeitgeber */
        JSValue arg = JS_NewFloat64(ctx, (double)dn_ms()); r = JS_Call(ctx, v->w.f_tick, JS_UNDEFINED, 1, &arg); JS_FreeValue(ctx, arg); break; }
    case 7: break;   /* nur Mikroaufgaben abarbeiten */
    }
    if (JS_IsException(r)) sw_ausnahme(v);
    JS_FreeValue(ctx, r);
    sw_w_pump(v);
}
static void sw_auf(struct swver* v, struct swauf* a) { a->v = v; qg_aufruf_arena(SWA(v), sw_auf_fn, a); if (qg_war_abbruch()) { dn_msg("ServiceWorker: Laufzeit abgebrochen"); v->tot = 1; } }
static void sw_auf_str(struct swver* v, int art, const char* s) { struct swauf a; memset(&a, 0, sizeof a); a.art = art; a.s = s; sw_auf(v, &a); }

/* ── Registrierungen und Lebenszyklus ── */
static void sw_reg_entfernen(struct swreg* r) {
    for (int i = 0; i < SWT_MAX; i++) if (SWT[i].belegt && SWT[i].reg == r->id && SWT[i].zustand != 2) { SWT[i].ergebnis = 0; SWT[i].zustand = 2; if (SWT[i].quelle == 1) sw_log(5, SWT[i].id, 0, 0, 0); }
    if (r->aktiv >= 0) { sw_zustand(&SWV[r->aktiv], SWS_REDUNDANT); sw_ver_frei(&SWV[r->aktiv]); }
    if (r->warten >= 0) { sw_zustand(&SWV[r->warten], SWS_REDUNDANT); sw_ver_frei(&SWV[r->warten]); }
    if (g_sw_seite_reg == r->id) g_sw_seite_reg = g_sw_seite_ver = 0;
    memset(r, 0, sizeof *r);
}
static void sw_aktivieren(struct swreg* r, struct swver* v) {
    int alt = r->aktiv; r->aktiv = (int)(v - SWV); r->warten = -1;
    v->aktivieren_gesendet = 0; v->aktivieren_fertig = 0; sw_zustand(v, SWS_ACTIVATING);
    if (alt >= 0) { sw_zustand(&SWV[alt], SWS_REDUNDANT); sw_ver_frei(&SWV[alt]); }
}
static int sw_ver_pruefen_start(struct swver* v) {   /* Laufzeit sicherstellen; 1 = laeuft und ist bereit */
    if (v->tot) return 0;
    if (!v->w.rt) sw_laufzeit_starten(v);
    return v->laeuft && !v->tot;
}
static void sw_ticket_beantworten_nicht(struct swticket* t) { t->ergebnis = 0; t->zustand = 2; if (t->quelle == 1) sw_log(5, t->id, 0, 0, 0); }
static void sw_melden_fn(void* p) {
    (void)p; JSValue gl = JS_GetGlobalObject(S.ctx); JSValue f = JS_GetPropertyStr(S.ctx, gl, "__swpoll"); JS_FreeValue(S.ctx, gl);
    if (JS_IsFunction(S.ctx, f)) { JSValue r = JS_Call(S.ctx, f, JS_UNDEFINED, 0, 0); if (JS_IsException(r)) melde_ausnahme(); JS_FreeValue(S.ctx, r); pump(); }
    JS_FreeValue(S.ctx, f);
}
int jsd_sw_aktiv(void) { for (int i = 0; i < SWR_MAX; i++) if (SWR[i].belegt) return 1; return 0; }
void jsd_sw_tick(void) {
    unsigned long long jetzt = dn_ms();
    for (int ri = 0; ri < SWR_MAX; ri++) {
        struct swreg* r = &SWR[ri]; if (!r->belegt) continue;
        if (r->loeschen) { sw_reg_entfernen(r); continue; }
        if (r->warten >= 0) {
            struct swver* v = &SWV[r->warten];
            if (v->state == SWS_INSTALLING) {
                if (!sw_ver_pruefen_start(v)) { dn_msg("ServiceWorker: Installation fehlgeschlagen (Laufzeit nicht startbar)"); sw_zustand(v, SWS_REDUNDANT); sw_ver_frei(v); r->warten = -1; }
                else if (!v->install_gesendet) { v->install_gesendet = 1; sw_auf_str(v, 1, "install"); }
                if (r->warten >= 0 && v->install_fertig) {
                    if (v->install_ok) sw_zustand(v, SWS_INSTALLED);
                    else { dn_msg("ServiceWorker: Installation fehlgeschlagen (install-Ereignis abgelehnt)"); sw_zustand(v, SWS_REDUNDANT); sw_ver_frei(v); r->warten = -1; if (r->aktiv < 0) { r->loeschen = 1; } }
                }
            }
            if (r->warten >= 0 && v->state == SWS_INSTALLED) {
                int kontrolliert = r->aktiv >= 0 && g_sw_seite_reg == r->id;
                if (r->aktiv < 0 || v->skip || !kontrolliert) sw_aktivieren(r, v);
            }
        }
        if (r->aktiv >= 0) {
            struct swver* v = &SWV[r->aktiv];
            if (v->state == SWS_ACTIVATING) {
                if (!sw_ver_pruefen_start(v)) { sw_zustand(v, SWS_REDUNDANT); sw_ver_frei(v); r->aktiv = -1; continue; }
                if (!v->aktivieren_gesendet) { v->aktivieren_gesendet = 1; sw_auf_str(v, 1, "activate"); }
                if (v->aktivieren_fertig) {
                    sw_zustand(v, SWS_ACTIVATED);
                    if (g_sw_seite_reg == r->id && g_sw_seite_ver != v->id) sw_seite_steuern(r, v);   /* ersetzt den bisherigen Controller der Seite */
                }
            }
            if (v->state == SWS_ACTIVATED || v->state == SWS_ACTIVATING) {
                /* Anfragen und Nachrichten zustellen */
                for (int i = 0; i < SWT_MAX; i++) {
                    struct swticket* t = &SWT[i]; if (!t->belegt || t->reg != r->id) continue;
                    if (t->zustand == 0 && v->state == SWS_ACTIVATED) {
                        if (!sw_ver_pruefen_start(v)) { sw_ticket_beantworten_nicht(t); continue; }
                        t->zustand = 1; struct swauf a; memset(&a, 0, sizeof a); a.art = 4; a.t = t; sw_auf(v, &a);
                    }
                    if (t->zustand != 2 && jetzt - t->start > SW_TICKET_MS) { dn_msg("ServiceWorker: Zeitgrenze fuer eine Anfrage - sie geht normal ins Netz"); sw_ticket_beantworten_nicht(t); }
                }
                while (v->msg_k && v->state == SWS_ACTIVATED && sw_ver_pruefen_start(v)) {
                    struct swmsg* m = v->msg_k; v->msg_k = m->next; if (!v->msg_k) v->msg_e = 0;
                    struct swauf a; memset(&a, 0, sizeof a); a.art = 3; a.m = m; sw_auf(v, &a); kfree(m->d); kfree(m);
                }
            }
        }
        if (r->warten >= 0) {   /* auch wartende Versionen erhalten Nachrichten */
            struct swver* v = &SWV[r->warten];
            while (v->msg_k && v->state == SWS_INSTALLED && sw_ver_pruefen_start(v)) {
                struct swmsg* m = v->msg_k; v->msg_k = m->next; if (!v->msg_k) v->msg_e = 0;
                struct swauf a; memset(&a, 0, sizeof a); a.art = 3; a.m = m; sw_auf(v, &a); kfree(m->d); kfree(m);
            }
        }
        /* Laufzeiten der Versionen dieser Registrierung bedienen (Zeitgeber, Mikroaufgaben, Leerlauf) */
        for (int k = 0; k < 2; k++) {
            int vi = k ? r->warten : r->aktiv; if (vi < 0) continue; struct swver* v = &SWV[vi];
            if (!v->w.rt || v->tot) { if (v->tot && v->w.rt) sw_laufzeit_beenden(v); continue; }
            if (v->w.next_due >= 0 && (long long)jetzt >= v->w.next_due) { struct swauf a; memset(&a, 0, sizeof a); a.art = 6; sw_auf(v, &a); }
            else if (JS_IsJobPending(v->w.rt)) { struct swauf a; memset(&a, 0, sizeof a); a.art = 7; sw_auf(v, &a); }
            int offen = 0; for (int i = 0; i < SWT_MAX; i++) if (SWT[i].belegt && SWT[i].reg == r->id && SWT[i].zustand != 2) offen = 1;
            if (!offen && v->state != SWS_INSTALLING && v->state != SWS_ACTIVATING && jetzt - v->aktiv_zeit > SW_LEERLAUF_MS) sw_laufzeit_beenden(v);
        }
    }
    if (g_swlog_k && S.aktiv && !S.tot) ausfuehren(sw_melden_fn, 0, EREIGNIS_FRIST_MS);
}
/* Netzergebnis fuer eine SW-Laufzeit (aus dem Browser) */
void jsd_sw_netz_fertig(int gid, int status, const char* url, const char* kopf, const void* body, int len, const char* fehler) {
    int slot = (gid >> 20) - 1; int id = gid & 0xFFFFF;
    if (slot < 0 || slot >= SWV_MAX || !SWV[slot].belegt || !SWV[slot].w.rt || SWV[slot].tot) return;
    struct swauf a; memset(&a, 0, sizeof a); a.art = 5; a.id = id; a.status = status; a.url = url; a.kopf = kopf; a.body = body; a.body_len = (size_t)(len > 0 ? len : 0); a.fehler = fehler;
    sw_auf(&SWV[slot], &a);
}

/* ── Operationen der Seite (D.sw) ── */
static char* sw_cs(JSContext* ctx, JSValueConst v) { const char* s = JS_ToCString(ctx, v); if (!s) return 0; char* r = sw_dup(s); JS_FreeCString(ctx, s); return r; }
static char* sw_prop_cs(JSContext* ctx, JSValueConst o, const char* k) { JSValue v = JS_GetPropertyStr(ctx, o, k); char* r = JS_IsUndefined(v) || JS_IsNull(v) ? 0 : sw_cs(ctx, v); JS_FreeValue(ctx, v); return r; }
static void sw_set_text(char* d, size_t max, const char* s) { size_t n = s ? strlen(s) : 0; if (n > max - 1) n = max - 1; if (n) memcpy(d, s, n); d[n] = 0; }
static JSValue sw_arr2(JSContext* ctx, JSValue a, JSValue b) { JSValue r = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, r, 0, a); JS_SetPropertyUint32(ctx, r, 1, b); return r; }
static JSValue sw_registrieren(JSContext* ctx, JSValueConst scope_v, JSValueConst script_v, JSValueConst code_v, JSValueConst imports) {
    char* scope = sw_cs(ctx, scope_v); char* script = sw_cs(ctx, script_v); char* code = sw_cs(ctx, code_v);
    JSValue res = JS_UNDEFINED;
    if (!scope || !script || !code || strlen(scope) > 500 || strlen(script) > 500) { res = sw_arr2(ctx, JS_NewInt32(ctx, 0), JS_NewString(ctx, "Adresse zu lang")); goto ende; }
    struct swreg* r = 0;
    for (int i = 0; i < SWR_MAX; i++) if (SWR[i].belegt && !strcmp(SWR[i].scope, scope)) { r = &SWR[i]; break; }
    if (!r) {
        for (int i = 0; i < SWR_MAX; i++) if (!SWR[i].belegt) { r = &SWR[i]; break; }
        if (!r) { res = sw_arr2(ctx, JS_NewInt32(ctx, 0), JS_NewString(ctx, "Zu viele Registrierungen (hoechstens 6)")); goto ende; }
        memset(r, 0, sizeof *r); r->belegt = 1; r->id = g_swrid++; r->aktiv = r->warten = -1; sw_set_text(r->scope, sizeof r->scope, scope);
    } else {
        int vi = r->warten >= 0 ? r->warten : r->aktiv;
        if (vi >= 0 && !strcmp(r->script, script) && SWV[vi].code && !strcmp(SWV[vi].code, code) && SWV[vi].state != SWS_REDUNDANT) {
            JSValue a = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, 1)); JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, r->id)); JS_SetPropertyUint32(ctx, a, 2, JS_NewInt32(ctx, SWV[vi].id));
            res = a; goto ende;
        }
        r->loeschen = 0;
    }
    sw_set_text(r->script, sizeof r->script, script);
    if (r->warten >= 0) { sw_zustand(&SWV[r->warten], SWS_REDUNDANT); sw_ver_frei(&SWV[r->warten]); r->warten = -1; }
    int vi = sw_ver_neu(r, code, ctx, imports);
    if (vi < 0) { res = sw_arr2(ctx, JS_NewInt32(ctx, 0), JS_NewString(ctx, "Zu viele Service-Worker-Versionen oder zu wenig Speicher")); if (r->aktiv < 0) memset(r, 0, sizeof *r); goto ende; }
    r->warten = vi; sw_log(1, SWV[vi].id, SWS_INSTALLING, 0, 0); sw_log(4, r->id, SWV[vi].id, 0, 0);
    { JSValue a = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, 1)); JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, r->id)); JS_SetPropertyUint32(ctx, a, 2, JS_NewInt32(ctx, SWV[vi].id)); res = a; }
ende:
    kfree(scope); kfree(script); kfree(code);
    return res;
}
static JSValue sw_ticket_aus_objekt(JSContext* ctx, JSValueConst o) {
    struct swreg* r = sw_reg_von_id(g_sw_seite_reg);
    if (!r || r->aktiv < 0 || SWV[r->aktiv].state != SWS_ACTIVATED) return JS_NewInt32(ctx, 0);
    int ti = -1; for (int i = 0; i < SWT_MAX; i++) if (!SWT[i].belegt) { ti = i; break; }
    if (ti < 0) return JS_NewInt32(ctx, 0);
    struct swticket* t = &SWT[ti]; memset(t, 0, sizeof *t); t->belegt = 1; t->id = g_swtid++; t->reg = r->id; t->quelle = 1; t->start = dn_ms();
    t->url = sw_prop_cs(ctx, o, "url"); char* m = sw_prop_cs(ctx, o, "method"); t->kopf = sw_prop_cs(ctx, o, "headers");
    char *mo = sw_prop_cs(ctx, o, "mode"), *de = sw_prop_cs(ctx, o, "destination"), *cr = sw_prop_cs(ctx, o, "credentials"), *ca = sw_prop_cs(ctx, o, "cache"), *rd = sw_prop_cs(ctx, o, "redirect"), *rf = sw_prop_cs(ctx, o, "referrer");
    sw_set_text(t->methode, sizeof t->methode, m ? m : "GET"); sw_set_text(t->mode, sizeof t->mode, mo ? mo : "cors"); sw_set_text(t->dest, sizeof t->dest, de ? de : ""); sw_set_text(t->cred, sizeof t->cred, cr ? cr : "same-origin");
    sw_set_text(t->cache, sizeof t->cache, ca ? ca : "default"); sw_set_text(t->redirect, sizeof t->redirect, rd ? rd : "follow"); sw_set_text(t->referrer, sizeof t->referrer, rf ? rf : "");
    kfree(m); kfree(mo); kfree(de); kfree(cr); kfree(ca); kfree(rd); kfree(rf);
    JSValue b = JS_GetPropertyStr(ctx, o, "body"); size_t bl = 0; uint8_t* bp = JS_IsObject(b) ? JS_GetArrayBuffer(ctx, &bl, b) : 0; if (!bp) JS_FreeValue(ctx, JS_GetException(ctx));
    if (bp && bl) { t->body = sw_dupb(bp, bl); t->body_len = t->body ? (uint32_t)bl : 0; }
    JS_FreeValue(ctx, b);
    if (!t->url || !t->kopf) { sw_ticket_frei(t); return JS_NewInt32(ctx, 0); }
    return JS_NewInt32(ctx, t->id);
}
enum { SP_REGISTER, SP_POLL, SP_INFO, SP_CONTROLLER, SP_UNREGISTER, SP_VERINFO, SP_POSTMSG, SP_FETCH, SP_TAKE, SP_FIND, SP_LIST };
JSValue qjs_sw_page_op(JSContext* ctx, int argc, JSValueConst* argv) {
    int sub = -1; if (argc > 0) JS_ToInt32(ctx, &sub, argv[0]);
    int a1 = -1; if (argc > 1) JS_ToInt32(ctx, &a1, argv[1]);
    switch (sub) {
    case SP_REGISTER: return sw_registrieren(ctx, SARG(1), SARG(2), SARG(3), SARG(4));
    case SP_POLL: {
        JSValue out = JS_NewArray(ctx); uint32_t n = 0;
        while (g_swlog_k && n < 200) {
            struct swlog* l = g_swlog_k; g_swlog_k = l->next; if (!g_swlog_k) g_swlog_e = 0;
            JSValue e = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, e, 0, JS_NewInt32(ctx, l->art)); JS_SetPropertyUint32(ctx, e, 1, JS_NewInt32(ctx, l->a)); JS_SetPropertyUint32(ctx, e, 2, JS_NewInt32(ctx, l->b));
            if (l->art == 1) JS_SetPropertyUint32(ctx, e, 3, JS_NewString(ctx, SWS_NAME[l->b]));
            else if (l->art == 2) { JSValue v = JS_ReadObject(ctx, l->d, l->len, JS_READ_OBJ_REFERENCE); if (JS_IsException(v)) { JS_FreeValue(ctx, JS_GetException(ctx)); v = JS_UNDEFINED; } JS_SetPropertyUint32(ctx, e, 3, v); }
            JS_SetPropertyUint32(ctx, out, n++, e); kfree(l->d); kfree(l);
        }
        return out; }
    case SP_INFO: {
        struct swreg* r = sw_reg_von_id(a1); if (!r) return JS_NULL;
        JSValue a = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, a, 0, JS_NewString(ctx, r->scope)); JS_SetPropertyUint32(ctx, a, 1, JS_NewString(ctx, r->script));
        JS_SetPropertyUint32(ctx, a, 2, JS_NewInt32(ctx, r->aktiv >= 0 ? SWV[r->aktiv].id : 0)); JS_SetPropertyUint32(ctx, a, 3, JS_NewInt32(ctx, r->warten >= 0 ? SWV[r->warten].id : 0));
        return a; }
    case SP_CONTROLLER: {
        struct swver* v = sw_ver_von_id(g_sw_seite_ver); struct swreg* r = sw_reg_von_id(g_sw_seite_reg); if (!v || !r) return JS_NULL;
        JSValue a = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, r->id)); JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, v->id));
        JS_SetPropertyUint32(ctx, a, 2, JS_NewString(ctx, r->script)); JS_SetPropertyUint32(ctx, a, 3, JS_NewString(ctx, SWS_NAME[v->state])); return a; }
    case SP_UNREGISTER: { struct swreg* r = sw_reg_von_id(a1); if (!r) return JS_FALSE; sw_reg_entfernen(r); return JS_TRUE; }
    case SP_VERINFO: {
        struct swver* v = sw_ver_von_id(a1); if (!v) return JS_NULL; struct swreg* r = sw_reg_von_id(v->reg);
        return sw_arr2(ctx, JS_NewString(ctx, SWS_NAME[v->state]), JS_NewString(ctx, r ? r->script : "")); }
    case SP_POSTMSG: {
        struct swver* v = sw_ver_von_id(a1); if (!v || v->state == SWS_REDUNDANT) return JS_FALSE;
        size_t len = 0; uint8_t* b = JS_WriteObject(ctx, &len, SARG(2), JS_WRITE_OBJ_REFERENCE); if (!b) return JS_EXCEPTION;
        struct swmsg* m = (struct swmsg*)kmalloc(sizeof *m); uint8_t* c = sw_dupb(b, len); js_free(ctx, b);
        if (!m || !c) { kfree(m); kfree(c); return JS_FALSE; }
        m->next = 0; m->d = c; m->len = len; sw_set_text(m->client_url, sizeof m->client_url, g_sw_seite_url);
        if (v->msg_e) v->msg_e->next = m; else v->msg_k = m; v->msg_e = m; return JS_TRUE; }
    case SP_FETCH: return sw_ticket_aus_objekt(ctx, SARG(1));
    case SP_TAKE: {
        struct swticket* t = sw_ticket_von_id(a1); if (!t || t->zustand != 2) return JS_NULL;
        JSValue a = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, t->ergebnis));
        if (t->ergebnis == 1) {
            JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, t->status)); JS_SetPropertyUint32(ctx, a, 2, JS_NewString(ctx, t->status_text ? t->status_text : "")); JS_SetPropertyUint32(ctx, a, 3, JS_NewString(ctx, t->res_kopf ? t->res_kopf : ""));
            JS_SetPropertyUint32(ctx, a, 4, JS_NewArrayBufferCopy(ctx, t->res_body ? t->res_body : (const uint8_t*)"", t->res_body ? t->res_len : 0));
            JS_SetPropertyUint32(ctx, a, 5, JS_NewString(ctx, t->res_url ? t->res_url : "")); JS_SetPropertyUint32(ctx, a, 6, JS_NewString(ctx, t->res_typ)); JS_SetPropertyUint32(ctx, a, 7, JS_NewBool(ctx, t->redirected));
        }
        sw_ticket_frei(t); return a; }
    case SP_FIND: {
        char* u = sw_cs(ctx, SARG(1)); if (!u) return JS_EXCEPTION;
        struct swreg* best = 0; size_t bl = 0;
        for (int i = 0; i < SWR_MAX; i++) if (SWR[i].belegt && sw_url_in_scope(u, SWR[i].scope)) { size_t l = strlen(SWR[i].scope); if (l >= bl) { bl = l; best = &SWR[i]; } }
        kfree(u); return JS_NewInt32(ctx, best ? best->id : 0); }
    case SP_LIST: {
        JSValue a = JS_NewArray(ctx); uint32_t n = 0;
        for (int i = 0; i < SWR_MAX; i++) if (SWR[i].belegt) { JSValue e = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, e, 0, JS_NewInt32(ctx, SWR[i].id)); JS_SetPropertyUint32(ctx, e, 1, JS_NewString(ctx, SWR[i].scope)); JS_SetPropertyUint32(ctx, a, n++, e); }
        return a; }
    }
    return JS_UNDEFINED;
}

/* ── Schnittstelle fuer den Lader des Browsers (Hintergrund-Tasks) ── */
/* art: 0 Seitenaufruf, 1 Skript, 2 Stylesheet, 3 Bild. Rueckgabe: Ticket (> 0) oder 0 = kein Service Worker zustaendig. */
int jsd_sw_lader_start(const char* url, int art, const char* client_url) {
    struct swreg* r = sw_reg_fuer_url(art == 0 ? url : (client_url && client_url[0] ? client_url : g_sw_seite_url));
    if (!r || !strcmp(url, r->script)) return 0;
    if (strncmp(url, "http://", 7) && strncmp(url, "https://", 8)) return 0;
    int ti = -1; for (int i = 0; i < SWT_MAX; i++) if (!SWT[i].belegt) { ti = i; break; }
    if (ti < 0) return 0;
    struct swticket* t = &SWT[ti]; memset(t, 0, sizeof *t); t->belegt = 1; t->id = g_swtid++; t->reg = r->id; t->quelle = 0; t->start = dn_ms();
    t->url = sw_dup(url); t->kopf = sw_dup("accept: */*\n");
    sw_set_text(t->methode, sizeof t->methode, "GET"); sw_set_text(t->cred, sizeof t->cred, "include"); sw_set_text(t->cache, sizeof t->cache, "default"); sw_set_text(t->redirect, sizeof t->redirect, "manual");
    sw_set_text(t->mode, sizeof t->mode, art == 0 ? "navigate" : "no-cors");
    sw_set_text(t->dest, sizeof t->dest, art == 0 ? "document" : art == 1 ? "script" : art == 2 ? "style" : "image");
    sw_set_text(t->referrer, sizeof t->referrer, client_url ? client_url : "");
    if (!t->url || !t->kopf) { sw_ticket_frei(t); return 0; }
    return t->id;
}
int jsd_sw_lader_fertig(int tid) { struct swticket* t = sw_ticket_von_id(tid); return !t || t->zustand == 2; }
void jsd_sw_lader_abbruch(int tid) { struct swticket* t = sw_ticket_von_id(tid); if (t) sw_ticket_frei(t); }
/* Ergebnis abholen und Ticket freigeben: 1 = Antwort (Koerper in out), 0 = nicht behandelt, -1 = Netzwerkfehler */
int jsd_sw_lader_ergebnis(int tid, uint8_t* out, uint32_t cap, int* status, uint32_t* len, int* abgeschnitten, char* url_out, int url_max, char* kopf_out, int kopf_max) {
    struct swticket* t = sw_ticket_von_id(tid); if (!t) return 0;
    int erg = t->ergebnis;
    if (erg == 1) {
        *status = t->status; uint32_t n = t->res_len; *abgeschnitten = 0; if (n > cap) { n = cap; *abgeschnitten = 1; }
        if (n) memcpy(out, t->res_body, n); *len = n;
        sw_set_text(url_out, (size_t)url_max, t->res_url && t->res_url[0] ? t->res_url : t->url); sw_set_text(kopf_out, (size_t)kopf_max, t->res_kopf);
    }
    sw_ticket_frei(t);
    return erg == 1 ? 1 : erg == 2 ? -1 : 0;
}
