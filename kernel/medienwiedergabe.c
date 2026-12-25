/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "medienwiedergabe.h"
#include "wav.h"
#include "audio.h"
#include "audiodec.h"
#include "heap.h"
#include "wm.h"
#include "widgets.h"
#include "framebuffer.h"
#include "dialog.h"
#include "task.h"
#include "string.h"
#include "vfs.h"

/* Siehe medienwiedergabe.h fuer die Einordnung.
 *
 * Dez 2026: Wiedergabeliste und weitere Formate.
 *  - WAV (16 Bit PCM) wird wie bisher stueckweise von der Platte gespielt (wav.c).
 *  - MP3, FLAC, Ogg/Opus, M4A/MP4 (AAC-LC, Opus), roher AAC und WebM-Audio gehen ueber audiodec.c (derselbe Decoder wie im
 *    Browser). Der dekodiert die ganze Datei auf einmal in den Speicher - deshalb eine Obergrenze (MW_MAX_WERTE, gut 7
 *    Minuten Stereo bei 48 kHz). Laengere Stuecke werden bis dahin gespielt, die Anzeige sagt es. Dekodiert wird in der
 *    Hintergrund-Task, die Oberflaeche bleibt bedienbar.
 *  - Liste: Hinzufuegen (Datei / ganzer Ordner), Entfernen, Leeren, Laden/Speichern als .M3U (ein Pfad je Zeile, Zeilen mit
 *    # werden ueberlesen; relative Pfade gelten relativ zum Ordner der Liste). Weiter/Zurueck, nach dem Ende automatisch
 *    das naechste Stueck, Wiederholen (Liste von vorn).
 *  - Tasten (Fenster im Vordergrund), jede auch als Knopf: Leertaste Abspielen/Pause, S Stopp, N Weiter, B Zurueck,
 *    W Wiederholen, D Datei, O Ordner, M Liste laden, K Liste speichern, L Leeren, Entf Entfernen,
 *    Enter gewaehltes Stueck spielen (auch Doppelklick), Pfeile Auswahl.
 */

#define MW_W 482
#define MW_H 420
#define MW_MAX 256                          /* Eintraege in der Liste */
#define MW_MAX_WERTE (40u * 1024u * 1024u)  /* PCM-Werte im Speicher (80 MB): ca. 7 Min. Stereo 48 kHz */
#define MW_MAX_DATEI (96u * 1024u * 1024u)  /* groesste gepackte Datei, die gelesen wird */
#define MW_LISTE_Y 104
#define MW_LISTE_H 180

enum mw_status {
    MW_LEER = 0,     /* Liste leer */
    MW_BEREIT,       /* nichts laeuft */
    MW_LAEDT,        /* Stueck wird gelesen/dekodiert */
    MW_SPIELT,
    MW_PAUSE,
    MW_FERTIG,       /* Liste bis zum Ende durchgelaufen */
    MW_FEHLER,
};

static int mw_win_id = -1;
WM_ID_REG(mw_win_id)

static char mw_liste[MW_MAX][VFS_MAX_PATH];
static char mw_zeilen_text[MW_MAX][60];
static const char* mw_zeilen[MW_MAX];
static int mw_n = 0;
static struct wg_liste mw_lw;
static int mw_aktuell = -1;              /* Stueck, das gerade laeuft (oder zuletzt lief) */
static int mw_wiederholen = 0;
static char mw_fehlertext[96] = "";
static char mw_hinweis[96] = "";          /* z. B. "nur der Anfang" */
static char mw_titel[64] = "";

/* Zwischen UI und Hintergrund-Task (int ist auf x86-64 atomar lesbar, gleiches Muster wie bisher) */
static int mw_status = MW_LEER;
static int mw_soll_pause = 0;
static int mw_soll_stop = 0;
static int mw_sprung = 0;                 /* -1 zurueck, +1 weiter, 2 = zu mw_sprung_ziel */
static int mw_sprung_ziel = -1;
static int mw_task_laeuft = 0;
static uint32_t mw_dauer_ms = 0, mw_pos_ms = 0;

