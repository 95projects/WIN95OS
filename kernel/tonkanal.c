/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * tonkanal.c — Tonkanaele fuer Programme (Dez 2026), Beschreibung in tonkanal.h.
 *
 * Aufbau:
 *  - Tabelle tk[TK_MAX]; ein Handle ist (Generation << 8) | (Platz + 1), damit ein altes Handle nach dem Freiwerden ins
 *    Leere geht statt einen fremden Kanal zu treffen.
 *  - Besitzer ist der Adressraum (cr3) des aufrufenden Programms; alle Threads eines Programms teilen ihn.
 *  - Eine Lade-Aufgabe ("tonladen") liest und dekodiert Dateien, eine Spiel-Aufgabe ("tonspiel") fuettert die Datei- und
 *    Puffer-Kanaele in den Mischer, ohne je zu blockieren (es wird nur so viel geschrieben, wie in den Ring passt).
 *    Beide Aufgaben beenden sich, wenn nichts mehr zu tun ist, und werden bei Bedarf neu gestartet.
 *  - tonkanal_prozess_ende() (aus task.c, unter der Kernel-Sperre) blockiert nie: Stroeme werden sofort abgebrochen,
 *    Datei-/Puffer-Kanaele bekommen ein Abbruch-Flag und werden von ihrer Aufgabe freigegeben.
 */
#include "tonkanal.h"
#include "audio.h"
#include "audiodec.h"
#include "heap.h"
#include "task.h"
#include "string.h"
#include "vfs.h"
#include "spinlock.h"

enum { TZ_FREI = 0, TZ_STROM, TZ_LAEDT, TZ_SPIELT, TZ_AUSKLANG, TZ_FEHLER };
enum { TA_STROM = 0, TA_DATEI, TA_PUFFER };

struct tk_platz {
    volatile int z;
    int art;
    int standard;               /* 1 = Standardkanal fuer ton_aus_* */
    uint64_t cr3;
    uint16_t gen;
    struct audio_stream st;
    int st_offen;
    uint8_t laut;
    int16_t* pcm;               /* Datei/Puffer: verschraenkte 16-Bit-Werte (kmalloc / audiodec) */
    int pcm_audiodec;           /* 1 = mit audiodec_frei freigeben */
    uint32_t frames, pos, rate;
    int kan, flags;
    volatile int pause, abbrechen;
    char pfad[VFS_MAX_PATH];
};
static struct tk_platz tk[TK_MAX];
static struct spinlock tk_sperre = SPINLOCK_INIT("tonkanal");
static uint16_t tk_gen = 0;
static volatile int lader_laeuft = 0, spieler_laeuft = 0;

/* letzter Fehlertext je Programm (klein: ein Eintrag je moeglichem Besitzer reicht) */
static struct { uint64_t cr3; char text[96]; } tk_fehler[TK_MAX];

static uint64_t eigenes_cr3(void) {
    struct task* t = task_current();
    return t ? t->cr3 : 0;
}
static void text_kopieren(char* z, const char* q, int max) {
    int i = 0;
    while (q && q[i] && i < max - 1) { z[i] = q[i]; i++; }
    z[i] = 0;
}
static void fehler_merken(uint64_t cr3, const char* a, const char* b) {
    int f = -1;
    for (int i = 0; i < TK_MAX; i++) if (tk_fehler[i].cr3 == cr3) { f = i; break; }
    if (f < 0) for (int i = 0; i < TK_MAX; i++) if (!tk_fehler[i].cr3) { f = i; break; }
    if (f < 0) f = 0;
    tk_fehler[f].cr3 = cr3;
    char t[96]; text_kopieren(t, a, sizeof t);
    int n = (int)strlen(t); text_kopieren(t + n, b, (int)sizeof t - n);
    text_kopieren(tk_fehler[f].text, t, sizeof tk_fehler[f].text);
}

static int handle_von(int platz) { return ((int)tk[platz].gen << 8) | (platz + 1); }
/* Platz zu einem Handle des aufrufenden Programms, sonst -1 */
static int platz_von(int h) {
    int p = (h & 0xFF) - 1;
    if (p < 0 || p >= TK_MAX) return -1;
    if (tk[p].z == TZ_FREI || tk[p].gen != (uint16_t)((unsigned)h >> 8) || tk[p].cr3 != eigenes_cr3() || !tk[p].cr3) return -1;
    return p;
}
static void pcm_frei(struct tk_platz* k) {
    int16_t* p = k->pcm; k->pcm = 0;
    if (!p) return;
    if (k->pcm_audiodec) audiodec_frei(p); else kfree(p);
}
static void platz_frei(int p) {
    struct tk_platz* k = &tk[p];
    pcm_frei(k);
    unsigned long f = spin_lock_irqsave(&tk_sperre);
    k->cr3 = 0; k->standard = 0; k->st_offen = 0;
    __sync_synchronize();
    k->z = TZ_FREI;
    spin_unlock_irqrestore(&tk_sperre, f);
}

