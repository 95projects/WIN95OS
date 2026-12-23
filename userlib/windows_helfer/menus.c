/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll, Menues und Tastenkuerzel. Die Menue-Objekte liegen hier; die Menueleiste zeichnet der Fenstermanager (Bausteine w95k_SetMenuBar/PopupOpen/PopupPoll). */
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>

#define MI_SUB 0x10000
struct mi { UINT state; UINT id; struct menu* sub; int sep; char text[96]; ULONG_PTR data; };
struct menu { int n, cap; struct mi* it; int magic; };
#define MAGIC 0x4D454E55
__declspec(dllimport) BOOL w95k_SetMenuBar(HWND h, const void* blob, int len);
__declspec(dllimport) int w95k_PopupOpen(int x, int y, const void* blob, int len);
__declspec(dllimport) int w95k_PopupPoll(void);

static struct menu* M(HMENU h) { struct menu* m = (struct menu*)h; return m && (uintptr_t)m > 0x10000 && m->magic == MAGIC ? m : 0; }
/* Fenster -> Menue */
static struct { HWND w; HMENU m; } bar[64];
static HMENU bar_von(HWND w) { for (int i = 0; i < 64; i++) if (bar[i].w == w) return bar[i].m; return 0; }

/* ───── Blob fuer den Kern ───── */
struct bl { uint8_t* b; int n, cap; };
static void bput(struct bl* o, const void* d, int n) { if (o->n + n > o->cap) { int nc = o->cap ? o->cap * 2 : 1024; while (nc < o->n + n) nc *= 2; uint8_t* nb = realloc(o->b, nc); if (!nb) return; o->b = nb; o->cap = nc; } memcpy(o->b + o->n, d, n); o->n += n; }
static void bstr(struct bl* o, const char* s, int mnem) { char t[100]; int k = 0; for (; *s && k < 98; s++) { if (*s == '&') { if (s[1] == '&') { t[k++] = '&'; s++; } continue; } t[k++] = *s == '\t' ? ' ' : *s; if (*s == '\t' && k < 98) t[k++] = ' '; } (void)mnem; t[k++] = 0; bput(o, t, k); }
static uint8_t fl_von(const struct mi* i) { return (uint8_t)(((i->state & (MF_GRAYED | MF_DISABLED)) ? 0 : 1) | ((i->state & MF_CHECKED) ? 2 : 0) | (i->sep ? 4 : 0) | (i->sub ? 8 : 0)); }
static void bau_bar(struct bl* o, struct menu* m) {
    int nm = m->n > 8 ? 8 : m->n; uint8_t c = (uint8_t)nm; bput(o, &c, 1);
    for (int a = 0; a < nm; a++) {
        struct mi* t = &m->it[a]; bstr(o, t->text, 1); struct menu* sm = t->sub; int ni = sm ? sm->n : 1; if (ni > 16) ni = 16; uint8_t u = (uint8_t)ni; bput(o, &u, 1);
        if (!sm) { uint8_t fl = fl_von(t) & ~8; int32_t id = (int32_t)t->id; bput(o, &fl, 1); bput(o, &id, 4); bstr(o, t->text, 1); continue; }
        for (int i = 0; i < ni; i++) {
            struct mi* it = &sm->it[i]; uint8_t fl = fl_von(it); int32_t id = it->sub ? 0 : (int32_t)it->id; bput(o, &fl, 1); bput(o, &id, 4); bstr(o, it->text, 1);
            if (it->sub) { int ns = it->sub->n > 8 ? 8 : it->sub->n; uint8_t nn = (uint8_t)ns; bput(o, &nn, 1);
                for (int k = 0; k < ns; k++) { struct mi* s = &it->sub->it[k]; uint8_t sf = (uint8_t)(((s->state & (MF_GRAYED | MF_DISABLED)) ? 0 : 1) | ((s->state & MF_CHECKED) ? 2 : 0) | (s->sep ? 4 : 0)); int32_t sid = s->sub ? 0 : (int32_t)s->id; bput(o, &sf, 1); bput(o, &sid, 4);
                    if ((s->state & MF_CHECKED) && !s->sep) { char t2[110]; t2[0] = '*'; t2[1] = ' '; strncpy(t2 + 2, s->text, 96); t2[107] = 0; bstr(o, t2, 1); } else bstr(o, s->text, 1); } }
        }
    }
}
static void neu_zeichnen_alle(void) { for (int i = 0; i < 64; i++) if (bar[i].w && IsWindow(bar[i].w)) { struct bl o = { 0, 0, 0 }; bau_bar(&o, M(bar[i].m)); w95k_SetMenuBar(bar[i].w, o.b, o.n); free(o.b); } }
static int hat_leiste(void) { for (int i = 0; i < 64; i++) if (bar[i].w) return 1; return 0; }
static void geaendert(void) { if (hat_leiste()) neu_zeichnen_alle(); }