static void text_gebunden_kopieren(char* ziel, const char* quelle, int max) {
    int i = 0;
    if (quelle) while (quelle[i] && i < max - 1) { ziel[i] = quelle[i]; i++; }
    ziel[i] = 0;
}
static const char* mw_name(const char* pfad) {
    const char* l = pfad;
    for (const char* p = pfad; *p; p++) if (*p == '\\' || *p == '/') l = p + 1;
    return l;
}
static int mw_endet(const char* n, const char* e) {
    int a = (int)strlen(n), b = (int)strlen(e); if (a < b) return 0;
    for (int i = 0; i < b; i++) { char c = n[a - b + i]; if (c >= 'a' && c <= 'z') c = (char)(c - 32); if (c != e[i]) return 0; }
    return 1;
}
int medienwiedergabe_ist_audio(const char* n) {
    return mw_endet(n, ".WAV") || mw_endet(n, ".MP3") || mw_endet(n, ".FLAC") || mw_endet(n, ".OGG") || mw_endet(n, ".OPUS") ||
           mw_endet(n, ".M4A") || mw_endet(n, ".AAC") || mw_endet(n, ".WEBA");
}
static void mw_zeit_formatieren(uint32_t ms, char* out) {
    uint32_t sek = ms / 1000u, min = sek / 60u; sek %= 60u;
    if (min > 99) { min = 99; sek = 59; }
    out[0] = (char)('0' + min / 10); out[1] = (char)('0' + min % 10); out[2] = ':';
    out[3] = (char)('0' + sek / 10); out[4] = (char)('0' + sek % 10); out[5] = 0;
}

static void mw_liste_neu_aufbauen(void) {
    for (int i = 0; i < mw_n; i++) {
        char* z = mw_zeilen_text[i]; int p = 0;
        z[p++] = (i == mw_aktuell && mw_task_laeuft) ? '>' : ' ';
        z[p++] = ' ';
        const char* nm = mw_name(mw_liste[i]);
        for (int k = 0; nm[k] && p < (int)sizeof mw_zeilen_text[0] - 1; k++) z[p++] = nm[k];
        z[p] = 0;
        mw_zeilen[i] = z;
    }
    int alt = mw_lw.ausgewaehlt, oben = mw_lw.erster;
    wg_liste_init(&mw_lw, mw_zeilen, mw_n);
    if (alt < mw_n) mw_lw.ausgewaehlt = alt;
    if (oben < mw_n) mw_lw.erster = oben;
    if (mw_status == MW_LEER && mw_n) mw_status = MW_BEREIT;
    if (!mw_n && !mw_task_laeuft) mw_status = MW_LEER;
}
static int mw_hinzufuegen(const char* pfad) {
    if (mw_n >= MW_MAX) { text_gebunden_kopieren(mw_hinweis, "Die Liste ist voll (256 Eintraege).", sizeof mw_hinweis); return -1; }
    text_gebunden_kopieren(mw_liste[mw_n], pfad, VFS_MAX_PATH);
    return mw_n++;
}