/* Platz anlegen: hoechstens TK_JE_PROGRAMM je Programm; alte Fehler-Plaetze des Programms werden dabei wiederverwendet */
static int platz_anlegen(uint64_t cr3, int art, int zustand) {
    if (!cr3) return TK_E_KEINE_HW;
    for (int runde = 0; runde < 2; runde++) {
        int eigene = 0, frei = -1;
        unsigned long f = spin_lock_irqsave(&tk_sperre);
        for (int i = 0; i < TK_MAX; i++) {
            if (tk[i].z == TZ_FREI) { if (frei < 0) frei = i; }
            else if (tk[i].cr3 == cr3) eigene++;
        }
        if (eigene < TK_JE_PROGRAMM && frei >= 0) {
            struct tk_platz* k = &tk[frei];
            k->z = zustand; k->art = art; k->standard = 0; k->cr3 = cr3;
            if (++tk_gen == 0 || tk_gen > 0x7FFF) tk_gen = 1;
            k->gen = tk_gen;
            k->st_offen = 0; k->laut = 100; k->pcm = 0; k->pcm_audiodec = 0;
            k->frames = k->pos = k->rate = 0; k->kan = 0; k->flags = 0; k->pause = 0; k->abbrechen = 0; k->pfad[0] = 0;
            spin_unlock_irqrestore(&tk_sperre, f);
            return frei;
        }
        spin_unlock_irqrestore(&tk_sperre, f);
        if (runde == 0) {   /* liegengebliebene Fehler-Kanaele dieses Programms aufraeumen und noch einmal versuchen */
            int weg = 0;
            for (int i = 0; i < TK_MAX; i++) if (tk[i].z == TZ_FEHLER && tk[i].cr3 == cr3) { platz_frei(i); weg++; }
            if (!weg) break;
        }
    }
    return TK_E_BELEGT;
}

/* ───────── Strom-Kanaele ───────── */

int tonkanal_oeffnen(uint32_t rate, int kanaele) {
    uint64_t cr3 = eigenes_cr3();
    if (!audio_verfuegbar()) { fehler_merken(cr3, "Keine Tonhardware gefunden.", ""); return TK_E_KEINE_HW; }
    if (kanaele != 1 && kanaele != 2) return TK_E_KEINE_HW;
    int p = platz_anlegen(cr3, TA_STROM, TZ_STROM);
    if (p < 0) { fehler_merken(cr3, "Alle Tonkanaele sind belegt.", ""); return p; }
    int r = audio_open(&tk[p].st, rate, (uint8_t)kanaele, 16);
    if (r != 0) {
        platz_frei(p);
        fehler_merken(cr3, r == -2 ? "Der Tonmischer hat keinen freien Platz." : "Die Tonhardware nimmt dieses Format nicht an.", "");
        return r == -2 ? TK_E_BELEGT : TK_E_KEINE_HW;
    }
    tk[p].st_offen = 1; tk[p].rate = rate; tk[p].kan = kanaele;
    return handle_von(p);
}

int tonkanal_schreiben(int h, const void* kpuffer, uint32_t bytes) {
    int p = platz_von(h);
    if (p < 0 || tk[p].z != TZ_STROM || !tk[p].st_offen) return TK_E_HANDLE;
    return audio_write(&tk[p].st, kpuffer, bytes) == 0 ? 0 : TK_E_KEINE_HW;
}

int tonkanal_frei(int h) {
    int p = platz_von(h);
    if (p < 0 || tk[p].z != TZ_STROM || !tk[p].st_offen) return TK_E_HANDLE;
    int f = audio_frei_frames(&tk[p].st);
    return f < 0 ? TK_E_KEINE_HW : f * tk[p].kan * 2;
}

