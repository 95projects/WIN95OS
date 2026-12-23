/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "drucker_ipp.h"
#include "http.h"
#include "pdf_schreiben.h"
#include "string.h"
#include "heap.h"

/* Siehe drucker_ipp.h fuer den Gesamtplan. IPP-Binaerkodierung nach
 * RFC 8010 Abschnitt 3 — hier nur der Ausschnitt, den ein einzelner
 * "Print-Job"-Request braucht (siehe unten). */

#define IPP_PUFFER_MAX      70000   /* IPP-Kopf (klein) + PDF (siehe pdf_schreiben.h) */
#define IPP_ANTWORT_MAX     4096

/* Attribut-Gruppen-Tags */
#define IPP_TAG_OPERATION 0x01
#define IPP_TAG_END       0x03

/* Werte-Tags (nur die hier gebrauchten) */
#define IPP_TAG_CHARSET   0x47
#define IPP_TAG_NATLANG   0x48
#define IPP_TAG_URI       0x45
#define IPP_TAG_NAME      0x42
#define IPP_TAG_MIMETYPE  0x49
#define IPP_TAG_KEYWORD   0x44

static int ipp_an(uint8_t* buf, int pos, uint32_t max, const char* s) {
    if (pos < 0) return -1;
    while (*s) {
        if ((uint32_t)pos >= max) return -1;
        buf[pos++] = (uint8_t)*s++;
    }
    return pos;
}

static int ipp_byte_an(uint8_t* buf, int pos, uint32_t max, uint8_t b) {
    if (pos < 0 || (uint32_t)pos >= max) return -1;
    buf[pos++] = b;
    return pos;
}

static int ipp_u16_an(uint8_t* buf, int pos, uint32_t max, uint16_t v) {
    if (pos < 0 || (uint32_t)pos + 2 > max) return -1;
    buf[pos++] = (uint8_t)(v >> 8);
    buf[pos++] = (uint8_t)(v & 0xFF);
    return pos;
}

static int ipp_u32_an(uint8_t* buf, int pos, uint32_t max, uint32_t v) {
    if (pos < 0 || (uint32_t)pos + 4 > max) return -1;
    buf[pos++] = (uint8_t)(v >> 24);
    buf[pos++] = (uint8_t)(v >> 16);
    buf[pos++] = (uint8_t)(v >> 8);
    buf[pos++] = (uint8_t)(v & 0xFF);
    return pos;
}

/* Ein einzelnes "attribute-with-one-value": Tag, Name-Laenge+Name,
 * Wert-Laenge+Wert (RFC 8010, 3.5.1). */
static int ipp_attribut_an(uint8_t* buf, int pos, uint32_t max, uint8_t tag,
                           const char* name, const char* wert) {
    pos = ipp_byte_an(buf, pos, max, tag);
    uint16_t nlen = (uint16_t)strlen(name);
    pos = ipp_u16_an(buf, pos, max, nlen);
    pos = ipp_an(buf, pos, max, name);
    uint16_t vlen = (uint16_t)strlen(wert);
    pos = ipp_u16_an(buf, pos, max, vlen);
    pos = ipp_an(buf, pos, max, wert);
    return pos;
}


static int ipp_int_an(uint8_t* buf, int pos, uint32_t max, uint8_t tag, const char* name, int32_t v) {
    pos = ipp_byte_an(buf, pos, max, tag);
    pos = ipp_u16_an(buf, pos, max, (uint16_t)strlen(name));
    pos = ipp_an(buf, pos, max, name);
    pos = ipp_u16_an(buf, pos, max, 4);
    pos = ipp_u32_an(buf, pos, max, (uint32_t)v);
    return pos;
}

static int zahl_an(char* buf, int pos, int max, uint32_t wert) {
    char rev[6]; int ri = 0;
    if (wert == 0) rev[ri++] = '0';
    while (wert > 0) { rev[ri++] = (char)('0' + wert % 10); wert /= 10; }
    while (ri > 0 && pos < max - 1) buf[pos++] = rev[--ri];
    buf[pos] = 0;
    return pos;
}

static int text_an(char* buf, int pos, const char* t, int max) {
    int i = 0;
    while (t[i] && pos < max - 1) buf[pos++] = t[i++];
    buf[pos] = 0;
    return pos;
}

