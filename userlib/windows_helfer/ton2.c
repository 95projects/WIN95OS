/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll: Ton fuer Windows-Programme, Teil 2 (Dez 2026) - alles, was ueber den Mischer der DLL laeuft (ton.c):
 *  - WINMM: waveOut* (ein Geraet), PlaySound/sndPlaySound (WAV aus Datei, Speicher oder Ressource; Systemklaenge als
 *    Alias), MessageBeep (Klangschema von Win95OS)
 *  - DirectSound: DirectSoundCreate/8, DirectSoundEnumerate, IDirectSound8, IDirectSoundBuffer8 (Primaer- und
 *    Sekundaerpuffer), IDirectSoundNotify, einfache 3D-Wirkung (IDirectSound3DBuffer/Listener: Abstand und Seite;
 *    ohne Doppler und Kegel). Aufnahme (DirectSoundCapture) gibt es nicht: DSERR_NODRIVER.
 *  - XAudio2 2.8/2.9: XAudio2Create, Quell-, Submix- und Mastering-Stimmen, Puffer mit Schleifen, Rueckrufe,
 *    Lautstaerken und Ausgabematrix. Effekte (Hall usw.) werden angenommen, aber nicht angewendet; xWMA und ADPCM
 *    sind nicht abspielbar. X3DAudio: Abstand und Seite, ohne Doppler/Filter.
 * Alle Quellen werden mit linearer Interpolation auf 48 kHz gebracht. */
#define _WIN32_WINNT 0x0A00
#define CINTERFACE
#include <windows.h>
#include <mmsystem.h>
#include <mmreg.h>
#include <dsound.h>
#include <xaudio2.h>
#include <stddef.h>
#include <string.h>
#include <wchar.h>
#include <math.h>
#include "ton.h"
/* Die DLL wird mit -ffreestanding gebaut: memcpy/memset waeren sonst Importe (je Abtastwert ein Aufruf in die
 * Windows-Schicht). Eingebettet ist es um ein Vielfaches schneller, besonders in der 32-Bit-Fassung. */
#pragma GCC optimize("no-math-errno")
#define memcpy __builtin_memcpy
#define memset __builtin_memset
#define sqrtf __builtin_sqrtf
extern LANGID WINAPI w95_GetUserDefaultUILanguage(void);

#define W WINAPI
#define SM STDMETHODCALLTYPE
#define G(n, a, b, c, d0, d1, d2, d3, d4, d5, d6, d7) static const GUID n = { a, b, c, { d0, d1, d2, d3, d4, d5, d6, d7 } }
G(g_IUnknown, 0x00000000, 0x0000, 0x0000, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46);
G(g_IDirectSound, 0x279AFA83, 0x4981, 0x11CE, 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60);
G(g_IDirectSound8, 0xC50A7E93, 0xF395, 0x4834, 0x9E, 0xF6, 0x7F, 0xA9, 0x9D, 0xE5, 0x09, 0x66);
G(g_IDirectSoundBuffer, 0x279AFA85, 0x4981, 0x11CE, 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60);
G(g_IDirectSoundBuffer8, 0x6825A449, 0x7524, 0x4D82, 0x92, 0x0F, 0x50, 0xE3, 0x6A, 0xB3, 0xAB, 0x1E);
G(g_IDirectSoundNotify, 0xB0210783, 0x89CD, 0x11D0, 0xAF, 0x08, 0x00, 0xA0, 0xC9, 0x25, 0xCD, 0x16);
G(g_IDirectSound3DBuffer, 0x279AFA86, 0x4981, 0x11CE, 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60);
G(g_IDirectSound3DListener, 0x279AFA84, 0x4981, 0x11CE, 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60);
G(g_CLSID_DirectSound, 0x47D4D946, 0x62E8, 0x11CF, 0x93, 0xBC, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00);
G(g_CLSID_DirectSound8, 0x3901CC3F, 0x84B5, 0x4FA4, 0xBA, 0x35, 0xAA, 0x81, 0x72, 0xB8, 0xA0, 0x9B);
G(g_DefaultPlayback, 0xDEF00000, 0x9C6D, 0x47ED, 0xAA, 0xF1, 0x4D, 0xDA, 0x8F, 0x2B, 0x5C, 0x03);
G(g_DefaultVoicePlayback, 0xDEF00002, 0x9C6D, 0x47ED, 0xAA, 0xF1, 0x4D, 0xDA, 0x8F, 0x2B, 0x5C, 0x03);
G(g_DefaultCapture, 0xDEF00001, 0x9C6D, 0x47ED, 0xAA, 0xF1, 0x4D, 0xDA, 0x8F, 0x2B, 0x5C, 0x03);
G(g_DefaultVoiceCapture, 0xDEF00003, 0x9C6D, 0x47ED, 0xAA, 0xF1, 0x4D, 0xDA, 0x8F, 0x2B, 0x5C, 0x03);
G(g_Geraet, 0x57393530, 0x0000, 0x0000, 0x00, 0x00, 0x74, 0x6F, 0x6E, 0x00, 0x00, 0x02);
G(g_IXAudio2, 0x2B02E3CF, 0x2E0B, 0x4EC3, 0xBE, 0x45, 0x1B, 0x2A, 0x3F, 0xE7, 0x21, 0x0D);
G(g_IXAudio2_8, 0x60D8DAC8, 0x5AA1, 0x4E8E, 0xB5, 0x97, 0x2F, 0x5E, 0x28, 0x83, 0xD4, 0x84);
#define GLEICH(a, b) (!memcmp((a), &(b), sizeof(GUID)))

static int de(void) { return (w95_GetUserDefaultUILanguage() & 0x3FF) == 0x07; }
static float lin_aus_hdb(LONG v) { if (v <= -10000) return 0.0f; if (v >= 0) return 1.0f; return powf(10.0f, (float)v / 2000.0f); }

/* Zeiger auf einen Frame einer Quelle mit linearer Interpolation zum naechsten (sofern vorhanden) */
static inline void frame_ip(const ton_fmt* f, const BYTE* a, const BYTE* b, float t, float* l, float* r) {
    float l0, r0; ton_frame(f, a, &l0, &r0);
    if (b && t > 0.0f) { float l1, r1; ton_frame(f, b, &l1, &r1); l0 += (l1 - l0) * t; r0 += (r1 - r0) * t; }
    *l = l0; *r = r0;
}

/* ═════════════════════════ waveOut ═════════════════════════ */
#define WO_MAGIE 0x57304F55u
typedef struct wo_geraet {
    DWORD magie;
    ton_quelle q;
    ton_fmt f;
    DWORD cb_art; DWORD_PTR cb, inst;
    WAVEHDR *kopf, *akt, *schleife_start;   /* kopf..akt: gespielt, aber in einer Schleife noch nicht fertig */
    DWORD fr; float frac;                    /* Frame im aktuellen Kopf, Bruchteil */
    DWORD schleifen;
    int pause;
    UINT64 bytes;
    float vl, vr;
} wo_geraet;
static DWORD wo_lautstaerke = 0xFFFFFFFF;   /* waveOutSetVolume(NULL, ...) */

static void wo_rr(void* a, void* b, void* c, void* d) {
    wo_geraet* g = (wo_geraet*)a; UINT msg = (UINT)(UINT_PTR)c; (void)d;
    switch (g->cb_art) {
        case CALLBACK_FUNCTION: if (g->cb) ((void (CALLBACK*)(HWAVEOUT, UINT, DWORD_PTR, DWORD_PTR, DWORD_PTR))g->cb)((HWAVEOUT)g, msg, g->inst, (DWORD_PTR)b, 0); break;
        case CALLBACK_EVENT: if (g->cb) SetEvent((HANDLE)g->cb); break;
        case CALLBACK_WINDOW: if (g->cb) PostMessageW((HWND)g->cb, msg == WOM_DONE ? MM_WOM_DONE : msg == WOM_OPEN ? MM_WOM_OPEN : MM_WOM_CLOSE, (WPARAM)g, (LPARAM)b); break;
        case CALLBACK_THREAD: if (g->cb) PostThreadMessageW((DWORD)g->cb, msg == WOM_DONE ? MM_WOM_DONE : msg == WOM_OPEN ? MM_WOM_OPEN : MM_WOM_CLOSE, (WPARAM)g, (LPARAM)b); break;
    }
}
/* Koepfe von kopf bis (ausschliesslich) bis als fertig melden */
static void wo_fertig_bis(wo_geraet* g, WAVEHDR* bis) {
    while (g->kopf && g->kopf != bis) {
        WAVEHDR* h = g->kopf; g->kopf = h->lpNext;
        h->dwFlags = (h->dwFlags & ~WHDR_INQUEUE) | WHDR_DONE;
        ton_rueckruf(wo_rr, g, h, (void*)(UINT_PTR)WOM_DONE, 0);
    }
}
static int wo_mische(ton_quelle* q, float* mix, int frames) {
    wo_geraet* g = (wo_geraet*)((char*)q - offsetof(wo_geraet, q));
    if (g->pause) return 0;
    float schritt = (float)g->f.rate / (float)TON_RATE;
    float vl = g->vl * (float)LOWORD(wo_lautstaerke) / 65535.0f, vr = g->vr * (float)HIWORD(wo_lautstaerke) / 65535.0f;
    int o = 0;
    while (o < frames && g->akt) {
        WAVEHDR* h = g->akt;
        if (g->fr == 0 && g->frac == 0 && (h->dwFlags & WHDR_BEGINLOOP) && !g->schleife_start) { g->schleife_start = h; g->schleifen = h->dwLoops ? h->dwLoops : 1; }
        DWORD n = h->dwBufferLength / (DWORD)g->f.block;
        if (g->fr >= n) {
            g->fr = 0; g->frac = 0;
            if ((h->dwFlags & WHDR_ENDLOOP) && g->schleife_start) {
                if (g->schleifen > 1) { g->schleifen--; g->akt = g->schleife_start; continue; }
                g->schleife_start = 0;
            }
            g->akt = h->lpNext;
            if (!g->schleife_start) wo_fertig_bis(g, g->akt);
            continue;
        }
        const BYTE* p = (const BYTE*)h->lpData + (size_t)g->fr * g->f.block;
        const BYTE* p2 = g->fr + 1 < n ? p + g->f.block : 0;
        float l, r; frame_ip(&g->f, p, p2, g->frac, &l, &r);
        mix[2 * o] += l * vl; mix[2 * o + 1] += r * vr; o++;
        g->frac += schritt;
        while (g->frac >= 1.0f) { g->frac -= 1.0f; g->fr++; g->bytes += (UINT64)g->f.block; }
    }
    return 0;
}
static wo_geraet* wo_liste[64];   /* offene Geraete: Handles werden gegen diese Liste geprueft */
static wo_geraet* wo_hol(HWAVEOUT h) {
    if (!h) return 0;
    for (int i = 0; i < 64; i++) if (wo_liste[i] == (wo_geraet*)h) return wo_liste[i]->magie == WO_MAGIE ? wo_liste[i] : 0;
    return 0;
}

