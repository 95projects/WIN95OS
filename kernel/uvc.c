/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "uvc.h"
#include "treiber.h"
#include "serial.h"
#include "string.h"
#include "pmm.h"
#include "timer.h"
#include "task.h"
#include "config.h"
#include "vfs.h"
#include "usb_mikro.h"

/* ───────── Beschreibung des Geraets (aus dem Konfigurationsdeskriptor) ───────── */
#define MAX_MODI   48
#define MAX_IV     8
#define MAX_ALTS   16
#define BILD_MAX   (4u * 1024u * 1024u)     /* je Puffer */

struct modus {
    uint8_t fmt;                  /* UVC_FMT_* */
    uint8_t fmt_idx, frame_idx;
    uint16_t w, h;
    uint8_t n_iv;
    uint32_t iv[MAX_IV];          /* Frame-Intervalle (100 ns), aufsteigend */
    uint32_t max_frame;           /* dwMaxVideoFrameBufferSize */
};
struct alt {
    uint8_t alt, ep, binterval, burst;
    uint16_t mps;                 /* Bits 10:0 */
    uint32_t esit;                /* Nutzlast je Service-Intervall */
};

struct kamera {
    int used;
    uint32_t anschluss_port, anschluss_weg;   /* USB-Anschluss (Root-Port, Route): trennt zwei baugleiche Kameras */
    uint8_t adresse, max0;
    uint8_t vs_if;                /* VideoStreaming-Schnittstelle */
    uint16_t bcd;                 /* bcdUVC */
    int n_modi; struct modus modi[MAX_MODI];
    int n_alts; struct alt alts[MAX_ALTS];
    char name[40];
};
static struct kamera kams[KAM_MAX];
static int strom_kam;             /* Kamera, deren Strom offen ist (es laeuft hoechstens einer) */

/* ───────── Zuordnung hinten/vorne, Standardkamera, Spiegeln (C:\WIN95OS\KAMERA.CFG) ───────── */
#define CFG_PFAD "C:\\WIN95OS\\SYSTEM\\KAMERA.CFG"
static struct config_datei cfg;
static int cfg_da;
static int wahl_rolle = -1;       /* Wahl eines Programms (Kamera, Konferenz); gilt nur fuer dessen Prozess */
static uint64_t wahl_cr3;

static void cfg_holen(void) {
    if (cfg_da || !vfs_exists("C:\\")) return;
    cfg_da = 1;
    if (!vfs_exists(CFG_PFAD) || config_laden(CFG_PFAD, &cfg) != 0) cfg.anzahl = 0;
}
static int cfg_sichern(void) {
    if (!vfs_exists("C:\\WIN95OS")) vfs_mkdir("C:\\WIN95OS"); vfs_mkdir("C:\\WIN95OS\\SYSTEM");
    return config_speichern(CFG_PFAD, &cfg);
}
static void zahl_an(char* d, int* p, uint32_t v) {
    char t[12]; int n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n) d[(*p)++] = t[--n];
}
/* Anschluss als Text "P<port>-<route>" */
static void anschluss_text(const struct kamera* k, const char* vor, char* d) {
    int p = 0; while (vor[p]) { d[p] = vor[p]; p++; }
    d[p++] = 'P'; zahl_an(d, &p, k->anschluss_port); d[p++] = '-'; zahl_an(d, &p, k->anschluss_weg); d[p] = 0;
}
static int anzahl(void) { int n = 0; for (int i = 0; i < KAM_MAX; i++) if (kams[i].used) n++; return n; }

