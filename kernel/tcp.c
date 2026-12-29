/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "tcp.h"
#include "ip6.h"
#include "ip.h"
#include "netorder.h"
#include "string.h"
#include "serial.h"
#include "timer.h"
#include "heap.h"
#include "eth.h"
#include "netdev.h"
extern void netz_diag(const char* a, const char* b, long x, long y);

/*
 * TCP — Fassung November 2026 (schneller): siehe tcp.h fuer den Ueberblick.
 *
 * Empfangen: Puffer je Verbindung aus dem Heap (64 KB bis 1 MB je nach RAM), Fensterskalierung (RFC 7323), Lesezeiger statt
 *            memmove bei jedem tcp_lesen(); Luecken-Bereiche wie bisher direkt im Puffer.
 * Senden:    Sliding Window mit der MSS der Gegenseite, Ueberlastkontrolle (Slow Start / Congestion Avoidance, RFC 5681),
 *            RTT-Messung und berechnete Wartezeit (RFC 6298, Karn), Fast Retransmit nach drei doppelten ACKs.
 *            tcp_senden() sendet direkt aus dem Puffer des Aufrufers (der blockiert ohnehin, bis alles bestaetigt ist).
 * SYN und FIN laufen weiter ueber den einfachen "ausstehend"-Mechanismus (ein Kontrollsegment, fester Timer).
 */

#define TCP_MSS_STANDARD 536    /* ohne MSS-Option der Gegenseite (RFC 879) */
#define TCP_MSS_MAX 1460        /* Ethernet: 1500 - 20 IP - 20 TCP */
#define TCP_EMPFANGS_MSS 1460   /* in unserem SYN angekuendigt */
#define TCP_OOO_MAX 8           /* gleichzeitig gemerkte Luecken-Bereiche im Empfangspuffer */
#define TCP_FENSTER_SCHWELLE 1460   /* Silly-Window-Vermeidung (RFC 1122 4.2.3.3): kleinere Fenster als 1 Segment werden als 0 gemeldet */
#define TCP_KONTROLL_TIMEOUT_TICKS 100   /* SYN/FIN: 1 s je Versuch */
#define TCP_MAX_RETRIES 5
#define TCP_DATEN_MAX_RETRIES 8          /* Daten: so viele Timeouts in Folge (mit Verdopplung), dann aufgeben */
#define TCP_RTO_START 100       /* 1 s, solange keine Messung vorliegt (RFC 6298 2.1) */
#define TCP_RTO_MIN 20          /* 200 ms (wie Linux) */
#define TCP_RTO_MAX 6000        /* 60 s */
#define TCP_SLOT_MAX_ALTER_TICKS (1000u)   /* 10s — Notreserve, siehe slot_erzwungen_freigeben() */
#define TCP_PUFFER_KLEIN 65535u /* ohne Fensterskalierung das Maximum */

#define TCP_FLAG_FIN 0x01
#define TCP_FLAG_SYN 0x02
#define TCP_FLAG_RST 0x04
#define TCP_FLAG_PSH 0x08
#define TCP_FLAG_ACK 0x10

struct tcp_header {
    uint16_t quell_port;
    uint16_t ziel_port;
    uint32_t seq;
    uint32_t ack;
    uint8_t  daten_offset;   /* oberes Nibble = Header-Laenge in 32-Bit-Worten */
    uint8_t  flags;
    uint16_t fenster;
    uint16_t pruefsumme;
    uint16_t dringend;
} __attribute__((packed));

#define TCP_HEADER_LEN 20
#define TCP_OPT_MAX 40          /* SYN: MSS (4) + NOP+WS (4) + NOP+NOP+SACK erlaubt (4); ACK: NOP+NOP+SACK mit bis zu 4 Bereichen (36) */

struct tcp_pseudo_header {
    uint8_t  quell_ip[4];
    uint8_t  ziel_ip[4];
    uint8_t  null;
    uint8_t  protokoll;
    uint16_t tcp_laenge;
} __attribute__((packed));

enum tcp_status {
    TCP_ST_FREI = 0,
    TCP_ST_SYN_GESENDET,
    TCP_ST_SYN_EMPFANGEN,   /* Server-Seite: unser SYN+ACK raus, warten auf das ACK der Gegenseite */
    TCP_ST_ETABLIERT,
    TCP_ST_FIN_WAIT_1,
    TCP_ST_FIN_WAIT_2,
    TCP_ST_CLOSING,
    TCP_ST_CLOSE_WAIT,
    TCP_ST_LAST_ACK,
};

struct tcp_verbindung {
    int rst_erhalten;            /* Nov 2026: Verbindungsaufbau mit RST abgewiesen (Fehlergrund fuer Details) */
    enum tcp_status status;
    struct netdev* dev;
    uint8_t  remote_ip[4];
    uint8_t  v6;                /* 1 = IPv6-Verbindung: Gegenstelle in remote6 */
    uint8_t  remote6[16];
    uint16_t remote_port;
    uint16_t lokaler_port;

    uint32_t send_una;    /* aeltestes noch unbestaetigtes Sequenzbyte */
    uint32_t send_nxt;    /* naechstes zu sendendes Sequenzbyte */
    uint32_t recv_nxt;    /* naechstes erwartetes Sequenzbyte vom Peer */

    /* Optionen aus dem Verbindungsaufbau */
    uint16_t peer_mss;          /* Segmentgroesse beim Senden */
    uint8_t  ws_aktiv;          /* beide Seiten haben Fensterskalierung angeboten */
    uint8_t  ws_peer;           /* Verschiebung fuer die Fenster der Gegenseite */
    uint8_t  ws_eigen;          /* Verschiebung fuer unsere Fenster */
    uint8_t  ws_anbieten;       /* Server-Seite: die Gegenseite hat WS angeboten -> in unserem SYN+ACK mitschicken */
    uint8_t  sack_aktiv;        /* beide Seiten erlauben SACK (RFC 2018): unsere ACKs melden Bereiche hinter einer Luecke */
    uint8_t  sack_anbieten;     /* Server-Seite: die Gegenseite hat SACK erlaubt */
    uint8_t  ooo_neuester;      /* Index des zuletzt veraenderten Luecken-Bereichs (kommt im SACK zuerst, RFC 2018 Abschnitt 4) */

    /* Kontrollsegment (SYN oder FIN) */
    int      ausst_ist_syn;
    int      ausst_ist_fin;
    uint32_t ausst_start_seq;
    uint64_t ausst_letzter_versand_ticks;
    int      ausst_versuche;
    int      ausst_aktiv;

    /* Senden (Daten) */
    uint32_t peer_fenster;      /* zuletzt gemeldetes Empfangsfenster der Gegenseite, in Bytes */
    uint32_t cwnd, ssthresh;    /* Ueberlastfenster (RFC 5681) */
    uint32_t dupacks;
    uint32_t recover;           /* NewReno: snd_max beim Eintritt in die Fast Recovery (RFC 6582) */
    int      fast_retransmit;   /* tcp_empfangen hat 3 doppelte ACKs gesehen -> tcp_senden wiederholt sofort */
    int      in_recovery;
    int      rtt_aktiv;         /* gerade wird ein Segment vermessen */
    uint32_t rtt_seq;           /* Ende des vermessenen Segments */
    uint64_t rtt_start;
    uint32_t srtt8, rttvar8;    /* in Ticks * 8; 0 = noch keine Messung */
    uint32_t rto;               /* aktuelle Wartezeit in Ticks */
    uint64_t rto_start;         /* seit wann das aelteste unbestaetigte Byte unterwegs ist */
    uint32_t snd_max;           /* hoechstes je gesendetes Byte + 1 (nach einem Timeout liegt send_nxt darunter) */
    int      s_timeouts;        /* Timeouts in Folge ohne Fortschritt */
    uint64_t persist;           /* letzte Fensterprobe */
    uint8_t* spuf;              /* Sendepuffer (Heap, bleibt dem Slot erhalten): Byte s_lese = send_una */
    uint32_t scap, s_lese, s_len;   /* s_len = unbestaetigte + noch nicht gesendete Bytes */

    /* Empfangen */
    uint8_t* rpuf;              /* Heap, bleibt dem Slot erhalten (siehe slot_leeren) */
    uint32_t rcap;
    uint32_t rlese;             /* Beginn der ungelesenen Daten im Puffer */
    uint32_t recv_len;          /* ungelesene In-Order-Bytes ab rlese */
    uint32_t fenster_beworben;  /* zuletzt gemeldetes Empfangsfenster in Bytes */
    /* Ausser der Reihe eingetroffene Daten liegen direkt im Puffer (Index = rlese + recv_len + (seq - recv_nxt)); hier stehen nur die
       belegten Bereiche. Fehlen Bytes, wird jedes weitere Segment mit unveraenderter ACK-Nummer beantwortet (Duplicate-ACK), damit der
       Sender per Fast Retransmit nachliefert. */
    struct { uint32_t seq; uint32_t len; } ooo[TCP_OOO_MAX];
    int      ooo_n;

    int      peer_fin_erhalten;
    uint64_t letzte_aktivitaet_ticks;   /* fuer die Notreserve-Freigabe */
};

static struct tcp_verbindung g_verb[TCP_MAX_VERBINDUNGEN];
struct tcp_statistik g_tcp_stat;   /* netbench: Zaehler fuer Durchsatzmessungen (tcp.h) */
static uint64_t g_puffer_summe = 0;   /* alle Empfangspuffer zusammen */

