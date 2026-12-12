/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Windows-Laufzeit: weitere kernel32/user32/shell32/advapi32/comctl32/ole32-Funktionen (fuer Installer wie SteamSetup.exe).
 * Viele sind bewusst einfache Ersatzimplementierungen (Win95OS hat keine Shell-Ordner/Rechte/Bildlisten wie Windows); sie melden
 * ehrlich "nicht vorhanden" oder "ok", ohne etwas zu faken, was sich pruefen liesse. */
#include "windows_abi.h"
#include "serial.h"
#include "string.h"
#include "timer.h"
#include "vfs.h"
#include "dialog.h"
#include "task.h"

#define A(n) { #n, f_##n, 0 }
#define AL(n, fn) { #n, fn, 0 }
#define ERR_PARAM 87
static int wl(struct w_proz* w, uint64_t p, uint64_t n) { return w_uok(w, p, n); }

static uint64_t f_ret0(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 0; }
static uint64_t f_ret1(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 1; }
static uint64_t f_efail(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 0x80004005u; }
static uint64_t f_RegEnumKeyW(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 259; }   /* ERROR_NO_MORE_ITEMS */

static uint64_t f_CompareFileTime(struct w_proz* w, struct interrupt_frame* f) {
    if (!wl(w, P1, 8) || !wl(w, P2, 8)) return 0;
    uint64_t a = *(const uint64_t*)P1, b = *(const uint64_t*)P2;
    return a < b ? (uint64_t)(int64_t)-1 : a > b ? 1 : 0;
}
static uint64_t f_GetTempFileNameW(struct w_proz* w, struct interrupt_frame* f) {   /* (pfad, praefix, nr, out) */
    uint16_t* out = (uint16_t*)P4; if (!wl(w, P4, 520) || !wl(w, P1, 2)) { w_fehler(w, ERR_PARAM); return 0; }
    const uint16_t* d = (const uint16_t*)P1; const uint16_t* pf = wl(w, P2, 2) ? (const uint16_t*)P2 : (const uint16_t*)u"";
    int o = 0; while (d[o] && o < 240) { out[o] = d[o]; o++; }
    if (o && out[o - 1] != '\\') out[o++] = '\\';
    for (int i = 0; i < 3 && pf[i]; i++) out[o++] = pf[i];
    uint32_t nr = (uint32_t)P3; if (!nr) nr = (uint32_t)(timer_get_ticks() & 0xFFFF) | 1;
    const char* hx = "0123456789ABCDEF"; for (int s = 12; s >= 0; s -= 4) out[o++] = (uint16_t)hx[(nr >> s) & 15];
    out[o++] = '.'; out[o++] = 't'; out[o++] = 'm'; out[o++] = 'p'; out[o] = 0;
    if (!P3) {   /* uUnique == 0: Windows legt die leere Datei an */
        char n[300]; char hp[300]; int k = 0; while (out[k] && k < 299) { n[k] = (char)out[k]; k++; } n[k] = 0;
        if (w_pfad(w, n, hp, sizeof hp, 0) == 0) vfs_create(hp);
    }
    return nr;
}
static uint64_t f_GetShortPathNameW(struct w_proz* w, struct interrupt_frame* f) {   /* (lang, kurz, n): Win95OS hat keine 8.3-Zusatznamen -> unveraendert */
    if (!wl(w, P1, 2)) return 0;
    const uint16_t* s = (const uint16_t*)P1; uint64_t n = 0; while (wl(w, P1 + n * 2, 2) && s[n]) n++;
    if (P2 && P3 > n && wl(w, P2, (n + 1) * 2)) { uint16_t* d = (uint16_t*)P2; for (uint64_t i = 0; i <= n; i++) d[i] = s[i]; return n; }
    return n + 1;
}
static uint64_t f_SearchPathW(struct w_proz* w, struct interrupt_frame* f) { w_fehler(w, 2); (void)f; return 0; }
static uint64_t f_GetDiskFreeSpaceW(struct w_proz* w, struct interrupt_frame* f) {   /* (wurzel, spc*, bps*, frei*, gesamt*) */
    uint32_t* o[4] = { (uint32_t*)P2, (uint32_t*)P3, (uint32_t*)P4, (uint32_t*)P5 };
    uint32_t v[4] = { 8, 512, 1000000, 2000000 };
    for (int i = 0; i < 4; i++) if (o[i] && wl(w, (uint64_t)o[i], 4)) *o[i] = v[i];
    return 1;
}
static uint64_t f_GetPrivateProfileStringW(struct w_proz* w, struct interrupt_frame* f) {   /* (abschnitt, schluessel, standard, out, n, datei): es gibt keine INI-Datei -> Standardwert */
    uint16_t* out = (uint16_t*)P4; uint64_t n = P5 & 0xFFFFFFFFu;
    if (!n || !wl(w, P4, n * 2)) return 0;
    const uint16_t* d = P3 && wl(w, P3, 2) ? (const uint16_t*)P3 : (const uint16_t*)u"";
    uint64_t i = 0; while (d[i] && i + 1 < n && wl(w, P3 + i * 2, 2)) { out[i] = d[i]; i++; }
    out[i] = 0; return i;
}
static uint64_t f_ExpandEnvironmentStringsW(struct w_proz* w, struct interrupt_frame* f) {   /* (quelle, ziel, n) */
    if (!wl(w, P1, 2)) return 0;
    const uint16_t* s = (const uint16_t*)P1; uint16_t* d = (uint16_t*)P2; uint64_t n = P3 & 0xFFFFFFFFu, o = 0;
    for (uint64_t i = 0; s[i]; i++) {
        if (s[i] == '%') {
            uint64_t j = i + 1; char nm[64]; int k = 0;
            while (s[j] && s[j] != '%' && k < 62) { nm[k++] = s[j] < 128 ? (char)s[j] : '?'; j++; }
            nm[k] = 0;
            if (s[j] == '%' && k) {
                const char* val = 0;
                for (int e = 0; w->env[e]; e += (int)strlen(w->env + e) + 1) {
                    const char* p = w->env + e; int m = 0; while (nm[m] && p[m] && ((nm[m] | 32) == (p[m] | 32))) m++;
                    if (!nm[m] && p[m] == '=') { val = p + m + 1; break; }
                }
                if (val) { for (int q = 0; val[q]; q++) { if (d && o + 1 < n) d[o] = (uint16_t)(uint8_t)val[q]; o++; } i = j; continue; }
            }
        }
        if (d && o + 1 < n) d[o] = s[i]; o++;
    }
    if (d && n) d[o < n ? o : n - 1] = 0;
    return o + 1;
}
static uint64_t f_CharNextA(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, 1) || !*(const char*)P1) return P1; return P1 + 1; }
static uint64_t f_CharNextW(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, 2) || !*(const uint16_t*)P1) return P1; return P1 + 2; }
static uint64_t f_CharPrevA(struct w_proz* w, struct interrupt_frame* f) { (void)w; return P2 > P1 ? P2 - 1 : P1; }
static uint64_t f_CharPrevW(struct w_proz* w, struct interrupt_frame* f) { (void)w; return P2 > P1 ? P2 - 2 : P1; }
static uint64_t f_MessageBoxIndirectW(struct w_proz* w, struct interrupt_frame* f) {   /* IDOK; Text auf die serielle Konsole */
    if (w->pe32 && wl(w, P1, 24)) { uint32_t tp = *(uint32_t*)(P1 + 12); if (tp && wl(w, tp, 2)) { serial_debug_print("[w32] MessageBox: "); for (int i = 0; i < 200 && wl(w, tp + i * 2, 2) && ((uint16_t*)(uint64_t)tp)[i]; i++) serial_debug_putc((char)((uint16_t*)(uint64_t)tp)[i]); serial_debug_print("\n"); } }
    return 1;
}
static uint64_t f_EnumWindows(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 1; }   /* ohne Aufruf der Rueckruffunktion */
static uint64_t f_IsUserAnAdmin(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 1; }

