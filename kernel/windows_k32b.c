/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Windows-Laufzeit: weitere kernel32-/ntdll-Funktionen (Stufe 2d) — Dateizuordnung, Handles kopieren, Timer, Meldungstexte,
 * SLists, Nt*File, Zufall. Alle Aufrufe laufen unter der grossen Kernel-Sperre. */
#include "windows_abi.h"
#include "task.h"
#include "vfs.h"
#include "timer.h"
#include "string.h"
#include "serial.h"
#include "smp_lock.h"
#include "pmm.h"
#include "heap.h"
#include "userspace.h"
#include "http.h"
#include "netdev.h"

#define PG 4096ULL
#define ERR_FILE 2
#define ERR_PATH 3
#define ERR_FEXISTS 80
#define ERR_ACCESS 5
#define ERR_HANDLE 6
#define ERR_NOMEM 8
#define ERR_NOTSUPP 50
#define ERR_PARAM 87
#define ERR_BUFFER 122
#define ERR_NOTIMPL 120
#define INVALID_H ((uint64_t)-1)
#define A(n) { #n, f_##n, 0 }
#define AL(n, fn) { #n, fn, 0 }
static int wl(struct w_proz* w, uint64_t p, uint64_t n) { return w_uok(w, p, n); }

/* Windows-Pfad zu einem Datei-Handle (aus dem Host-Pfad): private C:\ oder Laufwerk Z: */
int w_datei_pfad_win(struct w_proz* w, struct w_h* h, char* out, int max) {
    const char* hp = h->pfad; int o = 0; const char* rest = 0; char lw = 'C';
    int wl_ = 0; while (w->wurzel[wl_]) wl_++;
    if (wl_ && !strncmp(hp, w->wurzel, (size_t)wl_)) { rest = hp + wl_; lw = 'C'; }
    else if (hp[0] == 'C' && hp[1] == ':') { rest = hp + 2; lw = w_dotnet_gemeinsam(rest) ? 'C' : 'Z'; }   /* gemeinsame .NET-Laufzeit heisst im Programm C:\\Program Files\\dotnet */
    else { rest = hp; lw = 'Z'; }
    if (max < 8) return -1;
    out[o++] = lw; out[o++] = ':';
    if (!*rest) out[o++] = '\\';
    for (; *rest && o < max - 1; rest++) out[o++] = *rest == '/' ? '\\' : *rest;
    out[o] = 0; return o;
}

/* ───── Zeichenketten ───── */
static uint16_t gross(uint16_t c) { return (c >= 'a' && c <= 'z') ? (uint16_t)(c - 32) : (c >= 0xE0 && c <= 0xFE && c != 0xF7) ? (uint16_t)(c - 32) : c; }
static uint64_t f_CompareStringOrdinal(struct w_proz* w, struct interrupt_frame* f) {
    const uint16_t* a = (const uint16_t*)P1; const uint16_t* b = (const uint16_t*)P3; int64_t na = (int32_t)P2, nb = (int32_t)P4; int ic = (int)(*(uint32_t*)(f->rsp + 0x28));
    if (!a || !b) { w_fehler(w, ERR_PARAM); return 0; }
    if (na < 0) { na = 0; while (w_uok(w, P1 + (uint64_t)na * 2, 2) && a[na]) na++; }
    if (nb < 0) { nb = 0; while (w_uok(w, P3 + (uint64_t)nb * 2, 2) && b[nb]) nb++; }
    if (!w_uok(w, P1, (uint64_t)na * 2) || !w_uok(w, P3, (uint64_t)nb * 2)) { w_fehler(w, ERR_PARAM); return 0; }
    for (int64_t i = 0; i < na && i < nb; i++) { uint16_t x = a[i], y = b[i]; if (ic) { x = gross(x); y = gross(y); } if (x != y) return x < y ? 1 : 3; }
    return na == nb ? 2 : na < nb ? 1 : 3;
}

/* ───── Dateizuordnung ───── */
/* ───── Gemeinsame Abschnitte ─────
 * CreateFileMapping ohne Datei (Auslagerungsdatei) legt einen Abschnitt an, dem seine Seiten gehoeren (wie memfd in
 * linux_abi.c). Jede Ansicht - auch in anderen Prozessen ueber vererbte Handles - blendet DIESELBEN physischen Seiten mit
 * PAGE_GEMEINSAM ein (nicht mit dem Adressraum freigegeben). Vorher war jede Ansicht eine eigene Kopie: Chromium gibt
 * Kindprozessen Daten ueber gemeinsamen Speicher mit (Feldversuche, Mojo). Der Abschnitt lebt, solange ein Handle oder eine
 * Ansicht darauf zeigt. Abschnitte mit Datei bleiben Kopien der Datei (Schreiben in die Ansicht erreicht die Datei nicht). */
