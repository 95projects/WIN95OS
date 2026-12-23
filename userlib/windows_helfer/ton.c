/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll: Ton fuer Windows-Programme (Dez 2026).
 *
 * Aufbau:
 *  - Jeder Ton landet in Tonkanaelen des Programms (kernel/windows_ton.c -> tonkanal.c). Ein Programm hat hoechstens
 *    4 Kanaele; der Kernel mischt alle Programme zusammen und rechnet die Rate um.
 *  - WASAPI (ton.c): IMMDeviceEnumerator, IMMDevice, IAudioClient/2/3, IAudioRenderClient, IAudioClock/2,
 *    ISimpleAudioVolume, IAudioStreamVolume, IChannelAudioVolume, IAudioSessionControl/2, IAudioSessionManager/2,
 *    IAudioEndpointVolume, IAudioMeterInformation. Jeder gestartete IAudioClient bekommt einen eigenen Kernel-Kanal.
 *  - waveOut, PlaySound/sndPlaySound, MessageBeep, DirectSound und XAudio2 (ton2.c) laufen ueber einen gemeinsamen
 *    Mischer der DLL (48 kHz Stereo, ein Kernel-Kanal).
 *  - Ein Ton-Thread je Programm (alle 10 ms): schiebt WASAPI-Daten in den Kernel, signalisiert Ereignisse, mischt
 *    die Quellen und ruft danach - ohne gehaltene Sperre - die Rueckrufe des Programms auf.
 * Formate: PCM 8/16/24/32 Bit und Float 32 Bit, 1-8 Kanaele, jede Rate. Mehr als zwei Kanaele werden auf Stereo
 * abgemischt (Win95OS gibt Stereo aus). Exklusiver Modus, Aufnahme und Loopback gibt es nicht: die Aufrufe melden
 * das mit den Fehlercodes, die Windows dafuer hat.
 * Ohne Tonhardware gibt es kein Wiedergabegeraet (wie unter Windows ohne Lautsprecher). */
#define _WIN32_WINNT 0x0A00
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <mmreg.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <audiopolicy.h>
#include <endpointvolume.h>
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

#define E_NICHT_DA     ((HRESULT)0x80070490)   /* HRESULT_FROM_WIN32(ERROR_NOT_FOUND) */
#define AE_NOT_INIT    ((HRESULT)0x88890001)
#define AE_ALREADY     ((HRESULT)0x88890002)
#define AE_WRONG_EP    ((HRESULT)0x88890003)
#define AE_NOT_STOPPED ((HRESULT)0x88890005)
#define AE_TOO_LARGE   ((HRESULT)0x88890006)
#define AE_ORDER       ((HRESULT)0x88890007)
#define AE_FORMAT      ((HRESULT)0x88890008)
#define AE_EXCLUSIVE   ((HRESULT)0x8889000E)
#define AE_SIZE        ((HRESULT)0x88890011)
#define AE_EV_NOT_EXP  ((HRESULT)0x88890014)
#define AE_EV_NOT_SET  ((HRESULT)0x88890015)

/* ───────── GUIDs (eigene Kopien: nicht jede Import-Bibliothek hat sie) ───────── */
#define G(n, a, b, c, d0, d1, d2, d3, d4, d5, d6, d7) const GUID n = { a, b, c, { d0, d1, d2, d3, d4, d5, d6, d7 } }
G(ton_CLSID_MMDeviceEnumerator, 0xBCDE0395, 0xE52F, 0x467C, 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E);
G(ton_IID_IUnknown, 0x00000000, 0x0000, 0x0000, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46);
G(ton_IID_IMMDeviceEnumerator, 0xA95664D2, 0x9614, 0x4F35, 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6);
G(ton_IID_IMMDevice, 0xD666063F, 0x1587, 0x4E43, 0x81, 0xF1, 0xB9, 0x48, 0xE8, 0x07, 0x36, 0x3F);
G(ton_IID_IMMDeviceCollection, 0x0BD7A1BE, 0x7A1A, 0x44DB, 0x83, 0x97, 0xCC, 0x53, 0x92, 0x38, 0x7B, 0x5E);
G(ton_IID_IMMEndpoint, 0x1BE09788, 0x6894, 0x4089, 0x85, 0x86, 0x9A, 0x2A, 0x6C, 0x26, 0x5A, 0xC5);
G(ton_IID_IAudioClient, 0x1CB9AD4C, 0xDBFA, 0x4C32, 0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2);
G(ton_IID_IAudioClient2, 0x726778CD, 0xF60A, 0x4EDA, 0x82, 0xDE, 0xE4, 0x76, 0x10, 0xCD, 0x78, 0xAA);
G(ton_IID_IAudioClient3, 0x7ED4EE07, 0x8E67, 0x4CD4, 0x8C, 0x1A, 0x2B, 0x7A, 0x59, 0x87, 0xAD, 0x42);
G(ton_IID_IAudioRenderClient, 0xF294ACFC, 0x3146, 0x4483, 0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2);
G(ton_IID_IAudioCaptureClient, 0xC8ADBD64, 0xE71E, 0x48A0, 0xA4, 0xDE, 0x18, 0x5C, 0x39, 0x5C, 0xD3, 0x17);
G(ton_IID_IAudioClock, 0xCD63314F, 0x3FBA, 0x4A1B, 0x81, 0x2C, 0xEF, 0x96, 0x35, 0x87, 0x28, 0xE7);
G(ton_IID_IAudioClock2, 0x6F49FF73, 0x6727, 0x49AC, 0xA0, 0x08, 0xD9, 0x8C, 0xF5, 0xE7, 0x00, 0x48);
G(ton_IID_ISimpleAudioVolume, 0x87CE5498, 0x68D6, 0x44E5, 0x92, 0x15, 0x6D, 0xA4, 0x7E, 0xF8, 0x83, 0xD8);
G(ton_IID_IAudioStreamVolume, 0x93014887, 0x242D, 0x4068, 0x8A, 0x15, 0xCF, 0x5E, 0x93, 0xB9, 0x0F, 0xE3);
G(ton_IID_IChannelAudioVolume, 0x1C158861, 0xB533, 0x4B30, 0xB1, 0xCF, 0xE8, 0x53, 0xE5, 0x1C, 0x59, 0xB8);
G(ton_IID_IAudioSessionControl, 0xF4B1A599, 0x7266, 0x4319, 0xA8, 0xCA, 0xE7, 0x0A, 0xCB, 0x11, 0xE8, 0xCD);
G(ton_IID_IAudioSessionControl2, 0xBFB7FF88, 0x7239, 0x4FC9, 0x8F, 0xA2, 0x07, 0xC9, 0x50, 0xBE, 0x9C, 0x6D);
G(ton_IID_IAudioSessionManager, 0xBFA971F1, 0x4D5E, 0x40BB, 0x93, 0x5E, 0x96, 0x70, 0x39, 0xBF, 0xBE, 0xE4);
G(ton_IID_IAudioSessionManager2, 0x77AA99A0, 0x1BD6, 0x484F, 0x8B, 0xC7, 0x2C, 0x65, 0x4C, 0x9A, 0x9B, 0x6F);
G(ton_IID_IAudioEndpointVolume, 0x5CDF2C82, 0x841E, 0x4546, 0x97, 0x22, 0x0C, 0xF7, 0x40, 0x78, 0x22, 0x9A);
G(ton_IID_IAudioMeterInformation, 0xC02216F6, 0x8C67, 0x4B5B, 0x9D, 0x00, 0xD0, 0x08, 0xE7, 0x3E, 0x00, 0x64);
G(ton_IID_IPropertyStore, 0x886D8EEB, 0x8CF2, 0x4446, 0x8D, 0x02, 0xCD, 0xBA, 0x1D, 0xBD, 0xCF, 0x99);
G(ton_FMTID_Device, 0xA45C254E, 0xDF1C, 0x4EFD, 0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0);           /* PKEY_Device_*: 14 FriendlyName, 2 DeviceDesc */
G(ton_FMTID_DevIf, 0x026E516E, 0xB814, 0x414B, 0x83, 0xCD, 0x85, 0x6D, 0x6F, 0xEF, 0x48, 0x22);            /* PKEY_DeviceInterface_FriendlyName: 2 */
G(ton_FMTID_Endpoint, 0x1DA5D803, 0xD492, 0x4EDD, 0x8C, 0x23, 0xE0, 0xC0, 0xFF, 0xEE, 0x7F, 0x0E);         /* 0 FormFactor, 3 PhysicalSpeakers */
G(ton_FMTID_EngineFmt, 0xF19F064D, 0x082C, 0x4E27, 0xBC, 0x73, 0x68, 0x82, 0xA1, 0xBB, 0x8E, 0x4C);        /* 0 DeviceFormat */
G(ton_SUB_PCM, 0x00000001, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71);
G(ton_SUB_FLOAT, 0x00000003, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71);
#define GLEICH(a, b) (!memcmp((a), &(b), sizeof(GUID)))

/* aus ton2.c */
HRESULT ton_ds_erzeugen(REFIID iid, void** pp, int init);
long ton2_cocreate(const GUID* c, const GUID* i, void** p);

/* ───────── Sperre, Thread, Rueckrufe ───────── */
static CRITICAL_SECTION g_cs;
static volatile LONG g_cs_zustand = 0;
static void cs_init(void) {
    if (g_cs_zustand == 2) return;
    if (InterlockedCompareExchange(&g_cs_zustand, 1, 0) == 0) { InitializeCriticalSection(&g_cs); g_cs_zustand = 2; }
    else while (g_cs_zustand != 2) Sleep(0);
}
void ton_sperre(void) { cs_init(); EnterCriticalSection(&g_cs); }
void ton_frei(void) { LeaveCriticalSection(&g_cs); }

int ton_hardware(void) { return w95k_Ton(TK_DA, 0, 0, 0) == 1; }