/* ole32: GUID <-> "{xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx}" */
static uint64_t f_StringFromGUID2(struct w_proz* w, struct interrupt_frame* f) {   /* (guid, puffer, cch) -> Zeichen inkl. 0 oder 0 */
    if (!wl(w, P1, 16) || (int)P3 < 39 || !wl(w, P2, 78)) return 0;
    const uint8_t* g = (const uint8_t*)P1; uint16_t* o = (uint16_t*)P2; const char* hx = "0123456789ABCDEF"; int n = 0;
    static const int ord[16] = { 3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15 };
    o[n++] = '{';
    for (int i = 0; i < 16; i++) {
        if (i == 4 || i == 6 || i == 8 || i == 10) o[n++] = '-';
        uint8_t b = g[ord[i]]; o[n++] = (uint16_t)hx[b >> 4]; o[n++] = (uint16_t)hx[b & 15];
    }
    o[n++] = '}'; o[n] = 0;
    return (uint64_t)(n + 1);
}
static int hexw(uint16_t c) { if (c >= '0' && c <= '9') return c - '0'; if (c >= 'a' && c <= 'f') return c - 'a' + 10; if (c >= 'A' && c <= 'F') return c - 'A' + 10; return -1; }
static uint64_t f_CLSIDFromString(struct w_proz* w, struct interrupt_frame* f) {   /* (text, clsid*) -> HRESULT */
    if (!wl(w, P1, 2) || !wl(w, P2, 16)) return 0x80070057u;
    const uint16_t* t = (const uint16_t*)P1; uint8_t* g = (uint8_t*)P2;
    static const int ord[16] = { 3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15 };
    uint8_t tmp[16]; int n = 0;
    if (t[n++] != '{') return 0x800401F3u;   /* CO_E_CLASSSTRING */
    for (int i = 0; i < 16; i++) {
        if (i == 4 || i == 6 || i == 8 || i == 10) { if (t[n++] != '-') return 0x800401F3u; }
        int h = hexw(t[n]), l = h < 0 ? -1 : hexw(t[n + 1]);
        if (h < 0 || l < 0) return 0x800401F3u;
        tmp[ord[i]] = (uint8_t)(h * 16 + l); n += 2;
    }
    if (t[n] != '}') return 0x800401F3u;
    for (int i = 0; i < 16; i++) g[i] = tmp[i];
    return 0;
}
/* comdlg32 (Nov 2026): GetOpenFileName/GetSaveFileName zeigen den Dateidialog von Win95OS (dialog.c). Der Aufruf wartet wie
 * unter Windows, bis der Nutzer gewaehlt oder abgebrochen hat (die Task schlaeft, die Oberflaeche laeuft weiter). Gezeigt
 * werden alle Dateien; der Filter des Programms schraenkt nichts ein. Pfade kommen in der Sicht des Programms zurueck:
 * Win95OS-C: heisst dort Z:, die private Welt des Programms C:. Der IFileOpenDialog der Hilfs-DLL ruft dieselben Funktionen.
 * OPENFILENAME (64 Bit): lpstrFile @48, nMaxFile @56, lpstrTitle @88, Flags @96, nFileOffset @100, nFileExtension @102;
 * 32 Bit: lpstrFile @28, nMaxFile @32, lpstrTitle @48, Flags @52, nFileOffset @56, nFileExtension @58. */