UINT W w95_waveOutGetNumDevs(void) { return ton_hardware() ? 1 : 0; }
static void wo_caps_name(WCHAR* n, int max) {
    char t[64] = ""; w95k_Ton(TK_NAME, (intptr_t)t, sizeof t, 0);
    WCHAR w[64]; int i = 0; for (; t[i] && i < 63; i++) w[i] = (WCHAR)(BYTE)t[i]; w[i] = 0;
    WCHAR s[96]; lstrcpyW(s, de() ? L"Lautsprecher (" : L"Speakers ("); lstrcatW(s, w[0] ? w : L"Win95OS"); lstrcatW(s, L")");
    lstrcpynW(n, s, max);
}
static int wo_id_ok(UINT_PTR id) { return id == 0 || id == WAVE_MAPPER || wo_hol((HWAVEOUT)id); }
MMRESULT W w95_waveOutGetDevCapsW(UINT_PTR id, LPWAVEOUTCAPSW c, UINT n) {
    if (!ton_hardware()) return MMSYSERR_NODRIVER;
    if (!wo_id_ok(id)) return MMSYSERR_BADDEVICEID;
    if (!c || n < sizeof(WAVEOUTCAPSW)) return MMSYSERR_INVALPARAM;
    memset(c, 0, sizeof *c);
    c->wMid = 1; c->wPid = 1; c->vDriverVersion = 0x0100; wo_caps_name(c->szPname, 32);
    c->dwFormats = 0xFFFFF; c->wChannels = 2; c->dwSupport = WAVECAPS_VOLUME | WAVECAPS_LRVOLUME | WAVECAPS_SAMPLEACCURATE;
    return MMSYSERR_NOERROR;
}
MMRESULT W w95_waveOutGetDevCapsA(UINT_PTR id, LPWAVEOUTCAPSA c, UINT n) {
    WAVEOUTCAPSW w; MMRESULT r = w95_waveOutGetDevCapsW(id, &w, sizeof w);
    if (r) return r;
    if (!c || n < sizeof(WAVEOUTCAPSA)) return MMSYSERR_INVALPARAM;
    memset(c, 0, sizeof *c);
    c->wMid = w.wMid; c->wPid = w.wPid; c->vDriverVersion = w.vDriverVersion; c->dwFormats = w.dwFormats; c->wChannels = w.wChannels; c->dwSupport = w.dwSupport;
    WideCharToMultiByte(CP_ACP, 0, w.szPname, -1, c->szPname, 32, 0, 0);
    return MMSYSERR_NOERROR;
}
MMRESULT W w95_waveOutOpen(LPHWAVEOUT ph, UINT id, LPCWAVEFORMATEX fmt, DWORD_PTR cb, DWORD_PTR inst, DWORD fl) {
    if (!ton_hardware()) return MMSYSERR_NODRIVER;
    if (id != 0 && id != WAVE_MAPPER) return MMSYSERR_BADDEVICEID;
    ton_fmt f;
    if (!fmt) return MMSYSERR_INVALPARAM;
    if (!ton_fmt_lesen(fmt, &f)) return WAVERR_BADFORMAT;
    if (fl & WAVE_FORMAT_QUERY) return MMSYSERR_NOERROR;
    if (!ph) return MMSYSERR_INVALPARAM;
    wo_geraet* g = (wo_geraet*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *g);
    if (!g) return MMSYSERR_NOMEM;
    g->magie = WO_MAGIE; g->f = f; g->cb_art = fl & CALLBACK_TYPEMASK; g->cb = cb; g->inst = inst; g->vl = g->vr = 1.0f;
    g->q.mische = wo_mische;
    ton_sperre();
    int platz = -1; for (int i = 0; i < 64; i++) if (!wo_liste[i]) { platz = i; break; }
    if (platz >= 0) wo_liste[platz] = g;
    ton_frei();
    if (platz < 0) { HeapFree(GetProcessHeap(), 0, g); return MMSYSERR_ALLOCATED; }
    *ph = (HWAVEOUT)g;
    wo_rr(g, 0, (void*)(UINT_PTR)WOM_OPEN, 0);
    return MMSYSERR_NOERROR;
}
MMRESULT W w95_waveOutClose(HWAVEOUT h) {
    wo_geraet* g = wo_hol(h); if (!g) return MMSYSERR_INVALHANDLE;
    ton_sperre();
    if (g->kopf) { ton_frei(); return WAVERR_STILLPLAYING; }
    ton_quelle_weg(&g->q); g->magie = 0;
    for (int i = 0; i < 64; i++) if (wo_liste[i] == g) wo_liste[i] = 0;
    ton_frei();
    wo_rr(g, 0, (void*)(UINT_PTR)WOM_CLOSE, 0);
    /* Rueckrufe dieses Geraets koennen noch in der Warteschlange stehen: Speicher erst nach dem naechsten Durchgang frei */
    LONG d = ton_durchgaenge; for (int i = 0; i < 50 && ton_durchgaenge - d < 2; i++) Sleep(10);
    HeapFree(GetProcessHeap(), 0, g);
    return MMSYSERR_NOERROR;
}
MMRESULT W w95_waveOutPrepareHeader(HWAVEOUT h, LPWAVEHDR w, UINT n) {
    if (!wo_hol(h)) return MMSYSERR_INVALHANDLE;
    if (!w || n < sizeof(WAVEHDR)) return MMSYSERR_INVALPARAM;
    if (w->dwFlags & WHDR_INQUEUE) return WAVERR_STILLPLAYING;
    w->dwFlags |= WHDR_PREPARED; return MMSYSERR_NOERROR;
}
MMRESULT W w95_waveOutUnprepareHeader(HWAVEOUT h, LPWAVEHDR w, UINT n) {
    if (!wo_hol(h)) return MMSYSERR_INVALHANDLE;
    if (!w || n < sizeof(WAVEHDR)) return MMSYSERR_INVALPARAM;
    if (w->dwFlags & WHDR_INQUEUE) return WAVERR_STILLPLAYING;
    w->dwFlags &= ~WHDR_PREPARED; return MMSYSERR_NOERROR;
}
MMRESULT W w95_waveOutWrite(HWAVEOUT h, LPWAVEHDR w, UINT n) {
    wo_geraet* g = wo_hol(h); if (!g) return MMSYSERR_INVALHANDLE;
    if (!w || n < sizeof(WAVEHDR)) return MMSYSERR_INVALPARAM;
    if (!(w->dwFlags & WHDR_PREPARED)) return WAVERR_UNPREPARED;
    if (w->dwFlags & WHDR_INQUEUE) return WAVERR_STILLPLAYING;
    ton_sperre();
    w->dwFlags = (w->dwFlags & ~WHDR_DONE) | WHDR_INQUEUE; w->lpNext = 0;
    if (!g->kopf) { g->kopf = g->akt = w; g->fr = 0; g->frac = 0; }
    else { WAVEHDR* e = g->kopf; while (e->lpNext) e = e->lpNext; e->lpNext = w; if (!g->akt) { g->akt = w; g->fr = 0; g->frac = 0; } }
    ton_quelle_dazu(&g->q);
    ton_frei();
    return MMSYSERR_NOERROR;
}
MMRESULT W w95_waveOutPause(HWAVEOUT h) { wo_geraet* g = wo_hol(h); if (!g) return MMSYSERR_INVALHANDLE; g->pause = 1; return MMSYSERR_NOERROR; }
MMRESULT W w95_waveOutRestart(HWAVEOUT h) { wo_geraet* g = wo_hol(h); if (!g) return MMSYSERR_INVALHANDLE; g->pause = 0; return MMSYSERR_NOERROR; }
MMRESULT W w95_waveOutReset(HWAVEOUT h) {
    wo_geraet* g = wo_hol(h); if (!g) return MMSYSERR_INVALHANDLE;
    ton_sperre();
    g->schleife_start = 0; wo_fertig_bis(g, 0); g->akt = 0; g->fr = 0; g->frac = 0; g->bytes = 0; g->pause = 0;
    ton_frei();
    /* Windows meldet die Koepfe vor der Rueckkehr als fertig: auf den naechsten Durchgang warten */
    LONG d = ton_durchgaenge; for (int i = 0; i < 50 && ton_durchgaenge - d < 2; i++) Sleep(10);
    return MMSYSERR_NOERROR;
}
MMRESULT W w95_waveOutBreakLoop(HWAVEOUT h) { wo_geraet* g = wo_hol(h); if (!g) return MMSYSERR_INVALHANDLE; ton_sperre(); g->schleifen = 1; ton_frei(); return MMSYSERR_NOERROR; }
MMRESULT W w95_waveOutGetPosition(HWAVEOUT h, LPMMTIME t, UINT n) {
    wo_geraet* g = wo_hol(h); if (!g) return MMSYSERR_INVALHANDLE;
    if (!t || n < sizeof(MMTIME)) return MMSYSERR_INVALPARAM;
    UINT64 b = g->bytes;
    switch (t->wType) {
        case TIME_SAMPLES: t->u.sample = (DWORD)(b / (UINT64)g->f.block); break;
        case TIME_MS: t->u.ms = (DWORD)(b * 1000 / ((UINT64)g->f.block * (UINT64)g->f.rate)); break;
        default: t->wType = TIME_BYTES; t->u.cb = (DWORD)b; break;
    }
    return MMSYSERR_NOERROR;
}
MMRESULT W w95_waveOutGetVolume(HWAVEOUT h, LPDWORD v) {
    if (!v) return MMSYSERR_INVALPARAM;
    if (!h || (UINT_PTR)h == 0) { *v = wo_lautstaerke; return MMSYSERR_NOERROR; }
    wo_geraet* g = wo_hol(h); if (!g) { *v = wo_lautstaerke; return MMSYSERR_NOERROR; }
    *v = (DWORD)(g->vl * 65535.0f + 0.5f) | ((DWORD)(g->vr * 65535.0f + 0.5f) << 16); return MMSYSERR_NOERROR;
}
MMRESULT W w95_waveOutSetVolume(HWAVEOUT h, DWORD v) {
    wo_geraet* g = h ? wo_hol(h) : 0;
    if (!g) { wo_lautstaerke = v; return MMSYSERR_NOERROR; }
    g->vl = (float)LOWORD(v) / 65535.0f; g->vr = (float)HIWORD(v) / 65535.0f; return MMSYSERR_NOERROR;
}
MMRESULT W w95_waveOutGetID(HWAVEOUT h, LPUINT id) { if (!wo_hol(h)) return MMSYSERR_INVALHANDLE; if (!id) return MMSYSERR_INVALPARAM; *id = 0; return MMSYSERR_NOERROR; }
MMRESULT W w95_waveOutMessage(HWAVEOUT h, UINT m, DWORD_PTR a, DWORD_PTR b) { (void)h; (void)m; (void)a; (void)b; return MMSYSERR_NOTSUPPORTED; }
MMRESULT W w95_waveOutGetPitch(HWAVEOUT h, LPDWORD p) { (void)h; (void)p; return MMSYSERR_NOTSUPPORTED; }
MMRESULT W w95_waveOutSetPitch(HWAVEOUT h, DWORD p) { (void)h; (void)p; return MMSYSERR_NOTSUPPORTED; }
MMRESULT W w95_waveOutGetPlaybackRate(HWAVEOUT h, LPDWORD p) { (void)h; (void)p; return MMSYSERR_NOTSUPPORTED; }
MMRESULT W w95_waveOutSetPlaybackRate(HWAVEOUT h, DWORD p) { (void)h; (void)p; return MMSYSERR_NOTSUPPORTED; }
static const char* mm_text(MMRESULT e) {
    switch (e) {
        case MMSYSERR_NOERROR: return "Kein Fehler.";
        case MMSYSERR_BADDEVICEID: return "Die Geraetekennung ist ungueltig.";
        case MMSYSERR_NODRIVER: return "Es ist keine Tonhardware vorhanden.";
        case MMSYSERR_NOMEM: return "Nicht genug Speicher.";
        case MMSYSERR_INVALHANDLE: return "Ungueltiges Handle.";
        case MMSYSERR_NOTSUPPORTED: return "Diese Funktion wird nicht unterstuetzt.";
        case WAVERR_BADFORMAT: return "Dieses Tonformat kann nicht abgespielt werden.";
        case WAVERR_STILLPLAYING: return "Es wird noch abgespielt.";
        case WAVERR_UNPREPARED: return "Der Puffer wurde nicht vorbereitet.";
        default: return "Unbekannter Fehler.";
    }
}
MMRESULT W w95_waveOutGetErrorTextA(MMRESULT e, LPSTR t, UINT n) { if (!t || !n) return MMSYSERR_INVALPARAM; lstrcpynA(t, mm_text(e), (int)n); return MMSYSERR_NOERROR; }
MMRESULT W w95_waveOutGetErrorTextW(MMRESULT e, LPWSTR t, UINT n) { if (!t || !n) return MMSYSERR_INVALPARAM; MultiByteToWideChar(CP_ACP, 0, mm_text(e), -1, t, (int)n); t[n - 1] = 0; return MMSYSERR_NOERROR; }