/* ───── Verwaltung ───── */
HMENU WINAPI w95_CreateMenu(void) { struct menu* m = calloc(1, sizeof *m); if (m) m->magic = MAGIC; return (HMENU)m; }
HMENU WINAPI w95_CreatePopupMenu(void) { return w95_CreateMenu(); }
BOOL WINAPI w95_IsMenu(HMENU h) { return M(h) != 0; }
static void leeren(struct menu* m) { for (int i = 0; i < m->n; i++) if (m->it[i].sub) { leeren(m->it[i].sub); free(m->it[i].sub->it); m->it[i].sub->magic = 0; free(m->it[i].sub); } m->n = 0; }
BOOL WINAPI w95_DestroyMenu(HMENU h) { struct menu* m = M(h); if (!m) return FALSE; for (int i = 0; i < 64; i++) if (bar[i].m == h) { w95k_SetMenuBar(bar[i].w, 0, 0); bar[i].w = 0; bar[i].m = 0; } leeren(m); free(m->it); m->magic = 0; free(m); return TRUE; }
static struct mi* einf(struct menu* m, int pos) {
    if (m->n >= m->cap) { int nc = m->cap ? m->cap * 2 : 8; struct mi* n = realloc(m->it, nc * sizeof *n); if (!n) return 0; m->it = n; m->cap = nc; }
    if (pos < 0 || pos > m->n) pos = m->n; memmove(m->it + pos + 1, m->it + pos, (m->n - pos) * sizeof *m->it); memset(&m->it[pos], 0, sizeof *m->it); m->n++; return &m->it[pos];
}
static void setze(struct mi* i, UINT fl, UINT_PTR id, const char* t) {
    i->state = fl & (MF_GRAYED | MF_DISABLED | MF_CHECKED | MF_HILITE | MF_DEFAULT); i->sep = (fl & MF_SEPARATOR) != 0; i->sub = 0; i->id = (UINT)id;
    if (fl & MF_POPUP) { i->sub = M((HMENU)id); i->id = 0; }
    if (!i->sep && !(fl & (MF_BITMAP | MF_OWNERDRAW)) && t && (uintptr_t)t >= 0x10000) { strncpy(i->text, t, sizeof i->text - 1); i->text[sizeof i->text - 1] = 0; } else if (fl & MF_OWNERDRAW) { i->data = (ULONG_PTR)t; i->text[0] = 0; } else i->text[0] = 0;
}
static int w2a(const WCHAR* w, char* o, int max) { if (!w || (uintptr_t)w < 0x10000) { o[0] = 0; return 0; } int k = WideCharToMultiByte(CP_ACP, 0, w, -1, o, max, 0, 0); o[max - 1] = 0; return k; }
static const char* text_a(UINT fl, LPCSTR t, LPCWSTR tw, char* buf, int wide) { if ((fl & (MF_BITMAP | MF_OWNERDRAW | MF_SEPARATOR))) return wide ? (const char*)tw : t; if (wide) { w2a(tw, buf, 96); return buf; } return t; }
BOOL WINAPI w95_AppendMenuA(HMENU h, UINT fl, UINT_PTR id, LPCSTR t) { struct menu* m = M(h); if (!m) return FALSE; struct mi* i = einf(m, -1); if (!i) return FALSE; setze(i, fl, id, t); geaendert(); return TRUE; }
BOOL WINAPI w95_AppendMenuW(HMENU h, UINT fl, UINT_PTR id, LPCWSTR t) { char b[96]; return w95_AppendMenuA(h, fl, id, text_a(fl, 0, t, b, 1)); }
/* Suche */
static int suche(struct menu* m, UINT id, UINT fl, struct menu** om) {
    if (fl & MF_BYPOSITION) { if ((int)id < 0 || (int)id >= m->n) return -1; *om = m; return (int)id; }
    for (int i = 0; i < m->n; i++) { if (!m->it[i].sub && !m->it[i].sep && m->it[i].id == id) { *om = m; return i; } if (m->it[i].sub) { int r = suche(m->it[i].sub, id, fl, om); if (r >= 0) return r; } }
    return -1;
}
BOOL WINAPI w95_InsertMenuA(HMENU h, UINT pos, UINT fl, UINT_PTR id, LPCSTR t) { struct menu* m = M(h); if (!m) return FALSE; int p = -1; if (pos != (UINT)-1) { struct menu* om; int r = suche(m, pos, fl, &om); if (r >= 0 && om == m) p = r; } struct mi* i = einf(m, p); if (!i) return FALSE; setze(i, fl, id, t); geaendert(); return TRUE; }
BOOL WINAPI w95_InsertMenuW(HMENU h, UINT pos, UINT fl, UINT_PTR id, LPCWSTR t) { char b[96]; return w95_InsertMenuA(h, pos, fl, id, text_a(fl, 0, t, b, 1)); }
BOOL WINAPI w95_ModifyMenuA(HMENU h, UINT pos, UINT fl, UINT_PTR id, LPCSTR t) { struct menu* m = M(h); struct menu* om; if (!m) return FALSE; int r = suche(m, pos, fl, &om); if (r < 0) return FALSE; setze(&om->it[r], fl, id, t); geaendert(); return TRUE; }
BOOL WINAPI w95_ModifyMenuW(HMENU h, UINT pos, UINT fl, UINT_PTR id, LPCWSTR t) { char b[96]; return w95_ModifyMenuA(h, pos, fl, id, text_a(fl, 0, t, b, 1)); }
static BOOL entf(HMENU h, UINT pos, UINT fl, int zerstoeren) { struct menu* m = M(h); struct menu* om; if (!m) return FALSE; int r = suche(m, pos, fl, &om); if (r < 0) return FALSE; struct mi* i = &om->it[r];
    if (zerstoeren && i->sub) w95_DestroyMenu((HMENU)i->sub); memmove(om->it + r, om->it + r + 1, (om->n - r - 1) * sizeof *om->it); om->n--; geaendert(); return TRUE; }