#define RR_MAX 1024
typedef struct { ton_rr_fn fn; void *a, *b, *c, *d; } rr_t;
static rr_t rr[RR_MAX], rr_lauf[RR_MAX];
static int rr_n = 0;
void ton_rueckruf(ton_rr_fn fn, void* a, void* b, void* c, void* d) {
    if (rr_n >= RR_MAX) return;   /* mehr als 1024 Rueckrufe in 10 ms: der Rest entfaellt (ein Programm mit so vielen Stimmen gibt es kaum) */
    rr[rr_n].fn = fn; rr[rr_n].a = a; rr[rr_n].b = b; rr[rr_n].c = c; rr[rr_n].d = d; rr_n++;
}
volatile LONG ton_durchgaenge = 0;

static void wasapi_pumpen(void);
static void mischer_pumpen(void);

static DWORD W ton_thread(void* p) {
    (void)p;
    for (;;) {
        Sleep(10);
        ton_sperre();
        wasapi_pumpen();
        mischer_pumpen();
        int n = rr_n; memcpy(rr_lauf, rr, (size_t)n * sizeof(rr_t)); rr_n = 0;
        ton_frei();
        for (int i = 0; i < n; i++) rr_lauf[i].fn(rr_lauf[i].a, rr_lauf[i].b, rr_lauf[i].c, rr_lauf[i].d);
        InterlockedIncrement(&ton_durchgaenge);
    }
    return 0;
}
static volatile LONG thread_da = 0;
void ton_thread_starten(void) {
    if (InterlockedCompareExchange(&thread_da, 1, 0) != 0) return;
    cs_init();
    HANDLE h = CreateThread(0, 0, ton_thread, 0, 0, 0);
    if (h) { SetThreadPriority(h, THREAD_PRIORITY_TIME_CRITICAL); CloseHandle(h); }
    else thread_da = 0;
}

/* ───────── Formate ───────── */
static void gewicht(DWORD bit, float* l, float* r) {
    switch (bit) {
        case 0x1: case 0x40: *l = 1.0f; *r = 0; break;                       /* vorn links, links Mitte */
        case 0x2: case 0x80: *l = 0; *r = 1.0f; break;
        case 0x4: *l = *r = 0.7071f; break;                                  /* Mitte */
        case 0x8: *l = *r = 0; break;                                        /* Tieftoner: ohne Bassweiche weggelassen */
        case 0x10: case 0x200: case 0x1000: case 0x8000: *l = 0.7071f; *r = 0; break;   /* hinten/seitlich/oben links */
        case 0x20: case 0x400: case 0x4000: case 0x20000: *l = 0; *r = 0.7071f; break;
        default: *l = *r = 0.5f; break;                                      /* hinten Mitte, oben Mitte */
    }
}
static int sub_gleich(const GUID* g, const GUID* v) { return !memcmp(g, v, sizeof(GUID)); }
int ton_fmt_lesen(const WAVEFORMATEX* w, ton_fmt* f) {
    if (!w) return 0;
    int tag = w->wFormatTag, bits = w->wBitsPerSample;
    DWORD maske = 0;
    if (tag == WAVE_FORMAT_EXTENSIBLE) {
        if (w->cbSize < 22) return 0;
        const WAVEFORMATEXTENSIBLE* x = (const WAVEFORMATEXTENSIBLE*)w;
        if (sub_gleich(&x->SubFormat, &ton_SUB_PCM)) tag = WAVE_FORMAT_PCM;
        else if (sub_gleich(&x->SubFormat, &ton_SUB_FLOAT)) tag = WAVE_FORMAT_IEEE_FLOAT;
        else return 0;
        maske = x->dwChannelMask;
    }
    memset(f, 0, sizeof *f);
    if (tag == WAVE_FORMAT_PCM) { if (bits != 8 && bits != 16 && bits != 24 && bits != 32) return 0; }
    else if (tag == WAVE_FORMAT_IEEE_FLOAT) { if (bits != 32) return 0; f->flt = 1; }
    else return 0;
    if (w->nChannels < 1 || w->nChannels > 8 || w->nSamplesPerSec < 1000 || w->nSamplesPerSec > 384000) return 0;
    f->bits = bits; f->kan = w->nChannels; f->rate = (int)w->nSamplesPerSec; f->block = f->kan * bits / 8;
    if (w->nBlockAlign && w->nBlockAlign != f->block) return 0;
    if (f->kan == 1) { f->wl[0] = f->wr[0] = 1.0f; return 1; }
    if (!maske) {
        static const DWORD std[9] = { 0, 0x4, 0x3, 0x7, 0x33, 0x37, 0x3F, 0x70F, 0x63F };
        maske = std[f->kan];
    }
    int k = 0; float sl = 0, sr = 0;
    for (int b = 0; b < 18 && k < f->kan; b++) if (maske & (1u << b)) { gewicht(1u << b, &f->wl[k], &f->wr[k]); sl += f->wl[k]; sr += f->wr[k]; k++; }
    if (f->kan > 2) {   /* abgemischt: Gesamtpegel begrenzen, damit volle Aussteuerung auf allen Kanaelen nicht nur noch clippt */
        float m = sl > sr ? sl : sr; m /= 1.5f;
        if (m > 1.0f) for (int i = 0; i < f->kan; i++) { f->wl[i] /= m; f->wr[i] /= m; }
    }
    return 1;
}
float ton_wert(const ton_fmt* f, const BYTE* p, int k) {
    if (f->flt) { float v; memcpy(&v, p + k * 4, 4); return v == v ? v : 0.0f; }
    switch (f->bits) {
        case 8: return ((int)p[k] - 128) * (1.0f / 128.0f);
        case 16: { int16_t v; memcpy(&v, p + k * 2, 2); return v * (1.0f / 32768.0f); }
        case 24: { const BYTE* q = p + k * 3; int32_t v = (int32_t)((uint32_t)q[0] << 8 | (uint32_t)q[1] << 16 | (uint32_t)q[2] << 24) >> 8; return v * (1.0f / 8388608.0f); }
        default: { int32_t v; memcpy(&v, p + k * 4, 4); return (float)v * (1.0f / 2147483648.0f); }
    }
}
void ton_frame(const ton_fmt* f, const BYTE* p, float* l, float* r) {
    if (f->kan == 1) { *l = *r = ton_wert(f, p, 0); return; }
    if (f->kan == 2) { *l = ton_wert(f, p, 0); *r = ton_wert(f, p, 1); return; }
    float a = 0, b = 0;
    for (int k = 0; k < f->kan; k++) { float v = ton_wert(f, p, k); a += v * f->wl[k]; b += v * f->wr[k]; }
    *l = a; *r = b;
}
void ton_mischformat(WAVEFORMATEXTENSIBLE* x) {
    memset(x, 0, sizeof *x);
    x->Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE; x->Format.nChannels = 2; x->Format.nSamplesPerSec = TON_RATE;
    x->Format.wBitsPerSample = 32; x->Format.nBlockAlign = 8; x->Format.nAvgBytesPerSec = TON_RATE * 8; x->Format.cbSize = 22;
    x->Samples.wValidBitsPerSample = 32; x->dwChannelMask = 3; x->SubFormat = ton_SUB_FLOAT;
}
static inline int16_t s16(float v) { v *= 32767.0f; if (v > 32767.0f) v = 32767.0f; if (v < -32768.0f) v = -32768.0f; return (int16_t)(v >= 0 ? v + 0.5f : v - 0.5f); }

int ton_wav_lesen(const BYTE* d, DWORD n, WAVEFORMATEX* fmt, const BYTE** daten, DWORD* laenge) {
    if (!d || n < 12 || memcmp(d, "RIFF", 4) || memcmp(d + 8, "WAVE", 4)) return 0;
    int hat_fmt = 0; *daten = 0; *laenge = 0;
    DWORD o = 12;
    while (o + 8 <= n) {
        DWORD cl; memcpy(&cl, d + o + 4, 4);
        const BYTE* c = d + o + 8;
        DWORD verf = n - o - 8; if (cl > verf) cl = verf;
        if (!memcmp(d + o, "fmt ", 4) && cl >= 16) {
            DWORD k = cl > sizeof(WAVEFORMATEXTENSIBLE) ? sizeof(WAVEFORMATEXTENSIBLE) : cl;
            memset(fmt, 0, sizeof(WAVEFORMATEXTENSIBLE)); memcpy(fmt, c, k);
            if (k < 18) fmt->cbSize = 0;
            hat_fmt = 1;
        } else if (!memcmp(d + o, "data", 4)) { *daten = c; *laenge = cl; }
        o += 8 + cl + (cl & 1);
    }
    return hat_fmt && *daten;
}

/* ───────── Mischer (waveOut, PlaySound, DirectSound, XAudio2) ───────── */
static ton_quelle* quellen = 0;
static intptr_t mix_h = 0;
static DWORD mix_leer_seit = 0;
static ULONGLONG mix_virt_t = 0;
/* Vorrat im Kernel: beginnt bei 60 ms, waechst nach einem Beinahe-Leerlauf (der Ton-Thread kam zu spaet dran) um 20 ms
 * bis 160 ms und geht nach 5 ruhigen Sekunden wieder um 10 ms zurueck. */
static int mix_ziel = 2880, mix_gefuellt = 0; static DWORD mix_ruhig_seit = 0;
static float mixbuf[TON_BLOCK * 2];
static int16_t mix16[TON_BLOCK * 2];