/* Folgenummern-Vergleiche mit Ueberlauf (RFC 1982-artig) */
static inline int seq_lt(uint32_t a, uint32_t b) { return (int32_t)(a - b) < 0; }
static inline int seq_le(uint32_t a, uint32_t b) { return (int32_t)(a - b) <= 0; }
static inline int seq_gt(uint32_t a, uint32_t b) { return (int32_t)(a - b) > 0; }
static inline int seq_ge(uint32_t a, uint32_t b) { return (int32_t)(a - b) >= 0; }

/* ─── Empfangspuffer ─── */

/* Groesse je Verbindung nach Kernel-Heap; alle Puffer zusammen hoechstens ein Achtel des Heaps */
static uint32_t puffer_wunsch(void) {
    uint64_t h = heap_total_bytes();
    return h >= (512ull << 20) ? (1u << 20) : h >= (256ull << 20) ? (512u << 10) : h >= (128ull << 20) ? (256u << 10) : TCP_PUFFER_KLEIN;
}
static int puffer_sicherstellen(struct tcp_verbindung* v) {
    uint32_t w = puffer_wunsch();
    /* Nov 2026: Viele gleichzeitige Verbindungen (Steam: ~16) bekamen je bis 1 MB Fenster. Die Server schickten dann
     * zusammen weit mehr auf einmal, als der Empfangsring der Karte waehrend einer Pause beim Abholen aufnimmt -
     * Rahmen gingen verloren, jede Verbindung wartete auf Wiederholungen (~50 KB/s). Zusammen hoechstens etwa 2 MB. */
    {
        int offen = 0;
        for (int i = 0; i < TCP_MAX_VERBINDUNGEN; i++)
            if (&g_verb[i] != v && (g_verb[i].status == TCP_ST_ETABLIERT || g_verb[i].status == TCP_ST_SYN_GESENDET)) offen++;
        uint32_t anteil = (2u << 20) / (uint32_t)(offen + 1);
        if (anteil < TCP_PUFFER_KLEIN) anteil = TCP_PUFFER_KLEIN;
        if (w > anteil) w = anteil;
    }
    if (v->rpuf && v->rcap == w) return 0;
    uint64_t andere = g_puffer_summe - (v->rpuf ? v->rcap : 0);
    if (andere + w > heap_total_bytes() / 8) w = TCP_PUFFER_KLEIN;   /* Budget erschoepft: kleiner Puffer, ohne Fensterskalierung */
    if (v->rpuf && v->rcap == w) return 0;
    uint8_t* neu = (uint8_t*)kmalloc(w);
    if (!neu && w > TCP_PUFFER_KLEIN) { w = TCP_PUFFER_KLEIN; neu = (uint8_t*)kmalloc(w); }
    if (!neu) return v->rpuf ? 0 : -1;
    if (v->rpuf) { kfree(v->rpuf); g_puffer_summe -= v->rcap; }
    v->rpuf = neu; v->rcap = w; g_puffer_summe += w;
    return 0;
}
/* Slot fuer eine neue Verbindung leeren, den Puffer behalten */
static void slot_leeren(struct tcp_verbindung* v) {
    uint8_t* p = v->rpuf; uint32_t c = v->rcap;
    uint8_t* sp = v->spuf; uint32_t sc = v->scap;
    memset(v, 0, sizeof(*v));
    v->rpuf = p; v->rcap = c;
    v->spuf = sp; v->scap = sc;
}
/* Verschiebung fuer unsere Fensterangaben, damit rcap in 16 Bit passt */
static uint8_t ws_fuer(uint32_t cap) { uint8_t s = 0; while ((cap >> s) > 65535u && s < 14) s++; return s; }

/* Bytes jenseits recv_nxt, die schon im Puffer liegen (hoechstes Ende aller Luecken-Bereiche). */
static uint32_t ooo_ausdehnung(const struct tcp_verbindung* v) {
    uint32_t m = 0;
    for (int i = 0; i < v->ooo_n; i++) {
        int32_t e = (int32_t)(v->ooo[i].seq + v->ooo[i].len - v->recv_nxt);
        if (e > 0 && (uint32_t)e > m) m = (uint32_t)e;
    }
    return m;
}

/* Freier Platz fuers Fenster (logisch, unabhaengig vom Lesezeiger). Daten ausser der Reihe zaehlen NICHT: sie liegen ohnehin
   innerhalb des schon gemeldeten Fensters. Wuerde das Fenster mit jedem solchen Segment schrumpfen, waeren unsere ACKs fuer den
   Sender keine doppelten ACKs mehr (RFC 5681: nur bei unveraendertem Fenster) -- er wuerde nie schnell wiederholen, sondern jedes
   Mal seine Wartezeit abwarten. */
static uint32_t empfangs_frei(const struct tcp_verbindung* v) {
    return v->recv_len >= v->rcap ? 0u : v->rcap - v->recv_len;
}

/* Ungelesenes (samt Luecken-Bereichen) an den Pufferanfang ruecken, wenn hinten nicht mehr genug Platz ist. */
static void puffer_verdichten(struct tcp_verbindung* v, uint32_t ende_noetig) {
    if (v->rlese == 0 || ende_noetig <= v->rcap) return;
    memmove(v->rpuf, v->rpuf + v->rlese, v->recv_len + ooo_ausdehnung(v));
    v->rlese = 0;
}

static void ooo_merken(struct tcp_verbindung* v, uint32_t seq, uint32_t len) {
    uint32_t ende = seq + len;
    for (int i = 0; i < v->ooo_n; i++) {   /* mit einem beruehrenden/ueberlappenden Bereich verschmelzen */
        uint32_t e2 = v->ooo[i].seq + v->ooo[i].len;
        if (seq_le(seq, e2) && seq_le(v->ooo[i].seq, ende)) {
            uint32_t ns = seq_lt(seq, v->ooo[i].seq) ? seq : v->ooo[i].seq;
            uint32_t ne = seq_gt(ende, e2) ? ende : e2;
            v->ooo[i].seq = ns; v->ooo[i].len = ne - ns;
            v->ooo_neuester = (uint8_t)i;
            for (int j = 0; j < v->ooo_n; j++) {   /* der erweiterte Bereich kann weitere beruehren: einen davon einziehen */
                if (j == i) continue;
                uint32_t sj = v->ooo[j].seq, ej = sj + v->ooo[j].len, si = v->ooo[i].seq, ei = si + v->ooo[i].len;
                if (seq_le(sj, ei) && seq_le(si, ej)) {
                    uint32_t ms = seq_lt(sj, si) ? sj : si, me = seq_gt(ej, ei) ? ej : ei;
                    v->ooo[i].seq = ms; v->ooo[i].len = me - ms;
                    v->ooo[j] = v->ooo[v->ooo_n - 1]; v->ooo_n--;
                    if (i == v->ooo_n) i = j;   /* i wurde an Stelle j verschoben */
                    v->ooo_neuester = (uint8_t)i;
                    break;
                }
            }
            return;
        }
    }
    if (v->ooo_n < TCP_OOO_MAX) { v->ooo[v->ooo_n].seq = seq; v->ooo[v->ooo_n].len = len; v->ooo_neuester = (uint8_t)v->ooo_n; v->ooo_n++; }
}

static uint16_t g_naechster_ephemeral_port = 49152;
static uint32_t g_naechste_iss = 0x1234;

/* Server-Listener — bewusst EIN einzelner Listener, siehe tcp.h. */
static int      g_horch_aktiv = 0;
static struct netdev* g_horch_dev = 0;
static uint16_t g_horch_port = 0;
static int      g_horch_index = -1;

void tcp_init(void) {
    for (int i = 0; i < TCP_MAX_VERBINDUNGEN; i++) slot_leeren(&g_verb[i]);
    /* Startwert fuer die initiale Sequenznummer aus der Tick-Zahl — kein kryptografischer Anspruch. */
    g_naechste_iss = (uint32_t)(timer_get_ticks() * 2654435761u + 0x1234);
}

static uint16_t naechster_ephemeral_port(void) {
    uint16_t p = g_naechster_ephemeral_port;
    g_naechster_ephemeral_port++;
    if (g_naechster_ephemeral_port < 49152) g_naechster_ephemeral_port = 49152;
    return p;
}

static uint16_t tcp_segment_pruefsumme(const uint8_t quell_ip[4], const uint8_t ziel_ip[4],
                                       const void* segment, uint32_t len) {
    struct tcp_pseudo_header pseudo;
    for (int i = 0; i < 4; i++) pseudo.quell_ip[i] = quell_ip[i];
    for (int i = 0; i < 4; i++) pseudo.ziel_ip[i] = ziel_ip[i];
    pseudo.null = 0;
    pseudo.protokoll = IP_PROTO_TCP;
    pseudo.tcp_laenge = htons((uint16_t)len);

    uint32_t summe = 0;
    const uint8_t* p1 = (const uint8_t*)&pseudo;
    uint32_t len1 = sizeof(pseudo);
    while (len1 > 1) { summe += (uint16_t)((p1[0] << 8) | p1[1]); p1 += 2; len1 -= 2; }
    if (len1 == 1) summe += (uint16_t)(p1[0] << 8);

    const uint8_t* p2 = (const uint8_t*)segment;
    uint32_t len2 = len;
    while (len2 > 1) { summe += (uint16_t)((p2[0] << 8) | p2[1]); p2 += 2; len2 -= 2; }
    if (len2 == 1) summe += (uint16_t)(p2[0] << 8);

    while (summe >> 16) summe = (summe & 0xFFFF) + (summe >> 16);
    return (uint16_t)~summe;
}