/* ─── Hintergrund-Task: spielt ab mw_aktuell die Liste durch ─── */
static int mw_ein_stueck_wav(const char* pfad) {
    struct wav_wiedergabe wg;
    uint32_t dauer = 0;
    if (wav_info(pfad, &dauer) != WAV_OK) { text_gebunden_kopieren(mw_fehlertext, "Kein lesbares WAV (16 Bit PCM).", sizeof mw_fehlertext); return -1; }
    if (wav_wiedergabe_oeffnen(&wg, pfad) != WAV_OK) { text_gebunden_kopieren(mw_fehlertext, "Keine Audio-Hardware verfuegbar oder belegt.", sizeof mw_fehlertext); return -2; }
    mw_dauer_ms = dauer; mw_pos_ms = 0; mw_status = MW_SPIELT;
    while (!mw_soll_stop && !mw_sprung) {
        if (mw_soll_pause) { task_yield(); continue; }
        int r = wav_wiedergabe_schritt(&wg);
        mw_pos_ms = wav_wiedergabe_position_ms(&wg);
        if (r <= 0) break;
    }
    wav_wiedergabe_schliessen(&wg);
    return 0;
}
static int mw_ein_stueck_dekodiert(const char* pfad) {
    struct vfs_dirent d;
    if (vfs_stat(pfad, &d) != 0) { text_gebunden_kopieren(mw_fehlertext, "Datei nicht gefunden.", sizeof mw_fehlertext); return -1; }
    if (d.size == 0 || d.size > MW_MAX_DATEI) { text_gebunden_kopieren(mw_fehlertext, "Datei leer oder groesser als 96 MB.", sizeof mw_fehlertext); return -1; }
    uint8_t* roh = (uint8_t*)kmalloc(d.size);
    if (!roh) { text_gebunden_kopieren(mw_fehlertext, "Nicht genug Speicher fuer diese Datei.", sizeof mw_fehlertext); return -1; }
    int fd = vfs_open(pfad);
    uint32_t gelesen = 0;
    if (fd >= 0) {
        while (gelesen < d.size && !mw_soll_stop && !mw_sprung) {
            uint32_t k = d.size - gelesen; if (k > 1024u * 1024u) k = 1024u * 1024u;
            int r = vfs_read(fd, roh + gelesen, k);
            if (r <= 0) break;
            gelesen += (uint32_t)r;
            task_yield();
        }
        vfs_close(fd);
    }
    if (mw_soll_stop || mw_sprung) { kfree(roh); return 0; }
    if (gelesen != d.size) { kfree(roh); text_gebunden_kopieren(mw_fehlertext, "Datei konnte nicht gelesen werden.", sizeof mw_fehlertext); return -1; }
    int16_t* pcm = 0; uint32_t frames = 0; int kan = 0, rate = 0; const char* fe = "";
    int r = audiodec_dekodieren_max(roh, d.size, &pcm, &frames, &kan, &rate, &fe, MW_MAX_WERTE);
    kfree(roh);
    if (r < 0) {
        char t[96]; int p = 0; const char* a = "Nicht abspielbar: ";
        while (*a && p < 90) t[p++] = *a++;
        while (*fe && p < 94) t[p++] = *fe++;
        t[p] = 0;
        text_gebunden_kopieren(mw_fehlertext, t, sizeof mw_fehlertext); return -1;
    }
    if (r == 1) text_gebunden_kopieren(mw_hinweis, "Sehr langes Stueck: gespielt wird nur der Anfang (ca. 7 Minuten).", sizeof mw_hinweis);
    struct audio_stream st;
    if (rate <= 0 || kan < 1 || kan > 2 || audio_open(&st, (uint32_t)rate, (uint8_t)kan, 16) != 0) {
        audiodec_frei(pcm);
        text_gebunden_kopieren(mw_fehlertext, "Keine Audio-Hardware verfuegbar oder belegt.", sizeof mw_fehlertext);
        return -2;
    }
    mw_dauer_ms = (uint32_t)((uint64_t)frames * 1000u / (uint32_t)rate); mw_pos_ms = 0; mw_status = MW_SPIELT;
    uint32_t f = 0, stueck = (uint32_t)rate / 20u;   /* 50 ms je Schreibvorgang */
    if (!stueck) stueck = 1;
    while (f < frames && !mw_soll_stop && !mw_sprung) {
        if (mw_soll_pause) { task_yield(); continue; }
        uint32_t k = frames - f; if (k > stueck) k = stueck;
        if (audio_write(&st, pcm + (size_t)f * (uint32_t)kan, k * (uint32_t)kan * 2u) != 0) break;
        f += k;
        mw_pos_ms = (uint32_t)((uint64_t)f * 1000u / (uint32_t)rate);
    }
    audio_close(&st);
    audiodec_frei(pcm);
    return 0;
}
static void mw_hintergrund_entry(void) {
    while (!mw_soll_stop) {
        if (mw_aktuell < 0 || mw_aktuell >= mw_n) { mw_status = MW_FERTIG; break; }
        char pfad[VFS_MAX_PATH];
        text_gebunden_kopieren(pfad, mw_liste[mw_aktuell], sizeof pfad);
        text_gebunden_kopieren(mw_titel, mw_name(pfad), sizeof mw_titel);
        mw_fehlertext[0] = 0; mw_dauer_ms = 0; mw_pos_ms = 0;
        mw_status = MW_LAEDT; wm_mark_dirty();
        int r = mw_endet(pfad, ".WAV") ? mw_ein_stueck_wav(pfad) : mw_ein_stueck_dekodiert(pfad);
        if (mw_soll_stop) break;
        if (r == -2) { mw_status = MW_FEHLER; break; }          /* keine Hardware: nicht die ganze Liste durchprobieren */
        if (r == -1) { mw_status = MW_FEHLER; wm_mark_dirty(); for (int i = 0; i < 100 && !mw_soll_stop && !mw_sprung; i++) task_yield(); }
        /* naechstes Stueck */
        int sp = mw_sprung; mw_sprung = 0;
        if (sp == 2) mw_aktuell = mw_sprung_ziel;
        else if (sp == -1) mw_aktuell = mw_aktuell > 0 ? mw_aktuell - 1 : 0;
        else mw_aktuell++;
        if (mw_aktuell >= mw_n) {
            if (mw_wiederholen && mw_n) mw_aktuell = 0;
            else { mw_aktuell = mw_n ? mw_n - 1 : -1; if (mw_status != MW_FEHLER) mw_status = MW_FERTIG; break; }
        }
    }
    if (mw_soll_stop) mw_status = mw_n ? MW_BEREIT : MW_LEER;
    mw_soll_stop = 0; mw_soll_pause = 0; mw_sprung = 0;
    mw_task_laeuft = 0;
    wm_mark_dirty();
    task_exit();
}