/* ═════════════════════════ PlaySound / sndPlaySound / MessageBeep ═════════════════════════ */
typedef struct klang {
    ton_quelle q;
    ton_fmt f;
    BYTE* daten; DWORD frames, fr; float frac;
    int schleife; volatile int fertig;
} klang;
static klang* ps_aktiv = 0;
static int klang_mische(ton_quelle* q, float* mix, int frames) {
    klang* k = (klang*)((char*)q - offsetof(klang, q));
    float schritt = (float)k->f.rate / (float)TON_RATE;
    for (int o = 0; o < frames; o++) {
        if (k->fr >= k->frames) {
            if (k->schleife && k->frames) { k->fr = 0; k->frac = 0; }
            else { k->fertig = 1; return 1; }
        }
        const BYTE* p = k->daten + (size_t)k->fr * k->f.block;
        float l, r; frame_ip(&k->f, p, k->fr + 1 < k->frames ? p + k->f.block : 0, k->frac, &l, &r);
        mix[2 * o] += l; mix[2 * o + 1] += r;
        k->frac += schritt;
        while (k->frac >= 1.0f) { k->frac -= 1.0f; k->fr++; }
    }
    return 0;
}
/* alter Klang: aus dem Mischer nehmen (Sperre gehalten); Speicher gibt der naechste Aufruf frei */
static klang* ps_alt = 0;
static void ps_stopp(void) {
    if (ps_aktiv) { ton_quelle_weg(&ps_aktiv->q); ps_aktiv->fertig = 1; if (ps_alt) { HeapFree(GetProcessHeap(), 0, ps_alt->daten); HeapFree(GetProcessHeap(), 0, ps_alt); } ps_alt = ps_aktiv; ps_aktiv = 0; }
}
static int alias_klang(const WCHAR* n) {
    static const struct { const WCHAR* n; int k; } t[] = {
        { L"SystemAsterisk", KLANG_WARNUNG }, { L"SystemDefault", KLANG_WARNUNG }, { L".Default", KLANG_WARNUNG }, { L"SystemExclamation", KLANG_WARNUNG },
        { L"SystemQuestion", KLANG_WARNUNG }, { L"SystemNotification", KLANG_WARNUNG }, { L"Notification.Default", KLANG_WARNUNG },
        { L"SystemHand", KLANG_FEHLER }, { L"SystemCriticalStop", KLANG_FEHLER }, { L"SystemStart", KLANG_START }, { L"WindowsLogon", KLANG_START },
        { L"SystemExit", KLANG_ENDE }, { L"WindowsLogoff", KLANG_ENDE }, { L"EmptyRecycleBin", KLANG_PAPIERKORB },
        { L"MenuCommand", KLANG_MENUE }, { L"MenuPopup", KLANG_MENUE } };
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) if (!lstrcmpiW(n, t[i].n)) return t[i].k;
    return -1;
}
static int alias_id_klang(UINT_PTR id) {
    switch (id) {
        case 0x4853: return KLANG_FEHLER;                                            /* SND_ALIAS_SYSTEMHAND */
        case 0x5353: case 0x5753: return KLANG_START;                                /* START, WELCOME */
        case 0x4553: return KLANG_ENDE;                                              /* EXIT */
        case 0x2A53: case 0x2153: case 0x3F53: case 0x4453: return KLANG_WARNUNG;    /* ASTERISK, EXCLAMATION, QUESTION, DEFAULT */
    }
    return -1;
}
static BYTE* datei_lesen(const WCHAR* name, DWORD* n) {
    HANDLE h = CreateFileW(name, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD g = GetFileSize(h, 0);
    BYTE* p = (g && g < 256u * 1024 * 1024) ? (BYTE*)HeapAlloc(GetProcessHeap(), 0, g) : 0;
    DWORD r = 0;
    if (p && (!ReadFile(h, p, g, &r, 0) || r != g)) { HeapFree(GetProcessHeap(), 0, p); p = 0; }
    CloseHandle(h);
    *n = g; return p;
}
static BOOL ps_wav(const BYTE* d, DWORD n, DWORD fl) {
    WAVEFORMATEXTENSIBLE wf; const BYTE* daten; DWORD laenge; ton_fmt f;
    if (!ton_wav_lesen(d, n, &wf.Format, &daten, &laenge) || !ton_fmt_lesen(&wf.Format, &f)) return FALSE;
    klang* k = (klang*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *k);
    BYTE* kopie = (BYTE*)HeapAlloc(GetProcessHeap(), 0, laenge ? laenge : 1);
    if (!k || !kopie) { if (k) HeapFree(GetProcessHeap(), 0, k); if (kopie) HeapFree(GetProcessHeap(), 0, kopie); return FALSE; }
    memcpy(kopie, daten, laenge);
    k->q.mische = klang_mische; k->f = f; k->daten = kopie; k->frames = laenge / (DWORD)f.block;
    k->schleife = (fl & SND_LOOP) && (fl & SND_ASYNC);
    ton_sperre(); ps_stopp(); ps_aktiv = k; ton_quelle_dazu(&k->q); ton_frei();
    if (!(fl & SND_ASYNC)) { while (!k->fertig) Sleep(10); Sleep((DWORD)ton_latenz_ms()); }   /* SND_SYNC: bis der Klang zu Ende zu hoeren ist */
    return TRUE;
}
static BOOL ps_system(int k) { if (k < 0) return FALSE; w95k_Ton(TK_KLANG, k, 0, 0); return TRUE; }
BOOL W w95_PlaySoundW(LPCWSTR n, HMODULE mod, DWORD fl) {
    if (!n || (fl & SND_PURGE)) { ton_sperre(); ps_stopp(); ton_frei(); return TRUE; }
    if ((fl & SND_NOSTOP) && ps_aktiv && !ps_aktiv->fertig) return FALSE;
    if (!ton_hardware()) return FALSE;
    BOOL ok = FALSE;
    if ((fl & SND_ALIAS_ID) == SND_ALIAS_ID) ok = ps_system(alias_id_klang((UINT_PTR)n));
    else if ((fl & SND_RESOURCE) == SND_RESOURCE) {
        HRSRC r = FindResourceW(mod, n, L"WAVE");
        HGLOBAL g = r ? LoadResource(mod, r) : 0;
        const BYTE* p = g ? (const BYTE*)LockResource(g) : 0;
        if (p) ok = ps_wav(p, SizeofResource(mod, r), fl);
    } else if (fl & SND_MEMORY) {
        const BYTE* p = (const BYTE*)n; DWORD g = 0;
        if (p && !memcmp(p, "RIFF", 4)) { memcpy(&g, p + 4, 4); g += 8; }   /* wie unter Windows: der Zeiger muss gueltig sein */
        if (g > 8) ok = ps_wav(p, g, fl);
    } else {
        int k = (fl & SND_FILENAME) ? -1 : alias_klang(n);
        if (k >= 0) ok = ps_system(k);
        else if (!(fl & SND_ALIAS) || (fl & SND_FILENAME)) {
            DWORD g = 0; BYTE* p = datei_lesen(n, &g);
            if (!p) {   /* wie Windows: auch unter Windows\Media suchen (Win95OS: C:\WIN95OS\TOENE) */
                WCHAR t[MAX_PATH]; lstrcpyW(t, L"C:\\WIN95OS\\TOENE\\"); lstrcatW(t, n);
                if (!wcschr(n, L'.')) lstrcatW(t, L".wav");
                p = datei_lesen(t, &g);
            }
            if (p) { ok = ps_wav(p, g, fl); HeapFree(GetProcessHeap(), 0, p); }
        }
    }
    if (!ok && !(fl & SND_NODEFAULT)) ps_system(KLANG_WARNUNG);   /* Standardklang wie unter Windows */
    return ok;
}
BOOL W w95_PlaySoundA(LPCSTR n, HMODULE mod, DWORD fl) {
    if (!n || (fl & SND_MEMORY) || (fl & SND_ALIAS_ID) == SND_ALIAS_ID || ((fl & SND_RESOURCE) == SND_RESOURCE && IS_INTRESOURCE(n)))
        return w95_PlaySoundW((LPCWSTR)n, mod, fl);
    WCHAR w[MAX_PATH]; MultiByteToWideChar(CP_ACP, 0, n, -1, w, MAX_PATH); w[MAX_PATH - 1] = 0;
    return w95_PlaySoundW(w, mod, fl);
}
BOOL W w95_PlaySound(LPCSTR n, HMODULE mod, DWORD fl) { return w95_PlaySoundA(n, mod, fl); }
BOOL W w95_sndPlaySoundW(LPCWSTR n, UINT fl) { return w95_PlaySoundW(n, 0, fl & (SND_ASYNC | SND_NODEFAULT | SND_MEMORY | SND_LOOP | SND_NOSTOP)); }
BOOL W w95_sndPlaySoundA(LPCSTR n, UINT fl) { return w95_PlaySoundA(n, 0, fl & (SND_ASYNC | SND_NODEFAULT | SND_MEMORY | SND_LOOP | SND_NOSTOP)); }
BOOL W w95_MessageBeep(UINT t) {
    int k = (t == MB_ICONHAND) ? KLANG_FEHLER : KLANG_WARNUNG;   /* Win95OS hat einen Fehler- und einen Warnklang */
    if (ton_hardware()) w95k_Ton(TK_KLANG, k, 0, 0);
    return TRUE;
}

/* ═════════════════════════ DirectSound ═════════════════════════ */
#define DSE_INVALIDPARAM ((HRESULT)0x80070057)
typedef struct ds_daten { LONG ref; BYTE* p; DWORD n; } ds_daten;
typedef struct ds_obj ds_obj;
typedef struct { float x, y, z; } v3;
typedef struct ds_puffer {
    IDirectSoundBuffer8 i;
    IDirectSoundNotify notify;
    IDirectSound3DBuffer b3d;
    IDirectSound3DListener lis;   /* nur Primaerpuffer */
    LONG ref;
    ton_quelle q;
    ds_obj* ds;
    ds_daten* d;
    ton_fmt f; WAVEFORMATEXTENSIBLE wfx;
    DWORD flags; int primaer;
    int spielt, schleife;
    DWORD fr; float frac;
    DWORD freq; LONG vol, pan;
    DSBPOSITIONNOTIFY* nt; DWORD n_nt;
    /* 3D */
    v3 pos; float min_d, max_d; DWORD modus;
    struct ds_puffer* next;
} ds_puffer;
struct ds_obj {
    IDirectSound8 i;
    LONG ref; int init;
    ds_puffer* primaer;
    ds_puffer* puffer;
    /* Hoerer (3D) */
    v3 l_pos, l_vorn, l_oben; float l_abstand, l_rolloff;
};
#define DSP(x, feld) ((ds_puffer*)((char*)(x) - offsetof(ds_puffer, feld)))
#define DSO(x) ((ds_obj*)(x))

static ULONG ds_puffer_release(ds_puffer* b);
static float v3_laenge(v3 a) { return sqrtf(a.x * a.x + a.y * a.y + a.z * a.z); }
/* 3D: Daempfung nach Abstand (DirectSound-Modell: Mindestabstand / Abstand, mit Abklingfaktor) und Seite (rechts/links) */
static void ds_3d(ds_puffer* b, float* gl, float* gr) {
    ds_obj* o = b->ds;
    if (b->modus == DS3DMODE_DISABLE) { *gl = *gr = 1.0f; return; }
    v3 d = b->pos;
    if (b->modus == DS3DMODE_NORMAL) { d.x -= o->l_pos.x; d.y -= o->l_pos.y; d.z -= o->l_pos.z; }
    float ab = v3_laenge(d) * (o->l_abstand > 0 ? o->l_abstand : 1.0f);
    float mn = b->min_d > 0 ? b->min_d : 1.0f;
    if (ab > b->max_d) ab = b->max_d;
    float g = ab <= mn ? 1.0f : mn / (mn + (ab - mn) * (o->l_rolloff >= 0 ? o->l_rolloff : 1.0f));
    /* rechts = oben x vorn (linkshaendiges System wie Direct3D) */
    v3 f = o->l_vorn, u = o->l_oben;
    v3 re = { u.y * f.z - u.z * f.y, u.z * f.x - u.x * f.z, u.x * f.y - u.y * f.x };
    float rl = v3_laenge(re), dl = v3_laenge(d);
    float seite = (rl > 0 && dl > 0) ? (d.x * re.x + d.y * re.y + d.z * re.z) / (rl * dl) : 0.0f;
    *gl = g * sqrtf((1.0f - seite) * 0.5f) * 1.4142f; *gr = g * sqrtf((1.0f + seite) * 0.5f) * 1.4142f;
    if (*gl > g) *gl = g; if (*gr > g) *gr = g;
}
static void ds_notify(ds_puffer* b, DWORD alt, DWORD neu, int umlauf) {
    for (DWORD i = 0; i < b->n_nt; i++) {
        DWORD o = b->nt[i].dwOffset;
        if (o == DSBPN_OFFSETSTOP) continue;
        int treffer = umlauf ? (o >= alt || o < neu) : (o >= alt && o < neu);
        if (treffer && b->nt[i].hEventNotify) SetEvent(b->nt[i].hEventNotify);
    }
}
static void ds_stopp_notify(ds_puffer* b) { for (DWORD i = 0; i < b->n_nt; i++) if (b->nt[i].dwOffset == DSBPN_OFFSETSTOP && b->nt[i].hEventNotify) SetEvent(b->nt[i].hEventNotify); }
static int ds_mische(ton_quelle* q, float* mix, int frames) {
    ds_puffer* b = (ds_puffer*)((char*)q - offsetof(ds_puffer, q));
    if (!b->spielt) return 1;
    DWORD n = b->d->n / (DWORD)b->f.block;
    if (!n) { b->spielt = 0; return 1; }
    float rate = b->freq ? (float)b->freq : (float)b->f.rate;
    float schritt = rate / (float)TON_RATE;
    float v = lin_aus_hdb(b->vol) * (b->ds->primaer ? lin_aus_hdb(b->ds->primaer->vol) : 1.0f);
    float gl = v, gr = v;
    if (b->pan > 0) gl *= lin_aus_hdb(-b->pan); else if (b->pan < 0) gr *= lin_aus_hdb(b->pan);
    int drei = (b->flags & DSBCAPS_CTRL3D) != 0;
    if (drei) { float a, c; ds_3d(b, &a, &c); gl *= a; gr *= c; }
    DWORD alt = b->fr * (DWORD)b->f.block; int umlauf = 0;
    for (int o = 0; o < frames; o++) {
        if (b->fr >= n) {
            if (b->schleife) { b->fr = 0; umlauf = 1; }
            else { ds_notify(b, alt, n * (DWORD)b->f.block, 0); b->spielt = 0; b->fr = 0; b->frac = 0; ds_stopp_notify(b); return 1; }
        }
        const BYTE* p = b->d->p + (size_t)b->fr * b->f.block;
        const BYTE* p2 = b->fr + 1 < n ? p + b->f.block : (b->schleife ? b->d->p : 0);
        float l, r; frame_ip(&b->f, p, p2, b->frac, &l, &r);
        if (drei) { l = r = (l + r) * 0.5f; }
        mix[2 * o] += l * gl; mix[2 * o + 1] += r * gr;
        b->frac += schritt;
        while (b->frac >= 1.0f) { b->frac -= 1.0f; b->fr++; }
    }
    DWORD neu = (b->fr % n) * (DWORD)b->f.block;
    if (b->n_nt) ds_notify(b, alt, neu, umlauf || neu < alt);
    return 0;
}
static DWORD ds_schreib_vorsprung(ds_puffer* b) {
    DWORD v = (DWORD)(b->freq ? b->freq : (DWORD)b->f.rate) / 100 * 3 * (DWORD)b->f.block;   /* 30 ms vor der Abspielposition */
    return b->d->n ? v % b->d->n : 0;
}

/* ── IDirectSoundBuffer8 ── */
#define DB(x) DSP(x, i)
static HRESULT ds_puffer_qi(ds_puffer* b, REFIID i, void** pp) {
    if (!pp) return E_POINTER;
    *pp = 0;
    if (GLEICH(i, g_IUnknown) || GLEICH(i, g_IDirectSoundBuffer) || GLEICH(i, g_IDirectSoundBuffer8)) *pp = &b->i;
    else if (GLEICH(i, g_IDirectSoundNotify) && !b->primaer) *pp = &b->notify;
    else if (GLEICH(i, g_IDirectSound3DBuffer) && !b->primaer && (b->flags & DSBCAPS_CTRL3D)) *pp = &b->b3d;
    else if (GLEICH(i, g_IDirectSound3DListener) && b->primaer) *pp = &b->lis;
    else return E_NOINTERFACE;
    InterlockedIncrement(&b->ref); return S_OK;
}
static HRESULT SM db_qi(IDirectSoundBuffer8* t, REFIID i, void** pp) { return ds_puffer_qi(DB(t), i, pp); }
static ULONG SM db_addref(IDirectSoundBuffer8* t) { return (ULONG)InterlockedIncrement(&DB(t)->ref); }
static ULONG SM db_release(IDirectSoundBuffer8* t) { return ds_puffer_release(DB(t)); }
static HRESULT SM db_caps(IDirectSoundBuffer8* t, LPDSBCAPS c) {
    ds_puffer* b = DB(t); if (!c || c->dwSize < sizeof(DSBCAPS)) return DSE_INVALIDPARAM;
    c->dwFlags = b->flags | DSBCAPS_LOCSOFTWARE; c->dwBufferBytes = b->primaer ? 4096 * (DWORD)b->f.block : b->d->n; c->dwUnlockTransferRate = 0; c->dwPlayCpuOverhead = 0;
    return DS_OK;
}
static HRESULT SM db_pos(IDirectSoundBuffer8* t, LPDWORD play, LPDWORD wr) {
    ds_puffer* b = DB(t);
    if (b->primaer) { if (play) *play = 0; if (wr) *wr = 0; return DS_OK; }
    ton_sperre();
    DWORD p = b->fr * (DWORD)b->f.block; if (p >= b->d->n) p = 0;
    DWORD w = b->spielt ? (p + ds_schreib_vorsprung(b)) % b->d->n : p;
    ton_frei();
    if (play) *play = p; if (wr) *wr = w;
    return DS_OK;
}
static HRESULT SM db_getfmt(IDirectSoundBuffer8* t, LPWAVEFORMATEX w, DWORD n, LPDWORD geschr) {
    ds_puffer* b = DB(t);
    DWORD g = sizeof(WAVEFORMATEX) + b->wfx.Format.cbSize;
    if (geschr) *geschr = g;
    if (!w) return geschr ? DS_OK : DSE_INVALIDPARAM;
    if (n < g) { if (n >= sizeof(WAVEFORMATEX)) { memcpy(w, &b->wfx, sizeof(WAVEFORMATEX)); w->cbSize = 0; if (geschr) *geschr = sizeof(WAVEFORMATEX); return DS_OK; } return DSE_INVALIDPARAM; }
    memcpy(w, &b->wfx, g); return DS_OK;
}
static HRESULT SM db_getvol(IDirectSoundBuffer8* t, LPLONG v) { if (!v) return DSE_INVALIDPARAM; *v = DB(t)->vol; return DS_OK; }
static HRESULT SM db_getpan(IDirectSoundBuffer8* t, LPLONG v) { if (!v) return DSE_INVALIDPARAM; *v = DB(t)->pan; return DS_OK; }
static HRESULT SM db_getfreq(IDirectSoundBuffer8* t, LPDWORD v) { ds_puffer* b = DB(t); if (!v) return DSE_INVALIDPARAM; *v = b->freq ? b->freq : (DWORD)b->f.rate; return DS_OK; }
static HRESULT SM db_status(IDirectSoundBuffer8* t, LPDWORD s) {
    ds_puffer* b = DB(t); if (!s) return DSE_INVALIDPARAM;
    *s = b->primaer ? DSBSTATUS_PLAYING | DSBSTATUS_LOOPING : (b->spielt ? DSBSTATUS_PLAYING | (b->schleife ? DSBSTATUS_LOOPING : 0) : 0);
    return DS_OK;
}
static HRESULT SM db_init(IDirectSoundBuffer8* t, LPDIRECTSOUND d, LPCDSBUFFERDESC desc) { (void)t; (void)d; (void)desc; return DSERR_ALREADYINITIALIZED; }
static HRESULT SM db_lock(IDirectSoundBuffer8* t, DWORD off, DWORD n, LPVOID* p1, LPDWORD n1, LPVOID* p2, LPDWORD n2, DWORD fl) {
    ds_puffer* b = DB(t);
    if (b->primaer) return DSERR_PRIOLEVELNEEDED;   /* direktes Schreiben in den Primaerpuffer gibt es nicht */
    if (!p1 || !n1) return DSE_INVALIDPARAM;
    DWORD gr = b->d->n;
    if (fl & DSBLOCK_FROMWRITECURSOR) { DWORD w; db_pos(t, 0, &w); off = w; }
    if (fl & DSBLOCK_ENTIREBUFFER) n = gr;
    if (off >= gr || n > gr || !n) return DSE_INVALIDPARAM;
    DWORD a = gr - off; if (a > n) a = n;
    *p1 = b->d->p + off; *n1 = a;
    if (p2) *p2 = n > a ? b->d->p : 0;
    if (n2) *n2 = n > a && p2 ? n - a : 0;
    return DS_OK;
}
static HRESULT SM db_play(IDirectSoundBuffer8* t, DWORD r1, DWORD prio, DWORD fl) {
    (void)r1; (void)prio;
    ds_puffer* b = DB(t);
    if (b->primaer) return DS_OK;
    ton_sperre();
    b->schleife = (fl & DSBPLAY_LOOPING) ? 1 : 0;
    if (!b->spielt) { b->spielt = 1; ton_quelle_dazu(&b->q); }
    ton_frei();
    return DS_OK;
}
static HRESULT SM db_setpos(IDirectSoundBuffer8* t, DWORD p) {
    ds_puffer* b = DB(t);
    if (b->primaer) return DSERR_INVALIDCALL;
    if (p >= b->d->n) return DSE_INVALIDPARAM;
    ton_sperre(); b->fr = p / (DWORD)b->f.block; b->frac = 0; ton_frei();
    return DS_OK;
}
static HRESULT SM db_setfmt(IDirectSoundBuffer8* t, LPCWAVEFORMATEX w) {
    ds_puffer* b = DB(t);
    if (!b->primaer) return DSERR_INVALIDCALL;
    ton_fmt f; if (!w || !ton_fmt_lesen(w, &f)) return DSERR_BADFORMAT;
    b->f = f; memset(&b->wfx, 0, sizeof b->wfx); memcpy(&b->wfx, w, sizeof(WAVEFORMATEX) + (w->wFormatTag == WAVE_FORMAT_EXTENSIBLE ? 22 : 0));
    if (w->wFormatTag != WAVE_FORMAT_EXTENSIBLE) b->wfx.Format.cbSize = 0;
    return DS_OK;
}
static HRESULT SM db_setvol(IDirectSoundBuffer8* t, LONG v) { if (v < DSBVOLUME_MIN || v > DSBVOLUME_MAX) return DSE_INVALIDPARAM; DB(t)->vol = v; return DS_OK; }
static HRESULT SM db_setpan(IDirectSoundBuffer8* t, LONG v) { if (v < DSBPAN_LEFT || v > DSBPAN_RIGHT) return DSE_INVALIDPARAM; DB(t)->pan = v; return DS_OK; }
static HRESULT SM db_setfreq(IDirectSoundBuffer8* t, DWORD v) {
    ds_puffer* b = DB(t);
    if (b->primaer) return DSERR_CONTROLUNAVAIL;
    if (v && (v < DSBFREQUENCY_MIN || v > DSBFREQUENCY_MAX)) return DSE_INVALIDPARAM;
    b->freq = v; return DS_OK;
}
static HRESULT SM db_stop(IDirectSoundBuffer8* t) {
    ds_puffer* b = DB(t);
    if (b->primaer) return DS_OK;
    ton_sperre();
    if (b->spielt) { b->spielt = 0; ton_quelle_weg(&b->q); ds_stopp_notify(b); }
    ton_frei();
    return DS_OK;
}
static HRESULT SM db_unlock(IDirectSoundBuffer8* t, LPVOID p1, DWORD n1, LPVOID p2, DWORD n2) { (void)t; (void)p1; (void)n1; (void)p2; (void)n2; return DS_OK; }
static HRESULT SM db_restore(IDirectSoundBuffer8* t) { (void)t; return DS_OK; }
static HRESULT SM db_setfx(IDirectSoundBuffer8* t, DWORD n, LPDSEFFECTDESC d, LPDWORD r) {
    (void)t; (void)d;
    if (r) for (DWORD i = 0; i < n; i++) r[i] = DSFXR_FAILED;
    return n ? DSERR_CONTROLUNAVAIL : DS_OK;   /* Klangeffekte (Hall, Echo ...) gibt es nicht */
}
static HRESULT SM db_acquire(IDirectSoundBuffer8* t, DWORD fl, DWORD n, LPDWORD r) { (void)t; (void)fl; if (r) for (DWORD i = 0; i < n; i++) r[i] = DSFXR_LOCSOFTWARE; return DS_OK; }
static HRESULT SM db_objpath(IDirectSoundBuffer8* t, REFGUID a, DWORD i, REFGUID b, LPVOID* pp) { (void)t; (void)a; (void)i; (void)b; if (pp) *pp = 0; return DSERR_OBJECTNOTFOUND; }
static IDirectSoundBuffer8Vtbl db_vt = { db_qi, db_addref, db_release, db_caps, db_pos, db_getfmt, db_getvol, db_getpan, db_getfreq, db_status,
    db_init, db_lock, db_play, db_setpos, db_setfmt, db_setvol, db_setpan, db_setfreq, db_stop, db_unlock, db_restore, db_setfx, db_acquire, db_objpath };

/* ── IDirectSoundNotify ── */
#define DN(x) DSP(x, notify)
static HRESULT SM dn_qi(IDirectSoundNotify* t, REFIID i, void** pp) { return ds_puffer_qi(DN(t), i, pp); }
static ULONG SM dn_addref(IDirectSoundNotify* t) { return (ULONG)InterlockedIncrement(&DN(t)->ref); }
static ULONG SM dn_release(IDirectSoundNotify* t) { return ds_puffer_release(DN(t)); }
static HRESULT SM dn_set(IDirectSoundNotify* t, DWORD n, LPCDSBPOSITIONNOTIFY p) {
    ds_puffer* b = DN(t);
    if (n && !p) return DSE_INVALIDPARAM;
    if (b->spielt) return DSERR_INVALIDCALL;
    for (DWORD i = 0; i < n; i++) if (p[i].dwOffset != DSBPN_OFFSETSTOP && p[i].dwOffset >= b->d->n) return DSE_INVALIDPARAM;
    DSBPOSITIONNOTIFY* neu = n ? (DSBPOSITIONNOTIFY*)HeapAlloc(GetProcessHeap(), 0, n * sizeof *neu) : 0;
    if (n && !neu) return DSERR_OUTOFMEMORY;
    if (n) memcpy(neu, p, n * sizeof *neu);
    ton_sperre();
    if (b->nt) HeapFree(GetProcessHeap(), 0, b->nt);
    b->nt = neu; b->n_nt = n;
    ton_frei();
    return DS_OK;
}
static IDirectSoundNotifyVtbl dn_vt = { dn_qi, dn_addref, dn_release, dn_set };

/* ── IDirectSound3DBuffer ── */
#define D3(x) DSP(x, b3d)
static HRESULT SM d3_qi(IDirectSound3DBuffer* t, REFIID i, void** pp) { return ds_puffer_qi(D3(t), i, pp); }
static ULONG SM d3_addref(IDirectSound3DBuffer* t) { return (ULONG)InterlockedIncrement(&D3(t)->ref); }
static ULONG SM d3_release(IDirectSound3DBuffer* t) { return ds_puffer_release(D3(t)); }
static HRESULT SM d3_getall(IDirectSound3DBuffer* t, LPDS3DBUFFER p) {
    ds_puffer* b = D3(t); if (!p || p->dwSize < sizeof(DS3DBUFFER)) return DSE_INVALIDPARAM;
    memset((BYTE*)p + 4, 0, sizeof(DS3DBUFFER) - 4);
    p->vPosition.x = b->pos.x; p->vPosition.y = b->pos.y; p->vPosition.z = b->pos.z;
    p->dwInsideConeAngle = p->dwOutsideConeAngle = 360; p->vConeOrientation.z = 1;
    p->flMinDistance = b->min_d; p->flMaxDistance = b->max_d; p->dwMode = b->modus;
    return DS_OK;
}
static HRESULT SM d3_getcone(IDirectSound3DBuffer* t, LPDWORD a, LPDWORD b) { (void)t; if (a) *a = 360; if (b) *b = 360; return DS_OK; }
static HRESULT SM d3_getconeor(IDirectSound3DBuffer* t, D3DVECTOR* v) { (void)t; if (!v) return DSE_INVALIDPARAM; v->x = 0; v->y = 0; v->z = 1; return DS_OK; }
static HRESULT SM d3_getconevol(IDirectSound3DBuffer* t, LPLONG v) { (void)t; if (!v) return DSE_INVALIDPARAM; *v = 0; return DS_OK; }
static HRESULT SM d3_getmax(IDirectSound3DBuffer* t, D3DVALUE* v) { if (!v) return DSE_INVALIDPARAM; *v = D3(t)->max_d; return DS_OK; }
static HRESULT SM d3_getmin(IDirectSound3DBuffer* t, D3DVALUE* v) { if (!v) return DSE_INVALIDPARAM; *v = D3(t)->min_d; return DS_OK; }
static HRESULT SM d3_getmode(IDirectSound3DBuffer* t, LPDWORD v) { if (!v) return DSE_INVALIDPARAM; *v = D3(t)->modus; return DS_OK; }
static HRESULT SM d3_getpos(IDirectSound3DBuffer* t, D3DVECTOR* v) { ds_puffer* b = D3(t); if (!v) return DSE_INVALIDPARAM; v->x = b->pos.x; v->y = b->pos.y; v->z = b->pos.z; return DS_OK; }
static HRESULT SM d3_getvel(IDirectSound3DBuffer* t, D3DVECTOR* v) { (void)t; if (!v) return DSE_INVALIDPARAM; v->x = v->y = v->z = 0; return DS_OK; }
static HRESULT SM d3_setall(IDirectSound3DBuffer* t, LPCDS3DBUFFER p, DWORD a) {
    (void)a; ds_puffer* b = D3(t); if (!p || p->dwSize < sizeof(DS3DBUFFER)) return DSE_INVALIDPARAM;
    b->pos.x = p->vPosition.x; b->pos.y = p->vPosition.y; b->pos.z = p->vPosition.z;
    b->min_d = p->flMinDistance; b->max_d = p->flMaxDistance; b->modus = p->dwMode; return DS_OK;
}
static HRESULT SM d3_setcone(IDirectSound3DBuffer* t, DWORD a, DWORD b, DWORD c) { (void)t; (void)a; (void)b; (void)c; return DS_OK; }   /* Schallkegel: ohne Wirkung */
static HRESULT SM d3_setconeor(IDirectSound3DBuffer* t, D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD a) { (void)t; (void)x; (void)y; (void)z; (void)a; return DS_OK; }
static HRESULT SM d3_setconevol(IDirectSound3DBuffer* t, LONG v, DWORD a) { (void)t; (void)v; (void)a; return DS_OK; }
static HRESULT SM d3_setmax(IDirectSound3DBuffer* t, D3DVALUE v, DWORD a) { (void)a; D3(t)->max_d = v; return DS_OK; }
static HRESULT SM d3_setmin(IDirectSound3DBuffer* t, D3DVALUE v, DWORD a) { (void)a; D3(t)->min_d = v; return DS_OK; }
static HRESULT SM d3_setmode(IDirectSound3DBuffer* t, DWORD v, DWORD a) { (void)a; if (v > DS3DMODE_DISABLE) return DSE_INVALIDPARAM; D3(t)->modus = v; return DS_OK; }
static HRESULT SM d3_setpos(IDirectSound3DBuffer* t, D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD a) { (void)a; ds_puffer* b = D3(t); b->pos.x = x; b->pos.y = y; b->pos.z = z; return DS_OK; }
static HRESULT SM d3_setvel(IDirectSound3DBuffer* t, D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD a) { (void)t; (void)x; (void)y; (void)z; (void)a; return DS_OK; }   /* kein Doppler */
static IDirectSound3DBufferVtbl d3_vt = { d3_qi, d3_addref, d3_release, d3_getall, d3_getcone, d3_getconeor, d3_getconevol, d3_getmax, d3_getmin,
    d3_getmode, d3_getpos, d3_getvel, d3_setall, d3_setcone, d3_setconeor, d3_setconevol, d3_setmax, d3_setmin, d3_setmode, d3_setpos, d3_setvel };

/* ── IDirectSound3DListener (am Primaerpuffer) ── */
#define DL(x) (DSP(x, lis)->ds)
static HRESULT SM dl_qi(IDirectSound3DListener* t, REFIID i, void** pp) { return ds_puffer_qi(DSP(t, lis), i, pp); }
static ULONG SM dl_addref(IDirectSound3DListener* t) { return (ULONG)InterlockedIncrement(&DSP(t, lis)->ref); }
static ULONG SM dl_release(IDirectSound3DListener* t) { return ds_puffer_release(DSP(t, lis)); }
static HRESULT SM dl_getall(IDirectSound3DListener* t, LPDS3DLISTENER p) {
    ds_obj* o = DL(t); if (!p || p->dwSize < sizeof(DS3DLISTENER)) return DSE_INVALIDPARAM;
    memset((BYTE*)p + 4, 0, sizeof(DS3DLISTENER) - 4);
    p->vPosition.x = o->l_pos.x; p->vPosition.y = o->l_pos.y; p->vPosition.z = o->l_pos.z;
    p->vOrientFront.x = o->l_vorn.x; p->vOrientFront.y = o->l_vorn.y; p->vOrientFront.z = o->l_vorn.z;
    p->vOrientTop.x = o->l_oben.x; p->vOrientTop.y = o->l_oben.y; p->vOrientTop.z = o->l_oben.z;
    p->flDistanceFactor = o->l_abstand; p->flRolloffFactor = o->l_rolloff; p->flDopplerFactor = 1.0f;
    return DS_OK;
}
static HRESULT SM dl_getdist(IDirectSound3DListener* t, D3DVALUE* v) { if (!v) return DSE_INVALIDPARAM; *v = DL(t)->l_abstand; return DS_OK; }
static HRESULT SM dl_getdop(IDirectSound3DListener* t, D3DVALUE* v) { (void)t; if (!v) return DSE_INVALIDPARAM; *v = 1.0f; return DS_OK; }
static HRESULT SM dl_getor(IDirectSound3DListener* t, D3DVECTOR* f, D3DVECTOR* u) {
    ds_obj* o = DL(t); if (!f || !u) return DSE_INVALIDPARAM;
    f->x = o->l_vorn.x; f->y = o->l_vorn.y; f->z = o->l_vorn.z; u->x = o->l_oben.x; u->y = o->l_oben.y; u->z = o->l_oben.z; return DS_OK;
}
static HRESULT SM dl_getpos(IDirectSound3DListener* t, D3DVECTOR* v) { ds_obj* o = DL(t); if (!v) return DSE_INVALIDPARAM; v->x = o->l_pos.x; v->y = o->l_pos.y; v->z = o->l_pos.z; return DS_OK; }
static HRESULT SM dl_getroll(IDirectSound3DListener* t, D3DVALUE* v) { if (!v) return DSE_INVALIDPARAM; *v = DL(t)->l_rolloff; return DS_OK; }
static HRESULT SM dl_getvel(IDirectSound3DListener* t, D3DVECTOR* v) { (void)t; if (!v) return DSE_INVALIDPARAM; v->x = v->y = v->z = 0; return DS_OK; }
static HRESULT SM dl_setall(IDirectSound3DListener* t, LPCDS3DLISTENER p, DWORD a) {
    (void)a; ds_obj* o = DL(t); if (!p || p->dwSize < sizeof(DS3DLISTENER)) return DSE_INVALIDPARAM;
    o->l_pos.x = p->vPosition.x; o->l_pos.y = p->vPosition.y; o->l_pos.z = p->vPosition.z;
    o->l_vorn.x = p->vOrientFront.x; o->l_vorn.y = p->vOrientFront.y; o->l_vorn.z = p->vOrientFront.z;
    o->l_oben.x = p->vOrientTop.x; o->l_oben.y = p->vOrientTop.y; o->l_oben.z = p->vOrientTop.z;
    o->l_abstand = p->flDistanceFactor; o->l_rolloff = p->flRolloffFactor; return DS_OK;
}
static HRESULT SM dl_setdist(IDirectSound3DListener* t, D3DVALUE v, DWORD a) { (void)a; DL(t)->l_abstand = v; return DS_OK; }
static HRESULT SM dl_setdop(IDirectSound3DListener* t, D3DVALUE v, DWORD a) { (void)t; (void)v; (void)a; return DS_OK; }
static HRESULT SM dl_setor(IDirectSound3DListener* t, D3DVALUE fx, D3DVALUE fy, D3DVALUE fz, D3DVALUE ux, D3DVALUE uy, D3DVALUE uz, DWORD a) {
    (void)a; ds_obj* o = DL(t); o->l_vorn.x = fx; o->l_vorn.y = fy; o->l_vorn.z = fz; o->l_oben.x = ux; o->l_oben.y = uy; o->l_oben.z = uz; return DS_OK;
}
static HRESULT SM dl_setpos(IDirectSound3DListener* t, D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD a) { (void)a; ds_obj* o = DL(t); o->l_pos.x = x; o->l_pos.y = y; o->l_pos.z = z; return DS_OK; }
static HRESULT SM dl_setroll(IDirectSound3DListener* t, D3DVALUE v, DWORD a) { (void)a; DL(t)->l_rolloff = v; return DS_OK; }
static HRESULT SM dl_setvel(IDirectSound3DListener* t, D3DVALUE x, D3DVALUE y, D3DVALUE z, DWORD a) { (void)t; (void)x; (void)y; (void)z; (void)a; return DS_OK; }
static HRESULT SM dl_commit(IDirectSound3DListener* t) { (void)t; return DS_OK; }   /* Einstellungen wirken sofort */
static IDirectSound3DListenerVtbl dl_vt = { dl_qi, dl_addref, dl_release, dl_getall, dl_getdist, dl_getdop, dl_getor, dl_getpos, dl_getroll, dl_getvel,
    dl_setall, dl_setdist, dl_setdop, dl_setor, dl_setpos, dl_setroll, dl_setvel, dl_commit };

static ds_puffer* ds_puffer_neu(ds_obj* o) {
    ds_puffer* b = (ds_puffer*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *b);
    if (!b) return 0;
    b->i.lpVtbl = &db_vt; b->notify.lpVtbl = &dn_vt; b->b3d.lpVtbl = &d3_vt; b->lis.lpVtbl = &dl_vt;
    b->ref = 1; b->q.mische = ds_mische; b->ds = o; b->min_d = DS3D_DEFAULTMINDISTANCE; b->max_d = DS3D_DEFAULTMAXDISTANCE;
    o->i.lpVtbl->AddRef(&o->i);
    return b;
}
static ULONG ds_puffer_release(ds_puffer* b) {
    LONG r = InterlockedDecrement(&b->ref);
    if (r) return (ULONG)r;
    ds_obj* o = b->ds;
    ton_sperre();
    ton_quelle_weg(&b->q); b->spielt = 0;
    if (o->primaer == b) o->primaer = 0;
    for (ds_puffer** p = &o->puffer; *p; p = &(*p)->next) if (*p == b) { *p = b->next; break; }
    ton_frei();
    if (b->d && InterlockedDecrement(&b->d->ref) == 0) { HeapFree(GetProcessHeap(), 0, b->d->p); HeapFree(GetProcessHeap(), 0, b->d); }
    if (b->nt) HeapFree(GetProcessHeap(), 0, b->nt);
    HeapFree(GetProcessHeap(), 0, b);
    o->i.lpVtbl->Release(&o->i);
    return 0;
}

/* ── IDirectSound8 ── */
static HRESULT SM ds_qi(IDirectSound8* t, REFIID i, void** pp) {
    if (!pp) return E_POINTER;
    if (GLEICH(i, g_IUnknown) || GLEICH(i, g_IDirectSound) || GLEICH(i, g_IDirectSound8)) { *pp = t; InterlockedIncrement(&DSO(t)->ref); return S_OK; }
    *pp = 0; return E_NOINTERFACE;
}
static ULONG SM ds_addref(IDirectSound8* t) { return (ULONG)InterlockedIncrement(&DSO(t)->ref); }
static ULONG SM ds_release(IDirectSound8* t) { LONG r = InterlockedDecrement(&DSO(t)->ref); if (!r) HeapFree(GetProcessHeap(), 0, t); return (ULONG)r; }
static HRESULT SM ds_create(IDirectSound8* t, LPCDSBUFFERDESC d, LPDIRECTSOUNDBUFFER* pp, LPUNKNOWN u) {
    ds_obj* o = DSO(t);
    if (u) return DSERR_NOAGGREGATION;
    if (!d || !pp || (d->dwSize != sizeof(DSBUFFERDESC) && d->dwSize != sizeof(DSBUFFERDESC1))) return DSE_INVALIDPARAM;
    *pp = 0;
    if (!o->init) return DSERR_UNINITIALIZED;
    if (d->dwFlags & DSBCAPS_PRIMARYBUFFER) {
        if (d->dwBufferBytes || d->lpwfxFormat) return DSE_INVALIDPARAM;
        if (o->primaer) { InterlockedIncrement(&o->primaer->ref); *pp = (LPDIRECTSOUNDBUFFER)&o->primaer->i; return DS_OK; }
        ds_puffer* b = ds_puffer_neu(o); if (!b) return DSERR_OUTOFMEMORY;
        b->primaer = 1; b->flags = d->dwFlags;
        WAVEFORMATEX w = { WAVE_FORMAT_PCM, 2, 44100, 44100 * 4, 4, 16, 0 };
        ton_fmt_lesen(&w, &b->f); memcpy(&b->wfx, &w, sizeof w);
        ton_sperre(); o->primaer = b; b->next = o->puffer; o->puffer = b; ton_frei();
        *pp = (LPDIRECTSOUNDBUFFER)&b->i; return DS_OK;
    }
    ton_fmt f;
    if (!d->lpwfxFormat) return DSE_INVALIDPARAM;
    if (!ton_fmt_lesen(d->lpwfxFormat, &f)) return DSERR_BADFORMAT;
    if (d->dwBufferBytes < DSBSIZE_MIN || d->dwBufferBytes > DSBSIZE_MAX) return DSE_INVALIDPARAM;
    if ((d->dwFlags & DSBCAPS_CTRL3D) && f.kan != 1) return DSE_INVALIDPARAM;   /* 3D-Puffer muessen mono sein (wie unter Windows) */
    ds_puffer* b = ds_puffer_neu(o); if (!b) return DSERR_OUTOFMEMORY;
    DWORD n = d->dwBufferBytes - d->dwBufferBytes % (DWORD)f.block;
    b->d = (ds_daten*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(ds_daten));
    if (b->d) { b->d->ref = 1; b->d->n = n; b->d->p = (BYTE*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n); }
    if (!b->d || !b->d->p) { if (b->d) HeapFree(GetProcessHeap(), 0, b->d); b->d = 0; ds_puffer_release(b); return DSERR_OUTOFMEMORY; }
    if (f.bits == 8) memset(b->d->p, 0x80, n);   /* Stille bei 8 Bit */
    b->f = f; b->flags = d->dwFlags;
    memcpy(&b->wfx, d->lpwfxFormat, sizeof(WAVEFORMATEX) + (d->lpwfxFormat->wFormatTag == WAVE_FORMAT_EXTENSIBLE ? 22 : 0));
    if (d->lpwfxFormat->wFormatTag != WAVE_FORMAT_EXTENSIBLE) b->wfx.Format.cbSize = 0;
    ton_sperre(); b->next = o->puffer; o->puffer = b; ton_frei();
    *pp = (LPDIRECTSOUNDBUFFER)&b->i; return DS_OK;
}
static HRESULT SM ds_caps(IDirectSound8* t, LPDSCAPS c) {
    (void)t; if (!c || c->dwSize < sizeof(DSCAPS)) return DSE_INVALIDPARAM;
    DWORD s = c->dwSize; memset(c, 0, sizeof *c); c->dwSize = s;
    c->dwFlags = DSCAPS_PRIMARYMONO | DSCAPS_PRIMARYSTEREO | DSCAPS_PRIMARY8BIT | DSCAPS_PRIMARY16BIT | DSCAPS_CONTINUOUSRATE |
        DSCAPS_SECONDARYMONO | DSCAPS_SECONDARYSTEREO | DSCAPS_SECONDARY8BIT | DSCAPS_SECONDARY16BIT;
    c->dwMinSecondarySampleRate = DSBFREQUENCY_MIN; c->dwMaxSecondarySampleRate = DSBFREQUENCY_MAX;
    c->dwPrimaryBuffers = 1; c->dwMaxHwMixingAllBuffers = c->dwMaxHwMixingStaticBuffers = c->dwMaxHwMixingStreamingBuffers = 0;
    c->dwFreeHwMixingAllBuffers = 0; c->dwMaxHw3DAllBuffers = 0;
    return DS_OK;
}
static HRESULT SM ds_dup(IDirectSound8* t, LPDIRECTSOUNDBUFFER q, LPDIRECTSOUNDBUFFER* pp) {
    ds_obj* o = DSO(t);
    if (!q || !pp) return DSE_INVALIDPARAM;
    ds_puffer* a = DB((IDirectSoundBuffer8*)q);
    if (a->primaer) return DSERR_INVALIDCALL;
    ds_puffer* b = ds_puffer_neu(o); if (!b) return DSERR_OUTOFMEMORY;
    b->d = a->d; InterlockedIncrement(&a->d->ref);
    b->f = a->f; b->wfx = a->wfx; b->flags = a->flags; b->vol = a->vol; b->pan = a->pan; b->freq = a->freq;
    b->min_d = a->min_d; b->max_d = a->max_d; b->modus = a->modus; b->pos = a->pos;
    ton_sperre(); b->next = o->puffer; o->puffer = b; ton_frei();
    *pp = (LPDIRECTSOUNDBUFFER)&b->i; return DS_OK;
}
static HRESULT SM ds_coop(IDirectSound8* t, HWND h, DWORD l) { (void)t; (void)h; (void)l; return DS_OK; }
static HRESULT SM ds_compact(IDirectSound8* t) { (void)t; return DS_OK; }
static HRESULT SM ds_getspk(IDirectSound8* t, LPDWORD c) { (void)t; if (!c) return DSE_INVALIDPARAM; *c = DSSPEAKER_COMBINED(DSSPEAKER_STEREO, DSSPEAKER_GEOMETRY_WIDE); return DS_OK; }
static HRESULT SM ds_setspk(IDirectSound8* t, DWORD c) { (void)t; (void)c; return DS_OK; }
static int ds_guid_ok(LPCGUID g) { return !g || GLEICH(g, g_DefaultPlayback) || GLEICH(g, g_DefaultVoicePlayback) || GLEICH(g, g_Geraet); }
static HRESULT SM ds_init(IDirectSound8* t, LPCGUID g) {
    ds_obj* o = DSO(t);
    if (o->init) return DSERR_ALREADYINITIALIZED;
    if (!ton_hardware() || !ds_guid_ok(g)) return DSERR_NODRIVER;
    o->init = 1; return DS_OK;
}
static HRESULT SM ds_cert(IDirectSound8* t, LPDWORD c) { (void)t; if (!c) return DSE_INVALIDPARAM; *c = DS_UNCERTIFIED; return DS_OK; }
static IDirectSound8Vtbl ds_vt = { ds_qi, ds_addref, ds_release, ds_create, ds_caps, ds_dup, ds_coop, ds_compact, ds_getspk, ds_setspk, ds_init, ds_cert };

HRESULT ton_ds_erzeugen(REFIID iid, void** pp, int init) {
    if (!GLEICH(iid, g_IDirectSound) && !GLEICH(iid, g_IDirectSound8) && !GLEICH(iid, g_IUnknown)) return E_NOINTERFACE;
    if (!pp) return E_POINTER;
    *pp = 0;
    if (init && !ton_hardware()) return DSERR_NODRIVER;
    ds_obj* o = (ds_obj*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *o);
    if (!o) return DSERR_OUTOFMEMORY;
    o->i.lpVtbl = &ds_vt; o->ref = 1; o->init = init;
    o->l_vorn.z = 1.0f; o->l_oben.y = 1.0f; o->l_abstand = 1.0f; o->l_rolloff = 1.0f;
    *pp = &o->i;
    ton_thread_starten();
    return S_OK;
}
HRESULT W w95_DirectSoundCreate8(LPCGUID g, LPDIRECTSOUND8* pp, LPUNKNOWN u) {
    if (!pp) return DSE_INVALIDPARAM;
    *pp = 0;
    if (u) return DSERR_NOAGGREGATION;
    if (!ds_guid_ok(g) || !ton_hardware()) return DSERR_NODRIVER;
    return ton_ds_erzeugen(&g_IDirectSound8, (void**)pp, 1);
}
HRESULT W w95_DirectSoundCreate(LPCGUID g, LPDIRECTSOUND* pp, LPUNKNOWN u) { return w95_DirectSoundCreate8(g, (LPDIRECTSOUND8*)pp, u); }
HRESULT W w95_DirectSoundEnumerateW(LPDSENUMCALLBACKW cb, LPVOID ctx) {
    if (!cb) return DSE_INVALIDPARAM;
    if (!ton_hardware()) return DS_OK;
    WCHAR n[96]; wo_caps_name(n, 96);
    if (!cb(0, de() ? L"Primärer Soundtreiber" : L"Primary Sound Driver", L"", ctx)) return DS_OK;
    GUID g = g_Geraet; cb(&g, n, L"w95os", ctx);
    return DS_OK;
}
HRESULT W w95_DirectSoundEnumerateA(LPDSENUMCALLBACKA cb, LPVOID ctx) {
    if (!cb) return DSE_INVALIDPARAM;
    if (!ton_hardware()) return DS_OK;
    WCHAR n[96]; wo_caps_name(n, 96); char a[96]; WideCharToMultiByte(CP_ACP, 0, n, -1, a, 96, 0, 0);
    if (!cb(0, de() ? "Prim\xe4rer Soundtreiber" : "Primary Sound Driver", "", ctx)) return DS_OK;
    GUID g = g_Geraet; cb(&g, a, "w95os", ctx);
    return DS_OK;
}
HRESULT W w95_GetDeviceID(LPCGUID q, LPGUID z) {
    if (!q || !z) return DSE_INVALIDPARAM;
    if (GLEICH(q, g_DefaultPlayback) || GLEICH(q, g_DefaultVoicePlayback) || GLEICH(q, g_Geraet)) { if (!ton_hardware()) return DSERR_NODRIVER; *z = g_Geraet; return DS_OK; }
    if (GLEICH(q, g_DefaultCapture) || GLEICH(q, g_DefaultVoiceCapture)) return DSERR_NODRIVER;
    return DSE_INVALIDPARAM;
}
/* Aufnahme ueber DirectSound gibt es nicht */
HRESULT W w95_DirectSoundCaptureCreate(LPCGUID g, void** pp, LPUNKNOWN u) { (void)g; (void)u; if (pp) *pp = 0; return DSERR_NODRIVER; }
HRESULT W w95_DirectSoundCaptureCreate8(LPCGUID g, void** pp, LPUNKNOWN u) { (void)g; (void)u; if (pp) *pp = 0; return DSERR_NODRIVER; }
HRESULT W w95_DirectSoundCaptureEnumerateA(LPDSENUMCALLBACKA cb, LPVOID ctx) { (void)cb; (void)ctx; return DS_OK; }
HRESULT W w95_DirectSoundCaptureEnumerateW(LPDSENUMCALLBACKW cb, LPVOID ctx) { (void)cb; (void)ctx; return DS_OK; }
HRESULT W w95_DirectSoundFullDuplexCreate(LPCGUID a, LPCGUID b, LPCDSCBUFFERDESC c, LPCDSBUFFERDESC d, HWND h, DWORD l, void** e, void** f, void** g, void** i) {
    (void)a; (void)b; (void)c; (void)d; (void)h; (void)l; if (e) *e = 0; if (f) *f = 0; if (g) *g = 0; if (i) *i = 0; return DSERR_NODRIVER;
}

/* ═════════════════════════ XAudio2 ═════════════════════════ */
#define XA_E_INVALID ((HRESULT)0x88960001)
#define XA_MAXPUF 64
enum { XA_QUELLE = 0, XA_SUBMIX = 1, XA_MASTER = 2 };
typedef struct xa_engine xa_engine;
typedef struct xa_stimme {
    const void* vt;                 /* IXAudio2SourceVoiceVtbl / SubmixVoiceVtbl / MasteringVoiceVtbl */
    int art;
    xa_engine* e;
    UINT32 kan, rate, flags;
    float vol, kvol[8];
    float m[8][8]; UINT32 m_ziel_kan; int m_gesetzt;   /* Ausgabematrix [Ziel][Quelle] */
    struct xa_stimme* ziel;         /* 0 = Mastering-Stimme */
    /* Quellstimme */
    ton_quelle q;
    ton_fmt f;
    IXAudio2VoiceCallback* cb;
    XAUDIO2_BUFFER puf[XA_MAXPUF]; int pk, pn;
    UINT32 fr, schleifen; float frac; int angefangen;
    float ratio, max_ratio;
    int laeuft;
    UINT64 gespielt;
    struct xa_stimme* next;
} xa_stimme;
struct xa_engine {
    IXAudio2 i;
    LONG ref;
    int laeuft;
    IXAudio2EngineCallback* ecb[16]; int necb;
    xa_stimme* stimmen;
    xa_stimme* master;
    ton_quelle takt;
};
#define XE(x) ((xa_engine*)(x))
#define XS(x) ((xa_stimme*)(x))

static void xa_rr_bufstart(void* a, void* b, void* c, void* d) { (void)c; (void)d; IXAudio2VoiceCallback* k = (IXAudio2VoiceCallback*)a; k->lpVtbl->OnBufferStart(k, b); }
static void xa_rr_bufend(void* a, void* b, void* c, void* d) { (void)c; (void)d; IXAudio2VoiceCallback* k = (IXAudio2VoiceCallback*)a; k->lpVtbl->OnBufferEnd(k, b); }
static void xa_rr_loopend(void* a, void* b, void* c, void* d) { (void)c; (void)d; IXAudio2VoiceCallback* k = (IXAudio2VoiceCallback*)a; k->lpVtbl->OnLoopEnd(k, b); }
static void xa_rr_streamend(void* a, void* b, void* c, void* d) { (void)b; (void)c; (void)d; IXAudio2VoiceCallback* k = (IXAudio2VoiceCallback*)a; k->lpVtbl->OnStreamEnd(k); }
static void xa_rr_passstart(void* a, void* b, void* c, void* d) { (void)c; (void)d; IXAudio2VoiceCallback* k = (IXAudio2VoiceCallback*)a; k->lpVtbl->OnVoiceProcessingPassStart(k, (UINT32)(UINT_PTR)b); k->lpVtbl->OnVoiceProcessingPassEnd(k); }
static void xa_rr_engstart(void* a, void* b, void* c, void* d) { (void)b; (void)c; (void)d; IXAudio2EngineCallback* k = (IXAudio2EngineCallback*)a; k->lpVtbl->OnProcessingPassStart(k); k->lpVtbl->OnProcessingPassEnd(k); }

/* Pegel links/rechts je Quellkanal: Kanal-Lautstaerken, Matrix, dann die Lautstaerken der Kette bis zur Mastering-Stimme */
static void xa_gewichte(xa_stimme* s, float* gl, float* gr) {
    ton_fmt zf; WAVEFORMATEX zw = { WAVE_FORMAT_PCM, 2, 48000, 192000, 4, 16, 0 };
    UINT32 zk = s->m_gesetzt ? s->m_ziel_kan : 0;
    if (zk) { zw.nChannels = (WORD)(zk > 8 ? 8 : zk); zw.nBlockAlign = (WORD)(zw.nChannels * 2); }
    ton_fmt_lesen(&zw, &zf);
    for (int c = 0; c < s->f.kan; c++) {
        float l, r;
        if (s->m_gesetzt) {
            l = r = 0;
            for (UINT32 d = 0; d < zk && d < 8; d++) { l += s->m[d][c] * zf.wl[d]; r += s->m[d][c] * zf.wr[d]; }
        } else { l = s->f.wl[c]; r = s->f.wr[c]; }
        gl[c] = l * s->kvol[c] * s->vol; gr[c] = r * s->kvol[c] * s->vol;
    }
    float kette = 1.0f; int tiefe = 0;
    for (xa_stimme* z = s->ziel ? s->ziel : s->e->master; z && tiefe < 8; z = z->ziel ? z->ziel : (z->art == XA_MASTER ? 0 : z->e->master), tiefe++) {
        float k = 0; for (UINT32 i = 0; i < z->kan && i < 8; i++) k += z->kvol[i];
        kette *= z->vol * (z->kan ? k / (float)(z->kan > 8 ? 8 : z->kan) : 1.0f);
        if (z->art == XA_MASTER) break;
    }
    for (int c = 0; c < s->f.kan; c++) { gl[c] *= kette; gr[c] *= kette; }
}
static UINT32 xa_puf_frames(xa_stimme* s, XAUDIO2_BUFFER* b) {
    UINT32 n = b->AudioBytes / (UINT32)s->f.block;
    UINT32 ende = b->PlayLength ? b->PlayBegin + b->PlayLength : n;
    return ende > n ? n : ende;
}
static UINT32 xa_schleife_ende(xa_stimme* s, XAUDIO2_BUFFER* b) {
    UINT32 e = xa_puf_frames(s, b);
    if (b->LoopLength) { UINT32 x = b->LoopBegin + b->LoopLength; if (x < e) e = x; }
    return e;
}
static void xa_puf_fertig(xa_stimme* s) {
    XAUDIO2_BUFFER* b = &s->puf[s->pk];
    if (s->cb) {
        ton_rueckruf(xa_rr_bufend, s->cb, b->pContext, 0, 0);
        if (b->Flags & XAUDIO2_END_OF_STREAM) ton_rueckruf(xa_rr_streamend, s->cb, 0, 0, 0);
    }
    s->pk = (s->pk + 1) % XA_MAXPUF; s->pn--;
    s->angefangen = 0; s->schleifen = 0; s->frac = 0;
    if (s->pn) s->fr = s->puf[s->pk].PlayBegin;
}
static int xa_mische(ton_quelle* q, float* mix, int frames) {
    xa_stimme* s = (xa_stimme*)((char*)q - offsetof(xa_stimme, q));
    if (!s->laeuft || !s->e->laeuft) return 0;
    float gl[8], gr[8]; xa_gewichte(s, gl, gr);
    float schritt = (float)s->f.rate * s->ratio / (float)TON_RATE;
    for (int o = 0; o < frames && s->pn; ) {
        XAUDIO2_BUFFER* b = &s->puf[s->pk];
        if (!s->angefangen) { s->angefangen = 1; if (s->cb) ton_rueckruf(xa_rr_bufstart, s->cb, b->pContext, 0, 0); }
        int schleife_aktiv = b->LoopCount && (b->LoopCount == XAUDIO2_LOOP_INFINITE || s->schleifen < b->LoopCount);
        UINT32 ende = schleife_aktiv ? xa_schleife_ende(s, b) : xa_puf_frames(s, b);
        if (s->fr >= ende) {
            if (schleife_aktiv) {
                if (s->cb) ton_rueckruf(xa_rr_loopend, s->cb, b->pContext, 0, 0);
                s->schleifen++; s->fr = b->LoopBegin; continue;
            }
            xa_puf_fertig(s); continue;
        }
        const BYTE* p = b->pAudioData + (size_t)s->fr * s->f.block;
        const BYTE* p2 = s->fr + 1 < ende ? p + s->f.block : 0;
        float l = 0, r = 0;
        for (int c = 0; c < s->f.kan; c++) {
            float v = ton_wert(&s->f, p, c);
            if (p2 && s->frac > 0) v += (ton_wert(&s->f, p2, c) - v) * s->frac;
            l += v * gl[c]; r += v * gr[c];
        }
        mix[2 * o] += l; mix[2 * o + 1] += r; o++;
        s->frac += schritt;
        while (s->frac >= 1.0f) { s->frac -= 1.0f; s->fr++; s->gespielt++; }
    }
    return 0;
}
/* vor jedem Durchgang: OnVoiceProcessingPassStart mit dem Bedarf, wenn die Stimme leer laeuft */
static void xa_durchgang(ton_quelle* q) {
    xa_stimme* s = (xa_stimme*)((char*)q - offsetof(xa_stimme, q));
    if (!s->cb || !s->laeuft || !s->e->laeuft) return;
    UINT32 bedarf = 0;
    if (!s->pn) bedarf = (UINT32)((float)s->f.rate * s->ratio / 100.0f + 1.0f) * (UINT32)s->f.block;   /* 10 ms */
    ton_rueckruf(xa_rr_passstart, s->cb, (void*)(UINT_PTR)bedarf, 0, 0);
}
static int xa_takt_mische(ton_quelle* q, float* mix, int frames) { (void)q; (void)mix; (void)frames; return 0; }
static void xa_takt(ton_quelle* q) {
    xa_engine* e = (xa_engine*)((char*)q - offsetof(xa_engine, takt));
    if (!e->laeuft) return;
    for (int i = 0; i < e->necb; i++) ton_rueckruf(xa_rr_engstart, e->ecb[i], 0, 0, 0);
}

/* ── gemeinsame Stimmen-Methoden (Quelle, Submix, Master) ── */
static void SM xv_details(IXAudio2Voice* t, XAUDIO2_VOICE_DETAILS* d) {
    xa_stimme* s = XS(t); if (!d) return;
    d->CreationFlags = s->flags; d->ActiveFlags = 0; d->InputChannels = s->kan; d->InputSampleRate = s->rate;
}
static HRESULT SM xv_outputs(IXAudio2Voice* t, const XAUDIO2_VOICE_SENDS* l) {
    xa_stimme* s = XS(t);
    if (s->art == XA_MASTER) return XA_E_INVALID;
    ton_sperre();
    s->ziel = (l && l->SendCount && l->pSends) ? XS(l->pSends[0].pOutputVoice) : 0;   /* mehrere Ziele: das erste zaehlt */
    if (s->ziel && s->ziel->art == XA_MASTER) s->ziel = 0;
    ton_frei();
    return S_OK;
}
static HRESULT SM xv_effchain(IXAudio2Voice* t, const XAUDIO2_EFFECT_CHAIN* c) { (void)t; (void)c; return S_OK; }   /* Effekte: angenommen, ohne Wirkung */
static HRESULT SM xv_eff2(IXAudio2Voice* t, UINT32 a, UINT32 b) { (void)t; (void)a; (void)b; return S_OK; }
static void SM xv_effstate(IXAudio2Voice* t, UINT32 a, WINBOOL* b) { (void)t; (void)a; if (b) *b = FALSE; }
static HRESULT SM xv_effset(IXAudio2Voice* t, UINT32 a, const void* p, UINT32 n, UINT32 o) { (void)t; (void)a; (void)p; (void)n; (void)o; return S_OK; }
static HRESULT SM xv_effget(IXAudio2Voice* t, UINT32 a, void* p, UINT32 n) { (void)t; (void)a; if (p && n) memset(p, 0, n); return S_OK; }
static HRESULT SM xv_filtset(IXAudio2Voice* t, const XAUDIO2_FILTER_PARAMETERS* p, UINT32 o) { (void)t; (void)p; (void)o; return S_OK; }   /* Filter: ohne Wirkung */
static void SM xv_filtget(IXAudio2Voice* t, XAUDIO2_FILTER_PARAMETERS* p) { (void)t; if (p) { p->Type = LowPassFilter; p->Frequency = 1.0f; p->OneOverQ = 1.0f; } }
static HRESULT SM xv_ofiltset(IXAudio2Voice* t, IXAudio2Voice* z, const XAUDIO2_FILTER_PARAMETERS* p, UINT32 o) { (void)t; (void)z; (void)p; (void)o; return S_OK; }
static void SM xv_ofiltget(IXAudio2Voice* t, IXAudio2Voice* z, XAUDIO2_FILTER_PARAMETERS* p) { (void)z; xv_filtget(t, p); }
static HRESULT SM xv_setvol(IXAudio2Voice* t, float v, UINT32 o) { (void)o; if (v < -XAUDIO2_MAX_VOLUME_LEVEL || v > XAUDIO2_MAX_VOLUME_LEVEL) return E_INVALIDARG; XS(t)->vol = v; return S_OK; }
static void SM xv_getvol(IXAudio2Voice* t, float* v) { if (v) *v = XS(t)->vol; }
static HRESULT SM xv_setkvol(IXAudio2Voice* t, UINT32 n, const float* v, UINT32 o) {
    (void)o; xa_stimme* s = XS(t);
    if (!v || n != s->kan) return E_INVALIDARG;
    for (UINT32 i = 0; i < n && i < 8; i++) s->kvol[i] = v[i];
    return S_OK;
}
static void SM xv_getkvol(IXAudio2Voice* t, UINT32 n, float* v) { xa_stimme* s = XS(t); if (!v) return; for (UINT32 i = 0; i < n; i++) v[i] = i < 8 ? s->kvol[i] : 1.0f; }
static HRESULT SM xv_setmat(IXAudio2Voice* t, IXAudio2Voice* z, UINT32 qk, UINT32 zk, const float* m, UINT32 o) {
    (void)z; (void)o; xa_stimme* s = XS(t);
    if (!m || qk != s->kan || !zk) return E_INVALIDARG;
    ton_sperre();
    memset(s->m, 0, sizeof s->m);
    for (UINT32 d = 0; d < zk && d < 8; d++) for (UINT32 c = 0; c < qk && c < 8; c++) s->m[d][c] = m[d * qk + c];
    s->m_ziel_kan = zk; s->m_gesetzt = 1;
    ton_frei();
    return S_OK;
}
static void SM xv_getmat(IXAudio2Voice* t, IXAudio2Voice* z, UINT32 qk, UINT32 zk, float* m) {
    (void)z; xa_stimme* s = XS(t); if (!m) return;
    for (UINT32 d = 0; d < zk; d++) for (UINT32 c = 0; c < qk; c++)
        m[d * qk + c] = s->m_gesetzt && d < 8 && c < 8 ? s->m[d][c] : (d < 2 && c < 8 ? (d == 0 ? s->f.wl[c] : s->f.wr[c]) : 0.0f);
}
static void SM xv_destroy(IXAudio2Voice* t) {
    xa_stimme* s = XS(t); xa_engine* e = s->e;
    ton_sperre();
    if (s->art == XA_QUELLE) ton_quelle_weg(&s->q);
    for (xa_stimme** p = &e->stimmen; *p; p = &(*p)->next) if (*p == s) { *p = s->next; break; }
    for (xa_stimme* x = e->stimmen; x; x = x->next) if (x->ziel == s) x->ziel = 0;
    if (e->master == s) e->master = 0;
    ton_frei();
    /* ausstehende Rueckrufe dieser Stimme abwarten (DestroyVoice kehrt unter Windows erst danach zurueck) */
    if (s->art == XA_QUELLE && s->cb && GetCurrentThreadId() != 0) { LONG d = ton_durchgaenge; for (int i = 0; i < 30 && ton_durchgaenge - d < 1; i++) Sleep(5); }
    HeapFree(GetProcessHeap(), 0, s);
}
/* ── Quellstimme ── */
static HRESULT SM xs_start(IXAudio2SourceVoice* t, UINT32 fl, UINT32 o) {
    (void)fl; (void)o; xa_stimme* s = XS(t);
    ton_sperre(); s->laeuft = 1; ton_quelle_dazu(&s->q); ton_frei();
    return S_OK;
}
static HRESULT SM xs_stop(IXAudio2SourceVoice* t, UINT32 fl, UINT32 o) { (void)fl; (void)o; xa_stimme* s = XS(t); ton_sperre(); s->laeuft = 0; ton_frei(); return S_OK; }
static HRESULT SM xs_submit(IXAudio2SourceVoice* t, const XAUDIO2_BUFFER* b, const XAUDIO2_BUFFER_WMA* w) {
    xa_stimme* s = XS(t);
    if (!b || w) return XA_E_INVALID;
    if (!b->pAudioData || !b->AudioBytes || b->AudioBytes % (UINT32)s->f.block) return XA_E_INVALID;
    UINT32 n = b->AudioBytes / (UINT32)s->f.block;
    if (b->PlayBegin >= n || b->PlayBegin + b->PlayLength > n) return XA_E_INVALID;
    if (b->LoopCount && (b->LoopBegin >= (b->PlayLength ? b->PlayBegin + b->PlayLength : n))) return XA_E_INVALID;
    ton_sperre();
    if (s->pn >= XA_MAXPUF) { ton_frei(); return XA_E_INVALID; }
    int i = (s->pk + s->pn) % XA_MAXPUF;
    s->puf[i] = *b;
    if (s->puf[i].LoopCount > XAUDIO2_MAX_LOOP_COUNT && s->puf[i].LoopCount != XAUDIO2_LOOP_INFINITE) s->puf[i].LoopCount = XAUDIO2_MAX_LOOP_COUNT;
    if (!s->pn) { s->fr = b->PlayBegin; s->frac = 0; s->angefangen = 0; s->schleifen = 0; }
    s->pn++;
    ton_frei();
    return S_OK;
}
static HRESULT SM xs_flush(IXAudio2SourceVoice* t) {
    xa_stimme* s = XS(t);
    ton_sperre();
    int behalten = s->laeuft && s->pn && s->angefangen ? 1 : 0;   /* der gerade spielende Puffer bleibt bei laufender Stimme */
    while (s->pn > behalten) {
        int i = (s->pk + s->pn - 1) % XA_MAXPUF;
        if (s->cb) ton_rueckruf(xa_rr_bufend, s->cb, s->puf[i].pContext, 0, 0);
        s->pn--;
    }
    if (!s->pn) { s->angefangen = 0; s->frac = 0; }
    ton_frei();
    return S_OK;
}
static HRESULT SM xs_disc(IXAudio2SourceVoice* t) { (void)t; return S_OK; }
static HRESULT SM xs_exitloop(IXAudio2SourceVoice* t, UINT32 o) {
    (void)o; xa_stimme* s = XS(t);
    ton_sperre(); if (s->pn) s->puf[s->pk].LoopCount = s->schleifen; ton_frei();
    return S_OK;
}
static void SM xs_state(IXAudio2SourceVoice* t, XAUDIO2_VOICE_STATE* st, UINT32 fl) {
    xa_stimme* s = XS(t); if (!st) return;
    ton_sperre();
    st->pCurrentBufferContext = s->pn ? s->puf[s->pk].pContext : 0;
    st->BuffersQueued = (UINT32)s->pn;
    st->SamplesPlayed = (fl & XAUDIO2_VOICE_NOSAMPLESPLAYED) ? 0 : s->gespielt;
    ton_frei();
}
static HRESULT SM xs_setratio(IXAudio2SourceVoice* t, float r, UINT32 o) {
    (void)o; xa_stimme* s = XS(t);
    if (r < XAUDIO2_MIN_FREQ_RATIO) r = XAUDIO2_MIN_FREQ_RATIO;
    if (r > s->max_ratio) r = s->max_ratio;
    s->ratio = r; return S_OK;
}
static void SM xs_getratio(IXAudio2SourceVoice* t, float* r) { if (r) *r = XS(t)->ratio; }
static HRESULT SM xs_setrate(IXAudio2SourceVoice* t, UINT32 r) {
    xa_stimme* s = XS(t);
    if (s->pn || r < XAUDIO2_MIN_SAMPLE_RATE || r > XAUDIO2_MAX_SAMPLE_RATE) return XA_E_INVALID;
    s->f.rate = (int)r; s->rate = r; return S_OK;
}
static IXAudio2SourceVoiceVtbl xs_vt = {
    (void*)xv_details, (void*)xv_outputs, (void*)xv_effchain, (void*)xv_eff2, (void*)xv_eff2, (void*)xv_effstate, (void*)xv_effset, (void*)xv_effget,
    (void*)xv_filtset, (void*)xv_filtget, (void*)xv_ofiltset, (void*)xv_ofiltget, (void*)xv_setvol, (void*)xv_getvol, (void*)xv_setkvol, (void*)xv_getkvol,
    (void*)xv_setmat, (void*)xv_getmat, (void*)xv_destroy, xs_start, xs_stop, xs_submit, xs_flush, xs_disc, xs_exitloop, xs_state, xs_setratio, xs_getratio, xs_setrate };
static IXAudio2SubmixVoiceVtbl xsub_vt = {
    (void*)xv_details, (void*)xv_outputs, (void*)xv_effchain, (void*)xv_eff2, (void*)xv_eff2, (void*)xv_effstate, (void*)xv_effset, (void*)xv_effget,
    (void*)xv_filtset, (void*)xv_filtget, (void*)xv_ofiltset, (void*)xv_ofiltget, (void*)xv_setvol, (void*)xv_getvol, (void*)xv_setkvol, (void*)xv_getkvol,
    (void*)xv_setmat, (void*)xv_getmat, (void*)xv_destroy };
static void SM xm_mask(IXAudio2MasteringVoice* t, DWORD* m) { xa_stimme* s = XS(t); if (!m) return; static const DWORD std[9] = { 0, 0x4, 0x3, 0x7, 0x33, 0x37, 0x3F, 0x70F, 0x63F }; *m = std[s->kan > 8 ? 8 : s->kan]; }
static IXAudio2MasteringVoiceVtbl xm_vt = {
    (void*)xv_details, (void*)xv_outputs, (void*)xv_effchain, (void*)xv_eff2, (void*)xv_eff2, (void*)xv_effstate, (void*)xv_effset, (void*)xv_effget,
    (void*)xv_filtset, (void*)xv_filtget, (void*)xv_ofiltset, (void*)xv_ofiltget, (void*)xv_setvol, (void*)xv_getvol, (void*)xv_setkvol, (void*)xv_getkvol,
    (void*)xv_setmat, (void*)xv_getmat, (void*)xv_destroy, xm_mask };

static xa_stimme* xa_stimme_neu(xa_engine* e, int art, UINT32 kan, UINT32 rate, UINT32 fl, const XAUDIO2_VOICE_SENDS* l) {
    xa_stimme* s = (xa_stimme*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *s);
    if (!s) return 0;
    s->vt = art == XA_QUELLE ? (const void*)&xs_vt : art == XA_SUBMIX ? (const void*)&xsub_vt : (const void*)&xm_vt;
    s->art = art; s->e = e; s->kan = kan; s->rate = rate; s->flags = fl; s->vol = 1.0f; s->ratio = 1.0f;
    for (int i = 0; i < 8; i++) s->kvol[i] = 1.0f;
    if (l && l->SendCount && l->pSends) { s->ziel = XS(l->pSends[0].pOutputVoice); if (s->ziel && s->ziel->art == XA_MASTER) s->ziel = 0; }
    ton_sperre(); s->next = e->stimmen; e->stimmen = s; ton_frei();
    return s;
}

/* ── IXAudio2 ── */
static HRESULT SM xe_qi(IXAudio2* t, REFIID i, void** pp) {
    if (!pp) return E_POINTER;
    if (GLEICH(i, g_IUnknown) || GLEICH(i, g_IXAudio2) || GLEICH(i, g_IXAudio2_8)) { *pp = t; InterlockedIncrement(&XE(t)->ref); return S_OK; }
    *pp = 0; return E_NOINTERFACE;
}
static ULONG SM xe_addref(IXAudio2* t) { return (ULONG)InterlockedIncrement(&XE(t)->ref); }
static ULONG SM xe_release(IXAudio2* t) {
    xa_engine* e = XE(t);
    LONG r = InterlockedDecrement(&e->ref);
    if (r) return (ULONG)r;
    ton_sperre();
    ton_quelle_weg(&e->takt);
    for (xa_stimme* s = e->stimmen; s; ) { xa_stimme* n = s->next; if (s->art == XA_QUELLE) ton_quelle_weg(&s->q); HeapFree(GetProcessHeap(), 0, s); s = n; }
    e->stimmen = 0;
    ton_frei();
    LONG d = ton_durchgaenge; for (int i = 0; i < 30 && ton_durchgaenge - d < 1; i++) Sleep(5);
    HeapFree(GetProcessHeap(), 0, e);
    return 0;
}
static HRESULT SM xe_regcb(IXAudio2* t, IXAudio2EngineCallback* c) {
    xa_engine* e = XE(t); if (!c) return E_INVALIDARG;
    ton_sperre();
    for (int i = 0; i < e->necb; i++) if (e->ecb[i] == c) { ton_frei(); return S_OK; }
    if (e->necb < 16) e->ecb[e->necb++] = c;
    ton_frei(); return S_OK;
}
static void SM xe_unregcb(IXAudio2* t, IXAudio2EngineCallback* c) {
    xa_engine* e = XE(t);
    ton_sperre();
    for (int i = 0; i < e->necb; i++) if (e->ecb[i] == c) { e->ecb[i] = e->ecb[--e->necb]; break; }
    ton_frei();
}
static HRESULT SM xe_source(IXAudio2* t, IXAudio2SourceVoice** pp, const WAVEFORMATEX* w, UINT32 fl, float maxr, IXAudio2VoiceCallback* cb, const XAUDIO2_VOICE_SENDS* l, const XAUDIO2_EFFECT_CHAIN* fx) {
    (void)fx; xa_engine* e = XE(t);
    if (!pp || !w) return E_INVALIDARG;
    *pp = 0;
    if (!e->master) return XA_E_INVALID;
    ton_fmt f; if (!ton_fmt_lesen(w, &f)) return XA_E_INVALID;   /* ADPCM, xWMA: nicht abspielbar */
    xa_stimme* s = xa_stimme_neu(e, XA_QUELLE, (UINT32)f.kan, (UINT32)f.rate, fl, l);
    if (!s) return E_OUTOFMEMORY;
    s->f = f; s->cb = cb; s->max_ratio = maxr >= 1.0f ? maxr : (maxr > 0 ? maxr : XAUDIO2_DEFAULT_FREQ_RATIO);
    if (s->max_ratio < 1.0f) s->max_ratio = 1.0f;
    s->q.mische = xa_mische; s->q.durchgang = xa_durchgang;
    *pp = (IXAudio2SourceVoice*)s; return S_OK;
}
static HRESULT SM xe_submix(IXAudio2* t, IXAudio2SubmixVoice** pp, UINT32 kan, UINT32 rate, UINT32 fl, UINT32 st, const XAUDIO2_VOICE_SENDS* l, const XAUDIO2_EFFECT_CHAIN* fx) {
    (void)st; (void)fx; xa_engine* e = XE(t);
    if (!pp || !kan || kan > XAUDIO2_MAX_AUDIO_CHANNELS) return E_INVALIDARG;
    *pp = 0;
    xa_stimme* s = xa_stimme_neu(e, XA_SUBMIX, kan, rate ? rate : TON_RATE, fl, l);
    if (!s) return E_OUTOFMEMORY;
    *pp = (IXAudio2SubmixVoice*)s; return S_OK;
}
static HRESULT SM xe_master(IXAudio2* t, IXAudio2MasteringVoice** pp, UINT32 kan, UINT32 rate, UINT32 fl, LPCWSTR id, const XAUDIO2_EFFECT_CHAIN* fx, AUDIO_STREAM_CATEGORY k) {
    (void)id; (void)fx; (void)k; xa_engine* e = XE(t);
    if (!pp) return E_INVALIDARG;
    *pp = 0;
    if (e->master) return XA_E_INVALID;
    if (!ton_hardware()) return (HRESULT)0x80070490;   /* kein Wiedergabegeraet (wie Windows ohne Lautsprecher) */
    xa_stimme* s = xa_stimme_neu(e, XA_MASTER, kan ? (kan > 8 ? 8 : kan) : 2, rate ? rate : TON_RATE, fl, 0);
    if (!s) return E_OUTOFMEMORY;
    e->master = s;
    *pp = (IXAudio2MasteringVoice*)s; return S_OK;
}
static HRESULT SM xe_start(IXAudio2* t) { xa_engine* e = XE(t); ton_sperre(); e->laeuft = 1; ton_quelle_dazu(&e->takt); ton_frei(); return S_OK; }
static void SM xe_stop(IXAudio2* t) { xa_engine* e = XE(t); ton_sperre(); e->laeuft = 0; ton_quelle_weg(&e->takt); ton_frei(); }
static HRESULT SM xe_commit(IXAudio2* t, UINT32 o) { (void)t; (void)o; return S_OK; }   /* Aenderungen wirken sofort */
static void SM xe_perf(IXAudio2* t, XAUDIO2_PERFORMANCE_DATA* p) {
    xa_engine* e = XE(t); if (!p) return;
    memset(p, 0, sizeof *p);
    ton_sperre();
    for (xa_stimme* s = e->stimmen; s; s = s->next) { if (s->art == XA_QUELLE) { p->TotalSourceVoiceCount++; if (s->laeuft) p->ActiveSourceVoiceCount++; } else if (s->art == XA_SUBMIX) p->ActiveSubmixVoiceCount++; }
    ton_frei();
    p->CurrentLatencyInSamples = 4800;
}
static void SM xe_debug(IXAudio2* t, const XAUDIO2_DEBUG_CONFIGURATION* d, void* r) { (void)t; (void)d; (void)r; }
static IXAudio2Vtbl xe_vt = { xe_qi, xe_addref, xe_release, xe_regcb, xe_unregcb, xe_source, xe_submix, xe_master, xe_start, xe_stop, xe_commit, xe_perf, xe_debug };

HRESULT W w95_XAudio2Create(IXAudio2** pp, UINT32 fl, XAUDIO2_PROCESSOR pr) {
    (void)fl; (void)pr;
    if (!pp) return E_INVALIDARG;
    *pp = 0;
    xa_engine* e = (xa_engine*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *e);
    if (!e) return E_OUTOFMEMORY;
    e->i.lpVtbl = &xe_vt; e->ref = 1; e->laeuft = 1;
    e->takt.mische = xa_takt_mische; e->takt.durchgang = xa_takt;
    ton_sperre(); ton_quelle_dazu(&e->takt); ton_frei();
    *pp = &e->i; return S_OK;
}
HRESULT W w95_XAudio2CreateWithVersionInfo(IXAudio2** pp, UINT32 fl, XAUDIO2_PROCESSOR pr, DWORD ver) { (void)ver; return w95_XAudio2Create(pp, fl, pr); }

/* Effekte fuer XAudio2 (Hall, Pegelmesser): ein leeres Objekt, damit SetEffectChain gelingt - ohne Klangwirkung */
typedef struct { IUnknown i; LONG ref; } xa_effekt;
static HRESULT SM xf_qi(IUnknown* t, REFIID i, void** pp) { if (!pp) return E_POINTER; *pp = t; (void)i; InterlockedIncrement(&((xa_effekt*)t)->ref); return S_OK; }
static ULONG SM xf_addref(IUnknown* t) { return (ULONG)InterlockedIncrement(&((xa_effekt*)t)->ref); }
static ULONG SM xf_release(IUnknown* t) { LONG r = InterlockedDecrement(&((xa_effekt*)t)->ref); if (!r) HeapFree(GetProcessHeap(), 0, t); return (ULONG)r; }
static IUnknownVtbl xf_vt = { xf_qi, xf_addref, xf_release };
static HRESULT xa_effekt_neu(IUnknown** pp) {
    if (!pp) return E_INVALIDARG;
    xa_effekt* x = (xa_effekt*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *x);
    if (!x) return E_OUTOFMEMORY;
    x->i.lpVtbl = &xf_vt; x->ref = 1; *pp = &x->i; return S_OK;
}
HRESULT W w95_CreateAudioReverb(IUnknown** pp) { return xa_effekt_neu(pp); }
HRESULT W w95_CreateAudioVolumeMeter(IUnknown** pp) { return xa_effekt_neu(pp); }
HRESULT W w95_CreateFX(REFCLSID c, IUnknown** pp, const void* init, UINT32 n) { (void)c; (void)init; (void)n; return xa_effekt_neu(pp); }

/* ── X3DAudio (in xaudio2_9.dll): Abstand und Seite ── */
#pragma pack(push, 1)
typedef struct { float x, y, z; } x3v;
typedef struct { float InnerAngle, OuterAngle, InnerVolume, OuterVolume, InnerLPF, OuterLPF, InnerReverb, OuterReverb; } x3_cone;
typedef struct { x3v OrientFront, OrientTop, Position, Velocity; x3_cone* pCone; } x3_listener;
typedef struct { x3_cone* pCone; x3v OrientFront, OrientTop, Position, Velocity; float InnerRadius, InnerRadiusAngle; UINT32 ChannelCount; float ChannelRadius;
    float* pChannelAzimuths; void *pVolumeCurve, *pLFECurve, *pLPFDirectCurve, *pLPFReverbCurve, *pReverbCurve; float CurveDistanceScaler, DopplerScaler; } x3_emitter;
typedef struct { float* pMatrixCoefficients; float* pDelayTimes; UINT32 SrcChannelCount, DstChannelCount; float LPFDirectCoefficient, LPFReverbCoefficient,
    ReverbLevel, DopplerFactor, EmitterToListenerAngle, EmitterToListenerDistance, EmitterVelocityComponent, ListenerVelocityComponent; } x3_dsp;
#pragma pack(pop)
HRESULT W w95_X3DAudioInitialize(UINT32 maske, float schall, BYTE* h) {
    (void)schall; if (!h) return E_INVALIDARG;
    memset(h, 0, 20); memcpy(h, &maske, 4); return S_OK;
}
void W w95_X3DAudioCalculate(const BYTE* h, const x3_listener* l, const x3_emitter* e, UINT32 fl, x3_dsp* d) {
    (void)h; (void)fl;
    if (!l || !e || !d) return;
    x3v v = { e->Position.x - l->Position.x, e->Position.y - l->Position.y, e->Position.z - l->Position.z };
    float ab = sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
    float skal = e->CurveDistanceScaler > 0 ? e->CurveDistanceScaler : 1.0f;
    float g = ab <= skal ? 1.0f : skal / ab;   /* Standardkurve: umgekehrt proportional zum Abstand */
    x3v f = l->OrientFront, u = l->OrientTop;
    x3v re = { u.y * f.z - u.z * f.y, u.z * f.x - u.x * f.z, u.x * f.y - u.y * f.x };
    float rl = sqrtf(re.x * re.x + re.y * re.y + re.z * re.z);
    float seite = (rl > 0 && ab > 0) ? (v.x * re.x + v.y * re.y + v.z * re.z) / (rl * ab) : 0.0f;
    float vorn = (ab > 0) ? (v.x * f.x + v.y * f.y + v.z * f.z) / ab : 1.0f;
    float gl = g * sqrtf((1.0f - seite) * 0.5f), gr = g * sqrtf((1.0f + seite) * 0.5f);
    if (d->pMatrixCoefficients) {
        for (UINT32 c = 0; c < d->SrcChannelCount; c++) for (UINT32 z = 0; z < d->DstChannelCount; z++) {
            float w = d->DstChannelCount == 1 ? g : (z == 0 ? gl : z == 1 ? gr : 0.0f);
            d->pMatrixCoefficients[c * d->DstChannelCount + z] = w;
        }
    }
    if (d->pDelayTimes) for (UINT32 z = 0; z < d->DstChannelCount; z++) d->pDelayTimes[z] = 0;
    d->LPFDirectCoefficient = 1.0f; d->LPFReverbCoefficient = 1.0f; d->ReverbLevel = 0; d->DopplerFactor = 1.0f;
    d->EmitterToListenerAngle = acosf(vorn < -1 ? -1 : vorn > 1 ? 1 : vorn); d->EmitterToListenerDistance = ab;
    d->EmitterVelocityComponent = 0; d->ListenerVelocityComponent = 0;
}

long ton2_cocreate(const GUID* c, const GUID* i, void** p) {
    if (GLEICH(c, g_CLSID_DirectSound) || GLEICH(c, g_CLSID_DirectSound8)) {
        HRESULT r = ton_ds_erzeugen(i, p, 0);
        return r == E_NOINTERFACE ? (long)E_NOINTERFACE : (long)r;
    }
    return (long)0x80040154;
}