static volatile int g_dd_laeuft, g_dd_fertig, g_dd_ok;
static char g_dd_pfad[300];
static void dd_rueckruf(int ok, const char* pfad) {
    g_dd_ok = ok && pfad && pfad[0]; g_dd_pfad[0] = 0;
    if (g_dd_ok) { int i = 0; for (; pfad[i] && i < (int)sizeof g_dd_pfad - 1; i++) g_dd_pfad[i] = pfad[i]; g_dd_pfad[i] = 0; }
    g_dd_fertig = 1; task_wecken((const void*)&g_dd_fertig);
}
/* Host-Pfad -> Pfad in der Sicht des Programms */
static void dd_win_pfad(struct w_proz* w, const char* host, char* out, int max) {
    int wl_ = 0; while (w->wurzel[wl_]) wl_++;
    int o = 0;
    int priv = wl_ > 0; for (int i = 0; i < wl_ && priv; i++) { char a = host[i], b = w->wurzel[i]; if (a >= 'a' && a <= 'z') a -= 32; if (b >= 'a' && b <= 'z') b -= 32; if (a != b) priv = 0; }
    if (priv && (host[wl_] == '\\' || host[wl_] == 0)) { out[o++] = 'C'; out[o++] = ':'; host += wl_; if (!*host) out[o++] = '\\'; }
    else if ((host[0] == 'C' || host[0] == 'c') && host[1] == ':') { out[o++] = 'Z'; out[o++] = ':'; host += 2; }
    for (; *host && o < max - 1; host++) out[o++] = *host;
    out[o] = 0;
}
static int dd_zeigen(int speichern, const char* vorschlag) {
    if (g_dd_laeuft) return -1;                                    /* schon ein Dialog offen (anderes Programm) */
    g_dd_laeuft = 1; g_dd_fertig = 0; g_dd_ok = 0;
    if (speichern) dialog_datei_speichern(0, vorschlag, dd_rueckruf); else dialog_datei_oeffnen(0, dd_rueckruf);
    for (;;) {
        task_warten_anmelden((const void*)&g_dd_fertig, 50);
        if (g_dd_fertig) { task_warten_abmelden(); break; }
        task_warten_schlafen();
    }
    g_dd_laeuft = 0;
    return g_dd_ok;
}
static uint64_t dd_ofn(struct w_proz* w, struct interrupt_frame* f, int speichern, int breit) {
    uint64_t o = P1; int p32 = w->pe32;
    if (!wl(w, o, p32 ? 76 : 136)) return 0;
    uint64_t datei = p32 ? *(uint32_t*)(o + 28) : *(uint64_t*)(o + 48);
    uint32_t nmax = p32 ? *(uint32_t*)(o + 32) : *(uint32_t*)(o + 56);
    if (!datei || nmax < 2 || !wl(w, datei, nmax * (breit ? 2u : 1u))) return 0;
    char vorschlag[260] = "";
    if (speichern) {   /* nur der Dateiname aus lpstrFile */
        char t[260] = ""; if (breit) w_wstr(w, datei, t, sizeof t); else w_str(w, datei, t, sizeof t);
        const char* b = t; for (const char* c = t; *c; c++) if (*c == '\\' || *c == '/' || *c == ':') b = c + 1;
        int i = 0; for (; b[i] && i < 259; i++) vorschlag[i] = b[i]; vorschlag[i] = 0;
    }
    serial_debug_print(speichern ? "[w32] Dateidialog (Speichern)\n" : "[w32] Dateidialog (Oeffnen)\n");
    int r = dd_zeigen(speichern, vorschlag);
    if (r <= 0) return 0;                                          /* Abbrechen: FALSE, CommDlgExtendedError() = 0 */
    char wp[300]; dd_win_pfad(w, g_dd_pfad, wp, sizeof wp);
    uint32_t n = 0; while (wp[n]) n++;
    if (n + 1 > nmax) {                                            /* FNERR_BUFFERTOOSMALL: die ersten 2 Zeichen = noetige Laenge */
        if (breit) *(uint16_t*)datei = (uint16_t)(n + 1); else { *(uint8_t*)datei = (uint8_t)(n + 1); }
        return 0;
    }
    for (uint32_t i = 0; i <= n; i++) { if (breit) ((uint16_t*)datei)[i] = (uint8_t)wp[i]; else ((uint8_t*)datei)[i] = (uint8_t)wp[i]; }
    uint16_t off = 0, ext = 0;
    for (uint32_t i = 0; i < n; i++) { if (wp[i] == '\\') off = (uint16_t)(i + 1); }
    for (uint32_t i = off; i < n; i++) if (wp[i] == '.') ext = (uint16_t)(i + 1);
    *(uint16_t*)(o + (p32 ? 56 : 100)) = off; *(uint16_t*)(o + (p32 ? 58 : 102)) = ext;
    return 1;
}
static uint64_t f_GetOpenFileNameW(struct w_proz* w, struct interrupt_frame* f) { return dd_ofn(w, f, 0, 1); }
static uint64_t f_GetSaveFileNameW(struct w_proz* w, struct interrupt_frame* f) { return dd_ofn(w, f, 1, 1); }
static uint64_t f_GetOpenFileNameA(struct w_proz* w, struct interrupt_frame* f) { return dd_ofn(w, f, 0, 0); }
static uint64_t f_GetSaveFileNameA(struct w_proz* w, struct interrupt_frame* f) { return dd_ofn(w, f, 1, 0); }


