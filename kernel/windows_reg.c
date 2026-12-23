/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Windows-Laufzeit: Registry (advapi32 Reg*) — eine kleine Registry je Programm, gespeichert in der privaten C:\-Welt
 * (\WINDOWS\REGISTRY.TXT). Schluessel sind Pfade (ohne Wurzelnamen-Aliasse), Werte liegen daneben. Alles unter der Kernel-Sperre. */
extern void serial_debug_print(const char*);
#include "windows_abi.h"
#include "vfs.h"
#include "heap.h"
#include "string.h"
#include "task.h"

#define ERR_FILE 2
#define ERR_ACCESS 5
#define ERR_HANDLE 6
#define ERR_NOMEM 14
#define ERR_PARAM 87
#define ERR_MOREDATA 234
#define ERR_NOMORE 259
#define MAXK 256
#define MAXV 1024
#define P9_DISP(f) (*(uint64_t*)((f)->rsp + 0x48))
#define A(n) { #n, f_##n, 0 }
#define AL(n, fn) { #n, fn, 0 }
struct rk { char pfad[200]; };
struct rv { int key; char name[72]; uint32_t typ, len; uint8_t* data; };
struct w_reg { int nk, nv, geladen; struct rk k[MAXK]; struct rv v[MAXV]; };

static int wl(struct w_proz* w, uint64_t p, uint64_t n) { return w_uok(w, p, n); }
static const char* const wurzeln[] = { "HKEY_CLASSES_ROOT", "HKEY_CURRENT_USER", "HKEY_LOCAL_MACHINE", "HKEY_USERS", "", "HKEY_CURRENT_CONFIG" };

static int sz_gleich(const char* a, const char* b) { return w_gleich_i(a, b); }
static int key_suche(struct w_reg* r, const char* p) { for (int i = 0; i < r->nk; i++) if (sz_gleich(r->k[i].pfad, p)) return i; return -1; }
static int key_neu(struct w_reg* r, const char* p) {
    int i = key_suche(r, p); if (i >= 0) return i;
    if (r->nk >= MAXK) return -1;
    w_kopie(r->k[r->nk].pfad, sizeof r->k[0].pfad, p); return r->nk++;
}
static int key_mit_eltern(struct w_reg* r, const char* p) {   /* legt alle Zwischenstufen an */
    char t[200]; int n = 0, last = -1;
    for (const char* c = p; ; c++) {
        if (*c == '\\' || !*c) { t[n] = 0; if (n) last = key_neu(r, t); if (!*c) break; }
        if (n < 198) t[n++] = *c;
    }
    return last;
}
static struct rv* val_suche(struct w_reg* r, int k, const char* n) { for (int i = 0; i < r->nv; i++) if (r->v[i].key == k && sz_gleich(r->v[i].name, n)) return &r->v[i]; return 0; }
static struct rv* val_setzen(struct w_reg* r, int k, const char* n, uint32_t typ, const void* d, uint32_t len) {
    struct rv* v = val_suche(r, k, n);
    if (!v) { if (r->nv >= MAXV) return 0; v = &r->v[r->nv++]; v->key = k; w_kopie(v->name, sizeof v->name, n); v->data = 0; v->len = 0; }
    uint8_t* nd = kmalloc(len ? len : 1); if (!nd) return 0;
    if (len) memcpy(nd, d, len);
    if (v->data) kfree(v->data);
    v->data = nd; v->len = len; v->typ = typ; return v;
}
static void sz_w(struct w_reg* r, int k, const char* n, const char* s) { uint16_t t[200]; int l = w_a2w(s, -1, t, 199); if (l < 0) l = 0; t[l] = 0; val_setzen(r, k, n, 1, t, (uint32_t)(l + 1) * 2); }
static void dw(struct w_reg* r, int k, const char* n, uint32_t v) { val_setzen(r, k, n, 4, &v, 4); }