/* Index der Kamera "hinten": die gespeicherte, sonst die am kleinsten Anschluss. Mit nur einer Kamera: diese. */
static int hinten_index(void) {
    cfg_holen();
    const char* h = config_wert(&cfg, "HINTEN");
    int klein = -1;
    for (int i = 0; i < KAM_MAX; i++) {
        if (!kams[i].used) continue;
        char t[24]; anschluss_text(&kams[i], "", t);
        if (h && !strcmp(h, t)) return i;
        if (klein < 0 || kams[i].anschluss_port < kams[klein].anschluss_port ||
            (kams[i].anschluss_port == kams[klein].anschluss_port && kams[i].anschluss_weg < kams[klein].anschluss_weg)) klein = i;
    }
    /* gespeichert ist "vorne" an einem Anschluss: dann ist die andere hinten */
    const char* v = config_wert(&cfg, "VORNE");
    if (v && anzahl() == 2) for (int i = 0; i < KAM_MAX; i++) { char t[24]; anschluss_text(&kams[i], "", t); if (!strcmp(v, t)) return 1 - i; }
    return klein;
}
static int rolle_von(int i) {
    if (anzahl() == 1) {          /* allein: nach der gespeicherten Zuordnung benennen, sonst "hinten" */
        cfg_holen();
        const char* v = config_wert(&cfg, "VORNE"); char t[24]; anschluss_text(&kams[i], "", t);
        return (v && !strcmp(v, t)) ? KAM_VORNE : KAM_HINTEN;
    }
    return i == hinten_index() ? KAM_HINTEN : KAM_VORNE;
}
static int index_von_rolle(int rolle) {
    int erste = -1;
    for (int i = 0; i < KAM_MAX; i++) if (kams[i].used) { if (rolle_von(i) == rolle) return i; if (erste < 0) erste = i; }
    return erste;
}
static uint64_t mein_cr3(void) { struct task* t = task_current(); return t ? (uint64_t)t->cr3 : 0; }

int uvc_standard_lesen(void) {
    cfg_holen();
    const char* w = config_wert(&cfg, "STANDARD");
    return (w && w[0] == 'V') ? KAM_VORNE : KAM_HINTEN;
}
static int aktuelle_rolle(void) { return (wahl_rolle >= 0 && wahl_cr3 == mein_cr3()) ? wahl_rolle : uvc_standard_lesen(); }
static int aktuell(void) { return index_von_rolle(aktuelle_rolle()); }

/* ───────── Streaming-Zustand ───────── */
static struct {
    int offen;
    int modus;
    uint32_t seq;                 /* Nummer des neuesten fertigen Bildes */
    uint8_t* buf[2];
    int bau, fertig;              /* Index: wird gebaut / zuletzt fertig (-1 = keins) */
    uint32_t bau_len, fertig_len;
    int fid, have_fid, fehler;
    uint32_t verworfen;
    uint8_t ep;
    uint32_t pakete; uint64_t t_diag;
} st;

static uint8_t konfig[2048];
static uint8_t pkt[3072 + 64];

static void dbg(const char* t, uint64_t v) { serial_debug_print(t); serial_debug_put_hex(v, 8); serial_debug_print("\n"); }

static int steuer(const struct kamera* k, uint8_t typ, uint8_t req, uint16_t wv, uint16_t wi, void* d, uint16_t len, int in) {
    uint8_t setup[8];
    usb_setup_paket_bauen(setup, typ, req, wv, wi, len);
    return usb_control_transfer(k->adresse, k->max0, setup, d, len, in, 0);
}

static uint32_t le32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }

/* GUID von YUY2: 32595559-0000-0010-8000-00aa00389b71 (erste vier Bytes "YUY2") */
static int guid_ist_yuy2(const uint8_t* g) { return g[0] == 'Y' && g[1] == 'U' && g[2] == 'Y' && g[3] == '2'; }