/* Ein einzelnes Segment senden — reine Uebertragungsfunktion. */
static void segment_senden(struct tcp_verbindung* v, uint32_t seq, uint8_t flags,
                           const void* daten, uint16_t daten_len) {
    uint8_t puffer[TCP_HEADER_LEN + TCP_OPT_MAX + TCP_MSS_MAX];
    if (daten_len > TCP_MSS_MAX) daten_len = TCP_MSS_MAX;
    struct tcp_header* hdr = (struct tcp_header*)puffer;
    hdr->quell_port = htons(v->lokaler_port);
    hdr->ziel_port = htons(v->remote_port);
    hdr->seq = htonl(seq);
    hdr->ack = htonl((flags & TCP_FLAG_ACK) ? v->recv_nxt : 0);

    /* Optionen nur im SYN / SYN+ACK: MSS, und Fensterskalierung (Client: immer anbieten; Server: nur wenn angeboten bekommen) */
    uint16_t opt_len = 0;
    if (flags & TCP_FLAG_SYN) {
        uint8_t* o = puffer + TCP_HEADER_LEN;
        { uint16_t em = v->v6 ? (uint16_t)(TCP_EMPFANGS_MSS - 20) : (uint16_t)TCP_EMPFANGS_MSS; o[0] = 2; o[1] = 4; o[2] = (uint8_t)(em >> 8); o[3] = (uint8_t)em; }
        opt_len = 4;
        int ws = (flags & TCP_FLAG_ACK) ? v->ws_anbieten : 1;
        if (ws && v->rcap > TCP_PUFFER_KLEIN) { o[opt_len] = 1; o[opt_len + 1] = 3; o[opt_len + 2] = 3; o[opt_len + 3] = ws_fuer(v->rcap); opt_len += 4; }
        int sack = (flags & TCP_FLAG_ACK) ? v->sack_anbieten : 1;
        if (sack) { o[opt_len] = 1; o[opt_len + 1] = 1; o[opt_len + 2] = 4; o[opt_len + 3] = 2; opt_len += 4; }   /* NOP NOP "SACK erlaubt" */
    } else if (v->sack_aktiv && v->ooo_n && (flags & TCP_FLAG_ACK)) {
        /* SACK-Bereiche (RFC 2018): der zuletzt veraenderte zuerst, dann die uebrigen, hoechstens 4 (ohne Zeitstempel-Option) */
        uint8_t* o = puffer + TCP_HEADER_LEN;
        int n = 0, reihe[TCP_OOO_MAX];
        if (v->ooo_neuester < v->ooo_n) reihe[n++] = v->ooo_neuester;
        for (int i = 0; i < v->ooo_n && n < 4; i++) if (i != v->ooo_neuester || v->ooo_neuester >= v->ooo_n) reihe[n++] = i;
        if (n > 4) n = 4;
        o[0] = 1; o[1] = 1; o[2] = 5; o[3] = (uint8_t)(2 + 8 * n);
        for (int k = 0; k < n; k++) {
            uint32_t l = v->ooo[reihe[k]].seq, r = l + v->ooo[reihe[k]].len;
            uint8_t* b = o + 4 + 8 * k;
            b[0] = (uint8_t)(l >> 24); b[1] = (uint8_t)(l >> 16); b[2] = (uint8_t)(l >> 8); b[3] = (uint8_t)l;
            b[4] = (uint8_t)(r >> 24); b[5] = (uint8_t)(r >> 16); b[6] = (uint8_t)(r >> 8); b[7] = (uint8_t)r;
        }
        opt_len = (uint16_t)(4 + 8 * n);
    }
    hdr->daten_offset = (uint8_t)(((TCP_HEADER_LEN + opt_len) / 4) << 4);
    hdr->flags = flags;

    uint32_t frei = empfangs_frei(v);
    if (frei < TCP_FENSTER_SCHWELLE) frei = 0;
    uint32_t feld;
    if (flags & TCP_FLAG_SYN) feld = frei > 65535u ? 65535u : frei;                 /* im SYN nie skaliert (RFC 7323 2.2) */
    else if (v->ws_aktiv) { feld = frei >> v->ws_eigen; if (feld > 65535u) feld = 65535u; frei = feld << v->ws_eigen; }
    else { feld = frei > 65535u ? 65535u : frei; frei = feld; }
    v->fenster_beworben = frei;
    hdr->fenster = htons((uint16_t)feld);
    hdr->pruefsumme = 0;
    hdr->dringend = 0;
    if (daten_len > 0) memcpy(puffer + TCP_HEADER_LEN + opt_len, daten, daten_len);

    if (v->v6) {
        uint8_t quell6[16]; ip6_quelladresse_waehlen(v->remote6, quell6);
        uint16_t s6 = ip6_pseudo_pruefsumme(quell6, v->remote6, IP6_PROTO_TCP, puffer, (uint32_t)(TCP_HEADER_LEN + opt_len + daten_len));
        hdr->pruefsumme = htons(s6);
        ip6_senden(v->dev, v->remote6, IP6_PROTO_TCP, puffer, (uint16_t)(TCP_HEADER_LEN + opt_len + daten_len));
        return;
    }
    const struct ip_konfig* konfig = ip_konfig_get();
    uint16_t summe = tcp_segment_pruefsumme(konfig->ip, v->remote_ip, puffer, (uint32_t)(TCP_HEADER_LEN + opt_len + daten_len));
    hdr->pruefsumme = htons(summe);

    ip_senden(v->dev, v->remote_ip, IP_PROTO_TCP, puffer, (uint16_t)(TCP_HEADER_LEN + opt_len + daten_len));
}

/* SYN oder FIN (erneut) senden. Ein initiales SYN (Client) traegt KEIN ACK, unser SYN als Server (SYN_EMPFANGEN) dagegen schon;
   FIN gehoert immer zu einer etablierten Verbindung und traegt ACK. */
static void ausstehend_senden(struct tcp_verbindung* v) {
    uint8_t flags;
    if (v->ausst_ist_syn) flags = (v->status == TCP_ST_SYN_EMPFANGEN) ? (uint8_t)(TCP_FLAG_SYN | TCP_FLAG_ACK) : TCP_FLAG_SYN;
    else flags = (uint8_t)(TCP_FLAG_ACK | TCP_FLAG_FIN);
    segment_senden(v, v->ausst_start_seq, flags, 0, 0);
    v->ausst_letzter_versand_ticks = timer_get_ticks();
    v->ausst_versuche++;
}

static void retransmit_pruefen(struct tcp_verbindung* v) {
    if (!v->ausst_aktiv) return;
    if (timer_get_ticks() - v->ausst_letzter_versand_ticks < TCP_KONTROLL_TIMEOUT_TICKS) return;
    if (v->ausst_versuche >= TCP_MAX_RETRIES) {
        serial_debug_print("[tcp] Maximale Retransmit-Versuche erreicht, Verbindung wird abgebrochen.\n");
        v->status = TCP_ST_FREI;
        v->ausst_aktiv = 0;
        return;
    }
    ausstehend_senden(v);
}

static struct tcp_verbindung* slot_erzwungen_freigeben(void) {
    /* Notreserve: ist kein Slot frei, den aeltesten Slot in einem Abschluss-Zustand reklamieren. */
    uint64_t jetzt = timer_get_ticks();
    for (int i = 0; i < TCP_MAX_VERBINDUNGEN; i++) {
        struct tcp_verbindung* v = &g_verb[i];
        if (v->status == TCP_ST_FREI) continue;
        if (v->status == TCP_ST_ETABLIERT || v->status == TCP_ST_SYN_GESENDET || v->status == TCP_ST_SYN_EMPFANGEN) continue;
        if (jetzt - v->letzte_aktivitaet_ticks > TCP_SLOT_MAX_ALTER_TICKS) {
            slot_leeren(v);
            return v;
        }
    }
    return 0;
}

/* Sende-Zustand einer neuen Verbindung */
static void sende_start(struct tcp_verbindung* v) {
    v->peer_mss = TCP_MSS_STANDARD;
    v->cwnd = 10u * TCP_MSS_STANDARD;   /* wird nach dem Handshake auf 10 * MSS gesetzt (RFC 6928) */
    v->ssthresh = 0xFFFFFFFFu;
    v->rto = TCP_RTO_START;
}