/* ── fuer Steam.exe (32 Bit, MSVC-Laufzeit): operator new/delete, __wgetmainargs, SystemTimeToFileTime u.a. ── */
static uint64_t f_op_new(struct w_proz* w, struct interrupt_frame* f) { return w_alloc(w, P1 ? P1 : 1, 0); }
static uint64_t f_op_delete(struct w_proz* w, struct interrupt_frame* f) { if (P1) w_frei(w, P1); return 0; }
static uint64_t f_wgetmainargs(struct w_proz* w, struct interrupt_frame* f) {   /* (int* argc, wchar_t*** argv, wchar_t*** env, int, startupinfo*) */
    /* Aus den schon zerlegten schmalen Feldern (w_init_laufzeit: Anfuehrungszeichen, Leerzeichen) - vorher stand die ganze
     * Befehlszeile in argv[0] (jq: Aufruf als "Z:\...\JQ32.EXE --version", Abbruch). */
    extern uint64_t w_breit_feld(struct w_proz* w, uint64_t schmal);
    if (!w->crt_wargv) w->crt_wargv = w_breit_feld(w, w->crt_argv);
    if (!w->crt_wenv) w->crt_wenv = w_breit_feld(w, w->crt_env);
    if (!w->crt_wargv || !w->crt_wenv) return 0xFFFFFFFFu;
    int zg = w->pe32 ? 4 : 8;
    if (wl(w, P1, 4)) *(int32_t*)P1 = (int32_t)w->crt_argc;
    if (wl(w, P2, (uint64_t)zg)) { if (zg == 4) *(uint32_t*)P2 = (uint32_t)w->crt_wargv; else *(uint64_t*)P2 = w->crt_wargv; }
    if (wl(w, P3, (uint64_t)zg)) { if (zg == 4) *(uint32_t*)P3 = (uint32_t)w->crt_wenv; else *(uint64_t*)P3 = w->crt_wenv; }
    return 0;
}
static uint64_t f_SystemTimeToFileTime(struct w_proz* w, struct interrupt_frame* f) {
    if (!wl(w, P1, 16) || !wl(w, P2, 8)) return 0;
    const uint16_t* s = (const uint16_t*)P1; int64_t y = s[0], m = s[1], d = s[3];
    if (m < 1 || m > 12 || d < 1 || d > 31) { w_fehler(w, ERR_PARAM); return 0; }
    y -= m <= 2; int64_t era = (y >= 0 ? y : y - 399) / 400; int64_t yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1; int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int64_t tage = era * 146097 + doe - 719468 + 134774;   /* Tage seit 1601-01-01 */
    uint64_t sek = (uint64_t)tage * 86400ULL + s[4] * 3600ULL + s[5] * 60ULL + s[6];
    *(uint64_t*)P2 = sek * 10000000ULL + (uint64_t)s[7] * 10000ULL; return 1;
}
static uint64_t f_VariantInit(struct w_proz* w, struct interrupt_frame* f) { if (wl(w, P1, 16)) memset((void*)P1, 0, 16); return 0; }