int uvc_geraet_pruefen(struct usb_geraet* g) {
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    int frei = -1; for (int i = KAM_MAX - 1; i >= 0; i--) if (!kams[i].used) frei = i;
    if (!g || frei < 0 || !hc || !hc->iso_in_einrichten || !hc->iso_in_starten || !hc->iso_in_lesen || !hc->iso_in_stoppen) return 0;
    uint8_t a = g->adresse, m0 = g->max_paketgroesse0;
    uint8_t setup[8];
    usb_setup_paket_bauen(setup, 0x80, 0x06, 0x0200, 0, 9);
    int n = usb_control_transfer(a, m0, setup, konfig, 9, 1, 0);
    if (n < 9) return 0;
    uint16_t gesamt = le16(konfig + 2);
    if (gesamt > sizeof(konfig)) gesamt = sizeof(konfig);
    usb_setup_paket_bauen(setup, 0x80, 0x06, 0x0200, 0, gesamt);
    n = usb_control_transfer(a, m0, setup, konfig, gesamt, 1, 0);
    if (n < 9) return 0;
    if (gesamt > (uint16_t)n) gesamt = (uint16_t)n;

    static struct kamera c;
    memset(&c, 0, sizeof(c));
    int cur_cls = 0, cur_sub = 0, cur_if = -1, cur_alt = 0;
    int vs_gefunden = 0, cur_fmt = 0, cur_fmt_idx = 0;
    int pos = konfig[0];
    while (pos + 2 <= (int)gesamt) {
        uint8_t len = konfig[pos], typ = konfig[pos + 1];
        if (len == 0 || pos + len > (int)gesamt) break;
        const uint8_t* d = konfig + pos;
        if (typ == 4 && len >= 9) {
            cur_if = d[2]; cur_alt = d[3]; cur_cls = d[5]; cur_sub = d[6];
            if (cur_cls == 0x0E && cur_sub == 2 && !vs_gefunden) { c.vs_if = (uint8_t)cur_if; vs_gefunden = 1; }
        } else if (typ == 0x24 && cur_cls == 0x0E && cur_sub == 1 && d[2] == 1 && len >= 5) {
            c.bcd = le16(d + 3);                                   /* VC_HEADER */
        } else if (typ == 0x24 && cur_cls == 0x0E && cur_sub == 2 && cur_if == c.vs_if && cur_alt == 0) {
            uint8_t sub = d[2];
            if (sub == 4 && len >= 27) {                           /* VS_FORMAT_UNCOMPRESSED */
                cur_fmt = guid_ist_yuy2(d + 5) ? UVC_FMT_YUY2 : 0; cur_fmt_idx = d[3];
            } else if (sub == 6 && len >= 11) {                    /* VS_FORMAT_MJPEG */
                cur_fmt = UVC_FMT_MJPEG; cur_fmt_idx = d[3];
            } else if (sub == 0x10 || sub == 0x12 || sub == 0x13 || sub == 0x11) {
                cur_fmt = 0;                                       /* Frame-Based/H.264/Stream: nicht unterstuetzt */
            } else if ((sub == 5 || sub == 7) && cur_fmt && len >= 26 && c.n_modi < MAX_MODI) {
                struct modus* m = &c.modi[c.n_modi];
                m->fmt = (uint8_t)cur_fmt; m->fmt_idx = (uint8_t)cur_fmt_idx; m->frame_idx = d[3];
                m->w = le16(d + 5); m->h = le16(d + 7);
                m->max_frame = le32(d + 17);
                int typ_iv = d[25];
                uint32_t list[MAX_IV]; int nl = 0;
                if (typ_iv == 0 && len >= 38) {                    /* stetig: min, max, Schritt */
                    uint32_t mn = le32(d + 26), mx = le32(d + 30), stp = le32(d + 34);
                    static const uint32_t fpswerte[] = { 60, 30, 25, 20, 15, 10, 5 };
                    for (unsigned k = 0; k < sizeof(fpswerte) / 4 && nl < MAX_IV; k++) {
                        uint32_t iv = 10000000u / fpswerte[k];
                        if (iv >= mn && iv <= mx && (stp == 0 || ((iv - mn) % stp) < stp / 16 + 1)) list[nl++] = iv;
                    }
                    if (nl == 0) list[nl++] = mn;
                } else {
                    for (int k = 0; k < typ_iv && nl < MAX_IV && 26 + 4 * k + 4 <= len; k++) list[nl++] = le32(d + 26 + 4 * k);
                }
                for (int x = 0; x < nl; x++) m->iv[x] = list[x];
                for (int x = 0; x < nl; x++) for (int y = x + 1; y < nl; y++) if (m->iv[y] < m->iv[x]) { uint32_t t = m->iv[x]; m->iv[x] = m->iv[y]; m->iv[y] = t; }
                m->n_iv = (uint8_t)nl;
                if (m->w && m->h && nl) c.n_modi++;
            }
        } else if (typ == 5 && cur_cls == 0x0E && cur_sub == 2 && cur_if == c.vs_if && cur_alt != 0 &&
                   len >= 7 && (d[2] & 0x80) && (d[3] & 3) == 1 && c.n_alts < MAX_ALTS) {
            struct alt* al = &c.alts[c.n_alts];
            uint16_t raw = le16(d + 4);
            al->alt = (uint8_t)cur_alt; al->ep = d[2]; al->binterval = d[6];
            al->mps = raw & 0x7FF;
            int hb = (raw >> 11) & 3;
            al->burst = (uint8_t)hb; al->esit = (uint32_t)al->mps * (uint32_t)(hb + 1);
            /* SuperSpeed-Endpunkt-Begleiter folgt direkt */
            int p2 = pos + len;
            if (p2 + 6 <= (int)gesamt && konfig[p2 + 1] == 0x30) {
                al->burst = konfig[p2 + 2];
                uint32_t bpi = le16(konfig + p2 + 4);
                al->esit = bpi ? bpi : (uint32_t)al->mps * (al->burst + 1u);
            }
            if (al->mps) c.n_alts++;
        }
        pos += len;
    }
    if (!vs_gefunden || c.n_modi == 0 || c.n_alts == 0) return 0;
    /* Alternativen nach Nutzlast aufsteigend sortieren */
    for (int x = 0; x < c.n_alts; x++) for (int y = x + 1; y < c.n_alts; y++)
        if (c.alts[y].esit < c.alts[x].esit) { struct alt t = c.alts[x]; c.alts[x] = c.alts[y]; c.alts[y] = t; }
    c.used = 1; c.adresse = a; c.max0 = m0;

    {
        const char* pre = "USB Webcam ";
        int i = 0; while (pre[i]) { c.name[i] = pre[i]; i++; }
        static const char hx[] = "0123456789ABCDEF";
        uint16_t v = g->dev_desc.idVendor, p = g->dev_desc.idProduct;
        for (int k = 3; k >= 0; k--) c.name[i++] = hx[(v >> (k * 4)) & 15];
        c.name[i++] = ':';
        for (int k = 3; k >= 0; k--) c.name[i++] = hx[(p >> (k * 4)) & 15];
        c.name[i] = 0;
    }
    c.anschluss_port = (uint32_t)g->root_hub_port; c.anschluss_weg = g->route_string;
    kams[frei] = c;       /* ein laufender Strom der anderen Kamera bleibt unberuehrt */
    treiber_eintragen(frei ? "uvc1" : "uvc0", "1.0", "USB-Videokamera (UVC)", TR_LAEUFT, TK_ANSCHLUESSE);
    serial_debug_print("[uvc] Kamera eingerichtet.\n");
    return 1;
}