/* MSS- und Fensterskalierungs-Option aus einem SYN bzw. SYN+ACK lesen */
static void optionen_lesen(const uint8_t* o, uint16_t n, uint16_t* mss, int* ws, int* sack) {
    *mss = 0; *ws = -1; *sack = 0;
    uint16_t i = 0;
    while (i < n) {
        uint8_t art = o[i];
        if (art == 0) break;
        if (art == 1) { i++; continue; }
        if (i + 1 >= n) break;
        uint8_t l = o[i + 1];
        if (l < 2 || i + l > n) break;
        if (art == 2 && l == 4) *mss = (uint16_t)((o[i + 2] << 8) | o[i + 3]);
        if (art == 3 && l == 3) *ws = o[i + 2] > 14 ? 14 : o[i + 2];
        if (art == 4 && l == 2) *sack = 1;
        i = (uint16_t)(i + l);
    }
}
static void mss_setzen(struct tcp_verbindung* v, uint16_t mss) {
    if (!mss) mss = TCP_MSS_STANDARD;
    if (mss > TCP_MSS_MAX) mss = TCP_MSS_MAX;
    if (v->v6 && mss > TCP_MSS_MAX - 20) mss = TCP_MSS_MAX - 20;   /* IPv6-Header ist 20 Byte groesser */
    if (mss < 88) mss = 88;
    v->peer_mss = mss;
    v->cwnd = 10u * mss;
}

/* Warum der letzte Verbindungsaufbau scheiterte (Nov 2026, fuer "Details >>" im Browser): Anlass war ein
 * Fall auf echter Hardware, in dem nach einer grossen Seite (Steam) JEDE neue Verbindung scheiterte. */
static int g_grund = 0;
static uint32_t g_fehlschlaege = 0;
static void scheitern(int grund) { g_grund = grund; g_fehlschlaege++; }
uint32_t tcp_fehlschlaege(void) { return g_fehlschlaege; }
const char* tcp_letzter_grund_text(void) {
    switch (g_grund) {
    case 1: return "TCP: alle Verbindungsplaetze belegt";
    case 2: return "TCP: kein Speicher fuer den Empfangspuffer";
    case 3: return "TCP: Server antwortet nicht, andere Pakete kommen an";
    case 4: return "TCP: Karte empfaengt gar nichts mehr";
    case 5: return "TCP: Server hat abgelehnt (RST)";
    case 6: return "TCP: abgebrochen";
    case 7: return "TCP: Karte empfaengt nichts, nach Kartenneustart weiter nichts";
    }
    return "TCP";
}

static tcp_handle verbinden_einmal(struct netdev* dev, const uint8_t ziel_ip[4],
                                   uint16_t ziel_port, uint64_t timeout_ticks);
static const uint8_t* g_verb_ziel6 = 0;   /* gesetzt, solange tcp_verbinden6() verbindet: verbinden_einmal() baut dann eine IPv6-Verbindung */

tcp_handle tcp_verbinden6(struct netdev* dev, const uint8_t ziel[16], uint16_t ziel_port, uint64_t timeout_ticks) {
    static const uint8_t platzhalter[4] = { 0, 0, 0, 0 };
    if (!ip6_bereit_machen(dev)) { uint8_t ll[16]; if (!ip6_ist_linklokal(ziel) || !ip6_eigene_adresse(0, ll)) { serial_debug_print("[tcp] IPv6 nicht bereit (kein Router-Advertisement).\n"); return -1; } }
    g_verb_ziel6 = ziel;
    tcp_handle h = verbinden_einmal(dev, platzhalter, ziel_port, timeout_ticks);
    g_verb_ziel6 = 0;
    return h;
}

tcp_handle tcp_verbinden(struct netdev* dev, const uint8_t ziel_ip[4],
                         uint16_t ziel_port, uint64_t timeout_ticks) {
    tcp_handle h = verbinden_einmal(dev, ziel_ip, ziel_port, timeout_ticks);
    if (h >= 0 || g_grund != 4) return h;
    /* Waehrend des ganzen Wartens kam kein einziger Rahmen an: wie bei DNS (dns.c) die Karte einmal neu
     * starten und genau einmal neu versuchen. Bisher gab es das nur bei DNS/ARP - mit DNS-Zwischenspeicher
     * und bekannter Router-Adresse wurde ein stehengebliebener Empfang deshalb nie behoben. */
    int nr = eth_karte_neu_starten(dev);
    if (nr != 1) return h;
    netz_diag("  Grund des Neustarts: TCP-Verbindungsaufbau, nichts empfangen", 0, -1, -1);
    h = verbinden_einmal(dev, ziel_ip, ziel_port, timeout_ticks);
    if (h < 0 && g_grund == 4) g_grund = 7;
    return h;
}

static tcp_handle verbinden_einmal(struct netdev* dev, const uint8_t ziel_ip[4],
                                   uint16_t ziel_port, uint64_t timeout_ticks) {
    if (!dev) return -1;
    uint32_t rx_vorher = dev->rx_rahmen;

    struct tcp_verbindung* v = 0;
    int index = -1;
    for (int i = 0; i < TCP_MAX_VERBINDUNGEN; i++) {
        if (g_verb[i].status == TCP_ST_FREI) { v = &g_verb[i]; index = i; break; }
    }
    if (!v) {
        v = slot_erzwungen_freigeben();
        if (v) {
            for (int i = 0; i < TCP_MAX_VERBINDUNGEN; i++) if (&g_verb[i] == v) { index = i; break; }
        }
    }
    if (!v) {
        serial_debug_print("[tcp] Keine freie Verbindung (alle Slots belegt).\n");
        scheitern(1);
        return -1;
    }

    slot_leeren(v);
    if (puffer_sicherstellen(v) != 0) { serial_debug_print("[tcp] Kein Speicher fuer den Empfangspuffer.\n"); scheitern(2); return -1; }
    v->dev = dev;
    for (int i = 0; i < 4; i++) v->remote_ip[i] = ziel_ip[i];
    if (g_verb_ziel6) { v->v6 = 1; for (int i = 0; i < 16; i++) v->remote6[i] = g_verb_ziel6[i]; }
    v->remote_port = ziel_port;
    v->lokaler_port = naechster_ephemeral_port();
    sende_start(v);

    uint32_t iss = g_naechste_iss;
    g_naechste_iss += 64000;

    v->send_una = iss;
    v->send_nxt = iss + 1;   /* SYN belegt 1 Sequenzbyte */
    v->snd_max = v->send_nxt;
    v->status = TCP_ST_SYN_GESENDET;
    v->letzte_aktivitaet_ticks = timer_get_ticks();

    v->ausst_aktiv = 1;
    v->ausst_ist_syn = 1;
    v->ausst_start_seq = iss;
    v->ausst_versuche = 0;
    v->ausst_letzter_versand_ticks = 0;   /* erzwingt sofortigen ersten Versand */

    uint64_t start = timer_get_ticks();
    netzwerk_wegpunkt_setzen("tcp: verbinden (warte auf SYN-ACK)");
    while (timer_get_ticks() - start < timeout_ticks) {
        retransmit_pruefen(v);
        netdev_poll_alle();
        timer_lebenszeichen();
        if (netdev_bg_abbruch()) { v->status = TCP_ST_FREI; scheitern(6); return -1; }
        if (v->status == TCP_ST_ETABLIERT) return index;
        if (v->status == TCP_ST_FREI) {   /* RST oder SYN zu oft unbeantwortet (retransmit_pruefen) */
            scheitern(v->rst_erhalten ? 5 : (dev->rx_rahmen == rx_vorher ? 4 : 3));
            return -1;
        }
    }

    serial_debug_print("[tcp] Verbindungsaufbau per Timeout fehlgeschlagen.\n");
    v->status = TCP_ST_FREI;
    scheitern(dev->rx_rahmen == rx_vorher ? 4 : 3);
    return -1;
}

void tcp_listen(struct netdev* dev, uint16_t port) {
    g_horch_dev = dev;
    g_horch_port = port;
    g_horch_aktiv = 1;
    g_horch_index = -1;
}

void tcp_horchen_beenden(void) {
    g_horch_aktiv = 0;
}

tcp_handle tcp_annehmen(uint64_t timeout_ticks) {
    if (!g_horch_aktiv) return -1;

    uint64_t start = timer_get_ticks();
    netzwerk_wegpunkt_setzen("tcp: annehmen (warte auf eingehende Verbindung)");
    while (timer_get_ticks() - start < timeout_ticks) {
        if (g_horch_index >= 0) retransmit_pruefen(&g_verb[g_horch_index]);
        netdev_poll_alle();
        timer_lebenszeichen();

        if (g_horch_index >= 0) {
            struct tcp_verbindung* v = &g_verb[g_horch_index];
            if (v->status == TCP_ST_ETABLIERT) {
                int index = g_horch_index;
                g_horch_index = -1;
                return index;
            }
            if (v->status == TCP_ST_FREI) g_horch_index = -1;
        }
    }
    return -1;
}

int tcp_eingehend_bereit(void) {
    if (!g_horch_aktiv || g_horch_index < 0) return 0;
    retransmit_pruefen(&g_verb[g_horch_index]);
    netdev_poll_alle();
    return g_horch_index >= 0 && g_verb[g_horch_index].status == TCP_ST_ETABLIERT;
}

/* RTT-Messung einarbeiten (RFC 6298, in Ticks * 8) */
static void rtt_messung(struct tcp_verbindung* v, uint64_t ticks) {
    uint32_t r8 = (uint32_t)(ticks * 8u);
    if (r8 < 4) r8 = 4;   /* unter einem Tick (10 ms): als halben Tick zaehlen */
    if (!v->srtt8) { v->srtt8 = r8; v->rttvar8 = r8 / 2; }
    else {
        uint32_t d = v->srtt8 > r8 ? v->srtt8 - r8 : r8 - v->srtt8;
        v->rttvar8 = (3u * v->rttvar8 + d) / 4u;
        v->srtt8 = (7u * v->srtt8 + r8) / 8u;
    }
    uint32_t var4 = 4u * v->rttvar8; if (var4 < 8) var4 = 8;
    uint32_t rto = (v->srtt8 + var4 + 7u) / 8u;
    if (rto < TCP_RTO_MIN) rto = TCP_RTO_MIN;
    if (rto > TCP_RTO_MAX) rto = TCP_RTO_MAX;
    v->rto = rto;
}