static void mw_starten_ab(int idx) {
    if (idx < 0 || idx >= mw_n) return;
    if (mw_task_laeuft) {                          /* laeuft schon: dorthin springen */
        mw_sprung_ziel = idx; mw_sprung = 2; mw_soll_pause = 0;
        return;
    }
    mw_aktuell = idx; mw_soll_pause = 0; mw_soll_stop = 0; mw_sprung = 0; mw_hinweis[0] = 0;
    mw_task_laeuft = 1; mw_status = MW_LAEDT;
    int tid = task_create_kernel("mw_bg", mw_hintergrund_entry);
    if (tid < 0) { mw_task_laeuft = 0; mw_status = MW_FEHLER; text_gebunden_kopieren(mw_fehlertext, "Kein freier Task-Platz.", sizeof mw_fehlertext); }
}
static void mw_abspielen_pause(void) {
    if (mw_status == MW_SPIELT) { mw_soll_pause = 1; mw_status = MW_PAUSE; return; }
    if (mw_status == MW_PAUSE) { mw_soll_pause = 0; mw_status = MW_SPIELT; return; }
    if (mw_task_laeuft) return;
    int idx = mw_lw.ausgewaehlt >= 0 ? mw_lw.ausgewaehlt : (mw_aktuell >= 0 && mw_aktuell < mw_n ? mw_aktuell : 0);
    if (mw_status == MW_FERTIG && mw_lw.ausgewaehlt < 0) idx = 0;
    mw_starten_ab(idx);
}
static void mw_stoppen(void) { if (mw_task_laeuft) { mw_soll_stop = 1; mw_soll_pause = 0; } }
static void mw_weiter(int richtung) {
    if (mw_task_laeuft) { mw_sprung = richtung; mw_soll_pause = 0; return; }
    int idx = (mw_aktuell < 0 ? 0 : mw_aktuell) + richtung;
    if (idx < 0) idx = 0;
    if (idx >= mw_n) idx = mw_wiederholen ? 0 : mw_n - 1;
    mw_starten_ab(idx);
}
static void mw_entfernen(void) {
    int i = mw_lw.ausgewaehlt;
    if (i < 0 || i >= mw_n) return;
    if (mw_task_laeuft && i == mw_aktuell) { text_gebunden_kopieren(mw_hinweis, "Das laufende Stueck laesst sich erst nach Stopp entfernen.", sizeof mw_hinweis); return; }
    for (int k = i; k < mw_n - 1; k++) memcpy(mw_liste[k], mw_liste[k + 1], VFS_MAX_PATH);
    mw_n--;
    if (mw_aktuell > i) mw_aktuell--;
    if (mw_lw.ausgewaehlt >= mw_n) mw_lw.ausgewaehlt = mw_n - 1;
    mw_liste_neu_aufbauen();
}
static void mw_leeren(void) {
    if (mw_task_laeuft) { text_gebunden_kopieren(mw_hinweis, "Erst Stopp, dann laesst sich die Liste leeren.", sizeof mw_hinweis); return; }
    mw_n = 0; mw_aktuell = -1; mw_lw.ausgewaehlt = -1; mw_liste_neu_aufbauen();
}