/* Zertifikats-/Datagramm-Funktionen: es gibt keine Windows-Zertifikatsverwaltung; sie melden ehrlich Fehler */
static uint64_t f_acceptex(struct w_proz* w, struct interrupt_frame* f) { (void)f; w_fehler(w, 10045); return 0; }   /* BOOL FALSE + WSAEOPNOTSUPP */
static uint64_t f_wsa_nosupp(struct w_proz* w, struct interrupt_frame* f) { (void)f; w_fehler(w, 10045); return (uint64_t)(int64_t)-1; }

/* Kleine kernel32-Funktionen (Steam.exe-Start): einfache, ehrliche Ersatzimplementierungen */
static uint64_t f_IsBadWritePtr(struct w_proz* w, struct interrupt_frame* f) { return (P1 && wl(w, P1, P2 ? P2 : 1)) ? 0 : 1; }
static uint64_t f_GetTimeZoneInformation(struct w_proz* w, struct interrupt_frame* f) { if (wl(w, P1, 172)) memset((void*)P1, 0, 172); return 0; }   /* UTC, TIME_ZONE_ID_UNKNOWN */
static uint64_t f_SystemTimeToTzSpecificLocalTime(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P2, 16) || !wl(w, P3, 16)) return 0; memcpy((void*)P3, (void*)P2, 16); return 1; }
static uint64_t f_ProcessIdToSessionId(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P2, 4)) return 0; *(uint32_t*)P2 = 1; return 1; }
static uint64_t f_GetFileTime(struct w_proz* w, struct interrupt_frame* f) { for (int k = 0; k < 3; k++) { uint64_t p = k == 0 ? P2 : k == 1 ? P3 : P4; if (p && wl(w, p, 8)) *(uint64_t*)p = 0; } return 1; }
static uint64_t f_err_access(struct w_proz* w, struct interrupt_frame* f) { (void)f; w_fehler(w, 5); return 0; }
static uint64_t f_err_nosupp(struct w_proz* w, struct interrupt_frame* f) { (void)f; w_fehler(w, 50); return 0; }   /* ERROR_NOT_SUPPORTED */

/* CommandLineToArgvW: Zeilen wie die MSVC-Laufzeit zerlegen (Anfuehrungszeichen, Backslashes vor Anfuehrungszeichen) */
static uint64_t f_CommandLineToArgvW(struct w_proz* w, struct interrupt_frame* f) {
    if (!P2 || !wl(w, P2, 4)) { w_fehler(w, ERR_PARAM); return 0; }
    uint16_t leer[1] = { 0 }; const uint16_t* c = (P1 && wl(w, P1, 2)) ? (const uint16_t*)P1 : leer;
    int len = 0; while (c[len] && len < 32768) len++;
    int psz = w->pe32 ? 4 : 8, maxarg = len / 2 + 2;
    uint64_t blk = w_alloc(w, (uint64_t)maxarg * psz + (uint64_t)(len + maxarg + 2) * 2, 1);
    if (!blk) { w_fehler(w, 8); return 0; }
    uint16_t* o = (uint16_t*)(blk + (uint64_t)maxarg * psz); int argc = 0, i = 0;
    if (!*c) {   /* leere Zeile: Programmname als leeres Argument */
        w->pe32 ? (void)(((uint32_t*)blk)[argc++] = (uint32_t)(uint64_t)o) : (void)(((uint64_t*)blk)[argc++] = (uint64_t)o); *o++ = 0;
    } else {
        int erstes = 1;
        for (;;) {
            while (c[i] == ' ' || c[i] == '\t') i++;
            if (!c[i]) break;
            uint64_t start = (uint64_t)o; int q = 0;
            for (;;) {
                int bs = 0; while (c[i] == '\\') { bs++; i++; }
                if (c[i] == '"' && !erstes) {
                    for (int k = 0; k < bs / 2; k++) *o++ = '\\';
                    if (bs & 1) { *o++ = '"'; i++; }
                    else { q = !q; i++; }
                } else if (c[i] == '"') { q = !q; for (int k = 0; k < bs; k++) *o++ = '\\'; i++; }
                else { for (int k = 0; k < bs; k++) *o++ = '\\'; if (!c[i] || (!q && (c[i] == ' ' || c[i] == '\t'))) break; *o++ = c[i++]; }
                if (!c[i] && !bs) break;
                if (!c[i] || (!q && (c[i] == ' ' || c[i] == '\t'))) break;
            }
            *o++ = 0; erstes = 0;
            if (argc < maxarg - 1) { if (w->pe32) ((uint32_t*)blk)[argc++] = (uint32_t)start; else ((uint64_t*)blk)[argc++] = start; }
        }
    }
    *(int32_t*)P2 = argc;
    return blk;
}
static uint64_t f_status2(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 2; }   /* ERROR_FILE_NOT_FOUND als LSTATUS */
/* Prozessoren: die Windows-Schicht meldet einen Prozessor (wie GetSystemInfo) */
static uint64_t f_GetActiveProcessorCount(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 1; }
static uint64_t f_GetSystemTimes(struct w_proz* w, struct interrupt_frame* f) {   /* (Leerlauf*, Kern*, Benutzer*): Laufzeit seit dem Start als Kernzeit */
    uint64_t t = timer_get_ticks() * 100000ULL;
    if (P1 && wl(w, P1, 8)) *(uint64_t*)P1 = 0;
    if (P2 && wl(w, P2, 8)) *(uint64_t*)P2 = t;
    if (P3 && wl(w, P3, 8)) *(uint64_t*)P3 = 0;
    return 1;
}
static uint64_t f_err_param0(struct w_proz* w, struct interrupt_frame* f) { (void)f; w_fehler(w, ERR_PARAM); return 0; }
/* Konsolenpuffer-Funktionen: das Befehlsfenster ist ein Zeilenterminal ohne adressierbaren Bildpuffer. Cursor-/Fuell-
 * Funktionen werden angenommen (Programme wie UPX loesen sie beim Start auf und brechen sonst stumm ab), Lesen aus dem
 * Bildpuffer meldet ehrlich "nicht unterstuetzt". */