int ton_latenz_ms(void) { return mix_ziel * 1000 / TON_RATE; }
void ton_quelle_dazu(ton_quelle* q) {
    if (q->drin) return;
    q->next = quellen; quellen = q; q->drin = 1;
    ton_thread_starten();
}
void ton_quelle_weg(ton_quelle* q) {
    if (!q->drin) return;
    for (ton_quelle** p = &quellen; *p; p = &(*p)->next) if (*p == q) { *p = q->next; break; }
    q->drin = 0; q->next = 0;
}
static void mische_block(void) {
    memset(mixbuf, 0, sizeof mixbuf);
    for (ton_quelle* q = quellen; q; ) {
        ton_quelle* nx = q->next;
        if (q->mische(q, mixbuf, TON_BLOCK)) ton_quelle_weg(q);
        q = nx;
    }
    for (int i = 0; i < TON_BLOCK * 2; i++) mix16[i] = s16(mixbuf[i]);
}
static void mischer_pumpen(void) {
    DWORD jetzt = GetTickCount();
    if (!quellen) {
        if (mix_h > 0 && jetzt - mix_leer_seit < 250) {   /* letzten Rest (unter einem Kernel-Block) mit Stille hinausschieben */
            if (w95k_Ton(TK_WARTET, mix_h, 0, 0) < mix_ziel) { memset(mix16, 0, sizeof mix16); w95k_Ton(TK_SCHREIB, mix_h, (intptr_t)mix16, (intptr_t)sizeof mix16); }
        } else if (mix_h > 0 && jetzt - mix_leer_seit > 3000) { w95k_Ton(TK_ZU, mix_h, 0, 0); mix_h = 0; mix_gefuellt = 0; }   /* Kanal fuer andere freigeben */
        mix_virt_t = 0;
        return;
    }
    mix_leer_seit = jetzt;
    for (ton_quelle* q = quellen; q; q = q->next) if (q->durchgang) q->durchgang(q);
    if (mix_h <= 0 && ton_hardware()) { mix_h = w95k_Ton(TK_AUF, TON_RATE, 2, 0); if (mix_h < 0) mix_h = 0; }
    if (mix_h > 0) {
        intptr_t wartet = w95k_Ton(TK_WARTET, mix_h, 0, 0);
        if (mix_gefuellt && wartet < TON_BLOCK + 1024 && mix_ziel < 7680) { mix_ziel += 960; mix_ruhig_seit = jetzt; }
        else if (jetzt - mix_ruhig_seit > 5000 && mix_ziel > 2880) { mix_ziel -= 480; mix_ruhig_seit = jetzt; }
        for (int runde = 0; wartet < mix_ziel && runde < 20 && quellen; runde++) {
            mische_block();
            intptr_t n = w95k_Ton(TK_SCHREIB, mix_h, (intptr_t)mix16, (intptr_t)sizeof mix16);
            if (n < 0) { w95k_Ton(TK_ZU, mix_h, 1, 0); mix_h = 0; mix_gefuellt = 0; break; }
            wartet += TON_BLOCK; mix_gefuellt = 1;
        }
        mix_virt_t = 0;
    } else {
        /* keine Tonhardware (mehr): Quellen im Takt der Zeit weiterlaufen lassen, damit Programme, die auf das Ende
         * ihrer Puffer warten, nicht stehen bleiben */
        ULONGLONG t = GetTickCount64();
        if (!mix_virt_t || t - mix_virt_t > 1000) mix_virt_t = t;
        while (t - mix_virt_t >= 10 && quellen) { mische_block(); mix_virt_t += 10; }
    }
}

/* ───────── WASAPI: Wiedergabe-Client ───────── */
typedef struct client {
    IAudioClient3 ac;
    IAudioRenderClient rc;
    IAudioClock clk;
    IAudioClock2 clk2;
    ISimpleAudioVolume sv;
    IAudioStreamVolume stv;
    IChannelAudioVolume cav;
    IAudioSessionControl2 ses;
    LONG ref;
    int init, laeuft, ereignis, get_offen;
    HANDLE ev;
    ton_fmt f;
    UINT32 puffer, get_n;
    int okan;
    BYTE* zw;
    int16_t* ring; UINT32 r, cnt;
    intptr_t h; ULONGLONG virt_t;
    UINT64 k_gesendet, k_echt_bis;   /* Frames an den Kernel (mit Stille) / Stand nach dem letzten echten Frame */
    UINT64 geschrieben, pos_letzt;
    float vol, kvol[8]; BOOL stumm; int laut_gesetzt;
    struct client* next;
} client;
static client* clients = 0;
#define VON(p, typ, feld) ((typ*)((char*)(p) - offsetof(typ, feld)))

static float sitzung_vol = 1.0f; static BOOL sitzung_stumm = FALSE;   /* ISimpleAudioVolume der Sitzung (alle Clients) */

/* Noch nicht abgespielte echte Frames im Kernel. Der Kernel-Mischer spielt einen offenen Kanal nur in vollen Bloecken
 * (gut 20 ms); nach dem letzten echten Frame schiebt cl_pumpen deshalb Stille nach. Diese Stille zaehlt hier nicht mit. */
static UINT64 cl_im_kernel(client* c) {
    if (c->h <= 0) return 0;
    intptr_t w = w95k_Ton(TK_WARTET, c->h, 0, 0); if (w < 0) w = 0;
    UINT64 verbraucht = c->k_gesendet > (UINT64)w ? c->k_gesendet - (UINT64)w : 0;
    return c->k_echt_bis > verbraucht ? c->k_echt_bis - verbraucht : 0;
}
static UINT32 cl_padding(client* c) {
    UINT64 p = (UINT64)c->cnt + cl_im_kernel(c);
    return p > c->puffer ? c->puffer : (UINT32)p;
}
static int cl_prozent(client* c) {
    if (c->stumm || sitzung_stumm) return 0;
    float k = 0; for (int i = 0; i < c->f.kan; i++) k += c->kvol[i];
    k = c->f.kan ? k / (float)c->f.kan : 1.0f;   /* Kanal-Lautstaerken: Mittelwert (Win95OS hat einen Pegel je Kanal-Strom) */
    float v = c->vol * sitzung_vol * k * 100.0f;
    return v < 0 ? 0 : v > 100 ? 100 : (int)(v + 0.5f);
}
static void cl_laut(client* c) { if (c->h > 0) w95k_Ton(TK_LAUT, c->h, cl_prozent(c), 0); }
static void cl_kanal_zu(client* c, int sofort) { if (c->h > 0) w95k_Ton(TK_ZU, c->h, sofort, 0); c->h = 0; c->k_gesendet = c->k_echt_bis = 0; }
static void cl_pumpen(client* c) {
    if (!c->init) return;
    if (c->laeuft && c->cnt) {
        if (c->h <= 0 && ton_hardware()) {
            c->h = w95k_Ton(TK_AUF, c->f.rate > 96000 ? 96000 : c->f.rate < 4000 ? 4000 : c->f.rate, c->okan, 0);
            if (c->h < 0) c->h = 0; else { c->k_gesendet = c->k_echt_bis = 0; cl_laut(c); }
        }
        if (c->h > 0) {
            c->virt_t = 0;
            while (c->cnt) {
                UINT32 n = c->puffer - c->r; if (n > c->cnt) n = c->cnt;
                intptr_t w = w95k_Ton(TK_SCHREIB, c->h, (intptr_t)(c->ring + (size_t)c->r * c->okan), (intptr_t)n * c->okan * 2);
                if (w < 0) { cl_kanal_zu(c, 1); break; }
                UINT32 fr = (UINT32)w / (UINT32)(c->okan * 2);
                c->r = (c->r + fr) % c->puffer; c->cnt -= fr;
                c->k_gesendet += fr; c->k_echt_bis = c->k_gesendet;
                if (fr < n) break;
            }
        } else {
            ULONGLONG t = GetTickCount64();
            if (!c->virt_t) c->virt_t = t;
            UINT64 fr = (t - c->virt_t) * (UINT64)c->f.rate / 1000;
            if (fr) { if (fr > c->cnt) fr = c->cnt; c->r = (c->r + (UINT32)fr) % c->puffer; c->cnt -= (UINT32)fr; c->virt_t = t; }
        }
    }
    /* Rest unter einem Kernel-Block: mit Stille auffuellen, damit er abgespielt wird */
    if (c->h > 0 && !c->cnt && cl_im_kernel(c)) {
        intptr_t w = w95k_Ton(TK_WARTET, c->h, 0, 0);
        UINT32 blk = (UINT32)(c->f.rate / 40) + 64;   /* etwas mehr als ein Kernel-Block (1024 Frames bei 48 kHz) */
        if (w >= 0 && (UINT32)w < 2 * blk) {
            static const int16_t stille[2 * 512];
            UINT32 n = blk; while (n) { UINT32 k = n > 512 ? 512 : n; intptr_t r = w95k_Ton(TK_SCHREIB, c->h, (intptr_t)stille, (intptr_t)k * c->okan * 2); if (r <= 0) break; c->k_gesendet += (UINT64)r / (UINT64)(c->okan * 2); n -= k; }
        }
    }
    if (c->laeuft && c->ereignis && c->ev && cl_padding(c) < c->puffer) SetEvent(c->ev);
}
static void wasapi_pumpen(void) { for (client* c = clients; c; c = c->next) cl_pumpen(c); }

/* ── IAudioClient3 ── */
static HRESULT cl_qi_obj(client* c, REFIID i, void** pp) {
    if (!pp) return E_POINTER;
    *pp = 0;
    if (GLEICH(i, ton_IID_IUnknown) || GLEICH(i, ton_IID_IAudioClient) || GLEICH(i, ton_IID_IAudioClient2) || GLEICH(i, ton_IID_IAudioClient3)) *pp = &c->ac;
    else return E_NOINTERFACE;
    InterlockedIncrement(&c->ref);
    return S_OK;
}
static ULONG cl_addref_obj(client* c) { return (ULONG)InterlockedIncrement(&c->ref); }
static ULONG cl_release_obj(client* c) {
    LONG r = InterlockedDecrement(&c->ref);
    if (r) return (ULONG)r;
    ton_sperre();
    for (client** p = &clients; *p; p = &(*p)->next) if (*p == c) { *p = c->next; break; }
    cl_kanal_zu(c, 0);
    ton_frei();
    if (c->zw) HeapFree(GetProcessHeap(), 0, c->zw);
    if (c->ring) HeapFree(GetProcessHeap(), 0, c->ring);
    HeapFree(GetProcessHeap(), 0, c);
    return 0;
}
#define CLA(x) VON(x, client, ac)
static HRESULT SM ac_qi(IAudioClient3* t, REFIID i, void** pp) { return cl_qi_obj(CLA(t), i, pp); }
static ULONG SM ac_addref(IAudioClient3* t) { return cl_addref_obj(CLA(t)); }
static ULONG SM ac_release(IAudioClient3* t) { return cl_release_obj(CLA(t)); }