int tonkanal_lautstaerke(int h, int prozent) {
    int p = platz_von(h);
    if (p < 0) return TK_E_HANDLE;
    if (prozent < 0) prozent = 0;
    if (prozent > 100) prozent = 100;
    tk[p].laut = (uint8_t)prozent;
    if (tk[p].st_offen) audio_stream_lautstaerke(&tk[p].st, (uint8_t)prozent);
    return 0;
}

int tonkanal_pause(int h, int an) {
    int p = platz_von(h);
    if (p < 0 || tk[p].art == TA_STROM) return TK_E_HANDLE;
    tk[p].pause = an ? 1 : 0;
    return 0;
}

int tonkanal_schliessen(int h, int sofort) {
    int p = platz_von(h);
    if (p < 0) return TK_E_HANDLE;
    struct tk_platz* k = &tk[p];
    if (k->z == TZ_STROM) {
        if (k->st_offen) { if (sofort) audio_abbrechen(&k->st); else audio_close(&k->st); }
        platz_frei(p);
        return 0;
    }
    if (k->z == TZ_FEHLER) { platz_frei(p); return 0; }
    /* Datei/Puffer: die zustaendige Aufgabe raeumt auf. Ohne "sofort" darf ein laufender Klang zu Ende klingen. */
    if (sofort || k->z == TZ_LAEDT) k->abbrechen = 1;
    else k->flags &= ~TK_SCHLEIFE;
    k->cr3 = 0;   /* gehoert ab jetzt niemandem mehr (zaehlt nicht mehr gegen das Programm, Handle ungueltig) */
    return 0;
}

int tonkanal_laeuft(int h) {
    int p = (h & 0xFF) - 1;
    if (p < 0 || p >= TK_MAX) return TK_E_HANDLE;
    struct tk_platz* k = &tk[p];
    if (k->gen != (uint16_t)((unsigned)h >> 8) || k->z == TZ_FREI) return 0;   /* fertig und freigegeben */
    if (k->cr3 != eigenes_cr3()) return 0;
    if (k->z == TZ_FEHLER) return TK_E_DATEI;
    return 1;
}

int tonkanal_fehlertext(int h, char* out, int max) {
    (void)h;
    uint64_t cr3 = eigenes_cr3();
    for (int i = 0; i < TK_MAX; i++)
        if (tk_fehler[i].cr3 == cr3 && cr3) { text_kopieren(out, tk_fehler[i].text, max); return (int)strlen(out); }
    if (max > 0) out[0] = 0;
    return 0;
}

int tonkanal_std(void) {
    uint64_t cr3 = eigenes_cr3();
    for (int i = 0; i < TK_MAX; i++)
        if (tk[i].z == TZ_STROM && tk[i].standard && tk[i].cr3 == cr3 && cr3) return handle_von(i);
    return 0;
}
int tonkanal_std_oeffnen(uint32_t rate, int kanaele) {
    if (tonkanal_std()) return TK_E_BELEGT;   /* wie bisher: das Programm hat seinen Standardkanal schon offen */
    int h = tonkanal_oeffnen(rate, kanaele);
    if (h > 0) tk[(h & 0xFF) - 1].standard = 1;
    return h;
}

int tonkanal_format(int h, uint32_t* rate, int* kanaele) {
    int p = platz_von(h);
    if (p < 0) return TK_E_HANDLE;
    *rate = tk[p].rate; *kanaele = tk[p].kan;
    return 0;
}

int tonkanal_belegt(void) {
    int n = 0;
    for (int i = 0; i < TK_MAX; i++) if (tk[i].z != TZ_FREI) n++;
    return n;
}

/* ───────── Spiel-Aufgabe (Datei- und Puffer-Kanaele) ───────── */