#define W_MAXSEK 512
static struct sek { int refs; uint64_t groesse, npg; uint64_t* pg; } sek_tab[W_MAXSEK];
static struct sek* sek_von(struct w_h* h) { int i = (int)h->besitzer - 1; return (h->typ == WH_MAP && h->fd < 0 && i >= 0 && i < W_MAXSEK && sek_tab[i].refs > 0) ? &sek_tab[i] : 0; }
static void sek_ref_los(int i) {
    struct sek* s = &sek_tab[i]; if (s->refs <= 0 || --s->refs > 0) return;
    for (uint64_t k = 0; k < s->npg; k++) if (s->pg[k]) pmm_free_page((void*)s->pg[k]);
    if (s->pg) kfree(s->pg);
    memset(s, 0, sizeof *s);
}
static uint64_t sek_seite(struct sek* s, uint64_t k) {
    if (k >= s->npg) return 0;
    if (!s->pg[k]) { uint64_t ph = (uint64_t)pmm_alloc_page(); if (!ph) return 0; memset((void*)ph, 0, PG); s->pg[k] = ph; }
    return s->pg[k];
}
static int sek_neu(uint64_t groesse) {
    for (int i = 0; i < W_MAXSEK; i++) if (sek_tab[i].refs <= 0) {
        uint64_t npg = (groesse + PG - 1) / PG; uint64_t* pg = kmalloc(npg * 8); if (!pg) return -1;
        memset(pg, 0, npg * 8); sek_tab[i].refs = 1; sek_tab[i].groesse = groesse; sek_tab[i].npg = npg; sek_tab[i].pg = pg; return i;
    }
    return -1;
}
void w_sek_dup(struct w_h* h) { struct sek* s = sek_von(h); if (s) s->refs++; }
void w_sek_los(struct w_h* h) { if (sek_von(h)) sek_ref_los((int)h->besitzer - 1); h->besitzer = 0; }
int w_view_finden(struct w_proz* w, uint64_t a) { for (int i = 0; i < W_MAXVIEW; i++) if (w->view[i].addr && a >= w->view[i].addr && a < w->view[i].addr + ((w->view[i].groesse + PG - 1) & ~(PG - 1))) return i; return -1; }
void w_sek_prozessende(struct w_proz* w) { for (int i = 0; i < W_MAXVIEW; i++) if (w->view[i].addr && w->view[i].sek) { sek_ref_los(w->view[i].sek - 1); w->view[i].sek = 0; } }
static uint64_t mapping_neu(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* src = P1 == INVALID_H ? 0 : w_h_hol(w, P1);
    uint64_t size = ((uint64_t)(uint32_t)P4 << 32) | (uint32_t)P5;   /* (hFile, sa, Schutz, dwMaximumSizeHigh, dwMaximumSizeLow, Name): vorher aus dem 5./6. Argument gelesen - Groesse * 2^32 */
    uint32_t prot = (uint32_t)P3;
    if (P1 != INVALID_H && (!src || src->typ != WH_DATEI)) { w_fehler(w, ERR_HANDLE); return 0; }
    int fd = -1;
    if (src) {
        fd = vfs_open(src->pfad); if (fd < 0) { w_fehler(w, ERR_FILE); return 0; }
        if (!size) size = (uint64_t)vfs_groesse(fd);
    } else if (!size) { w_fehler(w, ERR_PARAM); return 0; }
    int i = w_h_neu(w, WH_MAP); if (i < 0) { if (fd >= 0) vfs_close(fd); w_fehler(w, 4); return 0; }
    w->h[i].fd = fd; w->h[i].zaehler = (int)size; w->h[i].zugriff = prot; w->h[i].maximum = src ? 1 : 0;
    w->h[i].rechte = (prot & 0x44) ? 0xF001Fu : 0xF000Du;   /* PAGE_READWRITE/EXECUTE_READWRITE: SECTION_ALL_ACCESS, sonst ohne FILE_MAP_WRITE */
    if (!src) { int s = sek_neu(size); if (s < 0) { w->h[i].typ = WH_FREI; w_fehler(w, 8); return 0; } w->h[i].besitzer = (uint32_t)s + 1; }
    w->h[i].erben = w_sa_erben(w, P2);
    return w_h_wert(i);
}
static uint64_t f_CreateFileMappingW(struct w_proz* w, struct interrupt_frame* f) { return mapping_neu(w, f); }
static uint64_t f_MapViewOfFile(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* h = w_h_hol(w, P1); if (!h || h->typ != WH_MAP) { w_fehler(w, ERR_HANDLE); return 0; }
    uint64_t off = (P3 << 32) | (uint32_t)P4, groesse = P5; uint64_t total = (uint64_t)(uint32_t)h->zaehler;
    if (off > total) { w_fehler(w, ERR_PARAM); return 0; }
    if (!groesse) groesse = total - off;
    if (!groesse) { w_fehler(w, ERR_PARAM); return 0; }
    int slot = -1; for (int i = 0; i < W_MAXVIEW; i++) if (!w->view[i].addr) { slot = i; break; }
    if (slot < 0) { w_fehler(w, ERR_NOMEM); return 0; }
    uint64_t a = w_varreserve(w, groesse); if (!a) { w_fehler(w, ERR_NOMEM); return 0; }
    if (h->rechte && (P2 & 2) && !(h->rechte & 2)) { w_seiten_frei(w, a, groesse); w_fehler(w, ERR_ACCESS); return 0; }   /* FILE_MAP_WRITE ohne Recht */
    struct sek* s = sek_von(h);
    if (s) {   /* gemeinsamer Abschnitt: dessen Seiten einblenden */
        uint64_t fl = PAGE_USER | PAGE_NX | PAGE_GEMEINSAM | ((P2 & 2) ? PAGE_WRITABLE : 0);   /* FILE_MAP_WRITE */
        for (uint64_t k = 0; k * PG < groesse; k++) {
            uint64_t ph = sek_seite(s, off / PG + k);
            if (!ph) { w_seiten_frei(w, a, k * PG); w_fehler(w, ERR_NOMEM); return 0; }
            userspace_map_page(w->pml4, a + k * PG, ph, fl);
        }
        s->refs++;
        w->view[slot].sek = (int)h->besitzer;
    } else if (h->fd >= 0) {
        vfs_seek(h->fd, (int64_t)off, VFS_SEEK_SET);
        uint64_t done = 0; uint64_t want = groesse; if (off + want > total) want = total - off;
        while (done < want) { uint64_t k = want - done; if (k > 16384) k = 16384; int r = vfs_read(h->fd, (char*)(a + done), (size_t)k); if (r <= 0) break; done += (uint64_t)r; }
    }
    if (!s) w->view[slot].sek = 0;
    w->view[slot].addr = a; w->view[slot].groesse = groesse; w->view[slot].off = off; w->view[slot].h = (int)(h - w->h);
    return a;
}
static uint64_t f_UnmapViewOfFile(struct w_proz* w, struct interrupt_frame* f) {
    for (int i = 0; i < W_MAXVIEW; i++) if (w->view[i].addr && w->view[i].addr == P1) {
        w_seiten_frei(w, w->view[i].addr, w->view[i].groesse);   /* PAGE_GEMEINSAM-Seiten bleiben dem Abschnitt */
        if (w->view[i].sek) { sek_ref_los(w->view[i].sek - 1); w->view[i].sek = 0; }
        w->view[i].addr = 0; return 1;
    }
    w_fehler(w, 998); return 0;
}
static uint64_t f_FlushViewOfFile(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 1; }
/* NtQueryObject(h, Klasse, Puffer, Laenge, *RueckLaenge): ObjectBasicInformation (0) und ObjectTypeInformation (2) mit den
 * Windows-Typnamen. Chromium prueft damit, dass ein uebergebenes Handle wirklich ein Abschnitt ("Section") ist - vorher
 * meldete die Hilfs-DLL immer "nicht vorhanden" und jedes Feldversuchs-Handle galt im Kindprozess als ungueltig. */
static const char* typname(struct w_proz* w, uint64_t hv) {
    if (w_eigener_proz(w, hv)) return "Process";
    if (hv == (uint64_t)-2) return "Thread";
    struct w_h* h = w_h_hol(w, hv); if (!h) return 0;
    switch (h->typ) {
    case WH_STDIN: case WH_STDOUT: case WH_STDERR: case WH_DATEI: case WH_VERZ: case WH_PIPE_R: case WH_PIPE_W: case WH_NPIPE: case WH_SOCK: return "File";
    case WH_EREIGNIS: return "Event";
    case WH_THREAD: return "Thread";
    case WH_MUTEX: return "Mutant";
    case WH_SEM: return "Semaphore";
    case WH_MAP: return "Section";
    case WH_TIMER: return "Timer";
    case WH_KEY: return "Key";
    case WH_PROC: return "Process";
    case WH_IOCP: return "IoCompletion";
    case WH_FIND: return "File";
    default: return "Token";   /* WH_PSEUDO: Prozess-Token u. ae. */
    }
}
/* Zugriffsrechte eines Duplikats. Ohne DUPLICATE_SAME_ACCESS (2) gilt der angeforderte Zugriff (generische Rechte nach Art
 * des Objekts aufgeloest); mehr als das Quell-Handle hat, wird wie unter Windows abgelehnt. Chromium prueft so, dass ein
 * schreibgeschuetzter Abschnitt oder eine nur lesbare Datei im Kindprozess nicht beschreibbar wird. */
static int dup_rechte(struct w_h* h, uint32_t opt, uint32_t wunsch, uint32_t* r) {
    *r = h->rechte;
    if (!h->rechte || (opt & 2)) return 0;
    if (h->typ == WH_MAP) {
        if (wunsch & 0x80000000u) wunsch |= 0x5; if (wunsch & 0x40000000u) wunsch |= 0x2; if (wunsch & 0x20000000u) wunsch |= 0x8; if (wunsch & 0x10000000u) wunsch |= 0xF001F;
        wunsch &= 0x0FFFFFFFu;
        if (wunsch & ~h->rechte & 0xFFFFu) return -1;
        *r = wunsch; return 0;
    }
    if (h->typ == WH_DATEI) {
        wunsch = w_datei_rechte(wunsch);
        if (wunsch & ~h->rechte & 0x000F01FFu) return -1;
        *r = wunsch; return 0;
    }
    return 0;
}
static uint64_t f_NtQueryObject(struct w_proz* w, struct interrupt_frame* f) {
    uint32_t len = (uint32_t)P4; uint64_t buf = P3;
    if (P1 == 0) return 0xC0000008u;
    const char* t = typname(w, P1); if (!t) return 0xC0000008u;   /* STATUS_INVALID_HANDLE */
    if (P2 == 0) {   /* ObjectBasicInformation: 56 Byte */
        if (P5 && wl(w, P5, 4)) *(uint32_t*)P5 = 56;
        if (len < 56 || !wl(w, buf, 56)) return 0xC0000004u;
        memset((void*)buf, 0, 56);
        struct w_h* h = w_h_hol(w, P1);
        *(uint32_t*)(buf + 4) = (h && h->rechte) ? h->rechte : 0x001F0003u;   /* GrantedAccess */
        *(uint32_t*)(buf + 8) = 1; *(uint32_t*)(buf + 12) = 1;              /* HandleCount, PointerCount */
        return 0;
    }
    if (P2 == 2) {   /* ObjectTypeInformation: UNICODE_STRING TypeName, ULONG Reserved[22], dahinter der Name */
        int n = (int)strlen(t); uint32_t kopf = w->pe32 ? 96 : 104, ges = kopf + (uint32_t)(n + 1) * 2;
        if (P5 && wl(w, P5, 4)) *(uint32_t*)P5 = ges;
        if (len < ges || !wl(w, buf, ges)) return 0xC0000004u;   /* STATUS_INFO_LENGTH_MISMATCH */
        memset((void*)buf, 0, ges);
        *(uint16_t*)buf = (uint16_t)(n * 2); *(uint16_t*)(buf + 2) = (uint16_t)((n + 1) * 2);
        if (w->pe32) *(uint32_t*)(buf + 4) = (uint32_t)(buf + kopf); else *(uint64_t*)(buf + 8) = buf + kopf;
        for (int i = 0; i < n; i++) ((uint16_t*)(buf + kopf))[i] = (uint8_t)t[i];
        return 0;
    }
    if (P2 == 1) {   /* ObjectNameInformation: unbenannt (leerer Name) */
        uint32_t g = w->pe32 ? 8 : 16;
        if (P5 && wl(w, P5, 4)) *(uint32_t*)P5 = g;
        if (len < g || !wl(w, buf, g)) return 0xC0000004u;
        memset((void*)buf, 0, g); return 0;
    }
    return 0xC0000003u;   /* STATUS_INVALID_INFO_CLASS */
}
/* NtQuerySection(h, Klasse, Puffer, Laenge, *RueckLaenge): nur SectionBasicInformation (Groesse; Chromium prueft damit
 * gemeinsamen Speicher). Abbilder (SEC_IMAGE) gibt es nicht. */