static int format_ok(const WAVEFORMATEX* w) { ton_fmt f; return ton_fmt_lesen(w, &f); }
static HRESULT cl_init(client* c, DWORD flags, REFERENCE_TIME dauer, const WAVEFORMATEX* w) {
    if (c->init) return AE_ALREADY;
    if (!w) return E_POINTER;
    if (flags & AUDCLNT_STREAMFLAGS_LOOPBACK) return AE_WRONG_EP;   /* Mitschnitt der Ausgabe gibt es nicht */
    ton_fmt f;
    if (!ton_fmt_lesen(w, &f)) return AE_FORMAT;
    /* Puffer: mindestens 100 ms - der Kernel-Mischer arbeitet in Bloecken von gut 20 ms, und der Ton-Thread kommt bei
     * voller Auslastung nicht immer alle 10 ms dran; kuerzere Puffer liefen leer */
    UINT64 d = dauer < 1000000 ? 1000000 : (UINT64)dauer;
    if (d > 20000000) d = 20000000;
    UINT32 n = (UINT32)(d * (UINT64)f.rate / 10000000ULL);
    BYTE* zw = (BYTE*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)n * f.block);
    int okan = f.kan == 1 ? 1 : 2;
    int16_t* ring = (int16_t*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)n * okan * 2);
    if (!zw || !ring) { if (zw) HeapFree(GetProcessHeap(), 0, zw); if (ring) HeapFree(GetProcessHeap(), 0, ring); return E_OUTOFMEMORY; }
    ton_sperre();
    c->f = f; c->puffer = n; c->okan = okan; c->zw = zw; c->ring = ring; c->r = c->cnt = 0;
    c->ereignis = (flags & AUDCLNT_STREAMFLAGS_EVENTCALLBACK) ? 1 : 0;
    c->init = 1;
    c->next = clients; clients = c;
    ton_frei();
    ton_thread_starten();
    return S_OK;
}
static HRESULT SM ac_init(IAudioClient3* t, AUDCLNT_SHAREMODE m, DWORD fl, REFERENCE_TIME dauer, REFERENCE_TIME per, const WAVEFORMATEX* w, LPCGUID s) {
    (void)per; (void)s;
    if (m != AUDCLNT_SHAREMODE_SHARED) return AE_EXCLUSIVE;
    return cl_init(CLA(t), fl, dauer, w);
}
static HRESULT SM ac_bufsize(IAudioClient3* t, UINT32* n) { client* c = CLA(t); if (!n) return E_POINTER; if (!c->init) return AE_NOT_INIT; *n = c->puffer; return S_OK; }
static HRESULT SM ac_latency(IAudioClient3* t, REFERENCE_TIME* l) { client* c = CLA(t); if (!l) return E_POINTER; if (!c->init) return AE_NOT_INIT; *l = 300000; return S_OK; }   /* ~30 ms im Kernel */
static HRESULT SM ac_padding(IAudioClient3* t, UINT32* n) {
    client* c = CLA(t); if (!n) return E_POINTER; if (!c->init) return AE_NOT_INIT;
    ton_sperre(); *n = cl_padding(c); ton_frei(); return S_OK;
}
static HRESULT SM ac_supported(IAudioClient3* t, AUDCLNT_SHAREMODE m, const WAVEFORMATEX* w, WAVEFORMATEX** nah) {
    (void)t;
    if (!w) return E_POINTER;
    if (nah) *nah = 0;
    if (m != AUDCLNT_SHAREMODE_SHARED) return AE_FORMAT;
    if (format_ok(w)) return S_OK;
    if (nah) {
        WAVEFORMATEXTENSIBLE* x = (WAVEFORMATEXTENSIBLE*)CoTaskMemAlloc(sizeof *x);
        if (x) { ton_mischformat(x); *nah = &x->Format; return S_FALSE; }
    }
    return AE_FORMAT;
}
static HRESULT SM ac_mixfmt(IAudioClient3* t, WAVEFORMATEX** pp) {
    (void)t; if (!pp) return E_POINTER;
    WAVEFORMATEXTENSIBLE* x = (WAVEFORMATEXTENSIBLE*)CoTaskMemAlloc(sizeof *x);
    if (!x) return E_OUTOFMEMORY;
    ton_mischformat(x); *pp = &x->Format; return S_OK;
}
static HRESULT SM ac_period(IAudioClient3* t, REFERENCE_TIME* d, REFERENCE_TIME* mn) { (void)t; if (d) *d = 100000; if (mn) *mn = 100000; return S_OK; }   /* 10 ms (Takt des Ton-Threads) */
static HRESULT SM ac_start(IAudioClient3* t) {
    client* c = CLA(t);
    if (!c->init) return AE_NOT_INIT;
    if (c->laeuft) return AE_NOT_STOPPED;
    if (c->ereignis && !c->ev) return AE_EV_NOT_SET;
    ton_sperre(); c->laeuft = 1; cl_pumpen(c); ton_frei();
    if (c->ereignis && c->ev) SetEvent(c->ev);
    return S_OK;
}
static HRESULT SM ac_stop(IAudioClient3* t) {
    client* c = CLA(t);
    if (!c->init) return AE_NOT_INIT;
    if (!c->laeuft) return S_FALSE;
    ton_sperre(); c->laeuft = 0; ton_frei();
    return S_OK;
}
static HRESULT SM ac_reset(IAudioClient3* t) {
    client* c = CLA(t);
    if (!c->init) return AE_NOT_INIT;
    if (c->laeuft) return AE_NOT_STOPPED;
    if (c->get_offen) return AE_ORDER;
    ton_sperre();
    c->r = c->cnt = 0; c->geschrieben = 0; c->pos_letzt = 0;
    cl_kanal_zu(c, 1);   /* wartende Daten im Kernel verwerfen */
    ton_frei();
    return S_OK;
}
static HRESULT SM ac_event(IAudioClient3* t, HANDLE h) {
    client* c = CLA(t);
    if (!c->init) return AE_NOT_INIT;
    if (!c->ereignis) return AE_EV_NOT_EXP;
    if (!h) return E_INVALIDARG;
    c->ev = h; return S_OK;
}
static HRESULT SM ac_service(IAudioClient3* t, REFIID i, void** pp) {
    client* c = CLA(t);
    if (!pp) return E_POINTER;
    *pp = 0;
    if (!c->init) return AE_NOT_INIT;
    if (GLEICH(i, ton_IID_IAudioRenderClient)) *pp = &c->rc;
    else if (GLEICH(i, ton_IID_IAudioClock)) *pp = &c->clk;
    else if (GLEICH(i, ton_IID_IAudioClock2)) *pp = &c->clk2;
    else if (GLEICH(i, ton_IID_ISimpleAudioVolume)) *pp = &c->sv;
    else if (GLEICH(i, ton_IID_IAudioStreamVolume)) *pp = &c->stv;
    else if (GLEICH(i, ton_IID_IChannelAudioVolume)) *pp = &c->cav;
    else if (GLEICH(i, ton_IID_IAudioSessionControl) || GLEICH(i, ton_IID_IAudioSessionControl2)) *pp = &c->ses;
    else if (GLEICH(i, ton_IID_IAudioCaptureClient)) return AE_WRONG_EP;
    else return E_NOINTERFACE;
    cl_addref_obj(c);
    return S_OK;
}
static HRESULT SM ac_offload(IAudioClient3* t, AUDIO_STREAM_CATEGORY k, WINBOOL* b) { (void)t; (void)k; if (!b) return E_POINTER; *b = FALSE; return S_OK; }
static HRESULT SM ac_props(IAudioClient3* t, const AudioClientProperties* p) { (void)t; (void)p; return S_OK; }
static HRESULT SM ac_limits(IAudioClient3* t, const WAVEFORMATEX* w, WINBOOL ev, REFERENCE_TIME* mn, REFERENCE_TIME* mx) {
    (void)t; (void)ev; if (!w || !mn || !mx) return E_POINTER; if (!format_ok(w)) return AE_FORMAT;
    *mn = 1000000; *mx = 20000000; return S_OK;
}
static HRESULT SM ac_engper(IAudioClient3* t, const WAVEFORMATEX* w, UINT32* d, UINT32* fu, UINT32* mn, UINT32* mx) {
    (void)t; if (!w) return E_POINTER; ton_fmt f; if (!ton_fmt_lesen(w, &f)) return AE_FORMAT;
    UINT32 p = (UINT32)(f.rate / 100);
    if (d) *d = p; if (fu) *fu = p; if (mn) *mn = p; if (mx) *mx = p; return S_OK;
}
static HRESULT SM ac_curper(IAudioClient3* t, WAVEFORMATEX** pp, UINT32* per) {
    if (!pp || !per) return E_POINTER;
    HRESULT r = ac_mixfmt(t, pp); if (r) return r;
    *per = TON_RATE / 100; return S_OK;
}
static HRESULT SM ac_initshared(IAudioClient3* t, DWORD fl, UINT32 per, const WAVEFORMATEX* w, LPCGUID s) {
    (void)per; (void)s;
    return cl_init(CLA(t), fl, 0, w);
}
static IAudioClient3Vtbl ac_vt = { ac_qi, ac_addref, ac_release, ac_init, ac_bufsize, ac_latency, ac_padding, ac_supported, ac_mixfmt,
    ac_period, ac_start, ac_stop, ac_reset, ac_event, ac_service, ac_offload, ac_props, ac_limits, ac_engper, ac_curper, ac_initshared };