BOOL WINAPI w95_DeleteMenu(HMENU h, UINT pos, UINT fl) { return entf(h, pos, fl, 1); }
BOOL WINAPI w95_RemoveMenu(HMENU h, UINT pos, UINT fl) { return entf(h, pos, fl, 0); }
int WINAPI w95_GetMenuItemCount(HMENU h) { struct menu* m = M(h); return m ? m->n : -1; }
UINT WINAPI w95_GetMenuItemID(HMENU h, int pos) { struct menu* m = M(h); if (!m || pos < 0 || pos >= m->n) return (UINT)-1; return m->it[pos].sub ? (UINT)-1 : m->it[pos].id; }
HMENU WINAPI w95_GetSubMenu(HMENU h, int pos) { struct menu* m = M(h); if (!m || pos < 0 || pos >= m->n) return 0; return (HMENU)m->it[pos].sub; }
UINT WINAPI w95_GetMenuState(HMENU h, UINT pos, UINT fl) { struct menu* m = M(h); struct menu* om; if (!m) return (UINT)-1; int r = suche(m, pos, fl, &om); if (r < 0) return (UINT)-1; struct mi* i = &om->it[r]; UINT s = i->state & (MF_GRAYED | MF_DISABLED | MF_CHECKED | MF_HILITE | MF_DEFAULT); if (i->sep) s |= MF_SEPARATOR; if (i->sub) s = (s & 0xFF) | MF_POPUP | ((UINT)i->sub->n << 8); return s; }
DWORD WINAPI w95_CheckMenuItem(HMENU h, UINT pos, UINT fl) { struct menu* m = M(h); struct menu* om; if (!m) return (DWORD)-1; int r = suche(m, pos, fl, &om); if (r < 0) return (DWORD)-1; struct mi* i = &om->it[r]; DWORD alt = (i->state & MF_CHECKED) ? MF_CHECKED : MF_UNCHECKED; if (fl & MF_CHECKED) i->state |= MF_CHECKED; else i->state &= ~(UINT)MF_CHECKED; geaendert(); return alt; }
BOOL WINAPI w95_EnableMenuItem(HMENU h, UINT pos, UINT fl) { struct menu* m = M(h); struct menu* om; if (!m) return (BOOL)-1; int r = suche(m, pos, fl, &om); if (r < 0) return (BOOL)-1; struct mi* i = &om->it[r]; BOOL alt = (i->state & (MF_GRAYED | MF_DISABLED)) ? (i->state & (MF_GRAYED | MF_DISABLED)) : MF_ENABLED; i->state &= ~(UINT)(MF_GRAYED | MF_DISABLED); i->state |= fl & (MF_GRAYED | MF_DISABLED); geaendert(); return alt; }
BOOL WINAPI w95_CheckMenuRadioItem(HMENU h, UINT a, UINT b, UINT sel, UINT fl) { struct menu* m = M(h); if (!m) return FALSE; for (UINT i = a; i <= b; i++) { struct menu* om; int r = suche(m, i, fl, &om); if (r >= 0) { if (i == sel) om->it[r].state |= MF_CHECKED; else om->it[r].state &= ~(UINT)MF_CHECKED; } } geaendert(); return TRUE; }
int WINAPI w95_GetMenuStringA(HMENU h, UINT pos, LPSTR o, int max, UINT fl) { struct menu* m = M(h); struct menu* om; if (!m) return 0; int r = suche(m, pos, fl, &om); if (r < 0) return 0; int n = (int)strlen(om->it[r].text); if (!o || max <= 0) return n; if (n > max - 1) n = max - 1; memcpy(o, om->it[r].text, n); o[n] = 0; return n; }
int WINAPI w95_GetMenuStringW(HMENU h, UINT pos, LPWSTR o, int max, UINT fl) { char b[96]; int n = w95_GetMenuStringA(h, pos, b, sizeof b, fl); if (!o || max <= 0) return n; if (n > max - 1) n = max - 1; MultiByteToWideChar(CP_ACP, 0, b, n, o, n); o[n] = 0; return n; }
BOOL WINAPI w95_SetMenuDefaultItem(HMENU h, UINT pos, UINT byp) { struct menu* m = M(h); if (!m) return FALSE; for (int i = 0; i < m->n; i++) m->it[i].state &= ~(UINT)MF_DEFAULT; struct menu* om; int r = suche(m, pos, byp ? MF_BYPOSITION : 0, &om); if (r >= 0) om->it[r].state |= MF_DEFAULT; return TRUE; }
UINT WINAPI w95_GetMenuDefaultItem(HMENU h, UINT byp, UINT fl) { struct menu* m = M(h); if (!m) return (UINT)-1; for (int i = 0; i < m->n; i++) if (m->it[i].state & MF_DEFAULT) return byp ? (UINT)i : m->it[i].id; return (UINT)-1; }
BOOL WINAPI w95_SetMenuItemBitmaps(HMENU h, UINT p, UINT f, HBITMAP a, HBITMAP b) { (void)h; (void)p; (void)f; (void)a; (void)b; return TRUE; }
BOOL WINAPI w95_SetMenuInfo(HMENU h, LPCMENUINFO i) { (void)h; (void)i; return TRUE; }
BOOL WINAPI w95_GetMenuInfo(HMENU h, LPMENUINFO i) { if (!M(h) || !i) return FALSE; i->dwStyle = 0; i->cyMax = 0; return TRUE; }
BOOL WINAPI w95_GetMenuItemRect(HWND w, HMENU h, UINT pos, LPRECT r) { (void)w; (void)h; (void)pos; if (r) memset(r, 0, sizeof *r); return FALSE; }
int WINAPI w95_MenuItemFromPoint(HWND w, HMENU h, POINT p) { (void)w; (void)h; (void)p; return -1; }
/* MENUITEMINFO */
static BOOL gmii(HMENU h, UINT pos, BOOL byp, LPMENUITEMINFOA mi, int wide) {
    struct menu* m = M(h); struct menu* om; if (!m || !mi) return FALSE; int r = suche(m, pos, byp ? MF_BYPOSITION : 0, &om); if (r < 0) return FALSE; struct mi* i = &om->it[r]; UINT f = mi->fMask;
    if (f & MIIM_STATE) mi->fState = i->state & (MF_GRAYED | MF_DISABLED | MF_CHECKED | MF_HILITE | MF_DEFAULT); if (f & MIIM_ID) mi->wID = i->id; if (f & MIIM_SUBMENU) mi->hSubMenu = (HMENU)i->sub;
    if (f & MIIM_TYPE) mi->fType = i->sep ? MFT_SEPARATOR : MFT_STRING; if (f & MIIM_FTYPE) mi->fType = i->sep ? MFT_SEPARATOR : MFT_STRING; if (f & MIIM_DATA) mi->dwItemData = i->data;
    if ((f & (MIIM_STRING | MIIM_TYPE)) && mi->dwTypeData) { int n = (int)strlen(i->text); UINT cch = mi->cch; if (wide) { if ((int)cch > 0) { int k = n < (int)cch - 1 ? n : (int)cch - 1; MultiByteToWideChar(CP_ACP, 0, i->text, k, (LPWSTR)mi->dwTypeData, k); ((LPWSTR)mi->dwTypeData)[k] = 0; mi->cch = k; } } else if ((int)cch > 0) { int k = n < (int)cch - 1 ? n : (int)cch - 1; memcpy(mi->dwTypeData, i->text, k); mi->dwTypeData[k] = 0; mi->cch = k; } }
    else if (f & (MIIM_STRING | MIIM_TYPE)) mi->cch = (UINT)strlen(i->text);
    return TRUE;
}
BOOL WINAPI w95_GetMenuItemInfoA(HMENU h, UINT p, BOOL b, LPMENUITEMINFOA mi) { return gmii(h, p, b, mi, 0); }
BOOL WINAPI w95_GetMenuItemInfoW(HMENU h, UINT p, BOOL b, LPMENUITEMINFOW mi) { return gmii(h, p, b, (LPMENUITEMINFOA)mi, 1); }
static void smii(struct mi* i, const MENUITEMINFOA* mi, int wide) {
    UINT f = mi->fMask; if (f & MIIM_STATE) i->state = (i->state & ~(UINT)(MF_GRAYED | MF_DISABLED | MF_CHECKED | MF_DEFAULT)) | (mi->fState & (MF_GRAYED | MF_DISABLED | MF_CHECKED | MF_DEFAULT));
    if (f & MIIM_ID) i->id = mi->wID; if (f & MIIM_SUBMENU) i->sub = M(mi->hSubMenu); if (f & MIIM_DATA) i->data = mi->dwItemData;
    if (f & (MIIM_TYPE | MIIM_FTYPE)) i->sep = (mi->fType & MFT_SEPARATOR) != 0;
    if ((f & (MIIM_STRING | MIIM_TYPE)) && !i->sep && mi->dwTypeData) { if (wide) w2a((LPCWSTR)mi->dwTypeData, i->text, sizeof i->text); else { strncpy(i->text, mi->dwTypeData, sizeof i->text - 1); i->text[sizeof i->text - 1] = 0; } }
}
BOOL WINAPI w95_SetMenuItemInfoA(HMENU h, UINT pos, BOOL byp, LPCMENUITEMINFOA mi) { struct menu* m = M(h); struct menu* om; if (!m || !mi) return FALSE; int r = suche(m, pos, byp ? MF_BYPOSITION : 0, &om); if (r < 0) return FALSE; smii(&om->it[r], mi, 0); geaendert(); return TRUE; }
BOOL WINAPI w95_SetMenuItemInfoW(HMENU h, UINT pos, BOOL byp, LPCMENUITEMINFOW mi) { struct menu* m = M(h); struct menu* om; if (!m || !mi) return FALSE; int r = suche(m, pos, byp ? MF_BYPOSITION : 0, &om); if (r < 0) return FALSE; smii(&om->it[r], (const MENUITEMINFOA*)mi, 1); geaendert(); return TRUE; }
static BOOL imii(HMENU h, UINT pos, BOOL byp, const MENUITEMINFOA* mi, int wide) { struct menu* m = M(h); if (!m || !mi) return FALSE; int p = -1; if (pos != (UINT)-1) { struct menu* om; int r = suche(m, pos, byp ? MF_BYPOSITION : 0, &om); if (r >= 0 && om == m) p = r; } struct mi* i = einf(m, p); if (!i) return FALSE; smii(i, mi, wide); geaendert(); return TRUE; }
BOOL WINAPI w95_InsertMenuItemA(HMENU h, UINT p, BOOL b, LPCMENUITEMINFOA mi) { return imii(h, p, b, mi, 0); }
BOOL WINAPI w95_InsertMenuItemW(HMENU h, UINT p, BOOL b, LPCMENUITEMINFOW mi) { return imii(h, p, b, (const MENUITEMINFOA*)mi, 1); }