static uint64_t f_NtQuerySection(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* h = w_h_hol(w, P1); if (!h || h->typ != WH_MAP) return 0xC0000008u;   /* STATUS_INVALID_HANDLE */
    if (P2 == 1) return 0xC0000049u;                                                   /* STATUS_SECTION_NOT_IMAGE */
    if (P2 != 0) return 0xC0000003u;                                                   /* STATUS_INVALID_INFO_CLASS */
    uint64_t n = w->pe32 ? 16 : 24;
    if ((uint32_t)P4 < n || !wl(w, P3, n)) return 0xC0000004u;                         /* STATUS_INFO_LENGTH_MISMATCH */
    memset((void*)P3, 0, n);
    *(uint32_t*)(P3 + (w->pe32 ? 4 : 8)) = h->fd >= 0 ? 0x1000000u : 0x8000000u;       /* SEC_FILE / SEC_COMMIT */
    *(uint64_t*)(P3 + (w->pe32 ? 8 : 16)) = (uint64_t)(uint32_t)h->zaehler;
    if (P5 && wl(w, P5, 4)) *(uint32_t*)P5 = (uint32_t)n;
    return 0;
}

/* ───── Handles kopieren ───── */
static uint64_t f_DuplicateHandle(struct w_proz* w, struct interrupt_frame* f) {
    /* 32-Bit-Programme uebergeben Pseudo-Handles als 0xFFFFFFFF/0xFFFFFFFE und erwarten 4 Byte zurueck (vorher: Fehler ->
     * winpthreads rief abort(), z. B. jq beim Beenden) */
    uint64_t p1 = w->pe32 ? (uint64_t)(int64_t)(int32_t)P1 : P1, p3 = w->pe32 ? (uint64_t)(int64_t)(int32_t)P3 : P3;
    uint64_t src = w->pe32 ? (uint64_t)(int64_t)(int32_t)P2 : P2;
    int zg = w->pe32 ? 4 : 8;
    if (p1 != (uint64_t)-1 || p3 != (uint64_t)-1) {   /* zwischen Prozessen (Chromium: Ereignisse/gemeinsamer Speicher an Kindprozesse) */
        struct w_proz* qp = w_proz_von_handle(w, p1), *zp = w_proz_von_handle(w, p3);
        if (!qp || (!zp && !((uint32_t)P7 & 1))) { w_fehler(w, ERR_HANDLE); return 0; }
        if (src == (uint64_t)-1 || src == (uint64_t)-2) { w_fehler(w, ERR_NOTSUPP); return 0; }   /* Pseudo-Handles des Quellprozesses */
        struct w_h* h = w_h_hol(qp, src); if (!h) { w_fehler(w, ERR_HANDLE); return 0; }
        int k = (int)(h - qp->h); uint64_t ziel = 0;
        if (zp) {
            uint32_t r; if (dup_rechte(h, (uint32_t)P7, (uint32_t)P5, &r) < 0) { w_fehler(w, ERR_ACCESS); return 0; }
            int z = w_h_neu(zp, h->typ); if (z < 0) { w_fehler(w, 4); return 0; }
            if (w_handle_uebertragen(qp, k, zp, z) != 0) { zp->h[z].typ = WH_FREI; w_fehler(w, ERR_NOTSUPP); return 0; }
            zp->h[z].rechte = r; zp->h[z].erben = (uint32_t)P6 != 0;
            ziel = w_h_wert(z);
        }
        if (((uint32_t)P7 & 1) && k >= 4) w_datei_schliessen(qp, k);   /* DUPLICATE_CLOSE_SOURCE */
        if (P4 && wl(w, P4, (uint64_t)zg)) { if (zg == 4) *(uint32_t*)P4 = (uint32_t)ziel; else *(uint64_t*)P4 = ziel; }
        w_fehler(w, 0); return 1;
    }
    uint64_t neu;
    if (src == (uint64_t)-2) {   /* aktueller Thread: echtes Handle auf ihn */
        int n = w_h_neu(w, WH_THREAD); if (n < 0) { w_fehler(w, 4); return 0; }
        w->h[n].fd = -1;
        for (int i = 0; i < W_MAXTHR; i++) if (w->thr[i].benutzt && !w->thr[i].fertig && w->thr[i].tid == w_tid_aktuell()) w->h[n].fd = i;
        neu = w_h_wert(n);
    } else if (src == (uint64_t)-1) {   /* aktueller Prozess: echtes Handle wie unter Windows (vorher blieb es -1 -> Chromium-CHECK) */
        neu = w_eigener_proz_handle(w); if (!neu) { w_fehler(w, 4); return 0; }
    } else {
        struct w_h* h = w_h_hol(w, src); if (!h) { w_fehler(w, ERR_HANDLE); return 0; }
        int idx = (int)(h - w->h);
        if (idx >= 1 && idx <= 3) neu = src;
        else {
            /* Abschnitte: ohne DUPLICATE_SAME_ACCESS (2) gilt der angeforderte Zugriff; mehr als das Quell-Handle erlaubt, wird
             * wie unter Windows abgelehnt (Chromium prueft so, dass ein schreibgeschuetztes Handle nicht beschreibbar wird) */
            uint32_t r; if (dup_rechte(h, (uint32_t)P7, (uint32_t)P5, &r) < 0) { w_fehler(w, ERR_ACCESS); return 0; }
            int n = w_h_neu(w, h->typ); if (n < 0) { w_fehler(w, 4); return 0; }
            w->h[n] = *h; w->h[n].rechte = r; w_obj_dup(h);
            neu = w_h_wert(n);
        }
    }
    { struct w_h* nh = w_h_hol(w, neu); if (nh && neu != src) nh->erben = (uint32_t)P6 != 0; }   /* bInheritHandle */
    if (((uint32_t)P7 & 1) && neu != src) { struct w_h* q = w_h_hol(w, src); if (q) { int k = (int)(q - w->h); if (k >= 4) w_datei_schliessen(w, k); } }   /* DUPLICATE_CLOSE_SOURCE */
    if (P4 && wl(w, P4, (uint64_t)zg)) { if (zg == 4) *(uint32_t*)P4 = (uint32_t)neu; else *(uint64_t*)P4 = neu; }
    return 1;
}
static uint64_t f_GetFinalPathNameByHandleW(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* h = w_h_hol(w, P1); if (!h || (h->typ != WH_DATEI && h->typ != WH_VERZ)) { w_fehler(w, ERR_HANDLE); return 0; }
    char t[320]; int n = w_datei_pfad_win(w, h, t + 4, (int)sizeof t - 4); if (n < 0) { w_fehler(w, ERR_PARAM); return 0; }
    memcpy(t, "\\\\?\\", 4); n += 4;
    if (P3 < (uint64_t)n + 1) return (uint64_t)n + 1;
    if (!wl(w, P2, (uint64_t)(n + 1) * 2)) { w_fehler(w, ERR_PARAM); return 0; }
    w_a2w(t, n, (uint16_t*)P2, n + 1); ((uint16_t*)P2)[n] = 0; return (uint64_t)n;
}
static uint64_t f_GetFileInformationByHandleEx(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* h = w_h_hol(w, P1); if (!h) { w_fehler(w, ERR_HANDLE); return 0; }
    uint32_t cls = (uint32_t)P2; uint64_t buf = P3, len = (uint32_t)P4;
    int64_t sz = 0; if (h->typ == WH_DATEI && h->fd >= 0) sz = vfs_groesse(h->fd);
    uint32_t attr = h->typ == WH_VERZ ? 0x10u : 0x80u;
    switch (cls) {
    case 0: /* FileBasicInfo */ if (len < 40 || !wl(w, buf, 40)) break; memset((void*)buf, 0, 40); { uint64_t t = w_handle_filetime(h); for (int i = 0; i < 4; i++) ((uint64_t*)buf)[i] = t; } *(uint32_t*)(buf + 32) = attr; return 1;
    case 1: /* FileStandardInfo */ if (len < 24 || !wl(w, buf, 24)) break; memset((void*)buf, 0, 24); *(int64_t*)buf = sz; *(int64_t*)(buf + 8) = sz; *(uint32_t*)(buf + 16) = 1; *(uint8_t*)(buf + 21) = h->typ == WH_VERZ; return 1;
    case 9: /* FileAttributeTagInfo */ if (len < 8 || !wl(w, buf, 8)) break; *(uint32_t*)buf = attr; *(uint32_t*)(buf + 4) = 0; return 1;
    case 2: if (h->typ == WH_NPIPE) { /* FileNameInfo einer Pipe: "\name" */ char t[100]; t[0] = '\\'; int n = w_npipe_name(h, t + 1, (int)sizeof t - 1); if (n < 0) break; n++;
                if (len < 4 + (uint64_t)n * 2 || !wl(w, buf, 4 + (uint64_t)n * 2)) { w_fehler(w, ERR_BUFFER); return 0; } *(uint32_t*)buf = (uint32_t)n * 2; w_a2w(t, n, (uint16_t*)(buf + 4), n); return 1; }
            { /* FileNameInfo */ char t[300]; int n = w_datei_pfad_win(w, h, t, sizeof t); if (n < 3) break; if (len < 4 + (uint64_t)(n - 2) * 2 || !wl(w, buf, 4 + (uint64_t)(n - 2) * 2)) { w_fehler(w, ERR_BUFFER); return 0; } *(uint32_t*)buf = (uint32_t)(n - 2) * 2; w_a2w(t + 2, n - 2, (uint16_t*)(buf + 4), n - 2); return 1; }
    default: break;
    }
    w_fehler(w, ERR_PARAM); return 0;
}
static uint64_t f_SetFileInformationByHandle(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* h = w_h_hol(w, P1); if (!h) { w_fehler(w, ERR_HANDLE); return 0; }
    uint32_t cls = (uint32_t)P2; uint64_t b = P3; uint32_t n = (uint32_t)P4;
    if (cls == 5) return 1;   /* FileAllocationInfo: Platz wird beim Schreiben belegt */
    if (cls == 0) {   /* FileBasicInfo: Erstellt, Zugriff, Geaendert, Change (je 8 Byte), Attribute (4) */
        if (n < 36 || !wl(w, b, 36) || !h->pfad[0]) { w_fehler(w, ERR_PARAM); return 0; }
        uint32_t t[3] = { 0, 0, 0 };
        for (int i = 0; i < 3; i++) { int64_t ft = *(int64_t*)(b + i * 8); if (ft > 0) t[i] = w_filetime_zu_fat((uint64_t)ft); }
        if ((t[0] || t[1] || t[2]) && vfs_zeiten_setzen(h->pfad, t[2], t[0], t[1]) != 0) { w_fehler(w, ERR_ACCESS); return 0; }
        uint32_t a = *(uint32_t*)(b + 32);
        if (a && vfs_attribute_setzen(h->pfad, (uint8_t)(a & 0x27)) != 0) { w_fehler(w, ERR_ACCESS); return 0; }
        return 1;
    }
    if (cls == 4) {   /* FileDispositionInfo: BOOLEAN DeleteFile -> beim Schliessen loeschen */
        if (n < 1 || !wl(w, b, 1)) { w_fehler(w, ERR_PARAM); return 0; }
        h->loeschen = *(uint8_t*)b != 0; return 1;
    }
    if (cls == 6) {   /* FileEndOfFileInfo: LARGE_INTEGER */
        if (n < 8 || !wl(w, b, 8) || h->typ != WH_DATEI || h->fd < 0) { w_fehler(w, ERR_PARAM); return 0; }
        int64_t neu = *(int64_t*)b;
        if (neu < 0 || vfs_groesse_setzen(h->fd, (uint64_t)neu) != 0) { w_fehler(w, 112); return 0; }
        return 1;
    }
    if (cls == 3) {   /* FileRenameInfo: ReplaceIfExists, RootDirectory, FileNameLength, FileName (x64: 0/8/16/20, 32 Bit: 0/4/8/12) */
        uint32_t o_len = w->pe32 ? 8 : 16, o_name = w->pe32 ? 12 : 20;
        if (n < o_name || !wl(w, b, o_name) || !h->pfad[0]) { w_fehler(w, ERR_PARAM); return 0; }
        uint32_t nl = *(uint32_t*)(b + o_len);
        if (nl > 520 || !wl(w, b + o_name, nl)) { w_fehler(w, ERR_PARAM); return 0; }
        char win[300]; int k = 0;
        for (uint32_t i = 0; i < nl / 2 && k < (int)sizeof win - 1; i++) { uint16_t c = *(uint16_t*)(b + o_name + i * 2); win[k++] = c < 256 ? (char)c : '_'; }
        win[k] = 0;
        char ziel[300]; int r = w_pfad(w, win, ziel, sizeof ziel, 0);
        if (r != 0) { w_fehler(w, r == -3 ? ERR_ACCESS : ERR_PATH); return 0; }
        if (vfs_exists(ziel)) { if (!*(uint8_t*)b) { w_fehler(w, ERR_FEXISTS); return 0; } vfs_delete(ziel); }
        if (vfs_verschieben(h->pfad, ziel) != 0) { w_fehler(w, ERR_ACCESS); return 0; }
        if (h->typ == WH_DATEI && h->fd >= 0) vfs_pfad_setzen(h->fd, ziel);
        { int i = 0; for (; ziel[i] && i < (int)sizeof h->pfad - 1; i++) h->pfad[i] = ziel[i]; h->pfad[i] = 0; }
        return 1;
    }
    w_fehler(w, ERR_NOTSUPP); return 0;
}
static uint64_t f_ReadFileEx(struct w_proz* w, struct interrupt_frame* f) { w_fehler(w, ERR_NOTSUPP); return 0; }
static uint64_t f_WriteFileEx(struct w_proz* w, struct interrupt_frame* f) { w_fehler(w, ERR_NOTSUPP); return 0; }