static uint64_t f_GetConsoleCursorInfo(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P2, 8)) return 0; *(uint32_t*)P2 = 25; *(uint32_t*)(P2 + 4) = 1; return 1; }
static uint64_t f_FillConsoleOutputCharacterA(struct w_proz* w, struct interrupt_frame* f) { if (P5 && wl(w, P5, 4)) *(uint32_t*)P5 = (uint32_t)P3; return 1; }   /* (h, Zeichen, Anzahl, Ort, *geschrieben) */
/* nur fuer den Eingabepuffer: CPython (und die MS-CRT) unterscheiden so Konsolen-Ein- von -Ausgabe; vorher galt stdout als Eingabe
 * ("Cannot open console input buffer for writing") */
static uint64_t f_GetNumberOfConsoleInputEvents(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* h = w_h_hol(w, P1);
    if (!h || h->typ != WH_STDIN) { w_fehler(w, 6); return 0; }
    if (!wl(w, P2, 4)) return 0; *(uint32_t*)P2 = 0; return 1;
}
static uint64_t f_PeekConsoleInputA(struct w_proz* w, struct interrupt_frame* f) { if (P4 && wl(w, P4, 4)) *(uint32_t*)P4 = 0; return 1; }
static uint64_t f_PathIsRelativeA(struct w_proz* w, struct interrupt_frame* f) {
    char p[300]; if (w_str(w, P1, p, sizeof p) < 0) return 1;
    return !(p[0] == '\\' || p[0] == '/' || (p[0] && p[1] == ':'));
}
/* Gebietsschema: die Windows-Schicht ist durchgehend "en-US" (LCID 0x409, wie GetUserDefaultLCID) */
static int ws_aus(struct w_proz* w, uint64_t buf, uint64_t n, const char* s) {
    int l = (int)strlen(s); if (!buf || !n) return l + 1;
    if ((uint64_t)l + 1 > n || !wl(w, buf, (uint64_t)(l + 1) * 2)) { w_fehler(w, 122); return 0; }
    for (int i = 0; i <= l; i++) ((uint16_t*)buf)[i] = (uint8_t)s[i];
    return l + 1;
}
static uint64_t f_GetUserDefaultLocaleName(struct w_proz* w, struct interrupt_frame* f) { return (uint64_t)ws_aus(w, P1, (uint32_t)P2, "en-US"); }
static uint64_t f_LCIDToLocaleName(struct w_proz* w, struct interrupt_frame* f) { return (uint64_t)ws_aus(w, P2, (uint32_t)P3, "en-US"); }   /* (LCID, buf, n, Flags) */
static uint64_t f_LocaleNameToLCID(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 0x409; }
static uint64_t f_AppPolicyGetProcessTerminationMethod(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 15700; }   /* APPMODEL_ERROR_NO_PACKAGE: kein App-Paket */
static uint64_t f_RtlGetNtVersionNumbers(struct w_proz* w, struct interrupt_frame* f) {   /* (*major, *minor, *build) wie GetVersionEx: 10.0.19045 */
    if (P1 && wl(w, P1, 4)) *(uint32_t*)P1 = 10;
    if (P2 && wl(w, P2, 4)) *(uint32_t*)P2 = 0;
    if (P3 && wl(w, P3, 4)) *(uint32_t*)P3 = 0xF0000000u | 19045u;
    return 0;
}
static uint64_t f_RtlGetCurrentPeb(struct w_proz* w, struct interrupt_frame* f) { (void)f; return w->pe32 ? w->teb32 + 0x800 : w->peb; }
/* NtWaitForSingleObject(Handle, alertable, LARGE_INTEGER* Frist in 100 ns, negativ = relativ): Pflicht fuer die Go-Laufzeit
 * (usleep2 wartet auf das Prozess-Pseudo-Handle -1 = schlafen). Ueber WaitForSingleObject/Sleep der Tabelle. */