/* ───── Fenster <-> Menue ───── */
HMENU WINAPI w95_GetMenu(HWND w) { return bar_von(w); }
BOOL WINAPI w95_SetMenu(HWND w, HMENU h) {
    if (!IsWindow(w)) return FALSE; int slot = -1; for (int i = 0; i < 64; i++) if (bar[i].w == w) { slot = i; break; }
    if (!h) { if (slot >= 0) { w95k_SetMenuBar(w, 0, 0); bar[slot].w = 0; bar[slot].m = 0; } return TRUE; }
    if (!M(h)) return FALSE; if (slot < 0) for (int i = 0; i < 64; i++) if (!bar[i].w) { slot = i; break; } if (slot < 0) return FALSE; bar[slot].w = w; bar[slot].m = h;
    struct bl o = { 0, 0, 0 }; bau_bar(&o, M(h)); BOOL r = w95k_SetMenuBar(w, o.b, o.n); free(o.b); return r;
}
BOOL WINAPI w95_DrawMenuBar(HWND w) { HMENU h = bar_von(w); if (!h) return FALSE; return w95_SetMenu(w, h); }
BOOL WINAPI w95_EndMenu(void) { return TRUE; }

/* ───── Popup ───── */
static BOOL popup_fluss(HWND w, HMENU hm, UINT fl, int x, int y, int* cmd) {
    struct menu* m = M(hm); if (!m) return FALSE; *cmd = 0;
    for (int tiefe = 0; tiefe < 8; tiefe++) {
        if (w) SendMessageA(w, WM_INITMENUPOPUP, (WPARAM)m, MAKELPARAM(0, 0));
        struct bl o = { 0, 0, 0 }; int n = m->n > 16 ? 16 : m->n; uint8_t c = (uint8_t)n; bput(&o, &c, 1);
        for (int i = 0; i < n; i++) { struct mi* it = &m->it[i]; uint8_t f = (uint8_t)(((it->state & (MF_GRAYED | MF_DISABLED)) ? 0 : 1) | (it->sep ? 4 : 0)); int32_t id = it->sub ? (int32_t)(0x7F000000 + i) : (int32_t)it->id; bput(&o, &f, 1); bput(&o, &id, 4);
            char t[110]; t[0] = 0; if (it->state & MF_CHECKED) strcpy(t, "* "); strncat(t, it->text, 96); if (it->sub) strncat(t, " >", 4); bstr(&o, t, 1); }
        w95k_PopupOpen(x, y, o.b, o.n); free(o.b); int r;
        while (!(r = w95k_PopupPoll())) Sleep(5);
        if (r < 0) return FALSE; int id = r - 1;
        if (id >= 0x7F000000 && id - 0x7F000000 < m->n && m->it[id - 0x7F000000].sub) { int k = id - 0x7F000000; m = m->it[k].sub; x += 130; y += k * 18; continue; }
        *cmd = id; return TRUE;
    }
    return FALSE;
}
BOOL WINAPI w95_TrackPopupMenu(HMENU hm, UINT fl, int x, int y, int res, HWND w, const RECT* r) {
    (void)res; (void)r; int cmd; if (!popup_fluss(w, hm, fl, x, y, &cmd)) return (fl & TPM_RETURNCMD) ? 0 : FALSE;
    if (fl & TPM_RETURNCMD) return cmd; if (w) PostMessageA(w, WM_COMMAND, MAKEWPARAM(cmd, 0), 0); return TRUE;
}
BOOL WINAPI w95_TrackPopupMenuEx(HMENU hm, UINT fl, int x, int y, HWND w, LPTPMPARAMS p) { (void)p; return w95_TrackPopupMenu(hm, fl, x, y, 0, w, 0); }