/* ───── Prozesse (noch nicht) ───── */
static uint64_t f_InitializeProcThreadAttributeList(struct w_proz* w, struct interrupt_frame* f) {
    /* Groesse wie unter Windows: Kopf + je Attribut ein Eintrag. Ohne Liste (Groessenabfrage) immer FALSE mit
     * ERROR_INSUFFICIENT_BUFFER, auch bei 0 Attributen - Go (os/exec) wertet ein TRUE hier als Fehler. */
    /* (Liste, Anzahl, Flags, *Groesse): die Groesse steht im VIERTEN Parameter. Vorher wurde sie in die Flags (P3, immer 0)
     * geschrieben - der Aufrufer bekam keine Groesse, legte zu wenig Speicher an und das Nullen der Liste ueberschrieb das
     * Ende des Heap-Blocks (Chromium/crashpad: PartitionAlloc meldete "double free or corruption"). */
    uint64_t gr = 48 + 32 * (P2 & 0xFFFF), zg = w->pe32 ? 4 : 8;
    if (!P4 || !wl(w, P4, zg)) { w_fehler(w, ERR_PARAM); return 0; }
    uint64_t hat = w->pe32 ? *(uint32_t*)P4 : *(uint64_t*)P4;
    if (w->pe32) *(uint32_t*)P4 = (uint32_t)gr; else *(uint64_t*)P4 = gr;   /* SIZE_T */
    if (!P1 || hat < gr) { w_fehler(w, ERR_BUFFER); return 0; }
    if (wl(w, P1, gr)) memset((void*)P1, 0, gr);
    return 1;
}
static uint64_t f_Eins(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 1; }
static uint64_t f_Null(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 0; }