static uint64_t f_NtWaitForSingleObject(struct w_proz* w, struct interrupt_frame* f) {
    uint32_t ms = 0xFFFFFFFFu;
    if (P3) { if (!wl(w, P3, 8)) return 0xC0000005u; int64_t t = *(int64_t*)P3; if (t < 0) { uint64_t m = (uint64_t)(-t) / 10000ULL; ms = m > 0xFFFFFFFEull ? 0xFFFFFFFEu : (uint32_t)m; } else ms = 0; }
    uint64_t h = w->pe32 ? (uint64_t)(int64_t)(int32_t)P1 : P1;
    struct interrupt_frame g = *f;
    if (h == (uint64_t)-1 || h == (uint64_t)-2) {   /* eigener Prozess/Thread wird waehrend der Laufzeit nie signalisiert */
        if (ms == 0xFFFFFFFFu) ms = 0xFFFFFFFEu;
        g.rcx = ms; const struct w_api* a = w_api_nr(w_api_suche("Sleep")); if (a && a->fn) a->fn(w, &g);
        return 0x102;   /* STATUS_TIMEOUT */
    }
    g.rcx = h; g.rdx = ms;
    const struct w_api* a = w_api_nr(w_api_suche("WaitForSingleObject")); if (!a || !a->fn) return 0xC0000002u;
    uint32_t r = (uint32_t)a->fn(w, &g);
    return r == 0 ? 0 : r == 258 ? 0x102 : r == 0x80 ? 0x80 : 0xC0000008u;
}
const struct w_api w_api_k3[] = {
    AL(VerifyVersionInfoA, f_ret1), A(PathIsRelativeA),
    A(GetUserDefaultLocaleName), A(LCIDToLocaleName), A(LocaleNameToLCID), AL(IsValidLocaleName, f_ret1), A(AppPolicyGetProcessTerminationMethod),
    A(RtlGetNtVersionNumbers), A(RtlGetCurrentPeb), AL(AddDllDirectory, f_ret1), AL(RemoveDllDirectory, f_ret1), AL(SetDefaultDllDirectories, f_ret1), AL(SetDllDirectoryW, f_ret1), AL(SetDllDirectoryA, f_ret1), A(NtWaitForSingleObject), AL(PowerRegisterSuspendResumeNotification, f_err_nosupp),
    A(GetConsoleCursorInfo), AL(SetConsoleCursorInfo, f_ret1), AL(SetConsoleCursorPosition, f_ret1), A(FillConsoleOutputCharacterA),
    AL(FillConsoleOutputCharacterW, f_FillConsoleOutputCharacterA), AL(FillConsoleOutputAttribute, f_FillConsoleOutputCharacterA),
    AL(WriteConsoleOutputCharacterA, f_FillConsoleOutputCharacterA), AL(WriteConsoleOutputCharacterW, f_FillConsoleOutputCharacterA),
    AL(ScrollConsoleScreenBufferA, f_ret1), AL(ScrollConsoleScreenBufferW, f_ret1), A(GetNumberOfConsoleInputEvents), A(PeekConsoleInputA),
    AL(PeekConsoleInputW, f_PeekConsoleInputA), AL(ReadConsoleOutputA, f_err_nosupp), AL(ReadConsoleOutputW, f_err_nosupp), AL(ReadConsoleInputA, f_err_nosupp), AL(ReadConsoleInputW, f_err_nosupp),
    A(GetActiveProcessorCount), AL(GetMaximumProcessorCount, f_GetActiveProcessorCount), AL(timeBeginPeriod, f_ret0), AL(timeEndPeriod, f_ret0), A(GetSystemTimes),
    AL(GenerateConsoleCtrlEvent, f_ret1), AL(WriteConsoleOutputA, f_err_nosupp),
    AL(WritePrivateProfileStringW, f_ret1), A(CompareFileTime), A(GetTempFileNameW),
    A(GetShortPathNameW), A(SearchPathW), A(GetDiskFreeSpaceW), A(GetPrivateProfileStringW), A(ExpandEnvironmentStringsW),
    AL(SetClassLongW, f_ret0), AL(GetMessagePos, f_ret0), A(MessageBoxIndirectW), A(CharNextA), A(CharNextW), A(CharPrevA), A(CharPrevW), AL(ExitWindowsEx, f_ret0),
    AL(SHGetSpecialFolderLocation, f_efail), AL(SHGetPathFromIDListW, f_ret0), AL(SHBrowseForFolderW, f_ret0), AL(SHGetFileInfoW, f_ret0), AL(SHFileOperationW, f_ret0),
    AL(SetFileSecurityW, f_ret1), AL(LookupPrivilegeValueW, f_ret1), AL(AdjustTokenPrivileges, f_ret1), A(RegEnumKeyW),
    /* ImageList_*: echte Umsetzung in der Hilfs-DLL (extra2.c); die Platzhalter hier verdeckten sie (Rufus stuerzte ab) */
    A(StringFromGUID2), A(CLSIDFromString), A(GetOpenFileNameW), A(GetSaveFileNameW), A(GetOpenFileNameA), A(GetSaveFileNameA), AL(CommDlgExtendedError, f_ret0),
    AL(InitializeSecurityDescriptor, f_ret1), AL(SetSecurityDescriptorDacl, f_ret1), AL(SetSecurityDescriptorOwner, f_ret1), AL(SetSecurityDescriptorGroup, f_ret1), AL(SetSecurityDescriptorSacl, f_ret1), AL(InitializeAcl, f_ret1), AL(AddAccessAllowedAce, f_ret1), AL(IsValidSecurityDescriptor, f_ret1),
    { "??2@YAPAXI@Z", f_op_new, 0 }, { "??3@YAXPAX@Z", f_op_delete, 0 }, AL(__wgetmainargs, f_wgetmainargs), A(SystemTimeToFileTime), AL(AllowSetForegroundWindow, f_ret1), AL(IsOS, f_ret0), A(VariantInit), AL(VariantClear, f_ret0),
    AL(WSASendTo, f_wsa_nosupp), AL(WSARecvFrom, f_wsa_nosupp),
    AL(SetUnhandledExceptionFilter, f_ret0), AL(UnhandledExceptionFilter, f_ret1), A(IsBadWritePtr), A(GetTimeZoneInformation), A(SystemTimeToTzSpecificLocalTime), AL(HeapQueryInformation, f_err_nosupp), A(ProcessIdToSessionId), AL(VerSetConditionMask, f_ret0), AL(VerifyVersionInfoW, f_ret1), AL(DebugBreak, f_ret0), A(GetFileTime),
    A(CommandLineToArgvW),
    AL(GetModuleFileNameExW, f_err_nosupp), AL(GetModuleInformation, f_err_nosupp), AL(GetProcessMemoryInfo, f_err_nosupp),
    /* Fasern (ConvertThreadToFiber, CreateFiber, SwitchToFiber ...): echt in der Hilfs-DLL (faser.c), nicht mehr hier */
    AL(GetProcessHeaps, f_ret0), AL(GetDiskFreeSpaceA, f_err_nosupp),
    AL(HeapWalk, f_err_nosupp),
    AL(AddFontMemResourceEx, f_ret0), AL(RemoveFontMemResourceEx, f_ret0),
    AL(RegisterEventSourceW, f_ret0), AL(DeregisterEventSource, f_ret1), AL(ReportEventW, f_ret1), AL(RegOpenKeyA, f_status2), AL(ChoosePixelFormat, f_ret0), AL(SetPixelFormat, f_err_nosupp), AL(DescribePixelFormat, f_ret0), AL(GetPixelFormat, f_ret0), AL(SwapBuffers, f_err_nosupp), AL(GetAcceptExSockaddrs, f_ret0), AL(AcceptEx, f_acceptex),
    /* VS Code/Electron (userenv, ntdll): Gruppenrichtlinien-Benachrichtigung gibt es nicht, aber der Aufruf gelingt; Loader-Sperre ohne Wirkung */
    AL(CoGetMalloc, f_efail), AL(ActivateKeyboardLayout, f_ret1), AL(RegisterGPNotification, f_ret1), AL(UnregisterGPNotification, f_ret1), AL(LdrLockLoaderLock, f_ret0), AL(LdrUnlockLoaderLock, f_ret0),
    A(IsUserAnAdmin), A(EnumWindows), AL(OleInitialize, f_ret0), AL(OleUninitialize, f_ret0), /* CoCreateInstance: Hilfs-DLL (extra.c, winrt.c) */
};
const int w_api_k3_n = (int)(sizeof w_api_k3 / sizeof w_api_k3[0]);