static void stream_beenden(void) {
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    if (!st.offen) return;
    st.offen = 0;
    const struct kamera* k = &kams[strom_kam];
    if (k->used && hc) {
        /* Erst den Endpunkt beim Controller abmelden (laufende Transfers enden), dann die Kamera auf Alternative 0
         * (Strom aus) - wie Linux: zuerst Transfers beenden, dann umschalten. */
        if (hc->iso_in_stoppen) hc->iso_in_stoppen(k->adresse, st.ep);
        steuer(k, 0x01, 0x0B, 0, k->vs_if, 0, 0, 0);
    }
}

void uvc_geraet_entfernt(struct usb_geraet* g) {
    if (!g) return;
    for (int i = 0; i < KAM_MAX; i++) {
        if (!kams[i].used || kams[i].adresse != g->adresse) continue;
        if (st.offen && strom_kam == i) st.offen = 0;   /* Controller hat den Slot schon freigegeben */
        kams[i].used = 0;
        treiber_eintragen(i ? "uvc1" : "uvc0", "1.0", "USB-Videokamera: entfernt", TR_KEIN_GERAET, TK_ANSCHLUESSE);
    }
}

int uvc_verfuegbar(void) { return anzahl() > 0; }
const char* uvc_name(void) { int i = aktuell(); return i < 0 ? "" : kams[i].name; }
int uvc_modus_anzahl(void) { int i = aktuell(); return i < 0 ? 0 : kams[i].n_modi; }