/* ───── Waitable Timer ───── */
static uint64_t f_CreateWaitableTimerExW(struct w_proz* w, struct interrupt_frame* f) {
    int i = w_h_neu(w, WH_TIMER); if (i < 0) { w_fehler(w, 4); return 0; }
    w->h[i].manuell = (P3 & 1) != 0;   /* CREATE_WAITABLE_TIMER_MANUAL_RESET */
    return w_h_wert(i);
}
static uint64_t f_CreateWaitableTimerW(struct w_proz* w, struct interrupt_frame* f) {
    int i = w_h_neu(w, WH_TIMER); if (i < 0) { w_fehler(w, 4); return 0; }
    w->h[i].manuell = (int)(P2 & 1); return w_h_wert(i);
}
static uint64_t f_SetWaitableTimer(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* h = w_h_hol(w, P1); if (!h || h->typ != WH_TIMER || !wl(w, P2, 8)) { w_fehler(w, ERR_HANDLE); return 0; }
    int64_t t = *(int64_t*)P2; int32_t per = (int32_t)P3;
    uint64_t jetzt = timer_get_ticks(), due;
    if (t < 0) due = jetzt + (uint64_t)((-t) / 100000) + 1;                     /* relativ, 100-ns-Einheiten -> 10-ms-Ticks */
    else { uint64_t nu = w_filetime_jetzt(); due = (uint64_t)t > nu ? jetzt + (uint64_t)(((uint64_t)t - nu) / 100000) + 1 : jetzt; }
    h->signal = 0; h->maximum = per > 0 ? (per + 9) / 10 : 0;
    h->besitzer = (uint32_t)due; h->exitcode = (uint32_t)(due >> 32);
    task_wecken(w); return 1;
}
static uint64_t f_CancelWaitableTimer(struct w_proz* w, struct interrupt_frame* f) { struct w_h* h = w_h_hol(w, P1); if (!h || h->typ != WH_TIMER) { w_fehler(w, ERR_HANDLE); return 0; } h->besitzer = h->exitcode = 0; h->maximum = 0; return 1; }

/* ───── Meldungstexte ───── */
static const char* meldung(uint32_t c) {
    switch (c) {
    case 0: return "The operation completed successfully."; case 2: return "The system cannot find the file specified."; case 3: return "The system cannot find the path specified.";
    case 4: return "The system cannot open the file."; case 5: return "Access is denied."; case 6: return "The handle is invalid."; case 8: return "Not enough memory resources are available to process this command.";
    case 18: return "There are no more files."; case 32: return "The process cannot access the file because it is being used by another process."; case 50: return "The request is not supported.";
    case 80: return "The file exists."; case 87: return "The parameter is incorrect."; case 120: return "This function is not supported on this system."; case 122: return "The data area passed to a system call is too small.";
    case 123: return "The filename, directory name, or volume label syntax is incorrect."; case 126: return "The specified module could not be found."; case 127: return "The specified procedure could not be found.";
    case 145: return "The directory is not empty."; case 183: return "Cannot create a file when that file already exists."; case 267: return "The directory name is invalid.";
    case 997: return "Overlapped I/O operation is in progress."; case 1223: return "The operation was canceled by the user."; case 1460: return "This operation returned because the timeout period expired.";
    default: return 0;
    }
}
static uint64_t formatmessage_core(struct w_proz* w, struct interrupt_frame* f, int wide) {
    uint32_t fl = (uint32_t)P1, id = (uint32_t)P3; uint64_t buf = P5; uint32_t size = (uint32_t)P6;
    char t[320]; int n = 0;
    if (fl & 0x400) {   /* FROM_STRING */
        int k = wide ? w_wstr(w, P2, t, sizeof t - 4) : w_str(w, P2, t, sizeof t - 4); if (k < 0) { w_fehler(w, ERR_PARAM); return 0; }
        n = k;
    } else {
        const char* m = meldung(id);
        if (m) { while (*m && n < 300) t[n++] = *m++; }
        else { const char* a = "Unknown error (0x"; while (*a) t[n++] = *a++; for (int i = 7; i >= 0; i--) t[n++] = "0123456789ABCDEF"[(id >> (i * 4)) & 15]; t[n++] = ')'; t[n++] = '.'; }
        if (!(fl & 0x200) || 1) { t[n++] = '\r'; t[n++] = '\n'; }
    }
    t[n] = 0;
    uint64_t bytes = (uint64_t)(n + 1) * (wide ? 2 : 1);
    if (fl & 0x100) {   /* ALLOCATE_BUFFER */
        uint64_t p = w_alloc(w, bytes, 0); if (!p) { w_fehler(w, ERR_NOMEM); return 0; }
        if (!wl(w, buf, w->pe32 ? 4 : 8)) { w_fehler(w, ERR_PARAM); return 0; }
        if (w->pe32) *(uint32_t*)buf = (uint32_t)p; else *(uint64_t*)buf = p;   /* 32 Bit: Zeiger 4 Byte (vorher 8: zerstoerte den Stapel, CPython 32 Bit) */
        buf = p;
    } else if (size < (uint32_t)(n + 1) || !wl(w, buf, bytes)) { w_fehler(w, ERR_BUFFER); return 0; }
    if (wide) { w_a2w(t, n, (uint16_t*)buf, n + 1); ((uint16_t*)buf)[n] = 0; } else memcpy((void*)buf, t, (size_t)n + 1);
    return (uint64_t)n;
}
static uint64_t f_FormatMessageW(struct w_proz* w, struct interrupt_frame* f) { return formatmessage_core(w, f, 1); }
static uint64_t f_FormatMessageA(struct w_proz* w, struct interrupt_frame* f) { return formatmessage_core(w, f, 0); }

/* ───── Benutzer / Rechner ───── */
static uint64_t f_GetComputerNameExW(struct w_proz* w, struct interrupt_frame* f) {
    const char* n = "WIN95OS"; int l = 7;
    if (!wl(w, P3, 4)) { w_fehler(w, ERR_PARAM); return 0; }
    if (*(uint32_t*)P3 < (uint32_t)l + 1) { *(uint32_t*)P3 = (uint32_t)l + 1; w_fehler(w, 234); return 0; }
    if (!wl(w, P2, (uint64_t)(l + 1) * 2)) { w_fehler(w, ERR_PARAM); return 0; }
    w_a2w(n, l, (uint16_t*)P2, l + 1); ((uint16_t*)P2)[l] = 0; *(uint32_t*)P3 = (uint32_t)l; return 1;
}
static uint64_t f_GetUserProfileDirectoryW(struct w_proz* w, struct interrupt_frame* f) {
    const char* n = "C:\\Users\\User"; int l = 13;
    if (!wl(w, P3, 4)) { w_fehler(w, ERR_PARAM); return 0; }
    if (*(uint32_t*)P3 < (uint32_t)l + 1) { *(uint32_t*)P3 = (uint32_t)l + 1; w_fehler(w, ERR_BUFFER); return 0; }
    if (!wl(w, P2, (uint64_t)(l + 1) * 2)) { w_fehler(w, ERR_PARAM); return 0; }
    w_a2w(n, l, (uint16_t*)P2, l + 1); ((uint16_t*)P2)[l] = 0; *(uint32_t*)P3 = (uint32_t)l + 1; return 1;
}