static int g_ipp_tls;                 /* 1 = https:// / ipps:// */
static int g_opt_aktiv;
static struct druck_opt g_opt;
static int g_job_id;
static int g_range_von, g_range_bis;
/* Seitenbereich als IPP-Attribut page-ranges (nur fuer unveraenderte PDF-Dokumente); von = 0: aus */
void ipp_seitenbereich_setzen(int von, int bis) { g_range_von = von; g_range_bis = bis; }
void druck_opt_vorgabe(struct druck_opt* o) { o->kopien = 1; o->duplex = 0; o->farbe = 1; o->papier = 0; o->quer = 0; o->qualitaet = 0; o->von = 0; o->bis = 0; }
void druck_papier_mass(int papier, int* b, int* h, const char** nm) {
    static const struct { int b, h; const char* n; } t[4] = {
        { 21000, 29700, "iso_a4_210x297mm" }, { 14800, 21000, "iso_a5_148x210mm" },
        { 21590, 27940, "na_letter_8.5x11in" }, { 21590, 35560, "na_legal_8.5x14in" } };
    if (papier < 0 || papier > 3) papier = 0;
    if (b) *b = t[papier].b;
    if (h) *h = t[papier].h;
    if (nm) *nm = t[papier].n;
}
void ipp_optionen_setzen(const struct druck_opt* o) { if (o) { g_opt = *o; g_opt_aktiv = 1; } else g_opt_aktiv = 0; }
void ipp_tls_setzen(int tls) { g_ipp_tls = tls ? 1 : 0; }
int ipp_letzte_job_id(void) { return g_job_id; }
/* http(s)-URL fuer die Anfrage und ipp(s)-URI fuer printer-uri */
static void ipp_urls(const char* ip, uint16_t port, const char* pfad, char* hu, int hm, char* iu, int im) {
    int p1 = text_an(hu, 0, g_ipp_tls ? "https://" : "http://", hm);
    p1 = text_an(hu, p1, ip, hm); p1 = text_an(hu, p1, ":", hm);
    p1 = zahl_an(hu, p1, hm, port); text_an(hu, p1, pfad, hm);
    int p2 = text_an(iu, 0, g_ipp_tls ? "ipps://" : "ipp://", im);
    p2 = text_an(iu, p2, ip, im); p2 = text_an(iu, p2, ":", im);
    p2 = zahl_an(iu, p2, im, port); text_an(iu, p2, pfad, im);
}
static int ipp_auftrag(struct netdev* dev, const char* drucker_ip, uint16_t port,
                       const char* ressourcen_pfad, const char* text, int text_len,
                       const uint8_t* pdf, uint32_t pdf_n, const char* mime, char* fehler_out, int fehler_max);
static int g_ipp_status;   /* IPP-Statuscode der letzten Antwort (0 = keine/unbekannt) */
int ipp_letzter_status(void) { return g_ipp_status; }
int ipp_drucken(struct netdev* dev, const char* drucker_ip, uint16_t port,
                const char* ressourcen_pfad, const char* text, int text_len,
                char* fehler_out, int fehler_max) {
    return ipp_auftrag(dev, drucker_ip, port, ressourcen_pfad, text, text_len, 0, 0, "application/pdf", fehler_out, fehler_max);
}
/* Nov 2026: fertiges PDF (z. B. Seitenbilder aus dem Browser) als Druckauftrag; Puffer im Heap statt der 70-KB-Grenze */
int ipp_drucken_pdf(struct netdev* dev, const char* drucker_ip, uint16_t port,
                    const char* ressourcen_pfad, const uint8_t* pdf, uint32_t pdf_n,
                    char* fehler_out, int fehler_max) {
    return ipp_auftrag(dev, drucker_ip, port, ressourcen_pfad, 0, 0, pdf, pdf_n, "application/pdf", fehler_out, fehler_max);
}
/* Nov 2026: beliebiges Dokumentformat (z. B. "image/pwg-raster") */
int ipp_drucken_daten(struct netdev* dev, const char* drucker_ip, uint16_t port,
                      const char* ressourcen_pfad, const char* mime, const uint8_t* daten, uint32_t n,
                      char* fehler_out, int fehler_max) {
    return ipp_auftrag(dev, drucker_ip, port, ressourcen_pfad, 0, 0, daten, n, mime, fehler_out, fehler_max);
}