/* ─── Senden: Sendepuffer, Hintergrund-Versand ─── */

/* Sendepuffer anlegen: ein Viertel des Empfangspuffers (16 KB bis 256 KB), im selben Speicherbudget */
static int sende_puffer_sicherstellen(struct tcp_verbindung* v) {
    uint32_t w = v->rcap / 4; if (w < (16u << 10)) w = 16u << 10;
    if (v->spuf && v->scap == w) return 0;
    if (v->spuf && v->s_len) return 0;   /* nicht mitten im Versand tauschen */
    uint64_t andere = g_puffer_summe - (v->spuf ? v->scap : 0);
    if (andere + w > heap_total_bytes() / 8 && w > (16u << 10)) w = 16u << 10;
    if (v->spuf && v->scap == w) return 0;
    uint8_t* neu = (uint8_t*)kmalloc(w);
    if (!neu) return v->spuf ? 0 : -1;
    if (v->spuf) { kfree(v->spuf); g_puffer_summe -= v->scap; }
    v->spuf = neu; v->scap = w; g_puffer_summe += w;
    v->s_lese = 0; v->s_len = 0;
    return 0;
}

/* Den Sendepuffer bedienen: Fast Retransmit, Zeitueberschreitung (ab dem aeltesten Byte neu), neue Segmente im Rahmen von
   Empfangs- und Ueberlastfenster. Wird aus tcp_senden(), tcp_schliessen() und bei jedem netdev_poll_alle() (tcp_bedienen) aufgerufen. */
static void sende_schritt_innen(struct tcp_verbindung* v);
static void sende_schritt(struct tcp_verbindung* v) {
    static int tiefe = 0;
    if (tiefe) return;   /* ip_senden kann ueber ARP pollen -> tcp_empfangen -> hierher zurueck */
    tiefe = 1;
    sende_schritt_innen(v);
    tiefe = 0;
}
static void sende_schritt_innen(struct tcp_verbindung* v) {
    if (!v->spuf || v->s_len == 0) return;
    if (v->status != TCP_ST_ETABLIERT && v->status != TCP_ST_CLOSE_WAIT) return;
    uint64_t jetzt = timer_get_ticks();
    const uint32_t ende = v->send_una + v->s_len;
    const uint8_t* basis = v->spuf + v->s_lese;   /* Byte fuer send_una */

    if (v->fast_retransmit) {   /* 3 doppelte ACKs: das fehlende Segment sofort wiederholen */
        v->fast_retransmit = 0;
        g_tcp_stat.tx_schnell++;
        uint32_t n = v->snd_max - v->send_una; if (n > v->peer_mss) n = v->peer_mss; if (n > v->s_len) n = v->s_len;
        if (n) segment_senden(v, v->send_una, TCP_FLAG_ACK, basis, (uint16_t)n);
        v->rtt_aktiv = 0;   /* Karn: Wiederholungen nicht vermessen */
        v->rto_start = jetzt;
    }
    if (v->snd_max != v->send_una && jetzt - v->rto_start >= v->rto) {   /* Timeout: ab dem aeltesten Byte neu (Go-Back-N) */
        g_tcp_stat.tx_timeout++;
        if (++v->s_timeouts > TCP_DATEN_MAX_RETRIES) {
            serial_debug_print("[tcp] Daten nach wiederholten Timeouts nicht bestaetigt, Verbindung wird abgebrochen.\n");
            v->status = TCP_ST_FREI;
            return;
        }
        uint32_t flug = v->snd_max - v->send_una;
        v->ssthresh = flug / 2 > 2u * v->peer_mss ? flug / 2 : 2u * v->peer_mss;
        v->cwnd = v->peer_mss;
        v->in_recovery = 0; v->dupacks = 0;
        v->rto = v->rto * 2 > TCP_RTO_MAX ? TCP_RTO_MAX : v->rto * 2;
        v->send_nxt = v->send_una;
        v->rtt_aktiv = 0;
        v->rto_start = jetzt;
    }

    uint32_t unterwegs = v->send_nxt - v->send_una;
    uint32_t fenster = v->peer_fenster < v->cwnd ? v->peer_fenster : v->cwnd;
    while (seq_lt(v->send_nxt, ende)) {
        uint32_t off = v->send_nxt - v->send_una;
        uint32_t rest = v->s_len - off;
        uint32_t seg = rest < v->peer_mss ? rest : v->peer_mss;
        if (unterwegs + seg > fenster) {
            if (fenster == 0 && unterwegs == 0) {   /* Fenster zu: nach der Wartezeit ein Byte als Fensterprobe */
                if (jetzt - v->persist < v->rto) break;
                seg = 1; v->persist = jetzt;
            } else {
                uint32_t moeglich = fenster > unterwegs ? fenster - unterwegs : 0;
                if (moeglich == 0 || unterwegs > 0) break;   /* keine Mini-Segmente, solange noch etwas unterwegs ist (SWS) */
                seg = moeglich;
            }
        }
        if (!seg) break;
        segment_senden(v, v->send_nxt, (uint8_t)(TCP_FLAG_ACK | (off + seg == v->s_len ? TCP_FLAG_PSH : 0)), basis + off, (uint16_t)seg);
        if (!v->rtt_aktiv && seq_ge(v->send_nxt, v->snd_max)) { v->rtt_aktiv = 1; v->rtt_seq = v->send_nxt + seg; v->rtt_start = jetzt; }
        if (v->snd_max == v->send_una) v->rto_start = jetzt;   /* bisher nichts unterwegs: Zeitgeber startet */
        v->send_nxt += seg;
        if (seq_gt(v->send_nxt, v->snd_max)) v->snd_max = v->send_nxt;
        unterwegs += seg;
    }
}

/* Aus netdev_poll_alle(): alle Verbindungen mit Daten im Sendepuffer weiterbedienen */
void tcp_bedienen(void) {
    static int laeuft = 0;
    if (laeuft) return;   /* ip_senden kann ueber ARP selbst wieder pollen */
    laeuft = 1;
    for (int i = 0; i < TCP_MAX_VERBINDUNGEN; i++)
        if (g_verb[i].status != TCP_ST_FREI && g_verb[i].s_len) sende_schritt(&g_verb[i]);
    laeuft = 0;
}

/* Daten in den Sendepuffer legen. Kehrt zurueck, sobald alles im Puffer liegt (verschickt und wiederholt wird im Hintergrund);
   blockiert nur, solange der Puffer voll ist. timeout_ticks: so lange darf die Gegenseite gar nichts bestaetigen. */
int tcp_senden(tcp_handle h, const void* daten, uint16_t len, uint64_t timeout_ticks) {
    if (h < 0 || h >= TCP_MAX_VERBINDUNGEN) return -1;
    struct tcp_verbindung* v = &g_verb[h];
    if (v->status != TCP_ST_ETABLIERT && v->status != TCP_ST_CLOSE_WAIT) return -1;
    if (len == 0) return 0;
    if (sende_puffer_sicherstellen(v) != 0) return -1;

    const uint8_t* p = (const uint8_t*)daten;
    uint32_t kopiert = 0;
    uint64_t letzte_bewegung = timer_get_ticks();
    uint32_t una_vorher = v->send_una;
    netzwerk_wegpunkt_setzen("tcp: senden (Sendepuffer voll, warte auf ACK)");
    for (;;) {
        uint32_t frei = v->scap - v->s_len;
        if (frei && kopiert < len) {
            uint32_t n = len - kopiert; if (n > frei) n = frei;
            if (v->s_lese + v->s_len + n > v->scap) { memmove(v->spuf, v->spuf + v->s_lese, v->s_len); v->s_lese = 0; }
            memcpy(v->spuf + v->s_lese + v->s_len, p + kopiert, n);
            if (v->s_len == 0) { v->s_timeouts = 0; v->rto_start = timer_get_ticks(); }
            v->s_len += n;
            kopiert += n;
        }
        sende_schritt(v);
        if (kopiert >= len) return (int)len;

        netdev_poll_alle();
        timer_lebenszeichen();
        if (netdev_bg_abbruch() || v->status == TCP_ST_FREI) return (int)kopiert;
        if (v->send_una != una_vorher) { una_vorher = v->send_una; letzte_bewegung = timer_get_ticks(); }
        if (timer_get_ticks() - letzte_bewegung >= timeout_ticks) return (int)kopiert;
    }
}