/* ───── Laden / Speichern ───── */
static void host_datei(struct w_proz* w, char* out, int max) { int n = 0; for (; w->wurzel[n] && n < max - 24; n++) out[n] = w->wurzel[n]; const char* a = "\\WINDOWS\\REGISTRY.TXT"; for (int i = 0; a[i]; i++) out[n++] = a[i]; out[n] = 0; }
static void speichern(struct w_proz* w) {
    struct w_reg* r = w->reg; if (!r) return;
    char pf[300]; host_datei(w, pf, sizeof pf);
    uint32_t cap = 1 << 16; char* b = kmalloc(cap); if (!b) return; uint32_t n = 0;
    const char* hx = "0123456789ABCDEF";
#define PUTC(c) do { if (n + 4 < cap) b[n++] = (c); } while (0)
#define PUTS(s) do { for (const char* _q = (s); *_q; _q++) PUTC(*_q); } while (0)
    for (int i = 0; i < r->nk; i++) { PUTS("K|"); PUTS(r->k[i].pfad); PUTC('\n'); }
    for (int i = 0; i < r->nv; i++) {
        struct rv* v = &r->v[i]; if (!v->data) continue;
        PUTS("V|"); PUTS(r->k[v->key].pfad); PUTC('|'); PUTS(v->name); PUTC('|');
        char t[12]; int q = 0; uint32_t x = v->typ; if (!x) t[q++] = '0'; while (x) { t[q++] = (char)('0' + x % 10); x /= 10; } while (q) PUTC(t[--q]);
        PUTC('|'); for (uint32_t k2 = 0; k2 < v->len; k2++) { PUTC(hx[v->data[k2] >> 4]); PUTC(hx[v->data[k2] & 15]); } PUTC('\n');
    }
    if (vfs_exists(pf)) vfs_delete(pf);
    if (vfs_create(pf) >= 0) { int fd = vfs_open(pf); if (fd >= 0) { vfs_write(fd, b, n); vfs_close(fd); } }
    kfree(b);
}
static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }
static void laden(struct w_proz* w, struct w_reg* r) {
    char pf[300]; host_datei(w, pf, sizeof pf);
    int fd = vfs_open(pf); if (fd < 0) return;
    vfs_seek(fd, 0, VFS_SEEK_END); int sz = vfs_tell(fd); vfs_seek(fd, 0, VFS_SEEK_SET);
    if (sz <= 0 || sz > (1 << 20)) { vfs_close(fd); return; }
    char* b = kmalloc((size_t)sz + 1); if (!b) { vfs_close(fd); return; }
    int g = vfs_read(fd, b, (size_t)sz); vfs_close(fd); if (g < 0) g = 0; b[g] = 0;
    char* z = b;
    while (*z) {
        char* e = z; while (*e && *e != '\n') e++;
        char sv = *e; *e = 0;
        if (z[0] == 'K' && z[1] == '|') key_mit_eltern(r, z + 2);
        else if (z[0] == 'V' && z[1] == '|') {
            char* p1 = z + 2; char* p2 = p1; while (*p2 && *p2 != '|') p2++;
            if (*p2) { *p2++ = 0; char* p3 = p2; while (*p3 && *p3 != '|') p3++;
              if (*p3) { *p3++ = 0; char* p4 = p3; while (*p4 && *p4 != '|') p4++;
                if (*p4) { *p4++ = 0; uint32_t typ = 0; for (char* q = p3; *q; q++) typ = typ * 10 + (uint32_t)(*q - '0');
                  uint32_t len = 0; for (char* q = p4; hexv(q[0]) >= 0 && hexv(q[1]) >= 0; q += 2) len++;
                  uint8_t* d = kmalloc(len ? len : 1);
                  if (d) { for (uint32_t k2 = 0; k2 < len; k2++) d[k2] = (uint8_t)(hexv(p4[k2 * 2]) * 16 + hexv(p4[k2 * 2 + 1])); int k = key_mit_eltern(r, p1); if (k >= 0) val_setzen(r, k, p2, typ, d, len); kfree(d); } } } }
        }
        *e = sv; z = sv ? e + 1 : e;
    }
    kfree(b);
}
static struct w_reg* reg_hol(struct w_proz* w) {
    if (w->reg) return w->reg;
    struct w_reg* r = kmalloc(sizeof *r); if (!r) return 0;
    memset(r, 0, sizeof *r);
    for (int i = 0; i < 6; i++) if (wurzeln[i][0]) key_neu(r, wurzeln[i]);
    int k;
    k = key_mit_eltern(r, "HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion");
    sz_w(r, k, "ProductName", "Windows 10 Pro"); sz_w(r, k, "CurrentVersion", "6.3"); sz_w(r, k, "CurrentBuildNumber", "19045"); sz_w(r, k, "CurrentBuild", "19045");
    dw(r, k, "CurrentMajorVersionNumber", 10); dw(r, k, "CurrentMinorVersionNumber", 0); sz_w(r, k, "EditionID", "Professional"); sz_w(r, k, "SystemRoot", "C:\\Windows");
    k = key_mit_eltern(r, "HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion");
    sz_w(r, k, "ProgramFilesDir", "C:\\Program Files"); sz_w(r, k, "ProgramFilesDir (x86)", "C:\\Program Files (x86)"); sz_w(r, k, "CommonFilesDir", "C:\\Program Files\\Common Files");
    k = key_mit_eltern(r, "HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Cryptography"); sz_w(r, k, "MachineGuid", "7a1c2e40-95f0-4b6d-8d0c-0f95a0510001");
    k = key_mit_eltern(r, "HKEY_LOCAL_MACHINE\\SYSTEM\\CurrentControlSet\\Control\\Nls\\CodePage"); sz_w(r, k, "ACP", "1252"); sz_w(r, k, "OEMCP", "850");
    if (vfs_exists("C:\\Program Files\\dotnet\\host\\fxr")) {   /* .NET-Laufzeit installiert: apphost liest den Ort hier (wie unter Windows) */
        k = key_mit_eltern(r, "HKEY_LOCAL_MACHINE\\SOFTWARE\\dotnet\\Setup\\InstalledVersions\\x64");
        sz_w(r, k, "InstallLocation", "C:\\Program Files\\dotnet\\");
    }
    key_mit_eltern(r, "HKEY_CURRENT_USER\\Software");
    w->reg = r; laden(w, r); return r;
}
void w_reg_frei(struct w_proz* w) {
    struct w_reg* r = w->reg; if (!r) return;
    for (int i = 0; i < r->nv; i++) if (r->v[i].data) kfree(r->v[i].data);
    kfree(r); w->reg = 0;
}