/* ───── Menue aus Ressource ───── */
static const WORD* lade_alt(const WORD* p, struct menu* m) {
    for (;;) {
        WORD fl = *p++; UINT id = 0; int popup = (fl & 0x10) != 0; if (!popup) id = *p++; char t[96]; int k = 0; while (*p && k < 95) { t[k++] = *p > 127 ? '?' : (char)*p; p++; } t[k] = 0; p++;
        struct mi* it = einf(m, -1); if (!it) return p;
        if (popup) { struct menu* sm = (struct menu*)w95_CreateMenu(); p = lade_alt(p, sm); it->sub = sm; it->id = 0; } else { it->id = id; }
        it->state = ((fl & 1) ? MF_GRAYED : 0) | ((fl & 2) ? MF_DISABLED : 0) | ((fl & 8) ? MF_CHECKED : 0); strcpy(it->text, t); if (!popup && id == 0 && fl == 0 && !t[0]) it->sep = 1;
        if (fl & 0x80) return p;
    }
}
static const WORD* lade_ex(const WORD* st, const WORD* p, struct menu* m) {
    for (;;) {
        DWORD typ = *(const DWORD*)p; p += 2; DWORD stt = *(const DWORD*)p; p += 2; DWORD id = *(const DWORD*)p; p += 2; WORD ri = *p++; char t[96]; int k = 0; while (*p && k < 95) { t[k++] = *p > 127 ? '?' : (char)*p; p++; } t[k] = 0; p++;
        uintptr_t o = ((uintptr_t)p - (uintptr_t)st + 3) & ~(uintptr_t)3; p = (const WORD*)((const uint8_t*)st + o);
        struct mi* it = einf(m, -1); if (!it) return p; strcpy(it->text, t); it->state = stt & (MF_GRAYED | MF_DISABLED | MF_CHECKED | MF_DEFAULT); it->sep = (typ & MFT_SEPARATOR) != 0; it->id = id;
        if (ri & 1) { p += 2; struct menu* sm = (struct menu*)w95_CreateMenu(); p = lade_ex(st, p, sm); it->sub = sm; it->id = 0; }
        if (ri & 0x80) return p;
    }
}
HMENU WINAPI w95_LoadMenuIndirectA(const void* t) { const WORD* p = (const WORD*)t; struct menu* m = (struct menu*)w95_CreateMenu(); if (!m) return 0;
    if (p[0] == 1) { const WORD* it = (const WORD*)((const uint8_t*)p + 4 + p[1]); lade_ex(p, it, m); } else { const WORD* it = (const WORD*)((const uint8_t*)p + 4 + p[1]); lade_alt(it, m); } return (HMENU)m; }