/* ─── Get-Printer-Attributes (Nov 2026): welche Dokumentformate nimmt der Drucker? ─── */
static int ipp_wert_an(uint8_t* buf, int pos, uint32_t max, uint8_t tag, const char* name, const char* wert) {
    pos = ipp_byte_an(buf, pos, max, tag);
    pos = ipp_u16_an(buf, pos, max, (uint16_t)strlen(name));
    pos = ipp_an(buf, pos, max, name);
    pos = ipp_u16_an(buf, pos, max, (uint16_t)strlen(wert));
    pos = ipp_an(buf, pos, max, wert);
    return pos;
}
static int ipp_gleich(const uint8_t* v, int vl, const char* s) {
    int n = (int)strlen(s);
    if (vl != n) return 0;
    for (int i = 0; i < n; i++) if (v[i] != (uint8_t)s[i]) return 0;
    return 1;
}
static void liste_an(char* l, int max, const uint8_t* v, int vl) {
    int p = (int)strlen(l);
    if (p + vl + 3 >= max) return;
    if (p) { l[p++] = ','; l[p++] = ' '; }
    for (int i = 0; i < vl && p < max - 1; i++) l[p++] = (char)v[i];
    l[p] = 0;
}
int ipp_formate_lesen(struct netdev* dev, const char* drucker_ip, uint16_t port,
                      const char* ressourcen_pfad, struct ipp_formate* f) {
    memset(f, 0, sizeof *f);
    if (!dev || !drucker_ip || !drucker_ip[0] || !ressourcen_pfad || !ressourcen_pfad[0]) return 0;
    char http_url[160], ipp_uri[160];
    ipp_urls(drucker_ip, port, ressourcen_pfad, http_url, sizeof http_url, ipp_uri, sizeof ipp_uri);

    uint8_t q[600]; int pos = 0;
    pos = ipp_byte_an(q, pos, sizeof q, 0x01); pos = ipp_byte_an(q, pos, sizeof q, 0x01);
    pos = ipp_u16_an(q, pos, sizeof q, 0x000B);                    /* Get-Printer-Attributes */
    pos = ipp_u32_an(q, pos, sizeof q, 1);
    pos = ipp_byte_an(q, pos, sizeof q, IPP_TAG_OPERATION);
    pos = ipp_attribut_an(q, pos, sizeof q, IPP_TAG_CHARSET, "attributes-charset", "utf-8");
    pos = ipp_attribut_an(q, pos, sizeof q, IPP_TAG_NATLANG, "attributes-natural-language", "en");
    pos = ipp_attribut_an(q, pos, sizeof q, IPP_TAG_URI, "printer-uri", ipp_uri);
    pos = ipp_wert_an(q, pos, sizeof q, IPP_TAG_KEYWORD, "requested-attributes", "document-format-supported");
    pos = ipp_wert_an(q, pos, sizeof q, IPP_TAG_KEYWORD, "", "pwg-raster-document-type-supported");
    pos = ipp_wert_an(q, pos, sizeof q, IPP_TAG_KEYWORD, "", "pwg-raster-document-resolution-supported");
    pos = ipp_byte_an(q, pos, sizeof q, IPP_TAG_END);
    if (pos < 0) return 0;

    static uint8_t ant[8192];
    struct http_antwort ha;
    if (!http_post(dev, http_url, "application/ipp", q, (uint32_t)pos, ant, sizeof ant, &ha)) return 0;
    if (ha.status_code != 200 || ha.body_len < 8) return 0;
    int n = (int)ha.body_len < (int)sizeof ant ? (int)ha.body_len : (int)sizeof ant;
    if (((ant[2] << 8) | ant[3]) >= 0x0100) return 0;

    int p = 8; char name[48] = ""; int dpis[16]; int nd = 0;
    while (p < n) {
        uint8_t tag = ant[p++];
        if (tag == 0x03) break;
        if (tag <= 0x05) continue;                                   /* Anfang einer Attributgruppe */
        if (p + 2 > n) break;
        int nl = (ant[p] << 8) | ant[p + 1]; p += 2;
        if (p + nl + 2 > n) break;
        if (nl > 0) { int k = nl < 47 ? nl : 47; memcpy(name, ant + p, (size_t)k); name[k] = 0; }
        p += nl;
        int vl = (ant[p] << 8) | ant[p + 1]; p += 2;
        if (p + vl > n) break;
        const uint8_t* v = ant + p; p += vl;
        if (strcmp(name, "document-format-supported") == 0) {
            if (ipp_gleich(v, vl, "application/pdf")) f->pdf = 1;
            else if (ipp_gleich(v, vl, "image/pwg-raster")) f->pwg = 1;
            else if (ipp_gleich(v, vl, "image/urf")) f->urf = 1;
            else if (ipp_gleich(v, vl, "image/jpeg")) f->jpeg = 1;
            if (!ipp_gleich(v, vl, "application/octet-stream")) liste_an(f->liste, (int)sizeof f->liste, v, vl);
        } else if (strcmp(name, "pwg-raster-document-type-supported") == 0) {
            if (ipp_gleich(v, vl, "srgb_8")) f->srgb8 = 1;
            else if (ipp_gleich(v, vl, "sgray_8")) f->sgray8 = 1;
        } else if (strcmp(name, "pwg-raster-document-resolution-supported") == 0) {
            if (tag == 0x32 && vl == 9 && v[8] == 3 && nd < 16) {      /* resolution: x, y (je 4 Byte), Einheit 3 = dpi */
                int x = (v[0] << 24) | (v[1] << 16) | (v[2] << 8) | v[3];
                if (x > 0 && x <= 4800) dpis[nd++] = x;
            }
        }
    }
    f->dpi = 300;
    if (nd > 0) {
        int has300 = 0, klein = 0, gross = 0;
        for (int i = 0; i < nd; i++) {
            if (dpis[i] == 300) has300 = 1;
            if (dpis[i] >= 200 && (!klein || dpis[i] < klein)) klein = dpis[i];
            if (dpis[i] > gross) gross = dpis[i];
        }
        f->dpi = has300 ? 300 : klein ? klein : gross;
    }
    f->ok = 1;
    return 1;
}