/* ── IAudioRenderClient ── */
#define CLR(x) VON(x, client, rc)
static HRESULT SM rc_qi(IAudioRenderClient* t, REFIID i, void** pp) {
    if (!pp) return E_POINTER;
    if (GLEICH(i, ton_IID_IUnknown) || GLEICH(i, ton_IID_IAudioRenderClient)) { *pp = t; cl_addref_obj(CLR(t)); return S_OK; }
    *pp = 0; return E_NOINTERFACE;
}
static ULONG SM rc_addref(IAudioRenderClient* t) { return cl_addref_obj(CLR(t)); }
static ULONG SM rc_release(IAudioRenderClient* t) { return cl_release_obj(CLR(t)); }
static HRESULT SM rc_get(IAudioRenderClient* t, UINT32 n, BYTE** pp) {
    client* c = CLR(t);
    if (!pp) return E_POINTER;
    *pp = 0;
    if (c->get_offen) return AE_ORDER;
    ton_sperre(); UINT32 frei = c->puffer - cl_padding(c); ton_frei();
    if (n > frei) return AE_TOO_LARGE;
    c->get_offen = 1; c->get_n = n; *pp = c->zw;
    return S_OK;
}
static HRESULT SM rc_release_buf(IAudioRenderClient* t, UINT32 n, DWORD fl) {
    client* c = CLR(t);
    if (!c->get_offen) return n ? AE_ORDER : S_OK;
    if (n > c->get_n) return AE_SIZE;
    ton_sperre();
    if (c->cnt + n > c->puffer) n = c->puffer - c->cnt;   /* kann nur passieren, wenn der Kernel-Kanal neu aufging */
    UINT32 w = (c->r + c->cnt) % c->puffer;
    for (UINT32 i = 0; i < n; i++) {
        int16_t* z = c->ring + (size_t)w * c->okan;
        if (fl & AUDCLNT_BUFFERFLAGS_SILENT) { z[0] = 0; if (c->okan == 2) z[1] = 0; }
        else {
            float l, r; ton_frame(&c->f, c->zw + (size_t)i * c->f.block, &l, &r);
            if (c->okan == 1) z[0] = s16(l); else { z[0] = s16(l); z[1] = s16(r); }
        }
        if (++w == c->puffer) w = 0;
    }
    c->cnt += n; c->geschrieben += n; c->get_offen = 0;
    if (c->laeuft) cl_pumpen(c);
    ton_frei();
    return S_OK;
}
static IAudioRenderClientVtbl rc_vt = { rc_qi, rc_addref, rc_release, rc_get, rc_release_buf };

/* ── IAudioClock / IAudioClock2 ── */
#define CLK(x) VON(x, client, clk)
static UINT64 cl_pos(client* c) {
    ton_sperre();
    UINT32 pad = cl_padding(c);
    UINT64 p = c->geschrieben > pad ? c->geschrieben - pad : 0;
    if (p < c->pos_letzt) p = c->pos_letzt; else c->pos_letzt = p;
    ton_frei();
    return p;
}
static UINT64 qpc_100ns(void) { LARGE_INTEGER t, f; QueryPerformanceCounter(&t); QueryPerformanceFrequency(&f); return f.QuadPart ? (UINT64)((double)t.QuadPart * 10000000.0 / (double)f.QuadPart) : 0; }
static HRESULT SM clk_qi(IAudioClock* t, REFIID i, void** pp) {
    client* c = CLK(t); if (!pp) return E_POINTER;
    if (GLEICH(i, ton_IID_IUnknown) || GLEICH(i, ton_IID_IAudioClock)) *pp = &c->clk;
    else if (GLEICH(i, ton_IID_IAudioClock2)) *pp = &c->clk2;
    else { *pp = 0; return E_NOINTERFACE; }
    cl_addref_obj(c); return S_OK;
}
static ULONG SM clk_addref(IAudioClock* t) { return cl_addref_obj(CLK(t)); }
static ULONG SM clk_release(IAudioClock* t) { return cl_release_obj(CLK(t)); }
static HRESULT SM clk_freq(IAudioClock* t, UINT64* f) { if (!f) return E_POINTER; *f = (UINT64)CLK(t)->f.rate; return S_OK; }   /* Position in Frames */
static HRESULT SM clk_pos(IAudioClock* t, UINT64* p, UINT64* q) { if (!p) return E_POINTER; *p = cl_pos(CLK(t)); if (q) *q = qpc_100ns(); return S_OK; }
static HRESULT SM clk_char(IAudioClock* t, DWORD* d) { (void)t; if (!d) return E_POINTER; *d = 0; return S_OK; }
static IAudioClockVtbl clk_vt = { clk_qi, clk_addref, clk_release, clk_freq, clk_pos, clk_char };
#define CLK2(x) VON(x, client, clk2)
static HRESULT SM clk2_qi(IAudioClock2* t, REFIID i, void** pp) { return clk_qi(&CLK2(t)->clk, i, pp); }
static ULONG SM clk2_addref(IAudioClock2* t) { return cl_addref_obj(CLK2(t)); }
static ULONG SM clk2_release(IAudioClock2* t) { return cl_release_obj(CLK2(t)); }
static HRESULT SM clk2_devpos(IAudioClock2* t, UINT64* p, UINT64* q) { if (!p) return E_POINTER; *p = cl_pos(CLK2(t)); if (q) *q = qpc_100ns(); return S_OK; }
static IAudioClock2Vtbl clk2_vt = { clk2_qi, clk2_addref, clk2_release, clk2_devpos };

/* ── ISimpleAudioVolume (des Clients) ── */
#define CLS(x) VON(x, client, sv)
static HRESULT SM sv_qi(ISimpleAudioVolume* t, REFIID i, void** pp) {
    if (!pp) return E_POINTER;
    if (GLEICH(i, ton_IID_IUnknown) || GLEICH(i, ton_IID_ISimpleAudioVolume)) { *pp = t; cl_addref_obj(CLS(t)); return S_OK; }
    *pp = 0; return E_NOINTERFACE;
}
static ULONG SM sv_addref(ISimpleAudioVolume* t) { return cl_addref_obj(CLS(t)); }
static ULONG SM sv_release(ISimpleAudioVolume* t) { return cl_release_obj(CLS(t)); }
static HRESULT SM sv_set(ISimpleAudioVolume* t, float v, LPCGUID g) { (void)g; if (v < 0 || v > 1) return E_INVALIDARG; client* c = CLS(t); ton_sperre(); c->vol = v; cl_laut(c); ton_frei(); return S_OK; }
static HRESULT SM sv_get(ISimpleAudioVolume* t, float* v) { if (!v) return E_POINTER; *v = CLS(t)->vol; return S_OK; }
static HRESULT SM sv_mute(ISimpleAudioVolume* t, WINBOOL m, LPCGUID g) { (void)g; client* c = CLS(t); ton_sperre(); c->stumm = m ? TRUE : FALSE; cl_laut(c); ton_frei(); return S_OK; }
static HRESULT SM sv_getmute(ISimpleAudioVolume* t, WINBOOL* m) { if (!m) return E_POINTER; *m = CLS(t)->stumm; return S_OK; }
static ISimpleAudioVolumeVtbl sv_vt = { sv_qi, sv_addref, sv_release, sv_set, sv_get, sv_mute, sv_getmute };

/* ── IAudioStreamVolume ── */
#define CLV(x) VON(x, client, stv)
static HRESULT SM stv_qi(IAudioStreamVolume* t, REFIID i, void** pp) {
    if (!pp) return E_POINTER;
    if (GLEICH(i, ton_IID_IUnknown) || GLEICH(i, ton_IID_IAudioStreamVolume)) { *pp = t; cl_addref_obj(CLV(t)); return S_OK; }
    *pp = 0; return E_NOINTERFACE;
}
static ULONG SM stv_addref(IAudioStreamVolume* t) { return cl_addref_obj(CLV(t)); }
static ULONG SM stv_release(IAudioStreamVolume* t) { return cl_release_obj(CLV(t)); }
static HRESULT SM stv_count(IAudioStreamVolume* t, UINT32* n) { if (!n) return E_POINTER; *n = (UINT32)CLV(t)->f.kan; return S_OK; }
static HRESULT kv_set(client* c, UINT32 i, float v) { if (i >= (UINT32)c->f.kan) return E_INVALIDARG; if (v < 0 || v > 1) return E_INVALIDARG; ton_sperre(); c->kvol[i] = v; cl_laut(c); ton_frei(); return S_OK; }
static HRESULT kv_get(client* c, UINT32 i, float* v) { if (!v) return E_POINTER; if (i >= (UINT32)c->f.kan) return E_INVALIDARG; *v = c->kvol[i]; return S_OK; }
static HRESULT kv_setall(client* c, UINT32 n, const float* v) { if (!v) return E_POINTER; if (n != (UINT32)c->f.kan) return E_INVALIDARG; for (UINT32 i = 0; i < n; i++) if (v[i] < 0 || v[i] > 1) return E_INVALIDARG; ton_sperre(); for (UINT32 i = 0; i < n; i++) c->kvol[i] = v[i]; cl_laut(c); ton_frei(); return S_OK; }
static HRESULT kv_getall(client* c, UINT32 n, float* v) { if (!v) return E_POINTER; if (n != (UINT32)c->f.kan) return E_INVALIDARG; for (UINT32 i = 0; i < n; i++) v[i] = c->kvol[i]; return S_OK; }
static HRESULT SM stv_set(IAudioStreamVolume* t, UINT32 i, const float v) { return kv_set(CLV(t), i, v); }
static HRESULT SM stv_get(IAudioStreamVolume* t, UINT32 i, float* v) { return kv_get(CLV(t), i, v); }
static HRESULT SM stv_setall(IAudioStreamVolume* t, UINT32 n, const float* v) { return kv_setall(CLV(t), n, v); }
static HRESULT SM stv_getall(IAudioStreamVolume* t, UINT32 n, float* v) { return kv_getall(CLV(t), n, v); }
static IAudioStreamVolumeVtbl stv_vt = { stv_qi, stv_addref, stv_release, stv_count, stv_set, stv_get, stv_setall, stv_getall };

/* ── IChannelAudioVolume ── */
#define CLC(x) VON(x, client, cav)
static HRESULT SM cav_qi(IChannelAudioVolume* t, REFIID i, void** pp) {
    if (!pp) return E_POINTER;
    if (GLEICH(i, ton_IID_IUnknown) || GLEICH(i, ton_IID_IChannelAudioVolume)) { *pp = t; cl_addref_obj(CLC(t)); return S_OK; }
    *pp = 0; return E_NOINTERFACE;
}
static ULONG SM cav_addref(IChannelAudioVolume* t) { return cl_addref_obj(CLC(t)); }
static ULONG SM cav_release(IChannelAudioVolume* t) { return cl_release_obj(CLC(t)); }
static HRESULT SM cav_count(IChannelAudioVolume* t, UINT32* n) { if (!n) return E_POINTER; *n = (UINT32)CLC(t)->f.kan; return S_OK; }
static HRESULT SM cav_set(IChannelAudioVolume* t, UINT32 i, const float v, LPCGUID g) { (void)g; return kv_set(CLC(t), i, v); }
static HRESULT SM cav_get(IChannelAudioVolume* t, UINT32 i, float* v) { return kv_get(CLC(t), i, v); }
static HRESULT SM cav_setall(IChannelAudioVolume* t, UINT32 n, const float* v, LPCGUID g) { (void)g; return kv_setall(CLC(t), n, v); }
static HRESULT SM cav_getall(IChannelAudioVolume* t, UINT32 n, float* v) { return kv_getall(CLC(t), n, v); }
static IChannelAudioVolumeVtbl cav_vt = { cav_qi, cav_addref, cav_release, cav_count, cav_set, cav_get, cav_setall, cav_getall };