int tcp_lesen(tcp_handle h, void* puffer, uint16_t max_len) {
    if (h < 0 || h >= TCP_MAX_VERBINDUNGEN) return -1;
    struct tcp_verbindung* v = &g_verb[h];
    if (v->status == TCP_ST_FREI) return -1;

    if (v->recv_len == 0) {
        return v->peer_fin_erhalten ? -2 : 0;
    }

    uint32_t n = v->recv_len;
    if (n > max_len) n = max_len;
    memcpy(puffer, v->rpuf + v->rlese, n);
    v->rlese += n;
    v->recv_len -= n;
    if (v->recv_len == 0 && v->ooo_n == 0) v->rlese = 0;

    /* Fenster-Update: War das gemeldete Fenster fast zu, oder WAECHST das meldbare Fenster deutlich, die Gegenseite gleich
       informieren — sonst wartet sie auf ihren Persist-Timer (Sekunden). Nur wenn sich der gemeldete Wert wirklich aendert:
       ein ACK mit gleicher Nummer und gleichem Fenster ist fuer den Sender ein doppeltes ACK (nach drei davon wiederholt er und
       halbiert sein Tempo). Ohne Fensterskalierung bleibt das Fenster bei 65535, dann gibt es hier nichts zu melden. */
    uint32_t frei_nachher = empfangs_frei(v);
    uint32_t meldbar;
    if (v->ws_aktiv) { meldbar = frei_nachher >> v->ws_eigen; if (meldbar > 65535u) meldbar = 65535u; meldbar <<= v->ws_eigen; }
    else meldbar = frei_nachher > 65535u ? 65535u : frei_nachher;
    uint32_t hoechstens = v->ws_aktiv ? v->rcap : 65535u;
    uint32_t schritt = hoechstens / 4; if (schritt < 2u * TCP_MSS_MAX) schritt = 2u * TCP_MSS_MAX;
    if (v->status != TCP_ST_FREI && v->status != TCP_ST_SYN_GESENDET && meldbar >= TCP_FENSTER_SCHWELLE &&
        (v->fenster_beworben < TCP_FENSTER_SCHWELLE || meldbar >= v->fenster_beworben + schritt)) {
        segment_senden(v, v->send_nxt, TCP_FLAG_ACK, 0, 0);
    }

    return (int)n;
}

int tcp_horch_port(void) { return g_horch_aktiv ? g_horch_port : 0; }

int tcp_sendeplatz(tcp_handle h) {
    if (h < 0 || h >= TCP_MAX_VERBINDUNGEN) return -1;
    struct tcp_verbindung* v = &g_verb[h];
    if (v->status != TCP_ST_ETABLIERT && v->status != TCP_ST_CLOSE_WAIT) return -1;
    if (sende_puffer_sicherstellen(v) != 0) return -1;
    return (int)(v->scap - v->s_len);
}

void tcp_verwerfen(tcp_handle h) {
    if (h < 0 || h >= TCP_MAX_VERBINDUNGEN) return;
    struct tcp_verbindung* v = &g_verb[h];
    if (v->status == TCP_ST_FREI) return;
    segment_senden(v, v->send_nxt, TCP_FLAG_RST | TCP_FLAG_ACK, 0, 0);
    v->s_len = 0;
    v->status = TCP_ST_FREI;
}

int tcp_ist_offen(tcp_handle h) {
    if (h < 0 || h >= TCP_MAX_VERBINDUNGEN) return 0;
    return g_verb[h].status != TCP_ST_FREI;
}

void tcp_schliessen(tcp_handle h, uint64_t timeout_ticks) {
    if (h < 0 || h >= TCP_MAX_VERBINDUNGEN) return;
    struct tcp_verbindung* v = &g_verb[h];
    if (v->status == TCP_ST_FREI) return;

    /* Erst den Sendepuffer loswerden: bis alles bestaetigt ist, solange die Gegenseite vorankommt (je 5 s), hoechstens 60 s. */
    {
        uint64_t t0 = timer_get_ticks(), bewegt = t0; uint32_t una = v->send_una;
        netzwerk_wegpunkt_setzen("tcp: schliessen (Sendepuffer leeren)");
        while (v->s_len && (v->status == TCP_ST_ETABLIERT || v->status == TCP_ST_CLOSE_WAIT)) {
            sende_schritt(v);
            netdev_poll_alle();
            timer_lebenszeichen();
            uint64_t j = timer_get_ticks();
            if (v->send_una != una) { una = v->send_una; bewegt = j; }
            if (netdev_bg_abbruch() || j - bewegt > 500 || j - t0 > 6000) break;
        }
        if (v->status == TCP_ST_FREI) return;
    }

    if (v->status == TCP_ST_ETABLIERT) {
        v->status = TCP_ST_FIN_WAIT_1;
    } else if (v->status == TCP_ST_CLOSE_WAIT) {
        v->status = TCP_ST_LAST_ACK;
    } else {
        return;   /* schon mitten in einem anderen Abschluss */
    }

    v->send_una += v->s_len;   /* nicht mehr Bestaetigtes aus dem Sendepuffer gilt als verloren */
    v->s_len = 0; v->s_lese = 0;
    v->send_nxt = v->send_una;
    v->ausst_aktiv = 1;
    v->ausst_ist_syn = 0;
    v->ausst_ist_fin = 1;
    v->ausst_start_seq = v->send_nxt;
    v->send_nxt += 1;   /* FIN belegt 1 Sequenzbyte */
    v->snd_max = v->send_nxt;
    v->ausst_versuche = 0;
    v->ausst_letzter_versand_ticks = 0;

    uint64_t start = timer_get_ticks();
    netzwerk_wegpunkt_setzen("tcp: schliessen (warte auf FIN-ACK)");
    while (timer_get_ticks() - start < timeout_ticks) {
        retransmit_pruefen(v);
        netdev_poll_alle();
        timer_lebenszeichen();
        if (netdev_bg_abbruch()) break;
        if (!v->ausst_aktiv) break;
        if (v->status == TCP_ST_FREI) return;
    }
    /* Danach ist der Handle fuer den Aufrufer ungueltig; der Slot wickelt das Gegen-FIN im Hintergrund ab. */
}

/* ACK der Gegenseite: Kontrollsegment, Datenfortschritt, RTT, Ueberlastfenster, doppelte ACKs */
static void sende_schritt(struct tcp_verbindung* v);
static void verarbeite_ack(struct tcp_verbindung* v, uint32_t ack, uint16_t nutzlast_len, int fenster_gleich) {
    if (v->ausst_aktiv) {
        if (seq_ge(ack, v->ausst_start_seq + 1)) { v->ausst_aktiv = 0; if (seq_gt(ack, v->send_una)) v->send_una = ack; }
        return;
    }
    if (seq_gt(ack, v->send_una) && seq_le(ack, v->snd_max)) {
        uint32_t neu = ack - v->send_una;
        if (neu > v->s_len) neu = v->s_len;   /* (nur Daten liegen im Puffer) */
        v->s_lese += neu; v->s_len -= neu;
        if (v->s_len == 0) v->s_lese = 0;
        v->send_una = ack;
        if (seq_gt(ack, v->send_nxt)) v->send_nxt = ack;   /* nach Go-Back-N: schon frueher Gesendetes ist angekommen */
        v->s_timeouts = 0;
        v->rto_start = timer_get_ticks();
        if (v->rtt_aktiv && seq_ge(ack, v->rtt_seq)) { rtt_messung(v, timer_get_ticks() - v->rtt_start); v->rtt_aktiv = 0; }
        if (v->in_recovery) {
            if (seq_lt(ack, v->recover)) {   /* Teil-ACK (NewReno, RFC 6582): das naechste fehlende Segment gleich wiederholen */
                g_tcp_stat.tx_teil++;
                v->cwnd = v->cwnd > neu ? v->cwnd - neu + v->peer_mss : v->peer_mss;
                v->fast_retransmit = 1;
                v->dupacks = 0;
                return;
            }
            v->cwnd = v->ssthresh; v->in_recovery = 0;
        }
        else if (v->cwnd < v->ssthresh) v->cwnd += neu < v->peer_mss ? neu : v->peer_mss;               /* Slow Start */
        else { uint32_t z = (uint32_t)v->peer_mss * v->peer_mss / (v->cwnd ? v->cwnd : 1); v->cwnd += z ? z : 1; }   /* Congestion Avoidance */
        if (v->cwnd > (4u << 20)) v->cwnd = 4u << 20;
        v->dupacks = 0;
        return;
    }
    /* doppeltes ACK: nichts Neues bestaetigt, Daten unterwegs, keine Nutzlast, Fenster unveraendert (RFC 5681 Abschnitt 2) */
    if (ack == v->send_una && v->snd_max != v->send_una && nutzlast_len == 0 && fenster_gleich) {
        v->dupacks++;
        if (v->dupacks == 3 && !v->in_recovery) {
            uint32_t flug = v->snd_max - v->send_una;
            v->ssthresh = flug / 2 > 2u * v->peer_mss ? flug / 2 : 2u * v->peer_mss;
            v->cwnd = v->ssthresh + 3u * v->peer_mss;
            v->in_recovery = 1;
            v->recover = v->snd_max;
            v->fast_retransmit = 1;
        } else if (v->dupacks > 3 && v->in_recovery) {
            v->cwnd += v->peer_mss;   /* Fast Recovery: jedes weitere doppelte ACK = ein Segment hat den Empfaenger verlassen */
        }
    }
}

static void tcp_empfangen_intern(struct netdev* dev, const uint8_t quell_ip[4], const uint8_t* quell6, const uint8_t* data, uint16_t len);