/* ─── .M3U ─── */
static void mw_m3u_laden(const char* pfad) {
    int fd = vfs_open(pfad);
    if (fd < 0) { text_gebunden_kopieren(mw_hinweis, "Die Liste liess sich nicht oeffnen.", sizeof mw_hinweis); return; }
    char ordner[VFS_MAX_PATH]; text_gebunden_kopieren(ordner, pfad, sizeof ordner);
    { int sl = -1; for (int i = 0; ordner[i]; i++) if (ordner[i] == '\\') sl = i; if (sl >= 0) ordner[sl] = 0; }
    static char puf[32768];
    int n = vfs_read(fd, puf, sizeof puf - 1); vfs_close(fd);
    if (n < 0) n = 0;
    puf[n] = 0;
    int neu = 0;
    for (char* z = puf; *z; ) {
        char* e = z; while (*e && *e != '\n' && *e != '\r') e++;
        char sp = *e; *e = 0;
        while (*z == ' ' || *z == '\t') z++;
        if (z[0] && z[0] != '#') {
            char voll[VFS_MAX_PATH];
            if ((z[0] && z[1] == ':') || z[0] == '\\') text_gebunden_kopieren(voll, z, sizeof voll);
            else {                                          /* relativ zum Ordner der Liste; '/' wird zu '\' */
                int p = 0; for (int i = 0; ordner[i] && p < VFS_MAX_PATH - 2; i++) voll[p++] = ordner[i];
                voll[p++] = '\\';
                for (int i = 0; z[i] && p < VFS_MAX_PATH - 1; i++) voll[p++] = z[i] == '/' ? '\\' : z[i];
                voll[p] = 0;
            }
            if (mw_hinzufuegen(voll) < 0) break;
            neu++;
        }
        if (!sp) break;
        z = e + 1;
    }
    mw_liste_neu_aufbauen();
    if (!neu) text_gebunden_kopieren(mw_hinweis, "In der Liste stand kein Stueck.", sizeof mw_hinweis);
}
static void mw_m3u_speichern_cb(int ok, const char* pfad) {
    if (!ok || !pfad || !pfad[0]) return;
    char p[VFS_MAX_PATH]; text_gebunden_kopieren(p, pfad, sizeof p);
    if (!mw_endet(p, ".M3U") && !mw_endet(p, ".M3U8")) { int l = (int)strlen(p); if (l < VFS_MAX_PATH - 5) memcpy(p + l, ".M3U", 5); }
    vfs_delete(p);
    if (vfs_create(p) != 0) { text_gebunden_kopieren(mw_hinweis, "Die Liste liess sich nicht speichern.", sizeof mw_hinweis); wm_mark_dirty(); return; }
    int fd = vfs_open(p);
    if (fd < 0) return;
    vfs_write(fd, "#EXTM3U\r\n", 9);
    for (int i = 0; i < mw_n; i++) { vfs_write(fd, mw_liste[i], strlen(mw_liste[i])); vfs_write(fd, "\r\n", 2); }
    vfs_close(fd);
    text_gebunden_kopieren(mw_hinweis, "Liste gespeichert.", sizeof mw_hinweis);
    wm_mark_dirty();
}