/* ── IAudioSessionControl2 (je Client; eine Sitzung je Programm) ── */
static HRESULT ses_qi_gemeinsam(void* t, REFIID i, void** pp) {
    if (!pp) return E_POINTER;
    if (GLEICH(i, ton_IID_IUnknown) || GLEICH(i, ton_IID_IAudioSessionControl) || GLEICH(i, ton_IID_IAudioSessionControl2)) { *pp = t; return S_OK; }
    *pp = 0; return E_NOINTERFACE;
}
static WCHAR ses_name[128] = L"";
static LPWSTR wdup(const WCHAR* s) { size_t n = (wcslen(s) + 1) * sizeof(WCHAR); LPWSTR d = (LPWSTR)CoTaskMemAlloc(n); if (d) memcpy(d, s, n); return d; }
static HRESULT SM ses_state(IAudioSessionControl2* t, AudioSessionState* s);
static HRESULT SM ses_getname(IAudioSessionControl2* t, LPWSTR* s) { (void)t; if (!s) return E_POINTER; *s = wdup(ses_name); return *s ? S_OK : E_OUTOFMEMORY; }
static HRESULT SM ses_setname(IAudioSessionControl2* t, LPCWSTR s, LPCGUID g) { (void)t; (void)g; if (!s) return E_POINTER; lstrcpynW(ses_name, s, 128); return S_OK; }
static HRESULT SM ses_geticon(IAudioSessionControl2* t, LPWSTR* s) { (void)t; if (!s) return E_POINTER; *s = wdup(L""); return *s ? S_OK : E_OUTOFMEMORY; }
static HRESULT SM ses_seticon(IAudioSessionControl2* t, LPCWSTR s, LPCGUID g) { (void)t; (void)s; (void)g; return S_OK; }
static HRESULT SM ses_getgroup(IAudioSessionControl2* t, GUID* g) { (void)t; if (!g) return E_POINTER; memset(g, 0, sizeof *g); return S_OK; }
static HRESULT SM ses_setgroup(IAudioSessionControl2* t, LPCGUID g, LPCGUID k) { (void)t; (void)g; (void)k; return S_OK; }
static HRESULT SM ses_reg(IAudioSessionControl2* t, IAudioSessionEvents* e) { (void)t; return e ? S_OK : E_POINTER; }
static HRESULT SM ses_unreg(IAudioSessionControl2* t, IAudioSessionEvents* e) { (void)t; return e ? S_OK : E_POINTER; }
static HRESULT SM ses_id(IAudioSessionControl2* t, LPWSTR* s) { (void)t; if (!s) return E_POINTER; *s = wdup(L"{0.0.0.00000000}.{57393530-0000-0000-0000-746f6e000001}|Win95OS"); return *s ? S_OK : E_OUTOFMEMORY; }
static HRESULT SM ses_pid(IAudioSessionControl2* t, DWORD* p) { (void)t; if (!p) return E_POINTER; *p = GetCurrentProcessId(); return S_OK; }
static HRESULT SM ses_issys(IAudioSessionControl2* t) { (void)t; return S_FALSE; }
static HRESULT SM ses_duck(IAudioSessionControl2* t, WINBOOL b) { (void)t; (void)b; return S_OK; }
#define CLSE(x) VON(x, client, ses)
static HRESULT SM cses_qi(IAudioSessionControl2* t, REFIID i, void** pp) { HRESULT r = ses_qi_gemeinsam(t, i, pp); if (!r) cl_addref_obj(CLSE(t)); return r; }
static ULONG SM cses_addref(IAudioSessionControl2* t) { return cl_addref_obj(CLSE(t)); }
static ULONG SM cses_release(IAudioSessionControl2* t) { return cl_release_obj(CLSE(t)); }
static HRESULT SM ses_state(IAudioSessionControl2* t, AudioSessionState* s) {
    (void)t; if (!s) return E_POINTER;
    int aktiv = 0; ton_sperre(); for (client* c = clients; c; c = c->next) if (c->laeuft) aktiv = 1; ton_frei();
    *s = aktiv ? AudioSessionStateActive : AudioSessionStateInactive; return S_OK;
}
static IAudioSessionControl2Vtbl cses_vt = { cses_qi, cses_addref, cses_release, ses_state, ses_getname, ses_setname, ses_geticon, ses_seticon,
    ses_getgroup, ses_setgroup, ses_reg, ses_unreg, ses_id, ses_id, ses_pid, ses_issys, ses_duck };

static client* client_neu(void) {
    client* c = (client*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *c);
    if (!c) return 0;
    c->ac.lpVtbl = &ac_vt; c->rc.lpVtbl = &rc_vt; c->clk.lpVtbl = &clk_vt; c->clk2.lpVtbl = &clk2_vt; c->sv.lpVtbl = &sv_vt;
    c->stv.lpVtbl = &stv_vt; c->cav.lpVtbl = &cav_vt; c->ses.lpVtbl = &cses_vt;
    c->ref = 1; c->vol = 1.0f; for (int i = 0; i < 8; i++) c->kvol[i] = 1.0f;
    return c;
}

/* ───────── Sitzungsverwaltung (eine Sitzung je Programm) ───────── */
static ULONG SM st_addref(void* t) { (void)t; return 2; }
static ULONG SM st_release(void* t) { (void)t; return 1; }
/* Sitzung: IAudioSessionControl2 + ISimpleAudioVolume als statische Objekte */
static HRESULT SM gses_qi(IAudioSessionControl2* t, REFIID i, void** pp) { return ses_qi_gemeinsam(t, i, pp); }
static IAudioSessionControl2Vtbl gses_vt = { gses_qi, (void*)st_addref, (void*)st_release, ses_state, ses_getname, ses_setname, ses_geticon, ses_seticon,
    ses_getgroup, ses_setgroup, ses_reg, ses_unreg, ses_id, ses_id, ses_pid, ses_issys, ses_duck };
static IAudioSessionControl2 g_sitzung = { &gses_vt };
static void alle_laut(void) { for (client* c = clients; c; c = c->next) cl_laut(c); }
static HRESULT SM gsv_qi(ISimpleAudioVolume* t, REFIID i, void** pp) {
    if (!pp) return E_POINTER;
    if (GLEICH(i, ton_IID_IUnknown) || GLEICH(i, ton_IID_ISimpleAudioVolume)) { *pp = t; return S_OK; }
    *pp = 0; return E_NOINTERFACE;
}
static HRESULT SM gsv_set(ISimpleAudioVolume* t, float v, LPCGUID g) { (void)t; (void)g; if (v < 0 || v > 1) return E_INVALIDARG; ton_sperre(); sitzung_vol = v; alle_laut(); ton_frei(); return S_OK; }
static HRESULT SM gsv_get(ISimpleAudioVolume* t, float* v) { (void)t; if (!v) return E_POINTER; *v = sitzung_vol; return S_OK; }
static HRESULT SM gsv_mute(ISimpleAudioVolume* t, WINBOOL m, LPCGUID g) { (void)t; (void)g; ton_sperre(); sitzung_stumm = m ? TRUE : FALSE; alle_laut(); ton_frei(); return S_OK; }
static HRESULT SM gsv_getmute(ISimpleAudioVolume* t, WINBOOL* m) { (void)t; if (!m) return E_POINTER; *m = sitzung_stumm; return S_OK; }
static ISimpleAudioVolumeVtbl gsv_vt = { gsv_qi, (void*)st_addref, (void*)st_release, gsv_set, gsv_get, gsv_mute, gsv_getmute };
static ISimpleAudioVolume g_sitzung_vol = { &gsv_vt };

static HRESULT SM sm_qi(IAudioSessionManager2* t, REFIID i, void** pp) {
    if (!pp) return E_POINTER;
    if (GLEICH(i, ton_IID_IUnknown) || GLEICH(i, ton_IID_IAudioSessionManager) || GLEICH(i, ton_IID_IAudioSessionManager2)) { *pp = t; return S_OK; }
    *pp = 0; return E_NOINTERFACE;
}
static HRESULT SM sm_ctl(IAudioSessionManager2* t, LPCGUID g, DWORD f, IAudioSessionControl** pp) { (void)t; (void)g; (void)f; if (!pp) return E_POINTER; *pp = (IAudioSessionControl*)&g_sitzung; return S_OK; }
static HRESULT SM sm_vol(IAudioSessionManager2* t, LPCGUID g, DWORD f, ISimpleAudioVolume** pp) { (void)t; (void)g; (void)f; if (!pp) return E_POINTER; *pp = &g_sitzung_vol; return S_OK; }
static HRESULT SM sm_enum(IAudioSessionManager2* t, IAudioSessionEnumerator** pp) { (void)t; if (pp) *pp = 0; return E_NOTIMPL; }   /* Sitzungen anderer Programme sind nicht sichtbar */
static HRESULT SM sm_reg(IAudioSessionManager2* t, IAudioSessionNotification* n) { (void)t; return n ? S_OK : E_POINTER; }
static HRESULT SM sm_regduck(IAudioSessionManager2* t, LPCWSTR s, IAudioVolumeDuckNotification* n) { (void)t; (void)s; return n ? S_OK : E_POINTER; }
static HRESULT SM sm_unregduck(IAudioSessionManager2* t, IAudioVolumeDuckNotification* n) { (void)t; return n ? S_OK : E_POINTER; }
static IAudioSessionManager2Vtbl sm_vt = { sm_qi, (void*)st_addref, (void*)st_release, sm_ctl, sm_vol, sm_enum, sm_reg, sm_reg, sm_regduck, sm_unregduck };
static IAudioSessionManager2 g_sitzungen = { &sm_vt };