/* ───── Schluessel-Handles ───── */
static const char* wurzelname(uint64_t h) { uint32_t i = (uint32_t)h; if ((h >> 32) != 0 && (h >> 32) != 0xFFFFFFFFu) return 0; if (i >= 0x80000000u && i <= 0x80000005u && wurzeln[i - 0x80000000u][0]) return wurzeln[i - 0x80000000u]; return 0; }
static int key_von_handle(struct w_proz* w, struct w_reg* r, uint64_t h) {
    const char* wn = wurzelname(h); if (wn) return key_suche(r, wn);
    struct w_h* x = w_h_hol(w, h); if (!x || x->typ != WH_KEY) return -1;
    return x->zaehler < r->nk ? x->zaehler : -1;
}
static int pfad_ausbauen(struct w_reg* r, int basis, const char* sub, char* out, int max) {
    int n = 0; const char* bp = r->k[basis].pfad; while (*bp && n < max - 2) out[n++] = *bp++;
    if (sub && sub[0]) { if (n) out[n++] = '\\'; for (; *sub && n < max - 1; sub++) out[n++] = *sub == '/' ? '\\' : *sub; }
    while (n > 0 && out[n - 1] == '\\') n--; out[n] = 0; return n;
}
static uint64_t handle_neu(struct w_proz* w, int k) {
    int i = w_h_neu(w, WH_KEY); if (i < 0) return 0; w->h[i].zaehler = k; return w_h_wert(i);
}
static int name_lesen(struct w_proz* w, uint64_t p, int wide, char* o, int max) { if (!p) { o[0] = 0; return 0; } return wide ? w_wstr(w, p, o, max) : w_str(w, p, o, max); }