/* ─── Dialoge ─── */
static void mw_datei_cb(int ok, const char* pfad) {
    if (!ok || !pfad || !pfad[0]) return;
    mw_hinweis[0] = 0;
    if (mw_endet(pfad, ".M3U") || mw_endet(pfad, ".M3U8")) { mw_m3u_laden(pfad); wm_mark_dirty(); return; }
    if (!medienwiedergabe_ist_audio(pfad)) { text_gebunden_kopieren(mw_hinweis, "Keine Audiodatei (WAV, MP3, FLAC, OGG, OPUS, M4A, AAC, M3U).", sizeof mw_hinweis); wm_mark_dirty(); return; }
    int i = mw_hinzufuegen(pfad);
    mw_liste_neu_aufbauen();
    if (i >= 0) mw_lw.ausgewaehlt = i;
    wm_mark_dirty();
}
static void mw_ordner_cb(int ok, const char* pfad) {
    if (!ok || !pfad || !pfad[0]) return;
    int h = vfs_opendir(pfad);
    if (h < 0) { text_gebunden_kopieren(mw_hinweis, "Ordner nicht lesbar.", sizeof mw_hinweis); wm_mark_dirty(); return; }
    struct vfs_dirent e; int neu = 0;
    while (vfs_readdir(h, &e) == 0) {
        if (e.attributes & 0x10) continue;
        if (!medienwiedergabe_ist_audio(e.name)) continue;
        char voll[VFS_MAX_PATH]; int p = 0;
        for (int i = 0; pfad[i] && p < VFS_MAX_PATH - 2; i++) voll[p++] = pfad[i];
        if (p && voll[p - 1] != '\\') voll[p++] = '\\';
        for (int i = 0; e.name[i] && p < VFS_MAX_PATH - 1; i++) voll[p++] = e.name[i];
        voll[p] = 0;
        if (mw_hinzufuegen(voll) < 0) break;
        neu++;
    }
    vfs_closedir(h);
    mw_liste_neu_aufbauen();
    if (!neu) text_gebunden_kopieren(mw_hinweis, "In diesem Ordner liegt keine Audiodatei.", sizeof mw_hinweis);
    wm_mark_dirty();
}

/* ─── Zeichnen ─── */
static const char* mw_status_text(void) {
    switch (mw_status) {
        case MW_LEER:   return "Die Liste ist leer. Datei... oder Ordner... fuegt Stuecke hinzu.";
        case MW_BEREIT: return "Bereit.";
        case MW_LAEDT:  return "Wird geladen...";
        case MW_SPIELT: return "Wird abgespielt...";
        case MW_PAUSE:  return "Angehalten.";
        case MW_FERTIG: return "Ende der Liste.";
        case MW_FEHLER: return mw_fehlertext;
        default:        return "";
    }
}
/* Knoepfe: dieselbe Tabelle fuer Zeichnen und Klick; jeder Knopf ist eine Taste (mw_taste) */
struct mw_knopf { int reihe, x, w; const char* text; int taste; };
static const struct mw_knopf mw_knoepfe[] = {
    { 0, 8,   86, "Abspielen", ' ' },  { 0, 98,  60, "Stopp", 's' },     { 0, 162, 96, "<< Zurueck", 'b' }, { 0, 262, 92, "Weiter >>", 'n' },
    { 1, 8,   70, "Datei...", 'd' },   { 1, 82,  76, "Ordner...", 'o' }, { 1, 162, 80, "Entfernen", 0x7F }, { 1, 246, 60, "Leeren", 'l' },
    { 1, 310, 72, "Laden...", 'm' },   { 1, 386, 76, "Speichern", 'k' },
};
#define MW_NK ((int)(sizeof mw_knoepfe / sizeof mw_knoepfe[0]))
static int mw_knopf_y(int reihe, uint32_t h) { return (int)h - 10 - WG_KNOPF_H - (1 - reihe) * (WG_KNOPF_H + 6); }
static int mw_knopf_aktiv(int taste) {
    switch (taste) {
        case ' ': return mw_n > 0 && mw_status != MW_LAEDT;
        case 's': return mw_task_laeuft;
        case 'b': case 'n': return mw_n > 0;
        case 0x7F: return mw_lw.ausgewaehlt >= 0;
        case 'l': case 'k': return mw_n > 0;
        default: return 1;
    }
}