static void spieler_task(void) {
    for (;;) {
        int aktiv = 0;
        for (int p = 0; p < TK_MAX; p++) {
            struct tk_platz* k = &tk[p];
            int z = k->z;
            if (z == TZ_SPIELT) {
                aktiv++;
                if (k->abbrechen) { if (k->st_offen) audio_abbrechen(&k->st); platz_frei(p); continue; }
                if (!k->st_offen) {
                    if (audio_open(&k->st, k->rate, (uint8_t)k->kan, 16) != 0) {
                        fehler_merken(k->cr3, "Die Tonhardware ist nicht verfuegbar oder nimmt das Format nicht an.", "");
                        pcm_frei(k);
                        if (k->cr3) k->z = TZ_FEHLER; else platz_frei(p);
                        continue;
                    }
                    k->st_offen = 1;
                    if (k->laut < 100) audio_stream_lautstaerke(&k->st, k->laut);
                }
                if (k->pause) continue;
                int f = audio_frei_frames(&k->st);
                if (f < 0) { audio_abbrechen(&k->st); k->st_offen = 0; pcm_frei(k); if (k->cr3) k->z = TZ_FEHLER; else platz_frei(p); continue; }
                while (f > 0 && k->pos < k->frames) {
                    uint32_t n = k->frames - k->pos;
                    if (n > (uint32_t)f) n = (uint32_t)f;
                    if (n > 4096) n = 4096;
                    if (audio_write(&k->st, k->pcm + (size_t)k->pos * (uint32_t)k->kan, n * (uint32_t)k->kan * 2u) != 0) break;
                    k->pos += n; f -= (int)n;
                    if (k->pos >= k->frames && (k->flags & TK_SCHLEIFE)) k->pos = 0;
                }
                if (k->pos >= k->frames && !(k->flags & TK_SCHLEIFE)) {
                    audio_schliessen_ohne_warten(&k->st);   /* der Rest liegt im Ring, die Werte selbst werden nicht mehr gebraucht */
                    pcm_frei(k);
                    k->z = TZ_AUSKLANG;
                }
            } else if (z == TZ_AUSKLANG) {
                aktiv++;
                if (k->abbrechen) audio_abbrechen(&k->st);
                if (!audio_aktiv(&k->st)) platz_frei(p);
            } else if (z == TZ_LAEDT) aktiv++;   /* gleich kommt Arbeit */
        }
        if (!aktiv) {
            unsigned long f = spin_lock_irqsave(&tk_sperre);
            int noch = 0;
            for (int p = 0; p < TK_MAX; p++) if (tk[p].z == TZ_SPIELT || tk[p].z == TZ_AUSKLANG || tk[p].z == TZ_LAEDT) noch = 1;
            if (!noch) spieler_laeuft = 0;
            spin_unlock_irqrestore(&tk_sperre, f);
            if (!noch) task_exit();
        }
        task_yield();
    }
}
static void spieler_wecken(void) {
    unsigned long f = spin_lock_irqsave(&tk_sperre);
    int neu = !spieler_laeuft; spieler_laeuft = 1;
    spin_unlock_irqrestore(&tk_sperre, f);
    if (neu && task_create_kernel_systemraum("tonspiel", spieler_task, -2) < 0) spieler_laeuft = 0;
}

/* ───────── Dateien laden ───────── */

static uint32_t le32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }

/* WAV im Speicher -> 16 Bit. PCM mit 8, 16 oder 24 Bit, Mono oder Stereo (auch WAVE_FORMAT_EXTENSIBLE mit PCM). */
static int wav_dekodieren(const uint8_t* d, uint32_t n, int16_t** pcm, uint32_t* frames, int* kan, int* rate, const char** fe) {
    *fe = "Keine gueltige WAV-Datei.";
    if (n < 12 || memcmp(d, "RIFF", 4) != 0 || memcmp(d + 8, "WAVE", 4) != 0) return -1;
    uint32_t pos = 12; int fmt_ok = 0, bits = 0, k = 0, r = 0;
    while (pos + 8 <= n) {
        uint32_t len = le32(d + pos + 4);
        const uint8_t* c = d + pos + 8;
        uint32_t rest = n - pos - 8;
        if (memcmp(d + pos, "fmt ", 4) == 0 && len >= 16 && len <= rest) {
            uint16_t tag = le16(c);
            if (tag == 0xFFFE && len >= 26) tag = le16(c + 24);   /* EXTENSIBLE: Unterformat */
            if (tag != 1) { *fe = "WAV ist nicht PCM (komprimiert oder Gleitkomma)."; return -1; }
            k = le16(c + 2); r = (int)le32(c + 4); bits = le16(c + 14);
            if (k < 1 || k > 2) { *fe = "WAV mit mehr als zwei Kanaelen."; return -1; }
            if (bits != 8 && bits != 16 && bits != 24) { *fe = "WAV mit dieser Bittiefe wird nicht unterstuetzt."; return -1; }
            fmt_ok = 1;
        } else if (memcmp(d + pos, "data", 4) == 0 && fmt_ok) {
            if (len > rest) len = rest;   /* abgeschnittene Datei: was da ist */
            uint32_t bpw = (uint32_t)bits / 8u, werte = len / bpw;
            werte -= werte % (uint32_t)k;
            if (werte > TK_DATEI_MAX_WERTE) werte = TK_DATEI_MAX_WERTE - TK_DATEI_MAX_WERTE % (uint32_t)k;
            if (!werte) { *fe = "Die WAV-Datei enthaelt keine Toene."; return -1; }
            int16_t* o = (int16_t*)kmalloc((size_t)werte * 2);
            if (!o) { *fe = "Nicht genug Speicher fuer diese Datei."; return -1; }
            for (uint32_t i = 0; i < werte; i++) {
                if (bits == 16) o[i] = (int16_t)le16(c + 2 * i);
                else if (bits == 8) o[i] = (int16_t)(((int)c[i] - 128) << 8);
                else o[i] = (int16_t)(c[3 * i + 1] | (c[3 * i + 2] << 8));
            }
            *pcm = o; *frames = werte / (uint32_t)k; *kan = k; *rate = r;
            return 0;
        }
        pos += 8 + len + (len & 1);
    }
    return -1;
}