static uint64_t open_core(struct w_proz* w, struct interrupt_frame* f, int wide, int create) {
    struct w_reg* r = reg_hol(w); if (!r) return ERR_NOMEM;
    int b = key_von_handle(w, r, P1); if (b < 0) return ERR_HANDLE;
    char sub[200], full[260]; if (name_lesen(w, P2, wide, sub, sizeof sub) < 0) return ERR_PARAM;
    pfad_ausbauen(r, b, sub, full, sizeof full);
    uint64_t out = create ? P8 : P5;
    if (!wl(w, out, 8)) return ERR_PARAM;
    int k = key_suche(r, full);
    uint32_t disp = 2;   /* REG_OPENED_EXISTING_KEY */
    if (k < 0) { if (!create) { serial_debug_print("[windows] Registry-Schluessel fehlt: "); serial_debug_print(full); serial_debug_print("\n"); return ERR_FILE; } k = key_mit_eltern(r, full); if (k < 0) return ERR_NOMEM; disp = 1; speichern(w); }
    uint64_t h = handle_neu(w, k); if (!h) return 4;
    if (w->pe32) *(uint32_t*)out = (uint32_t)h; else *(uint64_t*)out = h;
    if (create && P9_DISP(f) && wl(w, P9_DISP(f), 4)) *(uint32_t*)P9_DISP(f) = disp;
    return 0;
}

static uint64_t f_RegOpenKeyExW(struct w_proz* w, struct interrupt_frame* f) { return open_core(w, f, 1, 0); }
static uint64_t f_RegOpenKeyExA(struct w_proz* w, struct interrupt_frame* f) { return open_core(w, f, 0, 0); }
static uint64_t f_RegCreateKeyExW(struct w_proz* w, struct interrupt_frame* f) { return open_core(w, f, 1, 1); }
static uint64_t f_RegCreateKeyExA(struct w_proz* w, struct interrupt_frame* f) { return open_core(w, f, 0, 1); }
static uint64_t f_RegCloseKey(struct w_proz* w, struct interrupt_frame* f) {
    if (wurzelname(P1)) return 0;
    struct w_h* h = w_h_hol(w, P1); if (!h || h->typ != WH_KEY) return ERR_HANDLE;
    h->typ = WH_FREI; return 0;
}
static uint64_t f_RegFlushKey(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 0; }