int uvc_modus_lesen(int i, struct uvc_modus_info* m) {
    int k_ = aktuell();
    if (k_ < 0 || i < 0 || i >= kams[k_].n_modi) return -1;
    const struct modus* s = &kams[k_].modi[i];
    m->w = s->w; m->h = s->h; m->format = s->fmt; m->n_fps = 0;
    for (int k = 0; k < s->n_iv && m->n_fps < 6; k++) {   /* kleinstes Intervall = hoechste Bildrate zuerst */
        uint32_t f = (10000000u + s->iv[k] / 2) / s->iv[k];
        if (m->n_fps && m->fps[m->n_fps - 1] == f) continue;
        m->fps[m->n_fps++] = f;
    }
    return 0;
}

/* ───────── Zwei Kameras: Auskunft, Wahl, Zuordnung ───────── */
int uvc_anzahl(void) { return anzahl(); }

int uvc_info(int rolle, struct uvc_info* o) {
    memset(o, 0, sizeof(*o));
    int i = index_von_rolle(rolle);
    if (i < 0 || rolle_von(i) != rolle) return -1;
    cfg_holen();
    char key[32]; anschluss_text(&kams[i], "SPIEGEL_", key);
    const char* sp = config_wert(&cfg, key);
    o->rolle = rolle;
    o->anzahl = anzahl();
    o->aktiv = (i == aktuell());
    o->standard = uvc_standard_lesen();
    o->spiegel = (sp && sp[0] == '1');
    o->hat_mikro = usb_mikro_hat(kams[i].adresse);
    int n = 0; while (kams[i].name[n] && n < 47) { o->name[n] = kams[i].name[n]; n++; }
    return 0;
}

int uvc_waehlen(int rolle) {
    int i = index_von_rolle(rolle);
    if (i < 0 || rolle_von(i) != rolle) return -1;
    if (st.offen && strom_kam != i) stream_beenden();
    wahl_rolle = rolle; wahl_cr3 = mein_cr3();
    return 0;
}

int uvc_vertauschen(void) {
    int h = index_von_rolle(KAM_HINTEN);
    if (h < 0) return -1;
    if (anzahl() == 2) {
        char t[24];
        anschluss_text(&kams[1 - h], "", t); config_setzen(&cfg, "HINTEN", t);
        anschluss_text(&kams[h], "", t); config_setzen(&cfg, "VORNE", t);
    } else {                     /* eine Kamera: hinten <-> vorne umbenennen */
        char t[24]; anschluss_text(&kams[h], "", t);
        int war = rolle_von(h);
        config_setzen(&cfg, war == KAM_HINTEN ? "VORNE" : "HINTEN", t);
        config_setzen(&cfg, war == KAM_HINTEN ? "HINTEN" : "VORNE", "-");
    }
    if (wahl_rolle >= 0 && wahl_cr3 == mein_cr3()) wahl_rolle = 1 - wahl_rolle;   /* dieselbe Kamera bleibt gewaehlt */
    return cfg_sichern() == 0 ? 0 : 1;           /* 1 = gilt, liess sich aber nicht speichern */
}

int uvc_spiegel_setzen(int rolle, int an) {
    int i = index_von_rolle(rolle);
    if (i < 0) return -1;
    cfg_holen();
    char key[32]; anschluss_text(&kams[i], "SPIEGEL_", key);
    config_setzen(&cfg, key, an ? "1" : "0");
    return cfg_sichern() == 0 ? 0 : 1;
}

int uvc_standard_setzen(int rolle) {
    cfg_holen();
    config_setzen(&cfg, "STANDARD", rolle == KAM_VORNE ? "VORNE" : "HINTEN");
    return cfg_sichern() == 0 ? 0 : 1;
}

uint8_t uvc_adresse(int andere) {
    int i = aktuell();
    if (i < 0) return 0;
    if (andere) { i = 1 - i; if (!kams[i].used) return 0; }
    return kams[i].adresse;
}

void uvc_prozess_ende(uint64_t cr3) { if (wahl_cr3 == cr3) wahl_rolle = -1; }