void tcp_empfangen(struct netdev* dev, const uint8_t quell_ip[4], const uint8_t* data, uint16_t len) {
    tcp_empfangen_intern(dev, quell_ip, 0, data, len);
}
void tcp_empfangen6(struct netdev* dev, const uint8_t quell[16], const uint8_t ziel[16], const uint8_t* data, uint16_t len) {
    if (len < TCP_HEADER_LEN) return;
    if (ip6_pseudo_pruefsumme(quell, ziel, IP6_PROTO_TCP, data, len) != 0xffff) return;   /* falsche Pruefsumme */
    tcp_empfangen_intern(dev, 0, quell, data, len);
}

static void tcp_empfangen_intern(struct netdev* dev, const uint8_t quell_ip[4], const uint8_t* quell6, const uint8_t* data, uint16_t len) {
    if (len < TCP_HEADER_LEN) return;
    const struct tcp_header* hdr = (const struct tcp_header*)data;

    uint16_t remote_port = ntohs(hdr->quell_port);
    uint16_t lokaler_port = ntohs(hdr->ziel_port);
    uint8_t header_worte = (uint8_t)(hdr->daten_offset >> 4);
    uint16_t header_len = (uint16_t)(header_worte * 4);
    if (header_len < TCP_HEADER_LEN || header_len > len) return;

    struct tcp_verbindung* v = 0;
    for (int i = 0; i < TCP_MAX_VERBINDUNGEN; i++) {
        struct tcp_verbindung* kandidat = &g_verb[i];
        if (kandidat->status == TCP_ST_FREI) continue;
        if (kandidat->lokaler_port != lokaler_port) continue;
        if (kandidat->remote_port != remote_port) continue;
        int ip_gleich = 1;
        if (quell6) { if (!kandidat->v6) continue; for (int b = 0; b < 16; b++) if (kandidat->remote6[b] != quell6[b]) { ip_gleich = 0; break; } }
        else { if (kandidat->v6) continue; for (int b = 0; b < 4; b++) if (kandidat->remote_ip[b] != quell_ip[b]) { ip_gleich = 0; break; } }
        if (!ip_gleich) continue;
        v = kandidat;
        break;
    }
    if (!v) {
        /* Evtl. ein neues eingehendes SYN auf unseren lauschenden Port (nur einer gleichzeitig, siehe tcp.h) */
        if (!quell6 && g_horch_aktiv && g_horch_index < 0 && lokaler_port == g_horch_port
            && (hdr->flags & TCP_FLAG_SYN) && !(hdr->flags & TCP_FLAG_ACK)) {
            struct tcp_verbindung* neu = 0;
            int index = -1;
            for (int i = 0; i < TCP_MAX_VERBINDUNGEN; i++) {
                if (g_verb[i].status == TCP_ST_FREI) { neu = &g_verb[i]; index = i; break; }
            }
            if (!neu) {
                neu = slot_erzwungen_freigeben();
                if (neu) { for (int i = 0; i < TCP_MAX_VERBINDUNGEN; i++) if (&g_verb[i] == neu) { index = i; break; } }
            }
            if (neu) {
                slot_leeren(neu);
                if (puffer_sicherstellen(neu) != 0) return;   /* kein Speicher: SYN still verwerfen, der Client wiederholt */
                neu->dev = g_horch_dev ? g_horch_dev : dev;
                for (int b = 0; b < 4; b++) neu->remote_ip[b] = quell_ip[b];
                neu->remote_port = remote_port;
                neu->lokaler_port = g_horch_port;
                sende_start(neu);
                uint16_t mss; int ws, sack;
                optionen_lesen(data + TCP_HEADER_LEN, (uint16_t)(header_len - TCP_HEADER_LEN), &mss, &ws, &sack);
                mss_setzen(neu, mss);
                if (sack) { neu->sack_anbieten = 1; neu->sack_aktiv = 1; }
                if (ws >= 0 && neu->rcap > TCP_PUFFER_KLEIN) {
                    neu->ws_anbieten = 1; neu->ws_aktiv = 1; neu->ws_peer = (uint8_t)ws; neu->ws_eigen = ws_fuer(neu->rcap);
                }
                neu->peer_fenster = ntohs(hdr->fenster);   /* im SYN unskaliert */

                uint32_t iss = g_naechste_iss;
                g_naechste_iss += 64000;
                neu->send_una = iss;
                neu->send_nxt = iss + 1;
                neu->snd_max = neu->send_nxt;
                neu->recv_nxt = ntohl(hdr->seq) + 1;
                neu->status = TCP_ST_SYN_EMPFANGEN;
                neu->letzte_aktivitaet_ticks = timer_get_ticks();

                neu->ausst_aktiv = 1;
                neu->ausst_ist_syn = 1;
                neu->ausst_start_seq = iss;
                neu->ausst_versuche = 0;
                neu->ausst_letzter_versand_ticks = 0;

                g_horch_index = index;
            }
        }
        return;
    }

    v->letzte_aktivitaet_ticks = timer_get_ticks();

    uint8_t flags = hdr->flags;
    uint32_t seq = ntohl(hdr->seq);
    uint32_t ack = ntohl(hdr->ack);
    const uint8_t* nutzlast = data + header_len;
    uint16_t nutzlast_len = (uint16_t)(len - header_len);

    if (flags & TCP_FLAG_RST) {
        serial_debug_print("[tcp] RST empfangen, Verbindung wird abgebrochen.\n");
        v->rst_erhalten = 1;
        v->status = TCP_ST_FREI;
        return;
    }

    if (v->status == TCP_ST_SYN_GESENDET) {
        if ((flags & TCP_FLAG_SYN) && (flags & TCP_FLAG_ACK) && ack == v->send_nxt) {
            uint16_t mss; int ws, sack;
            optionen_lesen(data + TCP_HEADER_LEN, (uint16_t)(header_len - TCP_HEADER_LEN), &mss, &ws, &sack);
            mss_setzen(v, mss);
            v->sack_aktiv = (uint8_t)sack;
            if (ws >= 0 && v->rcap > TCP_PUFFER_KLEIN) { v->ws_aktiv = 1; v->ws_peer = (uint8_t)ws; v->ws_eigen = ws_fuer(v->rcap); }
            v->peer_fenster = ntohs(hdr->fenster);   /* im SYN+ACK unskaliert */
            v->recv_nxt = seq + 1;
            v->send_una = ack;
            v->ausst_aktiv = 0;
            v->status = TCP_ST_ETABLIERT;
            g_tcp_stat.sack_aktiv = v->sack_aktiv;
            g_tcp_stat.ws_aktiv = v->ws_aktiv; g_tcp_stat.ws_peer = v->ws_peer; g_tcp_stat.ws_eigen = v->ws_eigen; g_tcp_stat.rcap = v->rcap; g_tcp_stat.mss = v->peer_mss;
            segment_senden(v, v->send_nxt, TCP_FLAG_ACK, 0, 0);   /* Handshake abschliessen */
        }
        return;
    }

    if (v->status == TCP_ST_SYN_EMPFANGEN) {
        /* Server-Seite: letzter Schritt des Handshakes. Evtl. mitgeschickte Nutzdaten wiederholt der Client ohnehin. */
        if ((flags & TCP_FLAG_ACK) && ack == v->send_nxt) {
            v->send_una = ack;
            v->ausst_aktiv = 0;
            v->peer_fenster = (uint32_t)ntohs(hdr->fenster) << (v->ws_aktiv ? v->ws_peer : 0);
            v->status = TCP_ST_ETABLIERT;
        }
        return;
    }

    if (v->status == TCP_ST_FREI) return;

    if (flags & TCP_FLAG_ACK) {
        uint32_t fenster = (uint32_t)ntohs(hdr->fenster) << (v->ws_aktiv ? v->ws_peer : 0);
        int fenster_gleich = fenster == v->peer_fenster;
        verarbeite_ack(v, ack, nutzlast_len, fenster_gleich);
        if (seq_ge(ack, v->send_una)) v->peer_fenster = fenster;   /* kein veraltetes Segment: dessen Fenster gilt */
        if (v->s_len) sende_schritt(v);   /* ACK-getaktet: frei gewordenes Fenster gleich nutzen */
    }

    int neu_zu_ackende_daten_oder_fin = 0;

    if (nutzlast_len > 0 || (flags & TCP_FLAG_FIN)) {
        const uint32_t fin_seq = seq + nutzlast_len;   /* das FIN folgt auf das letzte Datenbyte dieses Segments */
        /* Teilweise oder ganz schon gesehene Daten (Wiederholung des Senders): den neuen Teil herausloesen. */
        int32_t diff = (int32_t)(seq - v->recv_nxt);
        if (diff < 0 && nutzlast_len > 0) {
            uint32_t skip = (uint32_t)(-diff);
            if (skip >= nutzlast_len) { nutzlast_len = 0; diff = -1; }   /* reines Duplikat */
            else { nutzlast += skip; nutzlast_len = (uint16_t)(nutzlast_len - skip); seq = v->recv_nxt; diff = 0; }
        }
        if (nutzlast_len > 0) { if (diff == 0) g_tcp_stat.rx_folge++; else if (diff > 0) g_tcp_stat.rx_luecke++; else g_tcp_stat.rx_doppelt++; }
        if (diff == 0) {
            if (nutzlast_len > 0 && v->rpuf) {
                uint32_t platz = v->rcap - v->recv_len;
                uint32_t kopieren = nutzlast_len;
                if (kopieren > platz) { kopieren = platz; g_tcp_stat.rx_kein_platz++; }   /* Puffer voll — Rest geht verloren, Peer wiederholt */
                puffer_verdichten(v, v->rlese + v->recv_len + kopieren);
                memcpy(v->rpuf + v->rlese + v->recv_len, nutzlast, kopieren);
                v->recv_len += kopieren;
                v->recv_nxt += kopieren;
                nutzlast_len = (uint16_t)kopieren;
            }
            /* Bereiche dahinter, die jetzt anschliessen: ihre Bytes liegen schon an der richtigen Stelle -- nur die Zaehler nachziehen. */
            for (int gefunden = 1; gefunden && v->ooo_n; ) {
                gefunden = 0;
                for (int i = 0; i < v->ooo_n; i++) {
                    if (seq_gt(v->ooo[i].seq, v->recv_nxt)) continue;
                    int32_t mehr = (int32_t)(v->ooo[i].seq + v->ooo[i].len - v->recv_nxt);
                    if (mehr > 0) { v->recv_len += (uint32_t)mehr; v->recv_nxt += (uint32_t)mehr; }
                    v->ooo[i] = v->ooo[v->ooo_n - 1]; v->ooo_n--;
                    gefunden = 1; break;
                }
            }
            neu_zu_ackende_daten_oder_fin = 1;
        } else if (diff > 0 && nutzlast_len > 0 && v->rpuf) {
            /* Luecke davor: Bytes an ihre spaetere Stelle im Puffer legen, Bereich merken, und sofort ein doppeltes ACK senden. */
            uint32_t ende_logisch = v->recv_len + (uint32_t)diff + nutzlast_len;
            if (ende_logisch <= v->rcap) {
                puffer_verdichten(v, v->rlese + ende_logisch);
                if (v->rlese + ende_logisch <= v->rcap) {
                    memcpy(v->rpuf + v->rlese + v->recv_len + (uint32_t)diff, nutzlast, nutzlast_len);
                    ooo_merken(v, seq, nutzlast_len);
                }
            }
            neu_zu_ackende_daten_oder_fin = 1;
        } else {
            neu_zu_ackende_daten_oder_fin = 1;   /* Duplikat: erneut bestaetigen, damit der Sender unseren Stand sieht */
        }
        /* FIN nur annehmen, wenn alle Daten davor angekommen sind (auch bei einer Wiederholung oder nach einer gefuellten Luecke);
           bei vollem Puffer abgeschnittene Daten fehlen dann noch -> das FIN kommt mit der Wiederholung erneut. */
        if ((flags & TCP_FLAG_FIN) && !v->peer_fin_erhalten && fin_seq == v->recv_nxt) {
            v->recv_nxt += 1;
            v->peer_fin_erhalten = 1;
            if (v->status == TCP_ST_ETABLIERT) v->status = TCP_ST_CLOSE_WAIT;
            else if (v->status == TCP_ST_FIN_WAIT_1) v->status = TCP_ST_CLOSING;
            else if (v->status == TCP_ST_FIN_WAIT_2) v->status = TCP_ST_FREI;   /* beide Seiten fertig — TIME_WAIT uebersprungen, siehe tcp.h */
        }
    }

    /* Zustandsuebergaenge, die nur von einem ACK abhaengen — z.B. unser eigenes FIN wurde bestaetigt. */
    if ((flags & TCP_FLAG_ACK) && !v->ausst_aktiv) {
        if (v->status == TCP_ST_FIN_WAIT_1) v->status = TCP_ST_FIN_WAIT_2;
        else if (v->status == TCP_ST_CLOSING) v->status = TCP_ST_FREI;
        else if (v->status == TCP_ST_LAST_ACK) v->status = TCP_ST_FREI;
    }

    if (v->status == TCP_ST_FREI) return;

    if (neu_zu_ackende_daten_oder_fin || (nutzlast_len == 0 && (flags & TCP_FLAG_FIN) == 0 && (flags & TCP_FLAG_SYN) == 0 && v->status != TCP_ST_ETABLIERT)) {
        /* Sofortige ACK ohne Verzoegerung (kein Delayed-ACK) */
        segment_senden(v, v->send_nxt, TCP_FLAG_ACK, 0, 0);
    }
}