static void lader_task(void) {
    for (;;) {
        int p = -1;
        for (int i = 0; i < TK_MAX; i++) if (tk[i].z == TZ_LAEDT && !tk[i].pcm) { p = i; break; }
        if (p < 0) {
            unsigned long f = spin_lock_irqsave(&tk_sperre);
            int noch = 0;
            for (int i = 0; i < TK_MAX; i++) if (tk[i].z == TZ_LAEDT && !tk[i].pcm) noch = 1;
            if (!noch) lader_laeuft = 0;
            spin_unlock_irqrestore(&tk_sperre, f);
            if (!noch) task_exit();
            task_yield(); continue;
        }
        struct tk_platz* k = &tk[p];
        uint64_t besitzer = k->cr3;
        const char* fe = 0;
        uint8_t* roh = 0; uint32_t groesse = 0;
        struct vfs_dirent d;
        if (vfs_stat(k->pfad, &d) != 0 || (d.attributes & VFS_ATTR_DIRECTORY)) fe = "Datei nicht gefunden.";
        else if (d.size == 0 || d.size > 128u * 1024u * 1024u) fe = "Datei leer oder groesser als 128 MB.";
        else if (!(roh = (uint8_t*)kmalloc((size_t)d.size))) fe = "Nicht genug Speicher fuer diese Datei.";
        else {
            int fd = vfs_open(k->pfad);
            if (fd >= 0) {
                while (groesse < d.size && !k->abbrechen) {
                    uint32_t s = (uint32_t)d.size - groesse; if (s > 1024u * 1024u) s = 1024u * 1024u;
                    int r = vfs_read(fd, roh + groesse, s);
                    if (r <= 0) break;
                    groesse += (uint32_t)r;
                    task_yield();
                }
                vfs_close(fd);
            }
            if (!k->abbrechen && groesse != d.size) fe = "Datei konnte nicht gelesen werden.";
        }
        int16_t* pcm = 0; uint32_t frames = 0; int kan = 0, rate = 0, von_audiodec = 0;
        if (!fe && !k->abbrechen) {
            int r;
            if (groesse >= 12 && memcmp(roh, "RIFF", 4) == 0) r = wav_dekodieren(roh, groesse, &pcm, &frames, &kan, &rate, &fe);
            else { r = audiodec_dekodieren_max(roh, groesse, &pcm, &frames, &kan, &rate, &fe, TK_DATEI_MAX_WERTE); von_audiodec = 1; }
            if (r >= 0) fe = 0;   /* die Leser setzen den Text teils vorsorglich - bei Erfolg gilt er nicht */
            if (r < 0) { if (!fe) fe = "Format nicht abspielbar."; pcm = 0; }
            else if (rate < 4000 || rate > 96000 || kan < 1 || kan > 2 || !frames) {
                fe = "Abtastrate oder Kanalzahl wird nicht unterstuetzt.";
                if (von_audiodec) audiodec_frei(pcm); else kfree(pcm);
                pcm = 0;
            }
        }
        if (roh) kfree(roh);
        if (k->abbrechen || k->z != TZ_LAEDT) {   /* inzwischen abgebrochen oder das Programm ist weg */
            if (pcm) { if (von_audiodec) audiodec_frei(pcm); else kfree(pcm); }
            platz_frei(p);
            continue;
        }
        if (fe) {
            fehler_merken(besitzer, "Nicht abspielbar: ", fe);
            if (k->cr3) k->z = TZ_FEHLER; else platz_frei(p);
            continue;
        }
        k->pcm = pcm; k->pcm_audiodec = von_audiodec; k->frames = frames; k->kan = kan; k->rate = (uint32_t)rate; k->pos = 0;
        __sync_synchronize();
        k->z = TZ_SPIELT;
        spieler_wecken();
    }
}