static int ipp_auftrag(struct netdev* dev, const char* drucker_ip, uint16_t port,
                       const char* ressourcen_pfad, const char* text, int text_len,
                       const uint8_t* pdf, uint32_t pdf_n, const char* mime, char* fehler_out, int fehler_max) {
    g_ipp_status = 0;
    if (fehler_out && fehler_max > 0) fehler_out[0] = 0;

    if (!dev || !drucker_ip || !drucker_ip[0] || !ressourcen_pfad || !ressourcen_pfad[0]) {
        text_an(fehler_out, 0, "Keine Drucker-Adresse eingerichtet.", fehler_max);
        return -1;
    }

    /* URLs zusammenbauen: "http://" fuer die eigentliche Anfrage,
     * "ipp://" fuer den printer-uri-Attributwert (IPP verlangt
     * dieses Schema im Attribut, auch wenn ueber HTTP transportiert
     * wird — Standardverhalten, kein Sonderfall). */
    char http_url[160];
    char ipp_uri[160];
    ipp_urls(drucker_ip, port, ressourcen_pfad, http_url, sizeof http_url, ipp_uri, sizeof ipp_uri);
    g_job_id = 0;

    /* PDF aus dem Text erzeugen — IPP-Everywhere/AirPrint-Drucker
     * akzeptieren ueblicherweise kein rohes text/plain, siehe
     * drucker_ipp.h. */
    static uint8_t anfrage_fest[IPP_PUFFER_MAX];
    uint8_t* anfrage = anfrage_fest;
    if (pdf) { anfrage = (uint8_t*)kmalloc(1024 + pdf_n); if (!anfrage) { text_an(fehler_out, 0, "Zu wenig Arbeitsspeicher fuer den Druckauftrag.", fehler_max); return -1; } }
    int pos = 0;

    /* IPP-Kopf: Version 1.1, Operation Print-Job (0x0002), Request-Id 1 */
    pos = ipp_byte_an(anfrage, pos, IPP_PUFFER_MAX, 0x01);
    pos = ipp_byte_an(anfrage, pos, IPP_PUFFER_MAX, 0x01);
    pos = ipp_u16_an(anfrage, pos, IPP_PUFFER_MAX, 0x0002);
    pos = ipp_u32_an(anfrage, pos, IPP_PUFFER_MAX, 1);

    pos = ipp_byte_an(anfrage, pos, IPP_PUFFER_MAX, IPP_TAG_OPERATION);
    pos = ipp_attribut_an(anfrage, pos, IPP_PUFFER_MAX, IPP_TAG_CHARSET,
                          "attributes-charset", "utf-8");
    pos = ipp_attribut_an(anfrage, pos, IPP_PUFFER_MAX, IPP_TAG_NATLANG,
                          "attributes-natural-language", "en");
    pos = ipp_attribut_an(anfrage, pos, IPP_PUFFER_MAX, IPP_TAG_URI,
                          "printer-uri", ipp_uri);
    pos = ipp_attribut_an(anfrage, pos, IPP_PUFFER_MAX, IPP_TAG_NAME,
                          "requesting-user-name", "Win95OS");
    pos = ipp_attribut_an(anfrage, pos, IPP_PUFFER_MAX, IPP_TAG_NAME,
                          "job-name", "Win95OS-Dokument");
    pos = ipp_attribut_an(anfrage, pos, IPP_PUFFER_MAX, IPP_TAG_MIMETYPE,
                          "document-format", mime);
    if (g_opt_aktiv) {   /* Auftragsattribute (Gruppe 0x02) */
        const char* pn; druck_papier_mass(g_opt.papier, 0, 0, &pn);
        pos = ipp_byte_an(anfrage, pos, IPP_PUFFER_MAX, 0x02);
        pos = ipp_int_an(anfrage, pos, IPP_PUFFER_MAX, 0x21, "copies", g_opt.kopien < 1 ? 1 : g_opt.kopien > 99 ? 99 : g_opt.kopien);
        pos = ipp_attribut_an(anfrage, pos, IPP_PUFFER_MAX, IPP_TAG_KEYWORD, "sides",
                              g_opt.duplex == 1 ? "two-sided-long-edge" : g_opt.duplex == 2 ? "two-sided-short-edge" : "one-sided");
        pos = ipp_attribut_an(anfrage, pos, IPP_PUFFER_MAX, IPP_TAG_KEYWORD, "print-color-mode", g_opt.farbe ? "color" : "monochrome");
        pos = ipp_attribut_an(anfrage, pos, IPP_PUFFER_MAX, IPP_TAG_KEYWORD, "media", pn);
        pos = ipp_int_an(anfrage, pos, IPP_PUFFER_MAX, 0x23, "orientation-requested", g_opt.quer ? 4 : 3);
        if (g_range_von > 0) {
            pos = ipp_byte_an(anfrage, pos, IPP_PUFFER_MAX, 0x33);
            pos = ipp_u16_an(anfrage, pos, IPP_PUFFER_MAX, 11); pos = ipp_an(anfrage, pos, IPP_PUFFER_MAX, "page-ranges");
            pos = ipp_u16_an(anfrage, pos, IPP_PUFFER_MAX, 8);
            pos = ipp_u32_an(anfrage, pos, IPP_PUFFER_MAX, (uint32_t)g_range_von);
            pos = ipp_u32_an(anfrage, pos, IPP_PUFFER_MAX, (uint32_t)(g_range_bis >= g_range_von ? g_range_bis : g_range_von));
        }
        if (g_opt.qualitaet >= 3 && g_opt.qualitaet <= 5) pos = ipp_int_an(anfrage, pos, IPP_PUFFER_MAX, 0x23, "print-quality", g_opt.qualitaet);
    }
    pos = ipp_byte_an(anfrage, pos, IPP_PUFFER_MAX, IPP_TAG_END);

    if (pos < 0) {
        if (anfrage != anfrage_fest) kfree(anfrage);
        text_an(fehler_out, 0, "IPP-Anfrage zu gross fuer den Puffer.", fehler_max);
        return -1;
    }

    int pdf_len;
    if (pdf) { memcpy(anfrage + pos, pdf, pdf_n); pdf_len = (int)pdf_n; }
    else pdf_len = pdf_aus_text(text, text_len, anfrage + pos, IPP_PUFFER_MAX - (uint32_t)pos);
    if (pdf_len < 0) {
        text_an(fehler_out, 0, "Dokument zu gross fuer einen Druckauftrag.", fehler_max);
        return -1;
    }
    int gesamt_len = pos + pdf_len;

    static uint8_t antwort[IPP_ANTWORT_MAX];
    struct http_antwort http_ant;
    int ok = http_post(dev, http_url, "application/ipp", anfrage, (uint32_t)gesamt_len,
                       antwort, IPP_ANTWORT_MAX, &http_ant);
    if (anfrage != anfrage_fest) kfree(anfrage);

    if (!ok) {
        text_an(fehler_out, 0, "Drucker nicht erreichbar (Netzwerk/Adresse pruefen).", fehler_max);
        return -1;
    }
    if (http_ant.status_code != 200) {
        int fp = text_an(fehler_out, 0, "Drucker antwortete mit HTTP-Fehler ", fehler_max);
        zahl_an(fehler_out, fp, fehler_max, (uint32_t)http_ant.status_code);
        return -1;
    }
    if (http_ant.body_len < 8) {
        text_an(fehler_out, 0, "Ungueltige Antwort vom Drucker (IPP zu kurz).", fehler_max);
        return -1;
    }

    uint16_t ipp_status = (uint16_t)((antwort[2] << 8) | antwort[3]);
    g_ipp_status = ipp_status;
    if (ipp_status >= 0x0100) {
        /* 0x00xx = "successful-*"-Statusklasse (RFC 8011). Alles
         * darueber (0x01xx client-error, 0x04xx server-error, ...)
         * ist ein Fehlschlag — der genaue Code wird nicht weiter
         * uebersetzt (bewusste, dokumentierte Vereinfachung). */
        int fp = text_an(fehler_out, 0, "Drucker hat den Auftrag abgelehnt (IPP-Status 0x", fehler_max);
        char hex[8]; int hp = 0;
        const char* ziffern = "0123456789ABCDEF";
        hex[hp++] = ziffern[(ipp_status >> 12) & 0xF];
        hex[hp++] = ziffern[(ipp_status >> 8) & 0xF];
        hex[hp++] = ziffern[(ipp_status >> 4) & 0xF];
        hex[hp++] = ziffern[ipp_status & 0xF];
        hex[hp] = 0;
        fp = text_an(fehler_out, fp, hex, fehler_max);
        text_an(fehler_out, fp, ").", fehler_max);
        return -1;
    }
    {   /* Job-Nummer aus der Antwort (Gruppe 0x02, "job-id") */
        int n = (int)http_ant.body_len < IPP_ANTWORT_MAX ? (int)http_ant.body_len : IPP_ANTWORT_MAX;
        int q = 8; char nm[24] = "";
        while (q < n) {
            uint8_t tag = antwort[q++];
            if (tag == 0x03) break;
            if (tag <= 0x05) continue;
            if (q + 2 > n) break;
            int nl = (antwort[q] << 8) | antwort[q + 1]; q += 2;
            if (q + nl + 2 > n) break;
            if (nl > 0) { int k = nl < 23 ? nl : 23; memcpy(nm, antwort + q, (size_t)k); nm[k] = 0; }
            q += nl;
            int vl = (antwort[q] << 8) | antwort[q + 1]; q += 2;
            if (q + vl > n) break;
            if (tag == 0x21 && vl == 4 && strcmp(nm, "job-id") == 0) g_job_id = (antwort[q] << 24) | (antwort[q + 1] << 16) | (antwort[q + 2] << 8) | antwort[q + 3];
            q += vl;
        }
    }
    return 0;
}