/* Eine Zeile Gesamtzustand fuer "Details >>" im Browser (Nov 2026): belegte Plaetze nach Zustand, Puffer gegen
 * Budget, freier Speicher, Zaehler seit dem Start. Damit laesst sich auf echter Hardware unterscheiden, ob nach
 * grossen Seiten Plaetze, Speicher oder die Leitung knapp werden. */
static int za(char* b, int p, int max, const char* s) { while (*s && p < max - 1) b[p++] = *s++; b[p] = 0; return p; }
static int zz(char* b, int p, int max, uint64_t v) {
    char r[24]; int n = 0; if (!v) r[n++] = '0';
    while (v && n < 23) { r[n++] = (char)('0' + v % 10); v /= 10; }
    while (n && p < max - 1) b[p++] = r[--n];
    b[p] = 0; return p;
}
int tcp_zustand_text(char* aus, int max) {
    int offen = 0, aufbau = 0, abbau = 0, gegenseite_zu = 0, voll = 0;
    for (int i = 0; i < TCP_MAX_VERBINDUNGEN; i++) {
        struct tcp_verbindung* v = &g_verb[i];
        switch (v->status) {
        case TCP_ST_FREI: break;
        case TCP_ST_ETABLIERT: offen++; if (v->peer_fenster == 0) voll++; break;
        case TCP_ST_SYN_GESENDET: case TCP_ST_SYN_EMPFANGEN: aufbau++; break;
        case TCP_ST_CLOSE_WAIT: gegenseite_zu++; break;
        default: abbau++; break;
        }
    }
    int p = za(aus, 0, max, "TCP jetzt: ");
    p = zz(aus, p, max, (uint64_t)(offen + aufbau + abbau + gegenseite_zu)); p = za(aus, p, max, "/");
    p = zz(aus, p, max, TCP_MAX_VERBINDUNGEN); p = za(aus, p, max, " belegt (offen ");
    p = zz(aus, p, max, (uint64_t)offen); p = za(aus, p, max, ", Aufbau "); p = zz(aus, p, max, (uint64_t)aufbau);
    p = za(aus, p, max, ", Abbau "); p = zz(aus, p, max, (uint64_t)abbau);
    p = za(aus, p, max, ", vom Server geschlossen "); p = zz(aus, p, max, (uint64_t)gegenseite_zu);
    p = za(aus, p, max, "), Puffer "); p = zz(aus, p, max, g_puffer_summe >> 20);
    p = za(aus, p, max, " von "); p = zz(aus, p, max, (heap_total_bytes() / 8) >> 20);
    p = za(aus, p, max, " MB, Speicher frei "); p = zz(aus, p, max, heap_free_bytes() >> 20); p = za(aus, p, max, " MB");
    if (voll) { p = za(aus, p, max, ", Gegenseite voll "); p = zz(aus, p, max, (uint64_t)voll); }
    p = za(aus, p, max, "\nTCP seit Start: Zeitueberschreitungen "); p = zz(aus, p, max, g_tcp_stat.tx_timeout);
    p = za(aus, p, max, ", schnelle Wiederholungen "); p = zz(aus, p, max, g_tcp_stat.tx_schnell);
    p = za(aus, p, max, ", Empfang voll "); p = zz(aus, p, max, g_tcp_stat.rx_kein_platz);
    p = za(aus, p, max, ", Luecken "); p = zz(aus, p, max, g_tcp_stat.rx_luecke);
    p = za(aus, p, max, ", doppelt "); p = zz(aus, p, max, g_tcp_stat.rx_doppelt);
    p = za(aus, p, max, ", Aufbau gescheitert "); p = zz(aus, p, max, g_fehlschlaege);
    if (g_fehlschlaege) { p = za(aus, p, max, " (zuletzt: "); p = za(aus, p, max, tcp_letzter_grund_text()); p = za(aus, p, max, ")"); }
    /* dritte Zeile: die Karten (Empfangsring voll = dort gingen Rahmen verloren) und Pausen beim Abholen */
    for (int i = 0; i < netdev_anzahl(); i++) {
        struct netdev* d = netdev_get(i);
        if (!d || !d->rx_rahmen) continue;
        p = za(aus, p, max, "\nKarte "); p = za(aus, p, max, d->name);
        p = za(aus, p, max, ": Rahmen "); p = zz(aus, p, max, d->rx_rahmen);
        if (d->rx_ring_groesse) {
            p = za(aus, p, max, ", Empfangsring "); p = zz(aus, p, max, d->rx_ring_groesse);
            p = za(aus, p, max, ", davon voll "); p = zz(aus, p, max, d->rx_ring_voll); p = za(aus, p, max, "-mal");
        }
    }
    p = za(aus, p, max, "\nAbholpausen bei Verkehr: laengste "); p = zz(aus, p, max, netdev_poll_pause_max_ms());
    p = za(aus, p, max, " ms, ueber 100 ms: "); p = zz(aus, p, max, netdev_poll_pausen_lang());
    p = za(aus, p, max, "\nZwischendurch geleert (lange Rechenarbeit): "); p = zz(aus, p, max, netdev_zwischen_runden());
    return p;
}