/* ───── SLists (unter der Kernel-Sperre: einfach) ───── */
/* SLIST_HEADER: x64 16 Byte { Next, Depth/Sequence }, 32 Bit 8 Byte { Next (4), Depth (2), Sequence (2) }; Eintraege beginnen mit dem Next-Zeiger */
static uint64_t sl_next(struct w_proz* w, uint64_t a) { return w->pe32 ? *(uint32_t*)a : *(uint64_t*)a; }
static void sl_setnext(struct w_proz* w, uint64_t a, uint64_t v) { if (w->pe32) *(uint32_t*)a = (uint32_t)v; else *(uint64_t*)a = v; }
static uint32_t sl_tiefe(struct w_proz* w, uint64_t h) { return w->pe32 ? *(uint16_t*)(h + 4) : (uint32_t)(*(uint64_t*)(h + 8) & 0xFFFF); }
static void sl_tiefe_setzen(struct w_proz* w, uint64_t h, uint32_t t) {
    if (w->pe32) { *(uint16_t*)(h + 4) = (uint16_t)t; (*(uint16_t*)(h + 6))++; } else *(uint64_t*)(h + 8) = t;
}
#define SL_GR (w->pe32 ? 8u : 16u)
static uint64_t f_InitializeSListHead(struct w_proz* w, struct interrupt_frame* f) { if (wl(w, P1, SL_GR)) memset((void*)P1, 0, SL_GR); return 0; }
static uint64_t f_InterlockedPushEntrySList(struct w_proz* w, struct interrupt_frame* f) {
    if (!wl(w, P1, SL_GR) || !wl(w, P2, w->pe32 ? 4 : 8)) return 0;
    uint64_t old = sl_next(w, P1); sl_setnext(w, P2, old); sl_setnext(w, P1, P2); sl_tiefe_setzen(w, P1, sl_tiefe(w, P1) + 1); return old;
}
static uint64_t f_InterlockedPopEntrySList(struct w_proz* w, struct interrupt_frame* f) {
    if (!wl(w, P1, SL_GR)) return 0;
    uint64_t e = sl_next(w, P1); if (!e) return 0;
    if (!wl(w, e, w->pe32 ? 4 : 8)) return 0;
    sl_setnext(w, P1, sl_next(w, e)); uint32_t t = sl_tiefe(w, P1); sl_tiefe_setzen(w, P1, t ? t - 1 : 0); return e;
}
static uint64_t f_InterlockedFlushSList(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, SL_GR)) return 0; uint64_t e = sl_next(w, P1); sl_setnext(w, P1, 0); sl_tiefe_setzen(w, P1, 0); return e; }
static uint64_t f_QueryDepthSList(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, SL_GR)) return 0; return sl_tiefe(w, P1) & 0xFFFF; }
static uint64_t f_RtlFirstEntrySList(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, SL_GR)) return 0; return sl_next(w, P1); }

/* ───── Zufall ───── */
static uint64_t g_zufall = 0x9E3779B97F4A7C15ULL;
static uint64_t zufall64(void) {
    uint64_t lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); g_zufall ^= (hi << 32) | lo;
    g_zufall ^= g_zufall << 13; g_zufall ^= g_zufall >> 7; g_zufall ^= g_zufall << 17; return g_zufall * 0x2545F4914F6CDD1DULL;
}
static uint64_t f_ProcessPrng(struct w_proz* w, struct interrupt_frame* f) {
    if (!wl(w, P1, P2)) return 0;
    uint8_t* b = (uint8_t*)P1; for (uint64_t i = 0; i < P2; i += 8) { uint64_t r = zufall64(); for (int k = 0; k < 8 && i + (uint64_t)k < P2; k++) b[i + (uint64_t)k] = (uint8_t)(r >> (k * 8)); }
    return 1;
}


/* ───── advapi32 / bcrypt / ole32 / shell32 (Rahmen: ohne Benutzerkonten-Modell der Windows-Schicht) ───── */
static uint64_t f_SystemFunction036(struct w_proz* w, struct interrupt_frame* f) {   /* RtlGenRandom(buf, len) */
    if (!wl(w, P1, P2)) return 0; uint8_t* b = (uint8_t*)P1; for (uint64_t i = 0; i < P2; i += 8) { uint64_t r = zufall64(); for (int k = 0; k < 8 && i + (uint64_t)k < P2; k++) b[i + (uint64_t)k] = (uint8_t)(r >> (k * 8)); }
    return 1;
}
static uint64_t f_BCryptGenRandom(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P2, (uint32_t)P3)) return 0xC000000D; uint8_t* b = (uint8_t*)P2; uint32_t n = (uint32_t)P3; for (uint32_t i = 0; i < n; i += 8) { uint64_t r = zufall64(); for (int k = 0; k < 8 && i + (uint32_t)k < n; k++) b[i + (uint32_t)k] = (uint8_t)(r >> (k * 8)); } return 0; }
static uint64_t f_OpenProcessToken(struct w_proz* w, struct interrupt_frame* f) { int i = w_h_neu(w, WH_PSEUDO); if (i < 0 || !wl(w, P3, w->pe32 ? 4 : 8)) { w_fehler(w, 4); return 0; } if (w->pe32) *(uint32_t*)P3 = (uint32_t)w_h_wert(i); else *(uint64_t*)P3 = w_h_wert(i); return 1; }
static uint64_t f_OpenThreadToken(struct w_proz* w, struct interrupt_frame* f) { w_fehler(w, 1008); return 0; }   /* ERROR_NO_TOKEN */
static uint64_t f_AccessCheck(struct w_proz* w, struct interrupt_frame* f) {   /* (sd, token, desired, mapping, privset, privlen*, granted*, status*) */
    if (P7 && wl(w, P7, 4)) *(uint32_t*)P7 = (uint32_t)P3; if (P8 && wl(w, P8, 4)) *(uint32_t*)P8 = 1; return 1;
}
static uint64_t f_GetNamedSecurityInfoW(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 120; }
static uint64_t f_MapGenericMask(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 0; }
/* Ergebnis eines OVERLAPPED-Vorgangs: die E/A arbeitet synchron, Internal/InternalHigh sind beim Abschluss gesetzt (0x103 = laeuft noch) */
uint64_t w_ov_ergebnis(struct w_proz* w, uint64_t ov, uint64_t bytes_aus) {
    if (!wl(w, ov, w->pe32 ? 20 : 32)) { w_fehler(w, 87); return 0; }
    w_npipe_abschliessen(w);   /* ausstehende Pipe-Vorgaenge dieses Prozesses */
    uint64_t st = w->pe32 ? *(uint32_t*)ov : *(uint64_t*)ov, n = w->pe32 ? *(uint32_t*)(ov + 4) : *(uint64_t*)(ov + 8);
    if (st == 0x103) { w_fehler(w, 996); return 0; }   /* ERROR_IO_INCOMPLETE */
    if (bytes_aus && wl(w, bytes_aus, 4)) *(uint32_t*)bytes_aus = (uint32_t)n;
    if (st) { w_fehler(w, st == 0xC0000011u ? 38u : st == 0xC000014Bu ? 109u : (uint32_t)st); return 0; }   /* EOF / Pipe beendet */   /* STATUS_END_OF_FILE -> ERROR_HANDLE_EOF */
    return 1;
}
static uint64_t f_GetOverlappedResult(struct w_proz* w, struct interrupt_frame* f) { return w_ov_ergebnis(w, P2, P3); }   /* (Handle, OVERLAPPED*, *Bytes, warten) */
static uint64_t f_GetTimeZoneInformationForYear(struct w_proz* w, struct interrupt_frame* f) { if (wl(w, P3, 172)) memset((void*)P3, 0, 172); return 1; }
static uint64_t f_CoTaskMemFree(struct w_proz* w, struct interrupt_frame* f) { if (P1) w_frei(w, P1); return 0; }
static uint64_t f_CoTaskMemAlloc(struct w_proz* w, struct interrupt_frame* f) { return w_alloc(w, P1, 0); }
static uint64_t f_SHGetKnownFolderPath(struct w_proz* w, struct interrupt_frame* f) {
    const char* pf = "C:\\Users\\User"; int n = 13; if (!wl(w, P4, 8)) return 0x80070057;
    uint64_t p = w_alloc(w, (uint64_t)(n + 1) * 2, 0); if (!p) return 0x8007000E;
    char t[32]; memcpy(t, "C:\\Users\\User", 14); (void)pf; w_a2w(t, n, (uint16_t*)p, n + 1); ((uint16_t*)p)[n] = 0; if (w->pe32) *(uint32_t*)P4 = (uint32_t)p; else *(uint64_t*)P4 = p; return 0;
}