static uint64_t abfrage(struct w_proz* w, int k, struct w_reg* r, const char* name, uint64_t ptyp, uint64_t pdata, uint64_t pcb, int wide_name) {
    (void)wide_name; struct rv* v = val_suche(r, k, name); if (!v) return ERR_FILE;
    if (ptyp && wl(w, ptyp, 4)) *(uint32_t*)ptyp = v->typ;
    if (!pcb) return pdata ? ERR_PARAM : 0;
    if (!wl(w, pcb, 4)) return ERR_PARAM;
    uint32_t cap = *(uint32_t*)pcb; *(uint32_t*)pcb = v->len;
    if (!pdata) return 0;
    if (cap < v->len) return ERR_MOREDATA;
    if (!wl(w, pdata, v->len)) return ERR_PARAM;
    memcpy((void*)pdata, v->data, v->len); return 0;
}
static uint64_t query_core(struct w_proz* w, struct interrupt_frame* f, int wide) {   /* (h, name, res, *type, data, *cb) */
    struct w_reg* r = reg_hol(w); if (!r) return ERR_NOMEM;
    int k = key_von_handle(w, r, P1); if (k < 0) return ERR_HANDLE;
    char n[100]; if (name_lesen(w, P2, wide, n, sizeof n) < 0) return ERR_PARAM;
    return abfrage(w, k, r, n, P4, P5, P6, wide);
}
static uint64_t f_RegQueryValueExW(struct w_proz* w, struct interrupt_frame* f) { return query_core(w, f, 1); }
static uint64_t f_RegQueryValueExA(struct w_proz* w, struct interrupt_frame* f) { return query_core(w, f, 0); }
static uint64_t f_RegGetValueW(struct w_proz* w, struct interrupt_frame* f) {   /* (h, subkey, value, flags, *type, data, *cb) */
    struct w_reg* r = reg_hol(w); if (!r) return ERR_NOMEM;
    int b = key_von_handle(w, r, P1); if (b < 0) return ERR_HANDLE;
    char sub[200], full[260], n[100];
    if (name_lesen(w, P2, 1, sub, sizeof sub) < 0 || name_lesen(w, P3, 1, n, sizeof n) < 0) return ERR_PARAM;
    pfad_ausbauen(r, b, sub, full, sizeof full); int k = key_suche(r, full); if (k < 0) return ERR_FILE;
    return abfrage(w, k, r, n, P5, P6, P7, 1);
}
static uint64_t set_core(struct w_proz* w, struct interrupt_frame* f, int wide) {   /* (h, name, res, type, data, cb) */
    struct w_reg* r = reg_hol(w); if (!r) return ERR_NOMEM;
    int k = key_von_handle(w, r, P1); if (k < 0) return ERR_HANDLE;
    char n[100]; if (name_lesen(w, P2, wide, n, sizeof n) < 0) return ERR_PARAM;
    uint32_t len = (uint32_t)P6; if (len > 65536 || (len && !wl(w, P5, len))) return ERR_PARAM;
    if (!val_setzen(r, k, n, (uint32_t)P4, (const void*)P5, len)) return ERR_NOMEM;
    speichern(w); return 0;
}
static uint64_t f_RegSetValueExW(struct w_proz* w, struct interrupt_frame* f) { return set_core(w, f, 1); }
static uint64_t f_RegSetValueExA(struct w_proz* w, struct interrupt_frame* f) { return set_core(w, f, 0); }
static uint64_t delval_core(struct w_proz* w, struct interrupt_frame* f, int wide) {
    struct w_reg* r = reg_hol(w); if (!r) return ERR_NOMEM;
    int k = key_von_handle(w, r, P1); if (k < 0) return ERR_HANDLE;
    char n[100]; if (name_lesen(w, P2, wide, n, sizeof n) < 0) return ERR_PARAM;
    struct rv* v = val_suche(r, k, n); if (!v) return ERR_FILE;
    if (v->data) kfree(v->data);
    *v = r->v[--r->nv]; speichern(w); return 0;
}
static uint64_t f_RegDeleteValueW(struct w_proz* w, struct interrupt_frame* f) { return delval_core(w, f, 1); }
static uint64_t f_RegDeleteValueA(struct w_proz* w, struct interrupt_frame* f) { return delval_core(w, f, 0); }
static uint64_t delkey_core(struct w_proz* w, struct interrupt_frame* f, int wide) {
    struct w_reg* r = reg_hol(w); if (!r) return ERR_NOMEM;
    int b = key_von_handle(w, r, P1); if (b < 0) return ERR_HANDLE;
    char sub[200], full[260]; if (name_lesen(w, P2, wide, sub, sizeof sub) < 0) return ERR_PARAM;
    pfad_ausbauen(r, b, sub, full, sizeof full); int k = key_suche(r, full); if (k < 0) return ERR_FILE;
    int fl = (int)strlen(full);
    for (int i = 0; i < r->nk; i++) if (i != k && !strncmp(r->k[i].pfad, full, (size_t)fl) && r->k[i].pfad[fl] == '\\') return 5;   /* hat Unterschluessel */
    for (int i = r->nv - 1; i >= 0; i--) if (r->v[i].key == k) { if (r->v[i].data) kfree(r->v[i].data); r->v[i] = r->v[--r->nv]; }
    /* Schluessel entfernen: letzten nach vorn, Verweise anpassen */
    int last = r->nk - 1; r->k[k] = r->k[last]; for (int i = 0; i < r->nv; i++) if (r->v[i].key == last) r->v[i].key = k;
    r->nk--; speichern(w); return 0;
}
static uint64_t f_RegDeleteKeyW(struct w_proz* w, struct interrupt_frame* f) { return delkey_core(w, f, 1); }
static uint64_t f_RegDeleteKeyA(struct w_proz* w, struct interrupt_frame* f) { return delkey_core(w, f, 0); }