int tonkanal_datei(const char* pfad, int prozent, int flags) {
    uint64_t cr3 = eigenes_cr3();
    if (!audio_verfuegbar()) { fehler_merken(cr3, "Keine Tonhardware gefunden.", ""); return TK_E_KEINE_HW; }
    struct vfs_dirent d;
    if (!pfad || vfs_stat(pfad, &d) != 0 || (d.attributes & VFS_ATTR_DIRECTORY)) { fehler_merken(cr3, "Nicht abspielbar: ", "Datei nicht gefunden."); return TK_E_DATEI; }
    int p = platz_anlegen(cr3, TA_DATEI, TZ_LAEDT);
    if (p < 0) { fehler_merken(cr3, "Alle Tonkanaele sind belegt.", ""); return p; }
    struct tk_platz* k = &tk[p];
    text_kopieren(k->pfad, pfad, sizeof k->pfad);
    k->laut = (uint8_t)(prozent < 0 ? 0 : prozent > 100 ? 100 : prozent);
    k->flags = flags & TK_SCHLEIFE;
    int h = handle_von(p);
    unsigned long f = spin_lock_irqsave(&tk_sperre);
    int neu = !lader_laeuft; lader_laeuft = 1;
    spin_unlock_irqrestore(&tk_sperre, f);
    if (neu && task_create_kernel_systemraum("tonladen", lader_task, -2) < 0) { lader_laeuft = 0; platz_frei(p); fehler_merken(cr3, "Kein freier Task-Platz.", ""); return TK_E_SPEICHER; }
    return h;
}

/* upcm darf ein Zeiger ins Programm sein (der Aufrufer hat ihn geprueft); er wird hier kopiert */
int tonkanal_puffer(const void* upcm, uint32_t bytes, uint32_t rate, int kanaele, int prozent, int flags) {
    uint64_t cr3 = eigenes_cr3();
    if (!audio_verfuegbar()) { fehler_merken(cr3, "Keine Tonhardware gefunden.", ""); return TK_E_KEINE_HW; }
    if ((kanaele != 1 && kanaele != 2) || rate < 4000 || rate > 96000) return TK_E_KEINE_HW;
    uint32_t frames = bytes / (uint32_t)(2 * kanaele);
    if (!frames || bytes > TK_PUFFER_MAX) return TK_E_KEINE_HW;
    int16_t* kopie = (int16_t*)kmalloc((size_t)frames * (uint32_t)kanaele * 2u);
    if (!kopie) return TK_E_SPEICHER;
    memcpy(kopie, upcm, (size_t)frames * (uint32_t)kanaele * 2u);
    int p = platz_anlegen(cr3, TA_PUFFER, TZ_LAEDT);   /* erst LAEDT, damit die Spiel-Aufgabe nichts Halbes sieht */
    if (p < 0) { kfree(kopie); fehler_merken(cr3, "Alle Tonkanaele sind belegt.", ""); return p; }
    struct tk_platz* k = &tk[p];
    k->pcm = kopie; k->pcm_audiodec = 0; k->frames = frames; k->kan = kanaele; k->rate = rate; k->pos = 0;
    k->laut = (uint8_t)(prozent < 0 ? 0 : prozent > 100 ? 100 : prozent);
    k->flags = flags & TK_SCHLEIFE;
    __sync_synchronize();
    k->z = TZ_SPIELT;
    int h = handle_von(p);
    spieler_wecken();
    return h;
}

/* ───────── Programmende ───────── */

void tonkanal_prozess_ende(uint64_t cr3) {
    if (!cr3) return;
    for (int p = 0; p < TK_MAX; p++) {
        struct tk_platz* k = &tk[p];
        if (k->z == TZ_FREI || k->cr3 != cr3) continue;
        if (k->z == TZ_STROM) { if (k->st_offen) audio_abbrechen(&k->st); platz_frei(p); }
        else if (k->z == TZ_FEHLER) platz_frei(p);
        else { k->abbrechen = 1; k->cr3 = 0; }   /* Lade-/Spiel-Aufgabe gibt den Platz frei */
    }
    for (int i = 0; i < TK_MAX; i++) if (tk_fehler[i].cr3 == cr3) tk_fehler[i].cr3 = 0;
}