/* ───────── Endpunkt-Lautstaerke = Systemlautstaerke von Win95OS ───────── */
static BOOL ep_stumm = FALSE; static int ep_vorher = 75;
static float ep_skalar(void) { intptr_t p = w95k_Ton(TK_SYSLAUT, -1, 0, 0); if (ep_stumm) p = ep_vorher; return (float)p / 100.0f; }
static void ep_setzen(float s) {
    if (s < 0) s = 0; if (s > 1) s = 1;
    int p = (int)(s * 100.0f + 0.5f);
    if (ep_stumm) ep_vorher = p; else w95k_Ton(TK_SYSLAUT, p, 0, 0);
}
static float db_aus(float s) { return s <= 0.0005f ? -65.25f : 20.0f * log10f(s); }
static float skalar_aus(float db) { return db <= -65.25f ? 0.0f : powf(10.0f, db / 20.0f); }
static HRESULT SM ev_qi(IAudioEndpointVolume* t, REFIID i, void** pp) {
    if (!pp) return E_POINTER;
    if (GLEICH(i, ton_IID_IUnknown) || GLEICH(i, ton_IID_IAudioEndpointVolume)) { *pp = t; return S_OK; }
    *pp = 0; return E_NOINTERFACE;
}
static HRESULT SM ev_reg(IAudioEndpointVolume* t, IAudioEndpointVolumeCallback* c) { (void)t; return c ? S_OK : E_POINTER; }
static HRESULT SM ev_count(IAudioEndpointVolume* t, UINT* n) { (void)t; if (!n) return E_POINTER; *n = 2; return S_OK; }
static HRESULT SM ev_setdb(IAudioEndpointVolume* t, float db, LPCGUID g) { (void)t; (void)g; ep_setzen(skalar_aus(db)); return S_OK; }
static HRESULT SM ev_setsk(IAudioEndpointVolume* t, float s, LPCGUID g) { (void)t; (void)g; if (s < 0 || s > 1) return E_INVALIDARG; ep_setzen(s); return S_OK; }
static HRESULT SM ev_getdb(IAudioEndpointVolume* t, float* db) { (void)t; if (!db) return E_POINTER; *db = db_aus(ep_skalar()); return S_OK; }
static HRESULT SM ev_getsk(IAudioEndpointVolume* t, float* s) { (void)t; if (!s) return E_POINTER; *s = ep_skalar(); return S_OK; }
static HRESULT SM ev_csetdb(IAudioEndpointVolume* t, UINT k, float db, LPCGUID g) { if (k >= 2) return E_INVALIDARG; return ev_setdb(t, db, g); }   /* ein Pegel fuer beide Kanaele */
static HRESULT SM ev_csetsk(IAudioEndpointVolume* t, UINT k, float s, LPCGUID g) { if (k >= 2) return E_INVALIDARG; return ev_setsk(t, s, g); }
static HRESULT SM ev_cgetdb(IAudioEndpointVolume* t, UINT k, float* db) { if (k >= 2) return E_INVALIDARG; return ev_getdb(t, db); }
static HRESULT SM ev_cgetsk(IAudioEndpointVolume* t, UINT k, float* s) { if (k >= 2) return E_INVALIDARG; return ev_getsk(t, s); }
static HRESULT SM ev_mute(IAudioEndpointVolume* t, WINBOOL m, LPCGUID g) {
    (void)t; (void)g;
    if (m && !ep_stumm) { ep_vorher = (int)w95k_Ton(TK_SYSLAUT, -1, 0, 0); w95k_Ton(TK_SYSLAUT, 0, 0, 0); ep_stumm = TRUE; }
    else if (!m && ep_stumm) { ep_stumm = FALSE; w95k_Ton(TK_SYSLAUT, ep_vorher, 0, 0); }
    return S_OK;
}
static HRESULT SM ev_getmute(IAudioEndpointVolume* t, WINBOOL* m) { (void)t; if (!m) return E_POINTER; *m = ep_stumm; return S_OK; }
static HRESULT SM ev_step(IAudioEndpointVolume* t, UINT* s, UINT* n) { (void)t; if (!s || !n) return E_POINTER; *n = 101; *s = (UINT)(ep_skalar() * 100.0f + 0.5f); return S_OK; }
static HRESULT SM ev_up(IAudioEndpointVolume* t, LPCGUID g) { (void)t; (void)g; ep_setzen(ep_skalar() + 0.01f); return S_OK; }
static HRESULT SM ev_down(IAudioEndpointVolume* t, LPCGUID g) { (void)t; (void)g; ep_setzen(ep_skalar() - 0.01f); return S_OK; }
static HRESULT SM ev_hw(IAudioEndpointVolume* t, DWORD* d) { (void)t; if (!d) return E_POINTER; *d = 0; return S_OK; }
static HRESULT SM ev_range(IAudioEndpointVolume* t, float* mn, float* mx, float* st) { (void)t; if (!mn || !mx || !st) return E_POINTER; *mn = -65.25f; *mx = 0.0f; *st = 0.65f; return S_OK; }
static IAudioEndpointVolumeVtbl ev_vt = { ev_qi, (void*)st_addref, (void*)st_release, ev_reg, ev_reg, ev_count, ev_setdb, ev_setsk, ev_getdb, ev_getsk,
    ev_csetdb, ev_csetsk, ev_cgetdb, ev_cgetsk, ev_mute, ev_getmute, ev_step, ev_up, ev_down, ev_hw, ev_range };
static IAudioEndpointVolume g_epvol = { &ev_vt };

/* IAudioMeterInformation: Pegelmesser - Win95OS misst die Ausgabe nicht, Spitzenwert immer 0 */
typedef struct IAudioMeterInformation IAudioMeterInformation;   /* fehlt in den MinGW-Headern */
typedef struct {
    HRESULT (SM *QueryInterface)(IAudioMeterInformation*, REFIID, void**);
    ULONG (SM *AddRef)(IAudioMeterInformation*);
    ULONG (SM *Release)(IAudioMeterInformation*);
    HRESULT (SM *GetPeakValue)(IAudioMeterInformation*, float*);
    HRESULT (SM *GetMeteringChannelCount)(IAudioMeterInformation*, UINT*);
    HRESULT (SM *GetChannelsPeakValues)(IAudioMeterInformation*, UINT32, float*);
    HRESULT (SM *QueryHardwareSupport)(IAudioMeterInformation*, DWORD*);
} IAudioMeterInformationVtbl;
struct IAudioMeterInformation { const IAudioMeterInformationVtbl* lpVtbl; };
static HRESULT SM mi_qi(IAudioMeterInformation* t, REFIID i, void** pp) {
    if (!pp) return E_POINTER;
    if (GLEICH(i, ton_IID_IUnknown) || GLEICH(i, ton_IID_IAudioMeterInformation)) { *pp = t; return S_OK; }
    *pp = 0; return E_NOINTERFACE;
}
static HRESULT SM mi_peak(IAudioMeterInformation* t, float* p) { (void)t; if (!p) return E_POINTER; *p = 0; return S_OK; }
static HRESULT SM mi_count(IAudioMeterInformation* t, UINT* n) { (void)t; if (!n) return E_POINTER; *n = 2; return S_OK; }
static HRESULT SM mi_peaks(IAudioMeterInformation* t, UINT32 n, float* p) { (void)t; if (!p) return E_POINTER; for (UINT32 i = 0; i < n; i++) p[i] = 0; return S_OK; }
static HRESULT SM mi_hw(IAudioMeterInformation* t, DWORD* d) { (void)t; if (!d) return E_POINTER; *d = 0; return S_OK; }
static IAudioMeterInformationVtbl mi_vt = { mi_qi, (void*)st_addref, (void*)st_release, mi_peak, mi_count, mi_peaks, mi_hw };
static IAudioMeterInformation g_meter = { &mi_vt };

/* ───────── Geraet, Eigenschaften, Sammlung, Aufzaehlung ───────── */
static const WCHAR GERAET_ID[] = L"{0.0.0.00000000}.{57393530-0000-0000-0000-746f6e000001}";
static void geraet_name(WCHAR* out, int max, int nur_hw) {
    char n[64] = ""; w95k_Ton(TK_NAME, (intptr_t)n, sizeof n, 0);
    WCHAR wn[64]; int i = 0; for (; n[i] && i < 63; i++) wn[i] = (WCHAR)(BYTE)n[i]; wn[i] = 0;
    if (!wn[0]) lstrcpyW(wn, L"Win95OS");
    if (nur_hw) { lstrcpynW(out, wn, max); return; }
    int de = (w95_GetUserDefaultUILanguage() & 0x3FF) == 0x07;
    WCHAR t[160]; lstrcpyW(t, de ? L"Lautsprecher (" : L"Speakers ("); lstrcatW(t, wn); lstrcatW(t, L")");
    lstrcpynW(out, t, max);
}

static HRESULT SM ps_qi(IPropertyStore* t, REFIID i, void** pp) {
    if (!pp) return E_POINTER;
    if (GLEICH(i, ton_IID_IUnknown) || GLEICH(i, ton_IID_IPropertyStore)) { *pp = t; return S_OK; }
    *pp = 0; return E_NOINTERFACE;
}
static const struct { const GUID* g; DWORD pid; } ps_keys[] = {
    { &ton_FMTID_Device, 14 }, { &ton_FMTID_Device, 2 }, { &ton_FMTID_DevIf, 2 }, { &ton_FMTID_Endpoint, 0 }, { &ton_FMTID_Endpoint, 3 }, { &ton_FMTID_EngineFmt, 0 } };