/* ───── Teams-Installer: urlmon / shlwapi / Version / Zeit ───── */
struct w_urlstrom { int fd; int fehler; };
static int w_url_kopf(void* u, int status, uint64_t laenge, const char* kopf_roh) { (void)u; (void)laenge; (void)kopf_roh; return (status >= 200 && status < 300) ? 0 : 1; }
static int w_url_daten(void* u, const uint8_t* d, uint32_t n) { struct w_urlstrom* s = u; if (vfs_write(s->fd, d, n) != (int)n) { s->fehler = 1; return 1; } return 0; }
static uint64_t f_URLDownloadToFileW(struct w_proz* w, struct interrupt_frame* f) {   /* (Aufrufer, URL, Datei, reserviert, Rueckruf) */
    char url[1024], ziel[300], hp[300];
    if (w_wstr(w, P2, url, sizeof url) < 0 || w_wstr(w, P3, ziel, sizeof ziel) < 0) return 0x80070057;
    if (w_pfad(w, ziel, hp, sizeof hp, 0) != 0) return 0x80070057;
    struct netdev* dev = netdev_default(); if (!dev) return 0x800C0005;   /* INET_E_RESOURCE_NOT_FOUND */
    vfs_delete(hp);
    if (vfs_create(hp) < 0) return 0x80070005;
    struct w_urlstrom s = { vfs_open(hp), 0 };
    if (s.fd < 0) return 0x80070005;
    struct http_strom st = { w_url_kopf, w_url_daten, &s, 0 };
    struct http_antwort a;
    int ok = http_get_strom(dev, url, &st, &a);
    vfs_close(s.fd);
    if (!ok || s.fehler || a.status_code < 200 || a.status_code >= 300 || a.body_abgeschnitten) { vfs_delete(hp); return 0x800C0005; }
    return 0;   /* S_OK */
}
static uint64_t f_PathFileExistsW(struct w_proz* w, struct interrupt_frame* f) {
    char n[300], hp[300]; struct vfs_dirent e;
    if (w_wstr(w, P1, n, sizeof n) < 0 || w_pfad(w, n, hp, sizeof hp, 0) != 0) return 0;
    if (hp[3] == 0) return 1;
    return vfs_stat(hp, &e) == 0;
}
static uint64_t f_LocalFileTimeToFileTime(struct w_proz* w, struct interrupt_frame* f) {   /* Ortszeit = UTC (keine Zeitzone) */
    if (!wl(w, P1, 8) || !wl(w, P2, 8)) { w_fehler(w, ERR_PARAM); return 0; }
    *(uint64_t*)P2 = *(uint64_t*)P1; return 1;
}
static uint64_t f_CoTaskMemRealloc(struct w_proz* w, struct interrupt_frame* f) { return w_realloc(w, P1, P2, 0); }
static uint64_t f_GetFileVersionInfoSizeExW(struct w_proz* w, struct interrupt_frame* f) { w_fehler(w, 1813); return 0; }   /* ERROR_RESOURCE_TYPE_NOT_FOUND: keine Versionsangaben */
static uint64_t f_GetFileVersionInfoExW(struct w_proz* w, struct interrupt_frame* f) { w_fehler(w, 1813); return 0; }
/* ───── ntdll: Nt*File ───── */
static uint32_t nt_status(uint32_t err) {
    switch (err) { case 0: return 0; case 2: return 0xC000000F; case 3: return 0xC000003A; case 5: return 0xC0000022; case 6: return 0xC0000008; case 8: return 0xC0000017; case 87: return 0xC000000D; case 80: case 183: return 0xC0000035; case 50: case 120: return 0xC00000BB; default: return 0xC0000001; }
}
static uint64_t f_RtlNtStatusToDosError(struct w_proz* w, struct interrupt_frame* f) {
    (void)w; uint32_t s = (uint32_t)P1;
    switch (s) { case 0: return 0; case 0xC000000F: case 0xC0000034: return 2; case 0xC000003A: case 0xC0000039: return 3; case 0xC0000022: return 5; case 0xC0000008: return 6; case 0xC0000017: return 8; case 0xC000000D: return 87; case 0xC0000035: return 183; case 0xC00000BB: return 50; case 0xC0000011: return 38; case 0x103: return 997; case 0xC000014B: return 109; /* PIPE_BROKEN */ case 0xC00000AB: return 231; /* PIPE_BUSY */ case 0xC00000AD: return 233; /* PIPE_NOT_AVAILABLE */ case 0xC00000AE: return 233; case 0xC00000B1: return 232; /* PIPE_CLOSING -> NO_DATA */ case 0xC00000B2: return 536; /* PIPE_LISTENING */ case 0xC0000120: return 995; /* CANCELLED */ case 0xC000007F: return 112; /* DISK_FULL */ case 0xC0000001: return 31; case 0xC0000005: return 998; case 0xC0000010: return 1; case 0xC0000024: return 6; case 0xC000009A: return 8; case 0xC0000043: return 32; case 0xC0000056: return 5; case 0xC0000101: return 145; case 0xC00000BA: return 5; case 0xC0000121: return 5; case 0xC0000103: return 267; default: return 317; }
}
/* NtReadFile/NtWriteFile(h, event, apcroutine, apcctx, iosb, buf, len, offset*, key) */
static uint64_t nt_rw(struct w_proz* w, struct interrupt_frame* f, int schreiben) {
    struct w_h* h = w_h_hol(w, P1); uint64_t iosb = P5, buf = P6, len = (uint32_t)P7, offp = P8;
    if (!h || !wl(w, iosb, 16)) return 0xC0000008;
    if (!wl(w, buf, len)) return 0xC0000005;
    struct interrupt_frame g = *f; uint64_t ok;
    if (offp && wl(w, offp, 8) && h->typ == WH_DATEI && h->fd >= 0 && (int64_t)*(int64_t*)offp >= 0) vfs_seek(h->fd, *(int64_t*)offp, VFS_SEEK_SET);
    uint32_t done = 0; uint32_t err = 0;
    if (h->typ == WH_STDOUT || h->typ == WH_STDERR) { if (!schreiben) return 0xC00000BB; for (uint64_t d = 0; d < len;) { int k = (int)(len - d); if (k > 4000) k = 4000; w_tty(w, (const char*)buf + d, k); d += (uint64_t)k; } done = (uint32_t)len; }
    else if (h->typ == WH_STDIN) { if (schreiben) return 0xC00000BB; done = (uint32_t)w_tty_lesen(w, (char*)buf, (int)(len > 4000 ? 4000 : len), 0); if (!done && len) { *(uint64_t*)iosb = 0xC0000011; *(uint64_t*)(iosb + 8) = 0; return 0xC0000011; } }
    else if (h->typ == WH_DATEI && h->fd >= 0) {
        uint64_t d = 0;
        while (d < len) { uint64_t k = len - d; if (k > 16384) k = 16384; int r = schreiben ? vfs_write(h->fd, (const char*)buf + d, (size_t)k) : vfs_read(h->fd, (char*)buf + d, (size_t)k); if (r <= 0) { if (r < 0 && schreiben) err = ERR_ACCESS; break; } d += (uint64_t)r; if ((uint64_t)r < k) break; }
        done = (uint32_t)d;
        if (!schreiben && done == 0 && len) { *(uint64_t*)iosb = 0xC0000011; *(uint64_t*)(iosb + 8) = 0; return 0xC0000011; }   /* STATUS_END_OF_FILE */
    } else return 0xC0000008;
    (void)g; (void)ok;
    *(uint64_t*)iosb = 0; *(uint64_t*)(iosb + 8) = done;
    if (err) return nt_status(err);
    if (P2) { struct w_h* e = w_h_hol(w, P2); if (e && e->typ == WH_EREIGNIS) w_ev_setzen(e, 1); }
    return 0;
}
static uint64_t f_NtReadFile(struct w_proz* w, struct interrupt_frame* f) { return nt_rw(w, f, 0); }
static uint64_t f_NtWriteFile(struct w_proz* w, struct interrupt_frame* f) { return nt_rw(w, f, 1); }