/* ───────── Streaming ───────── */
static int probe_commit(const struct kamera* k, const struct modus* m, uint32_t iv, uint32_t* payload) {
    uint8_t pc[48]; memset(pc, 0, sizeof(pc));
    int len = k->bcd >= 0x0150 ? 48 : (k->bcd >= 0x0110 ? 34 : 26);
    pc[0] = 1;                     /* bmHint: dwFrameInterval fix */
    pc[2] = m->fmt_idx; pc[3] = m->frame_idx;
    pc[4] = (uint8_t)iv; pc[5] = (uint8_t)(iv >> 8); pc[6] = (uint8_t)(iv >> 16); pc[7] = (uint8_t)(iv >> 24);
    if (steuer(k, 0x21, 0x01, 0x0100, k->vs_if, pc, (uint16_t)len, 0) < 0) return -1;     /* SET_CUR(PROBE) */
    uint8_t ist[48]; memset(ist, 0, sizeof(ist));
    int n = steuer(k, 0xA1, 0x81, 0x0100, k->vs_if, ist, (uint16_t)len, 1);                /* GET_CUR(PROBE) */
    if (n < 26) return -2;
    /* Format/Frame muessen angenommen sein; sonst ist die Kombination nicht moeglich */
    if (ist[2] != m->fmt_idx || ist[3] != m->frame_idx) return -3;
    *payload = le32(ist + 22);
    if (steuer(k, 0x21, 0x01, 0x0200, k->vs_if, ist, (uint16_t)n, 0) < 0) return -4;      /* SET_CUR(COMMIT) */
    return 0;
}

int uvc_oeffnen(int modus, int fps) {
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    int wahl_i = aktuell();
    if (wahl_i < 0 || !hc || modus < 0 || modus >= kams[wahl_i].n_modi) return -1;
    stream_beenden();                       /* auch den Strom der anderen Kamera */
    strom_kam = wahl_i;
    const struct kamera* k = &kams[wahl_i];
    const struct modus* m = &k->modi[modus];
    if (!st.buf[0]) {
        uint64_t seiten = (BILD_MAX * 2u) / 4096u;
        uint8_t* b = (uint8_t*)pmm_alloc_pages(seiten);
        if (!b) return -2;
        st.buf[0] = b; st.buf[1] = b + BILD_MAX;
    }
    /* gewuenschtes Intervall waehlen: das naechstliegende zur gewuenschten Bildrate */
    uint32_t wunsch = fps > 0 ? 10000000u / (uint32_t)fps : m->iv[0];
    int bi = 0; uint32_t bd = 0xFFFFFFFFu;
    for (int k = 0; k < m->n_iv; k++) {
        uint32_t d = m->iv[k] > wunsch ? m->iv[k] - wunsch : wunsch - m->iv[k];
        if (d < bd) { bd = d; bi = k; }
    }
    uint32_t iv = m->iv[bi];
    for (int versuch = 0; versuch < 4; versuch++, iv *= 2) {
        uint32_t payload = 0;
        int r = probe_commit(k, m, iv, &payload);
        dbg("[uvc] Probe/Commit Ergebnis=", (uint32_t)r);
        if (r < 0) { serial_debug_print("[uvc] Probe/Commit fehlgeschlagen.\n"); if (versuch == 0 && r != -3) continue; if (r == -3) return -3; continue; }
        /* kleinste Alternative, die die Nutzlast fasst; sonst die groesste */
        int wahl = k->n_alts - 1;
        for (int a = 0; a < k->n_alts; a++) if (k->alts[a].esit >= payload) { wahl = a; break; }
        dbg("[uvc] Nutzlast=", payload);
        for (int a = wahl; a < k->n_alts; a++) {
            const struct alt* al = &k->alts[a];
            dbg("[uvc] Alt=", al->alt); dbg("[uvc]  esit=", al->esit);
            if (!hc->iso_in_einrichten(k->adresse, al->ep, al->mps, al->burst, al->esit, al->binterval)) continue;
            if (steuer(k, 0x01, 0x0B, al->alt, k->vs_if, 0, 0, 0) < 0) { hc->iso_in_stoppen(k->adresse, al->ep); continue; }
            if (!hc->iso_in_starten(k->adresse, al->ep)) { steuer(k, 0x01, 0x0B, 0, k->vs_if, 0, 0, 0); hc->iso_in_stoppen(k->adresse, al->ep); continue; }
            serial_debug_print("[uvc] Strom laeuft.\n");
            st.offen = 1; st.modus = modus; st.ep = al->ep;
            st.bau = 0; st.fertig = -1; st.bau_len = 0; st.fertig_len = 0; st.seq = 0;
            st.have_fid = 0; st.fehler = 0; st.verworfen = 0;
            return 0;
        }
        /* zu wenig Bandbreite: mit halber Bildrate noch einmal */
    }
    return -5;
}