/* ═══ Nov 2026: Druckerstatus, Auftragsliste, Auftrag abbrechen ═══ */
static int ipp_kopf_bauen(uint8_t* q, int max, uint16_t op, const char* ipp_uri) {
    int pos = 0;
    pos = ipp_byte_an(q, pos, (uint32_t)max, 0x01); pos = ipp_byte_an(q, pos, (uint32_t)max, 0x01);
    pos = ipp_u16_an(q, pos, (uint32_t)max, op);
    pos = ipp_u32_an(q, pos, (uint32_t)max, 1);
    pos = ipp_byte_an(q, pos, (uint32_t)max, IPP_TAG_OPERATION);
    pos = ipp_attribut_an(q, pos, (uint32_t)max, IPP_TAG_CHARSET, "attributes-charset", "utf-8");
    pos = ipp_attribut_an(q, pos, (uint32_t)max, IPP_TAG_NATLANG, "attributes-natural-language", "en");
    pos = ipp_attribut_an(q, pos, (uint32_t)max, IPP_TAG_URI, "printer-uri", ipp_uri);
    return pos;
}
static int ipp_anfordern(struct netdev* dev, const char* url, const uint8_t* q, int n, uint8_t* ant, int amax, int* alen, int* ipp_status) {
    struct http_antwort ha;
    *alen = 0; *ipp_status = 0;
    if (!http_post(dev, url, "application/ipp", q, (uint32_t)n, ant, (uint32_t)amax, &ha)) return -1;
    if (ha.status_code != 200 || ha.body_len < 8) return -1;
    *alen = (int)ha.body_len < amax ? (int)ha.body_len : amax;
    *ipp_status = (ant[2] << 8) | ant[3];
    return 0;
}
static void kopiere_wert(char* d, int dm, const uint8_t* v, int vl) { int k = vl < dm - 1 ? vl : dm - 1; for (int i = 0; i < k; i++) d[i] = (char)v[i]; d[k] = 0; }
static void anhaengen_wert(char* d, int dm, const uint8_t* v, int vl) {
    int p = (int)strlen(d);
    if (p && p < dm - 3) { d[p++] = ','; d[p++] = ' '; }
    for (int i = 0; i < vl && p < dm - 1; i++) d[p++] = (char)v[i];
    d[p] = 0;
}