HMENU WINAPI w95_LoadMenuIndirectW(const void* t) { return w95_LoadMenuIndirectA(t); }
HMENU WINAPI w95_LoadMenuA(HINSTANCE i, LPCSTR n) { HRSRC r = FindResourceA(i, n, (LPCSTR)(uintptr_t)RT_MENU); if (!r) return 0; return w95_LoadMenuIndirectA(LockResource(LoadResource(i, r))); }
HMENU WINAPI w95_LoadMenuW(HINSTANCE i, LPCWSTR n) { HRSRC r = FindResourceW(i, n, (LPCWSTR)(uintptr_t)RT_MENU); if (!r) return 0; return w95_LoadMenuIndirectA(LockResource(LoadResource(i, r))); }

/* ───── Tastenkuerzel ───── */
struct acc { int n; ACCEL a[1]; };
HACCEL WINAPI w95_CreateAcceleratorTableA(LPACCEL a, int n) { if (n <= 0 || !a) return 0; struct acc* t = malloc(sizeof(struct acc) + n * sizeof(ACCEL)); if (!t) return 0; t->n = n; memcpy(t->a, a, n * sizeof(ACCEL)); return (HACCEL)t; }
HACCEL WINAPI w95_CreateAcceleratorTableW(LPACCEL a, int n) { return w95_CreateAcceleratorTableA(a, n); }
BOOL WINAPI w95_DestroyAcceleratorTable(HACCEL h) { free(h); return TRUE; }
int WINAPI w95_CopyAcceleratorTableA(HACCEL h, LPACCEL o, int n) { struct acc* t = (struct acc*)h; if (!t) return 0; if (!o) return t->n; if (n > t->n) n = t->n; memcpy(o, t->a, n * sizeof(ACCEL)); return n; }
int WINAPI w95_CopyAcceleratorTableW(HACCEL h, LPACCEL o, int n) { return w95_CopyAcceleratorTableA(h, o, n); }
static HACCEL lade_acc(HINSTANCE i, const void* n, int wide) {
    HRSRC r = wide ? FindResourceW(i, (LPCWSTR)n, (LPCWSTR)(uintptr_t)RT_ACCELERATOR) : FindResourceA(i, (LPCSTR)n, (LPCSTR)(uintptr_t)RT_ACCELERATOR); if (!r) return 0;
    const uint8_t* p = LockResource(LoadResource(i, r)); int sz = (int)SizeofResource(i, r) / 8; ACCEL* a = malloc(sz * sizeof *a); if (!a) return 0; int k = 0;
    for (int e = 0; e < sz; e++) { uint8_t fl = p[e * 8]; a[k].fVirt = fl & 0x7F; a[k].key = *(const WORD*)(p + e * 8 + 2); a[k].cmd = *(const WORD*)(p + e * 8 + 4); k++; if (fl & 0x80) break; }
    HACCEL h = w95_CreateAcceleratorTableA(a, k); free(a); return h;
}
HACCEL WINAPI w95_LoadAcceleratorsA(HINSTANCE i, LPCSTR n) { return lade_acc(i, n, 0); }
HACCEL WINAPI w95_LoadAcceleratorsW(HINSTANCE i, LPCWSTR n) { return lade_acc(i, n, 1); }
static int acc_pruefen(HWND w, HACCEL h, LPMSG m) {
    struct acc* t = (struct acc*)h; if (!t || !m) return 0; int ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0, shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    for (int i = 0; i < t->n; i++) { ACCEL* a = &t->a[i];
        if ((m->message == WM_KEYDOWN || m->message == WM_SYSKEYDOWN) && (a->fVirt & FVIRTKEY)) { if (m->wParam != a->key) continue; if (!!(a->fVirt & FCONTROL) != ctrl || !!(a->fVirt & FSHIFT) != shift || (a->fVirt & FALT)) continue; }
        else if (m->message == WM_CHAR && !(a->fVirt & FVIRTKEY)) { WPARAM want = a->key; if (a->fVirt & FCONTROL) { char k = (char)a->key; if (k >= 'a' && k <= 'z') k -= 32; if (k >= 'A' && k <= 'Z') want = (WPARAM)(k - 'A' + 1); else continue; } if (m->wParam != want) continue; }
        else continue;
        SendMessageA(w, WM_COMMAND, MAKEWPARAM(a->cmd, 1), 0); return 1; }
    return 0;
}
int WINAPI w95_TranslateAcceleratorA(HWND w, HACCEL h, LPMSG m) { return acc_pruefen(w, h, m); }
int WINAPI w95_TranslateAcceleratorW(HWND w, HACCEL h, LPMSG m) { return acc_pruefen(w, h, m); }