/* Unterschluessel / Werte aufzaehlen */
static uint64_t enumkey_core(struct w_proz* w, struct interrupt_frame* f, int wide) {   /* (h, idx, name, *namelen, res, class, *classlen, *ftime) */
    struct w_reg* r = reg_hol(w); if (!r) return ERR_NOMEM;
    int b = key_von_handle(w, r, P1); if (b < 0) return ERR_HANDLE;
    int pl = (int)strlen(r->k[b].pfad), idx = (int)P2, n = 0;
    for (int i = 0; i < r->nk; i++) {
        const char* p = r->k[i].pfad;
        if (strncmp(p, r->k[b].pfad, (size_t)pl) || p[pl] != '\\' || !p[pl + 1]) continue;
        const char* c = p + pl + 1; int hat = 0; for (const char* q = c; *q; q++) if (*q == '\\') hat = 1; if (hat) continue;
        if (n++ != idx) continue;
        int l = (int)strlen(c);
        if (!wl(w, P4, 4)) return ERR_PARAM;
        uint32_t cap = *(uint32_t*)P4;
        if (cap < (uint32_t)l + 1) return ERR_MOREDATA;
        if (!wl(w, P3, (uint64_t)(l + 1) * (wide ? 2 : 1))) return ERR_PARAM;
        if (wide) { w_a2w(c, l, (uint16_t*)P3, l + 1); ((uint16_t*)P3)[l] = 0; } else memcpy((void*)P3, c, (size_t)l + 1);
        *(uint32_t*)P4 = (uint32_t)l; return 0;
    }
    return ERR_NOMORE;
}
static uint64_t f_RegEnumKeyExW(struct w_proz* w, struct interrupt_frame* f) { return enumkey_core(w, f, 1); }
static uint64_t f_RegEnumKeyExA(struct w_proz* w, struct interrupt_frame* f) { return enumkey_core(w, f, 0); }
static uint64_t enumval_core(struct w_proz* w, struct interrupt_frame* f, int wide) {   /* (h, idx, name, *namelen, res, *type, data, *cb) */
    struct w_reg* r = reg_hol(w); if (!r) return ERR_NOMEM;
    int k = key_von_handle(w, r, P1); if (k < 0) return ERR_HANDLE;
    int idx = (int)P2, n = 0;
    for (int i = 0; i < r->nv; i++) {
        struct rv* v = &r->v[i]; if (v->key != k || n++ != idx) continue;
        int l = (int)strlen(v->name);
        if (!wl(w, P4, 4)) return ERR_PARAM;
        if (*(uint32_t*)P4 < (uint32_t)l + 1) return ERR_MOREDATA;
        if (!wl(w, P3, (uint64_t)(l + 1) * (wide ? 2 : 1))) return ERR_PARAM;
        if (wide) { w_a2w(v->name, l, (uint16_t*)P3, l + 1); ((uint16_t*)P3)[l] = 0; } else memcpy((void*)P3, v->name, (size_t)l + 1);
        *(uint32_t*)P4 = (uint32_t)l;
        uint64_t ptyp = P6, pdata = P7, pcb = P8;
        if (ptyp && wl(w, ptyp, 4)) *(uint32_t*)ptyp = v->typ;
        if (pcb && wl(w, pcb, 4)) { uint32_t cap = *(uint32_t*)pcb; *(uint32_t*)pcb = v->len; if (pdata) { if (cap < v->len) return ERR_MOREDATA; if (!wl(w, pdata, v->len)) return ERR_PARAM; memcpy((void*)pdata, v->data, v->len); } }
        return 0;
    }
    return ERR_NOMORE;
}
static uint64_t f_RegEnumValueW(struct w_proz* w, struct interrupt_frame* f) { return enumval_core(w, f, 1); }
static uint64_t f_RegEnumValueA(struct w_proz* w, struct interrupt_frame* f) { return enumval_core(w, f, 0); }
static uint64_t f_RegQueryInfoKeyW(struct w_proz* w, struct interrupt_frame* f) {   /* (h, class, *classlen, res, *nsub, *maxsub, *maxclass, *nval, *maxname, *maxdata ...) */
    struct w_reg* r = reg_hol(w); if (!r) return ERR_NOMEM;
    int k = key_von_handle(w, r, P1); if (k < 0) return ERR_HANDLE;
    int pl = (int)strlen(r->k[k].pfad), ns = 0, ms = 0, nv = 0, mn = 0, md = 0;
    for (int i = 0; i < r->nk; i++) { const char* p = r->k[i].pfad; if (strncmp(p, r->k[k].pfad, (size_t)pl) || p[pl] != '\\' || !p[pl + 1]) continue; const char* c = p + pl + 1; int hat = 0; for (const char* q = c; *q; q++) if (*q == '\\') hat = 1; if (hat) continue; ns++; int l = (int)strlen(c); if (l > ms) ms = l; }
    for (int i = 0; i < r->nv; i++) if (r->v[i].key == k) { nv++; int l = (int)strlen(r->v[i].name); if (l > mn) mn = l; if ((int)r->v[i].len > md) md = (int)r->v[i].len; }
    if (P5 && wl(w, P5, 4)) *(uint32_t*)P5 = (uint32_t)ns;
    if (P6 && wl(w, P6, 4)) *(uint32_t*)P6 = (uint32_t)ms;
    if (P7 && wl(w, P7, 4)) *(uint32_t*)P7 = 0;
    if (P8 && wl(w, P8, 4)) *(uint32_t*)P8 = (uint32_t)nv;
    { uint64_t a = *(uint64_t*)(f->rsp + 0x48); if (a && wl(w, a, 4)) *(uint32_t*)a = (uint32_t)mn; }
    { uint64_t a = *(uint64_t*)(f->rsp + 0x50); if (a && wl(w, a, 4)) *(uint32_t*)a = (uint32_t)md; }
    return 0;
}
static uint64_t f_RegOpenCurrentUser(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P2, 8)) return ERR_PARAM; if (w->pe32) *(uint32_t*)P2 = 0x80000001u; else *(uint64_t*)P2 = 0x80000001u; return 0; }

const struct w_api w_api_reg[] = {
    A(RegOpenKeyExW), A(RegOpenKeyExA), A(RegCreateKeyExW), A(RegCreateKeyExA), A(RegCloseKey), A(RegFlushKey),
    A(RegQueryValueExW), A(RegQueryValueExA), A(RegGetValueW), A(RegSetValueExW), A(RegSetValueExA),
    A(RegDeleteValueW), A(RegDeleteValueA), A(RegDeleteKeyW), A(RegDeleteKeyA), A(RegEnumKeyExW), A(RegEnumKeyExA), A(RegEnumValueW), A(RegEnumValueA),
    A(RegQueryInfoKeyW), A(RegOpenCurrentUser),
};
const int w_api_reg_n = (int)(sizeof w_api_reg / sizeof w_api_reg[0]);