int ipp_info_lesen(struct netdev* dev, const char* ip, uint16_t port, const char* pfad, struct ipp_info* in) {
    memset(in, 0, sizeof *in);
    in->nimmt_auf = 1;
    for (int i = 0; i < 4; i++) in->marker_pct[i] = -1;
    if (!dev || !ip || !ip[0] || !pfad || !pfad[0]) return 0;
    char hu[160], iu[160];
    ipp_urls(ip, port, pfad, hu, sizeof hu, iu, sizeof iu);
    static const char* const anf[] = { "printer-name", "printer-make-and-model", "printer-state", "printer-state-reasons",
        "printer-is-accepting-jobs", "sides-supported", "print-color-mode-supported", "marker-names", "marker-levels" };
    uint8_t q[700];
    int pos = ipp_kopf_bauen(q, sizeof q, 0x000B, iu);
    for (unsigned i = 0; i < sizeof anf / sizeof anf[0]; i++) pos = ipp_wert_an(q, pos, sizeof q, IPP_TAG_KEYWORD, i ? "" : "requested-attributes", anf[i]);
    pos = ipp_byte_an(q, pos, sizeof q, IPP_TAG_END);
    if (pos < 0) return 0;
    static uint8_t ant[8192];
    int n, st;
    if (ipp_anfordern(dev, hu, q, pos, ant, sizeof ant, &n, &st) != 0 || st >= 0x0100) return 0;
    int p = 8; char name[48] = ""; int ml = 0;
    while (p < n) {
        uint8_t tag = ant[p++];
        if (tag == 0x03) break;
        if (tag <= 0x05) continue;
        if (p + 2 > n) break;
        int nl = (ant[p] << 8) | ant[p + 1]; p += 2;
        if (p + nl + 2 > n) break;
        if (nl > 0) { int k = nl < 47 ? nl : 47; memcpy(name, ant + p, (size_t)k); name[k] = 0; if (strcmp(name, "marker-levels") == 0) ml = 0; }
        p += nl;
        int vl = (ant[p] << 8) | ant[p + 1]; p += 2;
        if (p + vl > n) break;
        const uint8_t* v = ant + p; p += vl;
        if (strcmp(name, "printer-name") == 0) kopiere_wert(in->name, sizeof in->name, v, vl);
        else if (strcmp(name, "printer-make-and-model") == 0) kopiere_wert(in->modell, sizeof in->modell, v, vl);
        else if (strcmp(name, "printer-state") == 0 && vl == 4) in->zustand = (v[0] << 24) | (v[1] << 16) | (v[2] << 8) | v[3];
        else if (strcmp(name, "printer-state-reasons") == 0) { if (!ipp_gleich(v, vl, "none")) anhaengen_wert(in->gruende, sizeof in->gruende, v, vl); }
        else if (strcmp(name, "printer-is-accepting-jobs") == 0 && vl == 1) in->nimmt_auf = v[0] ? 1 : 0;
        else if (strcmp(name, "sides-supported") == 0) { if (vl > 9 && memcmp(v, "two-sided", 9) == 0) in->duplex_ok = 1; }
        else if (strcmp(name, "print-color-mode-supported") == 0) { if (ipp_gleich(v, vl, "color")) in->farbe_ok = 1; else if (ipp_gleich(v, vl, "monochrome")) in->mono_ok = 1; }
        else if (strcmp(name, "marker-names") == 0) { if (in->marker_n < 4) { kopiere_wert(in->marker_name[in->marker_n], 24, v, vl); in->marker_n++; } }
        else if (strcmp(name, "marker-levels") == 0 && vl == 4) { int val = (v[0] << 24) | (v[1] << 16) | (v[2] << 8) | v[3]; if (ml < 4) { in->marker_pct[ml] = (val >= 0 && val <= 100) ? val : -1; } ml++; }
    }
    in->ok = 1;
    ipp_formate_lesen(dev, ip, port, pfad, &in->f);
    return 1;
}