/* ───── lstr*-Familie, MulDiv (kernel32; auch fuer 32-Bit-Programme) ───── */
static uint64_t f_lstrcpyA(struct w_proz* w, struct interrupt_frame* f) { if (!P1 || !P2) return 0; uint64_t i = 0; for (;; i++) { if (!wl(w, P2 + i, 1) || !wl(w, P1 + i, 1)) return 0; char c = ((const char*)P2)[i]; ((char*)P1)[i] = c; if (!c) break; } return P1; }
static uint64_t f_lstrcpyW(struct w_proz* w, struct interrupt_frame* f) { if (!P1 || !P2) return 0; uint64_t i = 0; for (;; i++) { if (!wl(w, P2 + i * 2, 2) || !wl(w, P1 + i * 2, 2)) return 0; uint16_t c = ((const uint16_t*)P2)[i]; ((uint16_t*)P1)[i] = c; if (!c) break; } return P1; }
static uint64_t f_lstrcpynA(struct w_proz* w, struct interrupt_frame* f) { int64_t n = (int32_t)P3; if (!P1 || !P2 || n <= 0) return 0; int64_t i = 0; for (; i < n - 1; i++) { if (!wl(w, P2 + (uint64_t)i, 1) || !wl(w, P1 + (uint64_t)i, 1)) break; char c = ((const char*)P2)[i]; if (!c) break; ((char*)P1)[i] = c; } if (wl(w, P1 + (uint64_t)i, 1)) ((char*)P1)[i] = 0; return P1; }
static uint64_t f_lstrcpynW(struct w_proz* w, struct interrupt_frame* f) { int64_t n = (int32_t)P3; if (!P1 || !P2 || n <= 0) return 0; int64_t i = 0; for (; i < n - 1; i++) { if (!wl(w, P2 + (uint64_t)i * 2, 2) || !wl(w, P1 + (uint64_t)i * 2, 2)) break; uint16_t c = ((const uint16_t*)P2)[i]; if (!c) break; ((uint16_t*)P1)[i] = c; } if (wl(w, P1 + (uint64_t)i * 2, 2)) ((uint16_t*)P1)[i] = 0; return P1; }
static uint64_t f_lstrcatA(struct w_proz* w, struct interrupt_frame* f) { if (!P1 || !P2) return 0; uint64_t n = 0; while (wl(w, P1 + n, 1) && ((const char*)P1)[n]) n++; uint64_t i = 0; for (;; i++) { if (!wl(w, P2 + i, 1) || !wl(w, P1 + n + i, 1)) return 0; char c = ((const char*)P2)[i]; ((char*)P1)[n + i] = c; if (!c) break; } return P1; }
static uint64_t f_lstrcatW(struct w_proz* w, struct interrupt_frame* f) { if (!P1 || !P2) return 0; uint64_t n = 0; while (wl(w, P1 + n * 2, 2) && ((const uint16_t*)P1)[n]) n++; uint64_t i = 0; for (;; i++) { if (!wl(w, P2 + i * 2, 2) || !wl(w, P1 + (n + i) * 2, 2)) return 0; uint16_t c = ((const uint16_t*)P2)[i]; ((uint16_t*)P1)[n + i] = c; if (!c) break; } return P1; }
static int lcmp_a(struct w_proz* w, uint64_t a, uint64_t b, int ig) {
    for (uint64_t i = 0;; i++) {
        if (!wl(w, a + i, 1) || !wl(w, b + i, 1)) return 0;
        int x = (uint8_t)((const char*)a)[i], y = (uint8_t)((const char*)b)[i];
        if (ig) { if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32; }
        if (x != y) return x < y ? -1 : 1;
        if (!x) return 0;
    }
}
static int lcmp_w(struct w_proz* w, uint64_t a, uint64_t b, int ig) {
    for (uint64_t i = 0;; i++) {
        if (!wl(w, a + i * 2, 2) || !wl(w, b + i * 2, 2)) return 0;
        int x = ((const uint16_t*)a)[i], y = ((const uint16_t*)b)[i];
        if (ig) { if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32; }
        if (x != y) return x < y ? -1 : 1;
        if (!x) return 0;
    }
}
static uint64_t f_lstrcmpA(struct w_proz* w, struct interrupt_frame* f) { return (uint64_t)(int64_t)lcmp_a(w, P1, P2, 0); }
static uint64_t f_lstrcmpiA(struct w_proz* w, struct interrupt_frame* f) { return (uint64_t)(int64_t)lcmp_a(w, P1, P2, 1); }
static uint64_t f_lstrcmpW(struct w_proz* w, struct interrupt_frame* f) { return (uint64_t)(int64_t)lcmp_w(w, P1, P2, 0); }
static uint64_t f_lstrcmpiW(struct w_proz* w, struct interrupt_frame* f) { return (uint64_t)(int64_t)lcmp_w(w, P1, P2, 1); }
static uint64_t f_MulDiv(struct w_proz* w, struct interrupt_frame* f) {
    (void)w; int64_t a = (int32_t)P1, b = (int32_t)P2, c = (int32_t)P3;
    if (!c) return (uint64_t)(int64_t)-1;
    int64_t p = a * b; int64_t r = (p >= 0) == (c > 0) ? (p + (c > 0 ? c : -c) / 2) / c : (p - (c > 0 ? c : -c) / 2) / c;
    return (uint64_t)(int64_t)(int32_t)r;
}

const struct w_api w_api_k2[] = {
    AL(CompareStringOrdinal, f_CompareStringOrdinal),
    A(lstrcpyA), A(lstrcpyW), A(lstrcpynA), A(lstrcpynW), A(lstrcatA), A(lstrcatW), A(lstrcmpA), A(lstrcmpiA), A(lstrcmpW), A(lstrcmpiW), A(MulDiv),
    AL(CreateFileMappingW, f_CreateFileMappingW), AL(CreateFileMappingA, f_CreateFileMappingW), AL(MapViewOfFile, f_MapViewOfFile), AL(MapViewOfFileEx, f_MapViewOfFile), A(UnmapViewOfFile), A(FlushViewOfFile),
    A(DuplicateHandle), A(GetFinalPathNameByHandleW), A(GetFileInformationByHandleEx), A(SetFileInformationByHandle), A(ReadFileEx), A(WriteFileEx),
    A(InitializeProcThreadAttributeList), AL(UpdateProcThreadAttribute, f_Eins), AL(DeleteProcThreadAttributeList, f_Null),
    A(CreateWaitableTimerExW), A(CreateWaitableTimerW), A(SetWaitableTimer), A(CancelWaitableTimer),
    A(FormatMessageW), A(FormatMessageA), A(GetComputerNameExW), A(GetUserProfileDirectoryW),
    A(InitializeSListHead), A(InterlockedPushEntrySList), A(InterlockedPopEntrySList), A(InterlockedFlushSList), A(QueryDepthSList),
    AL(RtlInitializeSListHead, f_InitializeSListHead), AL(RtlInterlockedPushEntrySList, f_InterlockedPushEntrySList), AL(RtlInterlockedPopEntrySList, f_InterlockedPopEntrySList),
    AL(RtlInterlockedFlushSList, f_InterlockedFlushSList), AL(RtlQueryDepthSList, f_QueryDepthSList), A(RtlFirstEntrySList),
    A(ProcessPrng), A(RtlNtStatusToDosError), A(NtReadFile), A(NtWriteFile), A(NtQuerySection), A(NtQueryObject),
    A(SystemFunction036), A(BCryptGenRandom), A(OpenProcessToken), A(OpenThreadToken), A(AccessCheck), A(GetNamedSecurityInfoW), A(MapGenericMask),
    AL(IsValidSid, f_Eins), AL(ImpersonateSelf, f_Eins), AL(RevertToSelf, f_Eins), AL(GetSidIdentifierAuthority, f_Null), A(GetOverlappedResult),
    A(GetTimeZoneInformationForYear), A(CoTaskMemFree), A(CoTaskMemAlloc), A(SHGetKnownFolderPath),
    A(URLDownloadToFileW), A(PathFileExistsW), A(LocalFileTimeToFileTime), A(CoTaskMemRealloc), A(GetFileVersionInfoSizeExW), A(GetFileVersionInfoExW),
};
const int w_api_k2_n = (int)(sizeof w_api_k2 / sizeof w_api_k2[0]);