static HRESULT SM ps_count(IPropertyStore* t, DWORD* n) { (void)t; if (!n) return E_POINTER; *n = sizeof ps_keys / sizeof ps_keys[0]; return S_OK; }
static HRESULT SM ps_at(IPropertyStore* t, DWORD i, PROPERTYKEY* k) {
    (void)t; if (!k) return E_POINTER;
    if (i >= sizeof ps_keys / sizeof ps_keys[0]) return E_INVALIDARG;
    k->fmtid = *ps_keys[i].g; k->pid = ps_keys[i].pid; return S_OK;
}
static HRESULT SM ps_get(IPropertyStore* t, REFPROPERTYKEY k, PROPVARIANT* v) {
    (void)t; if (!k || !v) return E_POINTER;
    memset(v, 0, sizeof *v);
    WCHAR n[160];
    if (GLEICH(&k->fmtid, ton_FMTID_Device) && (k->pid == 14 || k->pid == 2)) {
        if (k->pid == 14) geraet_name(n, 160, 0); else lstrcpyW(n, (w95_GetUserDefaultUILanguage() & 0x3FF) == 0x07 ? L"Lautsprecher" : L"Speakers");
        v->vt = VT_LPWSTR; v->pwszVal = wdup(n); return v->pwszVal ? S_OK : E_OUTOFMEMORY;
    }
    if (GLEICH(&k->fmtid, ton_FMTID_DevIf) && k->pid == 2) { geraet_name(n, 160, 1); v->vt = VT_LPWSTR; v->pwszVal = wdup(n); return v->pwszVal ? S_OK : E_OUTOFMEMORY; }
    if (GLEICH(&k->fmtid, ton_FMTID_Endpoint) && k->pid == 0) { v->vt = VT_UI4; v->ulVal = 1; return S_OK; }     /* Speakers */
    if (GLEICH(&k->fmtid, ton_FMTID_Endpoint) && k->pid == 3) { v->vt = VT_UI4; v->ulVal = 3; return S_OK; }     /* vorn links + rechts */
    if (GLEICH(&k->fmtid, ton_FMTID_EngineFmt) && k->pid == 0) {
        WAVEFORMATEXTENSIBLE* x = (WAVEFORMATEXTENSIBLE*)CoTaskMemAlloc(sizeof *x);
        if (!x) return E_OUTOFMEMORY;
        ton_mischformat(x); x->Format.wBitsPerSample = 16; x->Samples.wValidBitsPerSample = 16; x->Format.nBlockAlign = 4;
        x->Format.nAvgBytesPerSec = TON_RATE * 4; x->SubFormat = ton_SUB_PCM;   /* das Geraet selbst laeuft mit 16 Bit */
        v->vt = VT_BLOB; v->blob.cbSize = sizeof *x; v->blob.pBlobData = (BYTE*)x; return S_OK;
    }
    return S_OK;   /* unbekannte Eigenschaft: VT_EMPTY */
}
static HRESULT SM ps_set(IPropertyStore* t, REFPROPERTYKEY k, REFPROPVARIANT v) { (void)t; (void)k; (void)v; return STG_E_ACCESSDENIED; }
static HRESULT SM ps_commit(IPropertyStore* t) { (void)t; return STG_E_ACCESSDENIED; }
static IPropertyStoreVtbl ps_vt = { ps_qi, (void*)st_addref, (void*)st_release, ps_count, ps_at, ps_get, ps_set, ps_commit };
static IPropertyStore g_props = { &ps_vt };

static IMMEndpoint g_endpunkt;
static HRESULT SM dev_qi(IMMDevice* t, REFIID i, void** pp) {
    if (!pp) return E_POINTER;
    if (GLEICH(i, ton_IID_IUnknown) || GLEICH(i, ton_IID_IMMDevice)) { *pp = t; return S_OK; }
    if (GLEICH(i, ton_IID_IMMEndpoint)) { *pp = &g_endpunkt; return S_OK; }
    *pp = 0; return E_NOINTERFACE;
}
static HRESULT SM dev_activate(IMMDevice* t, REFIID i, DWORD ctx, PROPVARIANT* par, void** pp) {
    (void)t; (void)ctx; (void)par;
    if (!pp) return E_POINTER;
    *pp = 0;
    if (GLEICH(i, ton_IID_IAudioClient) || GLEICH(i, ton_IID_IAudioClient2) || GLEICH(i, ton_IID_IAudioClient3)) {
        client* c = client_neu(); if (!c) return E_OUTOFMEMORY;
        *pp = &c->ac; return S_OK;
    }
    if (GLEICH(i, ton_IID_IAudioEndpointVolume)) { *pp = &g_epvol; return S_OK; }
    if (GLEICH(i, ton_IID_IAudioSessionManager) || GLEICH(i, ton_IID_IAudioSessionManager2)) { *pp = &g_sitzungen; return S_OK; }
    if (GLEICH(i, ton_IID_IAudioMeterInformation)) { *pp = &g_meter; return S_OK; }
    { HRESULT r = ton_ds_erzeugen(i, pp, 1); if (r != E_NOINTERFACE) return r; }   /* IDirectSound(8) */
    return E_NOINTERFACE;
}
static HRESULT SM dev_props(IMMDevice* t, DWORD a, IPropertyStore** pp) { (void)t; (void)a; if (!pp) return E_POINTER; *pp = &g_props; return S_OK; }
static HRESULT SM dev_id(IMMDevice* t, LPWSTR* s) { (void)t; if (!s) return E_POINTER; *s = wdup(GERAET_ID); return *s ? S_OK : E_OUTOFMEMORY; }
static HRESULT SM dev_state(IMMDevice* t, DWORD* s) { (void)t; if (!s) return E_POINTER; *s = ton_hardware() ? DEVICE_STATE_ACTIVE : DEVICE_STATE_NOTPRESENT; return S_OK; }
static IMMDeviceVtbl dev_vt = { dev_qi, (void*)st_addref, (void*)st_release, dev_activate, dev_props, dev_id, dev_state };
static IMMDevice g_geraet = { &dev_vt };
static HRESULT SM epn_qi(IMMEndpoint* t, REFIID i, void** pp) { (void)t; return dev_qi(&g_geraet, i, pp); }
static HRESULT SM epn_flow(IMMEndpoint* t, EDataFlow* f) { (void)t; if (!f) return E_POINTER; *f = eRender; return S_OK; }
static IMMEndpointVtbl epn_vt = { epn_qi, (void*)st_addref, (void*)st_release, epn_flow };
static IMMEndpoint g_endpunkt = { &epn_vt };

typedef struct { IMMDeviceCollection i; LONG ref; UINT n; } sammlung;
static HRESULT SM co_qi(IMMDeviceCollection* t, REFIID i, void** pp) {
    if (!pp) return E_POINTER;
    if (GLEICH(i, ton_IID_IUnknown) || GLEICH(i, ton_IID_IMMDeviceCollection)) { *pp = t; InterlockedIncrement(&((sammlung*)t)->ref); return S_OK; }
    *pp = 0; return E_NOINTERFACE;
}
static ULONG SM co_addref(IMMDeviceCollection* t) { return (ULONG)InterlockedIncrement(&((sammlung*)t)->ref); }
static ULONG SM co_release(IMMDeviceCollection* t) { LONG r = InterlockedDecrement(&((sammlung*)t)->ref); if (!r) HeapFree(GetProcessHeap(), 0, t); return (ULONG)r; }
static HRESULT SM co_count(IMMDeviceCollection* t, UINT* n) { if (!n) return E_POINTER; *n = ((sammlung*)t)->n; return S_OK; }
static HRESULT SM co_item(IMMDeviceCollection* t, UINT i, IMMDevice** pp) { if (!pp) return E_POINTER; if (i >= ((sammlung*)t)->n) { *pp = 0; return E_INVALIDARG; } *pp = &g_geraet; return S_OK; }
static IMMDeviceCollectionVtbl co_vt = { co_qi, co_addref, co_release, co_count, co_item };

static HRESULT SM en_qi(IMMDeviceEnumerator* t, REFIID i, void** pp) {
    if (!pp) return E_POINTER;
    if (GLEICH(i, ton_IID_IUnknown) || GLEICH(i, ton_IID_IMMDeviceEnumerator)) { *pp = t; return S_OK; }
    *pp = 0; return E_NOINTERFACE;
}
static HRESULT SM en_enum(IMMDeviceEnumerator* t, EDataFlow f, DWORD maske, IMMDeviceCollection** pp) {
    (void)t; if (!pp) return E_POINTER;
    sammlung* s = (sammlung*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *s);
    if (!s) return E_OUTOFMEMORY;
    s->i.lpVtbl = &co_vt; s->ref = 1;
    s->n = (f != eCapture && (maske & DEVICE_STATE_ACTIVE) && ton_hardware()) ? 1 : 0;
    *pp = &s->i; return S_OK;
}
static HRESULT SM en_default(IMMDeviceEnumerator* t, EDataFlow f, ERole r, IMMDevice** pp) {
    (void)t; (void)r; if (!pp) return E_POINTER;
    *pp = 0;
    if (f != eRender || !ton_hardware()) return E_NICHT_DA;   /* kein Aufnahmegeraet; ohne Tonhardware kein Wiedergabegeraet */
    *pp = &g_geraet; return S_OK;
}
static HRESULT SM en_get(IMMDeviceEnumerator* t, LPCWSTR id, IMMDevice** pp) {
    (void)t; if (!pp || !id) return E_POINTER;
    *pp = 0;
    if (lstrcmpiW(id, GERAET_ID) || !ton_hardware()) return E_NICHT_DA;
    *pp = &g_geraet; return S_OK;
}
static HRESULT SM en_reg(IMMDeviceEnumerator* t, IMMNotificationClient* c) { (void)t; return c ? S_OK : E_POINTER; }
static IMMDeviceEnumeratorVtbl en_vt = { en_qi, (void*)st_addref, (void*)st_release, en_enum, en_default, en_get, en_reg, en_reg };
static IMMDeviceEnumerator g_aufzaehlung = { &en_vt };

/* CoCreateInstance (extra.c fragt hier): 0x80040154 = Klasse nicht von hier */
long ton_cocreate(const void* clsid, const void* iid, void** p) {
    const GUID* c = (const GUID*)clsid;
    if (!c || !p) return (long)0x80040154;
    if (GLEICH(c, ton_CLSID_MMDeviceEnumerator)) return (long)en_qi(&g_aufzaehlung, (REFIID)iid, p);
    return ton2_cocreate(c, (const GUID*)iid, p);
}