int ipp_jobs_lesen(struct netdev* dev, const char* ip, uint16_t port, const char* pfad, struct ipp_job* a, int max) {
    if (!dev || !ip || !ip[0] || !pfad || !pfad[0] || max <= 0) return -1;
    char hu[160], iu[160];
    ipp_urls(ip, port, pfad, hu, sizeof hu, iu, sizeof iu);
    uint8_t q[600];
    int pos = ipp_kopf_bauen(q, sizeof q, 0x000A, iu);
    pos = ipp_int_an(q, pos, sizeof q, 0x21, "limit", max);
    pos = ipp_attribut_an(q, pos, sizeof q, IPP_TAG_KEYWORD, "which-jobs", "not-completed");
    pos = ipp_wert_an(q, pos, sizeof q, IPP_TAG_KEYWORD, "requested-attributes", "job-id");
    pos = ipp_wert_an(q, pos, sizeof q, IPP_TAG_KEYWORD, "", "job-state");
    pos = ipp_wert_an(q, pos, sizeof q, IPP_TAG_KEYWORD, "", "job-name");
    pos = ipp_wert_an(q, pos, sizeof q, IPP_TAG_KEYWORD, "", "job-originating-user-name");
    pos = ipp_byte_an(q, pos, sizeof q, IPP_TAG_END);
    if (pos < 0) return -1;
    static uint8_t ant[8192];
    int n, st;
    if (ipp_anfordern(dev, hu, q, pos, ant, sizeof ant, &n, &st) != 0 || st >= 0x0100) return -1;
    int p = 8, cnt = 0; char name[48] = "";
    while (p < n) {
        uint8_t tag = ant[p++];
        if (tag == 0x03) break;
        if (tag <= 0x05) {
            if (tag == 0x02 && cnt < max) { memset(&a[cnt], 0, sizeof a[cnt]); a[cnt].zustand = 3; cnt++; }
            continue;
        }
        if (p + 2 > n) break;
        int nl = (ant[p] << 8) | ant[p + 1]; p += 2;
        if (p + nl + 2 > n) break;
        if (nl > 0) { int k = nl < 47 ? nl : 47; memcpy(name, ant + p, (size_t)k); name[k] = 0; }
        p += nl;
        int vl = (ant[p] << 8) | ant[p + 1]; p += 2;
        if (p + vl > n) break;
        const uint8_t* v = ant + p; p += vl;
        if (cnt == 0) continue;
        struct ipp_job* j = &a[cnt - 1];
        if (strcmp(name, "job-id") == 0 && vl == 4) j->id = (v[0] << 24) | (v[1] << 16) | (v[2] << 8) | v[3];
        else if (strcmp(name, "job-state") == 0 && vl == 4) j->zustand = (v[0] << 24) | (v[1] << 16) | (v[2] << 8) | v[3];
        else if (strcmp(name, "job-name") == 0) kopiere_wert(j->name, sizeof j->name, v, vl);
        else if (strcmp(name, "job-originating-user-name") == 0) kopiere_wert(j->benutzer, sizeof j->benutzer, v, vl);
    }
    return cnt;
}