static void mw_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    int laeuft = mw_task_laeuft && mw_aktuell >= 0;
    wg_text(x + 8, y + 8, laeuft ? mw_titel : "(nichts laeuft)", 0);
    wg_text(x + 8, y + 24, mw_status_text(), 1);

    int32_t bx = x + 8, by = y + 46;
    uint32_t bw = w - 16, bh = 16;
    fb_draw_bevel_sunken(bx, by, bw, bh);
    uint32_t pos = (mw_status == MW_SPIELT || mw_status == MW_PAUSE) ? mw_pos_ms : 0;
    uint32_t prozent = mw_dauer_ms ? (uint32_t)((uint64_t)pos * 100u / mw_dauer_ms) : 0;
    if (prozent > 100) prozent = 100;
    uint32_t fuell = (bw - 4) * prozent / 100u;
    if (fuell) fb_fill_rect(bx + 2, by + 2, fuell, bh - 4, 0x00000080);
    char za[6], zg[6], zeile[16]; int p = 0;
    mw_zeit_formatieren(pos, za); mw_zeit_formatieren(mw_dauer_ms, zg);
    for (int i = 0; za[i]; i++) zeile[p++] = za[i];
    zeile[p++] = ' '; zeile[p++] = '/'; zeile[p++] = ' ';
    for (int i = 0; zg[i]; i++) zeile[p++] = zg[i];
    zeile[p] = 0;
    wg_text(x + 8, y + 66, zeile, 1);
    wg_haekchen(x + 150, y + 66, "Wiederholen (W)", mw_wiederholen, 1);
    wg_text(x + 8, y + 86, "Wiedergabeliste:", 0);

    mw_liste_neu_aufbauen();
    wg_liste_zeichnen(&mw_lw, x + 8, y + MW_LISTE_Y, w - 16, MW_LISTE_H);
    if (mw_hinweis[0]) wg_text(x + 8, y + MW_LISTE_Y + MW_LISTE_H + 6, mw_hinweis, 1);

    for (int i = 0; i < MW_NK; i++) {
        const struct mw_knopf* k = &mw_knoepfe[i];
        const char* t = k->text;
        if (k->taste == ' ') t = mw_status == MW_SPIELT ? "Pause" : "Abspielen";
        wg_knopf(x + k->x, y + mw_knopf_y(k->reihe, h), (uint32_t)k->w, WG_KNOPF_H, t, 0, mw_knopf_aktiv(k->taste));
    }
}