void uvc_schliessen(void) { stream_beenden(); }

static int jpeg_gueltig(const uint8_t* b, uint32_t n) {
    if (n < 4 || b[0] != 0xFF || b[1] != 0xD8) return 0;
    while (n > 2 && b[n - 1] == 0) n--;                    /* Auffuell-Nullen */
    return b[n - 2] == 0xFF && b[n - 1] == 0xD9;
}

static void bild_fertig(void) {
    const struct modus* m = &kams[strom_kam].modi[st.modus];
    int ok = !st.fehler && st.bau_len > 0;
    if (ok && m->fmt == UVC_FMT_MJPEG) ok = jpeg_gueltig(st.buf[st.bau], st.bau_len);
    if (ok && m->fmt == UVC_FMT_YUY2) ok = st.bau_len >= (uint32_t)m->w * m->h * 2u;
    if (ok) {
        st.fertig = st.bau; st.fertig_len = st.bau_len; st.bau ^= 1; st.seq++;
    } else if (st.bau_len > 0) {
        st.verworfen++;
    }
    st.bau_len = 0; st.fehler = 0;
}

static void paket_verarbeiten(const uint8_t* p, int n) {
    if (n < 2) return;
    int hl = p[0];
    if (hl < 2 || hl > n) { st.fehler = 1; return; }
    uint8_t info = p[1];
    int fid = info & 1;
    if (st.have_fid && fid != st.fid) bild_fertig();       /* neues Bild ohne EOF des alten */
    st.fid = fid; st.have_fid = 1;
    if (info & 0x40) st.fehler = 1;                        /* Fehlerbit der Kamera */
    int nutz = n - hl;
    if (nutz > 0) {
        if (st.bau_len + (uint32_t)nutz > BILD_MAX) st.fehler = 1;
        else { memcpy(st.buf[st.bau] + st.bau_len, p + hl, (size_t)nutz); st.bau_len += (uint32_t)nutz; }
    }
    if (info & 2) bild_fertig();                           /* EOF */
}

void uvc_tick(void) {
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    if (!st.offen || !kams[strom_kam].used || !hc) return;
    for (int i = 0; i < 1024; i++) {
        int n = hc->iso_in_lesen(kams[strom_kam].adresse, st.ep, pkt, 3072);
        if (n < 0) break;
        paket_verarbeiten(pkt, n);
        st.pakete++;
    }
    {   /* Lebenszeichen auf COM1: alle 5 s Bilder/Pakete/verworfen */
        uint64_t jetzt = timer_get_ticks();
        if (jetzt - st.t_diag >= 500) {
            if (st.t_diag) { dbg("[uvc] Bilder=", st.seq); dbg("[uvc] Pakete=", st.pakete); dbg("[uvc] verworfen=", st.verworfen); }
            st.t_diag = jetzt;
        }
    }
}

int uvc_bild(void* ziel, uint32_t max, uint32_t* seq, uint32_t* format, uint32_t* w, uint32_t* h) {
    if (!st.offen || !kams[strom_kam].used) return -1;
    uvc_tick();
    if (st.fertig < 0 || st.seq == *seq) return 0;
    if (st.fertig_len > max) return -2;
    memcpy(ziel, st.buf[st.fertig], st.fertig_len);
    *seq = st.seq;
    const struct modus* m = &kams[strom_kam].modi[st.modus];
    *format = m->fmt; *w = m->w; *h = m->h;
    return (int)st.fertig_len;
}

uint32_t uvc_verworfen(void) { return st.verworfen; }