int ipp_job_abbrechen(struct netdev* dev, const char* ip, uint16_t port, const char* pfad, int id, char* fehler, int fehler_max) {
    if (fehler && fehler_max > 0) fehler[0] = 0;
    if (!dev || !ip || !ip[0] || !pfad || !pfad[0]) { if (fehler) text_an(fehler, 0, "Kein Drucker eingerichtet.", fehler_max); return -1; }
    char hu[160], iu[160];
    ipp_urls(ip, port, pfad, hu, sizeof hu, iu, sizeof iu);
    uint8_t q[400];
    int pos = ipp_kopf_bauen(q, sizeof q, 0x0008, iu);
    pos = ipp_int_an(q, pos, sizeof q, 0x21, "job-id", id);
    pos = ipp_attribut_an(q, pos, sizeof q, IPP_TAG_NAME, "requesting-user-name", "Win95OS");
    pos = ipp_byte_an(q, pos, sizeof q, IPP_TAG_END);
    if (pos < 0) return -1;
    static uint8_t ant[1024];
    int n, st;
    if (ipp_anfordern(dev, hu, q, pos, ant, sizeof ant, &n, &st) != 0) { if (fehler) text_an(fehler, 0, "Drucker nicht erreichbar.", fehler_max); return -1; }
    if (st >= 0x0100) { if (fehler) text_an(fehler, 0, "Der Drucker hat das Abbrechen abgelehnt.", fehler_max); return -1; }
    return 0;
}