static void mw_taste(int c) {
    if (c >= 'A' && c <= 'Z') c += 32;
    switch (c) {
        case ' ': mw_abspielen_pause(); break;
        case 's': mw_stoppen(); break;
        case 'n': mw_weiter(1); break;
        case 'b': mw_weiter(-1); break;
        case 'w': mw_wiederholen = !mw_wiederholen; break;
        case 'd': mw_hinweis[0] = 0; dialog_datei_oeffnen(0, mw_datei_cb); break;
        case 'o': mw_hinweis[0] = 0; dialog_ordner_waehlen(mw_ordner_cb); break;
        case 'm': mw_hinweis[0] = 0; dialog_datei_oeffnen("*.M3U", mw_datei_cb); break;
        case 'k': if (mw_n) dialog_datei_speichern("*.M3U", "LISTE.M3U", mw_m3u_speichern_cb); break;
        case 'l': mw_leeren(); break;
        case 0x7F: mw_entfernen(); break;
        case '\n': case '\r': if (mw_lw.ausgewaehlt >= 0) mw_starten_ab(mw_lw.ausgewaehlt); break;
        case 0x1C: if (mw_lw.ausgewaehlt > 0) mw_lw.ausgewaehlt--; else if (mw_n) mw_lw.ausgewaehlt = 0; break;   /* Pfeil hoch */
        case 0x1D: if (mw_lw.ausgewaehlt < mw_n - 1) mw_lw.ausgewaehlt++; break;                                    /* Pfeil runter */
        default: return;
    }
    wm_mark_dirty();
}

static int mw_letzt_klick = -1; static uint64_t mw_letzt_t = 0;
static void mw_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        mw_stoppen();
        wm_destroy_window(id);
        mw_win_id = -1;
        return;
    }
    if (type == WM_EVENT_KEY) { mw_taste(p1); return; }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    (void)cx; (void)cy;

    int i = wg_liste_klick(&mw_lw, 8, MW_LISTE_Y, cw - 16, MW_LISTE_H, rx, ry);
    if (i >= 0) {
        uint64_t t = wg_hook_ticks();
        if (i == mw_letzt_klick && t - mw_letzt_t < 40) { mw_starten_ab(i); mw_letzt_klick = -1; }   /* Doppelklick */
        else { mw_letzt_klick = i; mw_letzt_t = t; }
        wm_mark_dirty(); return;
    }
    if (wg_haekchen_getroffen(150, 66, "Wiederholen (W)", rx, ry)) { mw_taste('w'); return; }
    for (int k = 0; k < MW_NK; k++) {
        const struct mw_knopf* b = &mw_knoepfe[k];
        if (wg_knopf_getroffen(b->x, mw_knopf_y(b->reihe, ch), (uint32_t)b->w, WG_KNOPF_H, rx, ry)) {
            if (mw_knopf_aktiv(b->taste)) mw_taste(b->taste);
            return;
        }
    }
}

void programm_medienwiedergabe_open(void) {
    if (mw_win_id >= 0) { wm_focus_window(mw_win_id); return; }
    mw_win_id = wm_create_window("Medienwiedergabe", 200, 100, MW_W, MW_H, 0);
    if (mw_win_id >= 0) {
        wm_set_paint_callback(mw_win_id, mw_paint);
        wm_set_event_callback(mw_win_id, mw_event);
        wm_menubar_einfach(mw_win_id);
    }
    mw_liste_neu_aufbauen();
}

/* Explorer-Doppelklick: Audiodatei an die Liste haengen und sie spielen; .M3U laden und ab ihrem ersten Stueck spielen */
void programm_medienwiedergabe_open_pfad(const char* pfad) {
    programm_medienwiedergabe_open();
    mw_hinweis[0] = 0;
    if (mw_endet(pfad, ".M3U") || mw_endet(pfad, ".M3U8")) {
        if (!mw_task_laeuft) { mw_n = 0; mw_aktuell = -1; }
        int vorher = mw_n;
        mw_m3u_laden(pfad);
        if (mw_n > vorher) mw_starten_ab(vorher);
    } else {
        int i = mw_hinzufuegen(pfad);
        mw_liste_neu_aufbauen();
        if (i >= 0) { mw_lw.ausgewaehlt = i; mw_starten_ab(i); }
    }
    wm_mark_dirty();
}

void programm_medienwiedergabe_tick(void) {
    if (mw_win_id >= 0 && mw_task_laeuft) wm_mark_dirty();
}
