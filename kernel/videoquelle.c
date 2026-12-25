/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "videoquelle.h"
#include "string.h"
#ifndef VQ_HOST_TEST
#include "http.h"
#include "netdev.h"
#include "vfs.h"
#include "heap.h"
#endif

/* ---------- kleine Hilfen ---------- */
static char kl(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static int ap(char* d, int n, int max, const char* s) { while (*s && n < max - 1) d[n++] = *s++; d[n] = 0; return n; }
static int ap_n(char* d, int n, int max, const char* s, int len) { while (len-- > 0 && *s && n < max - 1) d[n++] = *s++; d[n] = 0; return n; }
static int ap_zahl(char* d, int n, int max, long v) { char t[24]; int l = 0; if (v < 0) { n = ap(d, n, max, "-"); v = -v; } if (!v) t[l++] = '0'; while (v) { t[l++] = (char)('0' + v % 10); v /= 10; } while (l && n < max - 1) d[n++] = t[--l]; d[n] = 0; return n; }
static int beginnt_ci(const char* s, const char* t) { while (*t) { if (kl(*s) != kl(*t)) return 0; s++; t++; } return 1; }
static const char* suche_ci(const char* s, const char* end, const char* t) {
    int tl = (int)strlen(t);
    for (; s + tl <= end; s++) { int i = 0; while (i < tl && kl(s[i]) == kl(t[i])) i++; if (i == tl) return s; }
    return 0;
}

static void host_von(const char* url, char* out, int max) {
    const char* p = url;
    while (*p && *p != ':' && *p != '/') p++;
    if (p[0] == ':' && p[1] == '/' && p[2] == '/') p += 3; else p = url;
    int n = 0;
    while (p[n] && p[n] != '/' && p[n] != ':' && p[n] != '?' && p[n] != '#' && n < max - 1) { out[n] = kl(p[n]); n++; }
    out[n] = 0;
}
static int host_endet(const char* host, const char* d) {
    int hl = (int)strlen(host), dl = (int)strlen(d);
    if (hl < dl) return 0;
    for (int i = 0; i < dl; i++) if (host[hl - dl + i] != d[i]) return 0;
    return hl == dl || host[hl - dl - 1] == '.';
}

/* ---------- Adressen ---------- */
int vq_ist_mediendatei(const char* url) {
    int n = 0; while (url[n] && url[n] != '?' && url[n] != '#') n++;
    static const char* const ext[] = { ".mp4", ".webm", ".m4v", ".mov", ".mkv", 0 };
    for (int i = 0; ext[i]; i++) {
        int l = (int)strlen(ext[i]);
        if (n >= l && beginnt_ci(url + n - l, ext[i])) return 1;
    }
    return 0;
}

void vq_url_aufloesen(const char* basis, const char* ref, char* out, int max) {
    int n = 0; out[0] = 0;
    if (beginnt_ci(ref, "http://") || beginnt_ci(ref, "https://")) { ap(out, 0, max, ref); return; }
    int sl = 0; while (basis[sl] && !(basis[sl] == ':' && basis[sl + 1] == '/' && basis[sl + 2] == '/')) sl++;
    if (!basis[sl]) { ap(out, 0, max, ref); return; }
    int ho = sl + 3; int he = ho; while (basis[he] && basis[he] != '/' && basis[he] != '?' && basis[he] != '#') he++;
    if (ref[0] == '/' && ref[1] == '/') { n = ap_n(out, 0, max, basis, sl + 1); ap(out, n, max, ref); return; }
    n = ap_n(out, 0, max, basis, he);
    if (ref[0] == '/') { ap(out, n, max, ref); return; }
    int le = he, q = he; while (basis[q] && basis[q] != '?' && basis[q] != '#') { if (basis[q] == '/') le = q; q++; }
    n = ap_n(out, 0, max, basis, le + (basis[le] == '/' ? 1 : 0));
    if (basis[le] != '/') n = ap(out, n, max, "/");
    ap(out, n, max, ref);
}

int vq_youtube_id(const char* url, char* id, int max) {
    char host[96]; host_von(url, host, sizeof host);
    int yt = host_endet(host, "youtube.com") || host_endet(host, "youtube-nocookie.com");
    int kurz = host_endet(host, "youtu.be");
    if (!yt && !kurz) return 0;
    const char* p = url; while (*p && !(p[0] == ':' && p[1] == '/' && p[2] == '/')) p++;
    p = *p ? p + 3 : url;
    while (*p && *p != '/' && *p != '?') p++;     /* hinter dem Host */
    const char* c = 0;
    if (kurz) { if (*p == '/') c = p + 1; }
    else {
        static const char* const pf[] = { "/shorts/", "/embed/", "/live/", "/v/", 0 };
        for (int i = 0; pf[i]; i++) if (beginnt_ci(p, pf[i])) { c = p + strlen(pf[i]); break; }
        if (!c) {
            const char* q = p; while (*q && *q != '?') q++;
            while (*q) {                                /* Abfrage: v=ID */
                q++;
                if (q[0] == 'v' && q[1] == '=') { c = q + 2; break; }
                while (*q && *q != '&') q++;
            }
        }
    }
    if (!c) return 0;
    int n = 0;
    while (((c[n] >= 'a' && c[n] <= 'z') || (c[n] >= 'A' && c[n] <= 'Z') || (c[n] >= '0' && c[n] <= '9') || c[n] == '_' || c[n] == '-') && n < 11) n++;
    if (n != 11 || max < 12) return 0;
    for (int i = 0; i < 11; i++) id[i] = c[i];
    id[11] = 0;
    return 1;
}

/* ---------- JSON (klein, nur Lesen) ---------- */
static const char* j_ws(const char* p, const char* e) { while (p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++; return p; }
static const char* j_str_ende(const char* p, const char* e) {      /* p hinter dem oeffnenden " ; Rueckgabe: Zeiger auf das schliessende " oder 0 */
    while (p < e && *p != '"') { if (*p == '\\') p++; p++; }
    return p < e ? p : 0;
}
static const char* j_skip(const char* p, const char* e) {
    p = j_ws(p, e); if (p >= e) return 0;
    if (*p == '"') { const char* q = j_str_ende(p + 1, e); return q ? q + 1 : 0; }
    if (*p == '{' || *p == '[') {
        int d = 0;
        while (p < e) {
            if (*p == '"') { p = j_str_ende(p + 1, e); if (!p) return 0; }
            else if (*p == '{' || *p == '[') d++;
            else if (*p == '}' || *p == ']') { d--; if (d == 0) return p + 1; }
            p++;
        }
        return 0;
    }
    while (p < e && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\n' && *p != '\r' && *p != '\t') p++;
    return p;
}
static const char* j_feld(const char* p, const char* e, const char* key) {
    int kl_ = (int)strlen(key);
    p = j_ws(p, e); if (!p || p >= e || *p != '{') return 0;
    p++;
    for (;;) {
        p = j_ws(p, e); if (p >= e || *p == '}') return 0;
        if (*p == ',') { p++; continue; }
        if (*p != '"') return 0;
        const char* ks = p + 1; const char* ke = j_str_ende(ks, e); if (!ke) return 0;
        p = j_ws(ke + 1, e); if (p >= e || *p != ':') return 0;
        p = j_ws(p + 1, e);
        if ((int)(ke - ks) == kl_ && memcmp(ks, key, (size_t)kl_) == 0) return p;
        p = j_skip(p, e); if (!p) return 0;
    }
}
static int hexw(char c) { if (c >= '0' && c <= '9') return c - '0'; c = kl(c); if (c >= 'a' && c <= 'f') return c - 'a' + 10; return -1; }
static int u8(char* o, int n, int max, unsigned cp) {
    if (cp < 0x80) { if (n < max - 1) o[n++] = (char)cp; }
    else if (cp < 0x800) { if (n < max - 2) { o[n++] = (char)(0xC0 | (cp >> 6)); o[n++] = (char)(0x80 | (cp & 63)); } }
    else if (cp < 0x10000) { if (n < max - 3) { o[n++] = (char)(0xE0 | (cp >> 12)); o[n++] = (char)(0x80 | ((cp >> 6) & 63)); o[n++] = (char)(0x80 | (cp & 63)); } }
    else { if (n < max - 4) { o[n++] = (char)(0xF0 | (cp >> 18)); o[n++] = (char)(0x80 | ((cp >> 12) & 63)); o[n++] = (char)(0x80 | ((cp >> 6) & 63)); o[n++] = (char)(0x80 | (cp & 63)); } }
    return n;
}
/* JSON-Zeichenkette ab p (zeigt auf ") nach out (UTF-8). Rueckgabe: Laenge oder -1 */
static int j_text(const char* p, const char* e, char* out, int max) {
    p = j_ws(p, e); if (!p || p >= e || *p != '"') { if (max) out[0] = 0; return -1; }
    p++; int n = 0;
    while (p < e && *p != '"') {
        if (*p == '\\' && p + 1 < e) {
            p++;
            switch (*p) {
            case 'n': n = u8(out, n, max, '\n'); break;
            case 't': n = u8(out, n, max, ' '); break;
            case 'r': break;
            case 'u': {
                unsigned cp = 0; int ok = 1;
                for (int i = 1; i <= 4; i++) { int h = (p + i < e) ? hexw(p[i]) : -1; if (h < 0) { ok = 0; break; } cp = cp * 16 + (unsigned)h; }
                if (!ok) break;
                p += 4;
                if (cp >= 0xD800 && cp < 0xDC00 && p + 6 < e && p[1] == '\\' && p[2] == 'u') {
                    unsigned lo = 0; int ok2 = 1;
                    for (int i = 3; i <= 6; i++) { int h = hexw(p[i]); if (h < 0) { ok2 = 0; break; } lo = lo * 16 + (unsigned)h; }
                    if (ok2 && lo >= 0xDC00 && lo < 0xE000) { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); p += 6; }
                }
                n = u8(out, n, max, cp);
                break; }
            default: if (n < max - 1) out[n++] = *p; break;
            }
            p++;
        } else { if (n < max - 1) out[n++] = *p; p++; }
    }
    if (max) out[n] = 0;
    return n;
}
static long j_zahl(const char* p, const char* e) {
    p = j_ws(p, e); if (!p || p >= e) return 0;
    if (*p == '"') p++;
    long v = 0; while (p < e && *p >= '0' && *p <= '9') { v = v * 10 + (*p - '0'); p++; }
    return v;
}

int vq_json_streams(const char* json, unsigned n, struct vq_ergebnis* e, char* fehler, int fmax) {
    const char* end = json + n;
    const char* root = json; while (root < end && *root != '{') root++;
    fehler[0] = 0;
    if (root >= end) { ap(fehler, 0, fmax, "Die Antwort ist keine JSON-Antwort."); return 1; }
    memset(e, 0, sizeof *e);
    const char* ps = j_feld(root, end, "playabilityStatus");
    if (ps) {
        char st[40] = "", gr[240] = "";
        const char* v = j_feld(ps, end, "status"); if (v) j_text(v, end, st, sizeof st);
        if (st[0] && strcmp(st, "OK") != 0) {
            v = j_feld(ps, end, "reason"); if (v) j_text(v, end, gr, sizeof gr);
            int k = ap(fehler, 0, fmax, "YouTube meldet: "); k = ap(fehler, k, fmax, st);
            if (gr[0]) { k = ap(fehler, k, fmax, " - "); ap(fehler, k, fmax, gr); }
            return 1;
        }
    }
    const char* vd = j_feld(root, end, "videoDetails");
    if (vd) {
        const char* v;
        if ((v = j_feld(vd, end, "title"))) j_text(v, end, e->titel, sizeof e->titel);
        if ((v = j_feld(vd, end, "author"))) j_text(v, end, e->kanal, sizeof e->kanal);
        if ((v = j_feld(vd, end, "lengthSeconds"))) e->dauer_s = (int)j_zahl(v, end);
    }
    const char* sd = j_feld(root, end, "streamingData");
    if (!sd) { ap(fehler, 0, fmax, "Die Antwort enthaelt keine Stream-Angaben (streamingData)."); return 1; }
    int beste_h = -1, cipher = 0;
    const char* fm = j_feld(sd, end, "formats");
    static char url[3072], mime[160];
    if (fm && *j_ws(fm, end) == '[') {
        const char* p = j_ws(fm, end) + 1;
        for (;;) {
            p = j_ws(p, end); if (p >= end || *p == ']') break;
            if (*p == ',') { p++; continue; }
            const char* nx = j_skip(p, end); if (!nx) break;
            const char* item = p; p = nx;
            const char* uv = j_feld(item, end, "url");
            if (!uv) { if (j_feld(item, end, "signatureCipher") || j_feld(item, end, "cipher")) cipher = 1; continue; }
            const char* mv = j_feld(item, end, "mimeType"); if (!mv) continue;
            j_text(mv, end, mime, sizeof mime);
            int mp4 = beginnt_ci(mime, "video/mp4"), webm = beginnt_ci(mime, "video/webm");
            int v_h264 = suche_ci(mime, mime + strlen(mime), "avc1") != 0, v_av1 = suche_ci(mime, mime + strlen(mime), "av01") != 0;
            int v_vp9 = suche_ci(mime, mime + strlen(mime), "vp9") != 0 || suche_ci(mime, mime + strlen(mime), "vp09") != 0;
            int a_aac = suche_ci(mime, mime + strlen(mime), "mp4a") != 0, a_opus = suche_ci(mime, mime + strlen(mime), "opus") != 0;
            int ok = (mp4 && (v_h264 || v_av1) && a_aac) || (webm && (v_vp9 || v_av1) && a_opus);
            if (!ok) continue;
            int h = 0; const char* hv = j_feld(item, end, "height"); if (hv) h = (int)j_zahl(hv, end);
            if (h <= beste_h) continue;
            if (j_text(uv, end, url, sizeof url) <= 0) continue;
            beste_h = h;
            ap(e->url, 0, sizeof e->url, url);
            e->hoehe = h;
            int k = ap(e->format, 0, sizeof e->format, mp4 ? "MP4 (" : "WebM (");
            k = ap(e->format, k, sizeof e->format, v_h264 ? "H.264" : v_vp9 ? "VP9" : "AV1");
            k = ap(e->format, k, sizeof e->format, a_aac ? "/AAC)" : "/Opus)");
        }
    }
    if (beste_h >= 0) return 0;
    int k = 0;
    if (cipher) k = ap(fehler, 0, fmax, "Die Adressen sind verschluesselt (signatureCipher); das wird nicht entschluesselt.");
    else if (j_feld(sd, end, "adaptiveFormats") && !fm) k = ap(fehler, 0, fmax, "YouTube bietet fuer dieses Video nur getrennte Video- und Tonspuren (DASH) an. Der Player spielt nur Dateien mit Bild und Ton in einer Datei.");
    else if (j_feld(sd, end, "adaptiveFormats")) k = ap(fehler, 0, fmax, "Keine Datei mit Bild und Ton in einer Datei in einem unterstuetzten Format gefunden (nur getrennte Spuren/DASH angeboten).");
    else k = ap(fehler, 0, fmax, "Keine abspielbare Datei in der Antwort.");
    if (j_feld(sd, end, "hlsManifestUrl")) ap(fehler, k, fmax, " HLS wird nicht unterstuetzt.");
    return 1;
}

/* ---------- Seiten durchsuchen ---------- */
static int attr_wert(const char* a, const char* e, const char* name, char* out, int max) {
    int nl = (int)strlen(name);
    for (const char* p = a; p + nl < e; p++) {
        if (p > a && p[-1] != ' ' && p[-1] != '\t' && p[-1] != '\n' && p[-1] != '\r' && p[-1] != '"' && p[-1] != '\'') continue;
        int i = 0; while (i < nl && kl(p[i]) == kl(name[i])) i++;
        if (i != nl) continue;
        const char* q = p + nl; while (q < e && *q == ' ') q++;
        if (q >= e || *q != '=') continue;
        q++; while (q < e && *q == ' ') q++;
        char qc = (q < e && (*q == '"' || *q == '\'')) ? *q++ : 0;
        int n = 0;
        while (q < e && n < max - 1 && (qc ? *q != qc : (*q != ' ' && *q != '>'))) {
            if (*q == '&' && beginnt_ci(q, "&amp;")) { out[n++] = '&'; q += 5; continue; }
            out[n++] = *q++;
        }
        out[n] = 0; return 1;
    }
    return 0;
}

int vq_html_video(const char* html, unsigned n, const char* basis, struct vq_ergebnis* e) {
    const char* end = html + n;
    static char w[1200], eig[100];
    int gefunden = 0; w[0] = 0;
    memset(e, 0, sizeof *e);
    /* Titel */
    { const char* t = suche_ci(html, end, "<meta property=\"og:title\""); if (!t) t = suche_ci(html, end, "<meta name=\"title\"");
      if (t) { const char* te = t; while (te < end && *te != '>') te++; attr_wert(t, te, "content", e->titel, sizeof e->titel); }
      if (!e->titel[0]) { const char* a = suche_ci(html, end, "<title>"); if (a) { a += 7; const char* b = suche_ci(a, end, "</title>"); if (b) { int l = (int)(b - a); if (l > (int)sizeof e->titel - 1) l = (int)sizeof e->titel - 1; memcpy(e->titel, a, (size_t)l); e->titel[l] = 0; } } } }
    /* meta-Angaben */
    static const char* const props[] = { "og:video:secure_url", "og:video:url", "og:video", "twitter:player:stream", 0 };
    for (int pi = 0; props[pi] && !gefunden; pi++) {
        for (const char* p = html; (p = suche_ci(p, end, "<meta")) != 0; p += 5) {
            const char* te = p; while (te < end && *te != '>') te++;
            char prop[64];
            if (!(attr_wert(p, te, "property", prop, sizeof prop) || attr_wert(p, te, "name", prop, sizeof prop))) continue;
            if (strcmp(prop, props[pi]) != 0) continue;
            if (!attr_wert(p, te, "content", eig, sizeof eig)) continue;
            vq_url_aufloesen(basis, eig, w, sizeof w);
            if (vq_ist_mediendatei(w)) { gefunden = 1; break; }
        }
    }
    /* <video src> und <source src> */
    for (int k = 0; k < 2 && !gefunden; k++) {
        const char* tag = k ? "<source" : "<video";
        for (const char* p = html; (p = suche_ci(p, end, tag)) != 0; p += 6) {
            const char* te = p; while (te < end && *te != '>') te++;
            if (!attr_wert(p, te, "src", w, sizeof w)) continue;
            char tmp[1200]; vq_url_aufloesen(basis, w, tmp, sizeof tmp);
            if (vq_ist_mediendatei(tmp)) { ap(w, 0, sizeof w, tmp); gefunden = 1; break; }
        }
    }
    /* JSON-LD: "contentUrl": "..." */
    if (!gefunden) {
        for (const char* p = html; (p = suche_ci(p, end, "\"contentUrl\"")) != 0; p += 12) {
            const char* q = j_ws(p + 12, end); if (q >= end || *q != ':') continue;
            char tmp[1200]; if (j_text(j_ws(q + 1, end), end, tmp, sizeof tmp) <= 0) continue;
            char res[1200]; vq_url_aufloesen(basis, tmp, res, sizeof res);
            if (vq_ist_mediendatei(res)) { ap(w, 0, sizeof w, res); gefunden = 1; break; }
        }
    }
    if (!gefunden) return 0;
    ap(e->url, 0, sizeof e->url, w);
    { char h[96]; host_von(basis, h, sizeof h); ap(e->quelle, 0, sizeof e->quelle, h); }
    { int l = (int)strlen(e->url); int mp4 = 0; for (int i = 0; i < l && e->url[i] != '?'; i++) if (e->url[i] == '.' && beginnt_ci(e->url + i, ".mp4")) mp4 = 1;
      ap(e->format, 0, sizeof e->format, mp4 ? "MP4" : "Videodatei"); }
    return 1;
}

/* ---------- Seite erzeugen ---------- */
static int esc(char* d, int n, int max, const char* s) {
    for (; *s && n < max - 8; s++) {
        if (*s == '<') n = ap(d, n, max, "&lt;"); else if (*s == '>') n = ap(d, n, max, "&gt;");
        else if (*s == '&') n = ap(d, n, max, "&amp;"); else if (*s == '"') n = ap(d, n, max, "&quot;");
        else d[n++] = *s;
    }
    d[n] = 0; return n;
}

unsigned vq_seite_html(const struct vq_ergebnis* e, const char* original, const char* fehler, char* out, uint32_t cap) {
    int max = (int)cap, n = 0;
    n = ap(out, n, max, "<html><head><title>Werbefreier Player</title><style>a{color:#9fc8ff}</style></head>"
                        "<body style=\"background:#202020;color:#ffffff;margin:16px\">"
                        "<h2>Werbefreier Player</h2>");
    if (fehler && fehler[0]) {
        n = ap(out, n, max, "<p><b>Das Video konnte nicht geoeffnet werden.</b></p><p>");
        n = esc(out, n, max, fehler);
        n = ap(out, n, max, "</p>");
    } else {
        n = ap(out, n, max, "<p><b>");
        n = esc(out, n, max, e->titel[0] ? e->titel : "(ohne Titel)");
        n = ap(out, n, max, "</b><br>");
        int erst = 1;
        if (e->kanal[0]) { n = esc(out, n, max, e->kanal); erst = 0; }
        if (e->quelle[0]) { if (!erst) n = ap(out, n, max, " - "); n = esc(out, n, max, e->quelle); erst = 0; }
        if (e->dauer_s > 0) { if (!erst) n = ap(out, n, max, " - "); n = ap_zahl(out, n, max, e->dauer_s / 60); n = ap(out, n, max, e->dauer_s % 60 < 10 ? ":0" : ":"); n = ap_zahl(out, n, max, e->dauer_s % 60); erst = 0; }
        if (e->hoehe > 0) { if (!erst) n = ap(out, n, max, " - "); n = ap_zahl(out, n, max, e->hoehe); n = ap(out, n, max, "p"); erst = 0; }
        if (e->format[0]) { if (!erst) n = ap(out, n, max, " "); n = esc(out, n, max, e->format); }
        n = ap(out, n, max, "</p><video src=\"player:strom\" width=\"640\" height=\"360\"></video>"
                            "<p>Zum Starten in das Bild klicken.</p>");
    }
    n = ap(out, n, max, "<p><a href=\"");
    n = esc(out, n, max, original);
    n = ap(out, n, max, "\">Originalseite oeffnen</a></p>"
                        "<p style=\"color:#aaaaaa\">Diese Seite zeigt nur das Video; die Seite des Anbieters wird nicht geladen.</p>"
                        "<p style=\"color:#aaaaaa\">Werbung, die der Anbieter in die Videodatei selbst einbaut, kann der Player nicht erkennen.</p>"
                        "</body></html>");
    return (unsigned)n;
}

/* ---------- gemerkte Datei ---------- */
static char g_strom[3072];
static char g_strom_ua[200];
const char* vq_strom_url(void) { return g_strom; }
void vq_strom_setzen(const char* url) { ap(g_strom, 0, sizeof g_strom, url); }
const char* vq_strom_ua(const char* url) {
    char h[96]; host_von(url, h, sizeof h);
    return host_endet(h, "googlevideo.com") ? g_strom_ua : "";
}

#ifndef VQ_HOST_TEST
/* ---------- Netz ---------- */
static char c_name[40]    = "ANDROID_VR";
static char c_version[24] = "1.62.27";
static char c_id[8]       = "28";
static char c_ua[200]     = "com.google.android.apps.youtube.vr.oculus/1.62.27 (Linux; U; Android 12L; eureka-user Build/SQ3A.220605.009.A1) gzip";
static char c_extra[300]  = "\"deviceMake\":\"Oculus\",\"deviceModel\":\"Quest 3\",\"osName\":\"Android\",\"osVersion\":\"12L\",\"androidSdkVersion\":32";
static int c_geladen = 0;

static void cfg_laden(void) {
    if (c_geladen) return;
    c_geladen = 1;
    int fd = vfs_open("C:\\WIN95OS\\SYSTEM\\VIDEOQUELLE.CFG");
    if (fd >= 0) {
        char* t = (char*)kmalloc(4097);
        if (t) {
            int g = vfs_read(fd, t, 4096); if (g < 0) g = 0; t[g] = 0;
            char* p = t;
            while (*p) {
                char* e = p; while (*e && *e != '\n') e++;
                char* b = e; while (b > p && (b[-1] == '\r' || b[-1] == ' ')) b--;
                char* eq = p; while (eq < b && *eq != '=') eq++;
                if (eq < b && *p != '#') {
                    int kn = (int)(eq - p); const char* v = eq + 1; int vn = (int)(b - v);
                    char* ziel = 0; int zm = 0;
                    if (kn == 11 && !memcmp(p, "client_name", 11)) { ziel = c_name; zm = sizeof c_name; }
                    else if (kn == 14 && !memcmp(p, "client_version", 14)) { ziel = c_version; zm = sizeof c_version; }
                    else if (kn == 9 && !memcmp(p, "client_id", 9)) { ziel = c_id; zm = sizeof c_id; }
                    else if (kn == 10 && !memcmp(p, "user_agent", 10)) { ziel = c_ua; zm = sizeof c_ua; }
                    else if (kn == 12 && !memcmp(p, "client_extra", 12)) { ziel = c_extra; zm = sizeof c_extra; }
                    if (ziel) { if (vn > zm - 1) vn = zm - 1; memcpy(ziel, v, (size_t)vn); ziel[vn] = 0; }
                }
                p = *e ? e + 1 : e;
            }
            kfree(t);
        }
        vfs_close(fd);
    }
    ap(g_strom_ua, 0, sizeof g_strom_ua, c_ua);
}

static int fehler_http(char* fehler, int fmax, const char* was, struct http_antwort* ant, int r) {
    int k = ap(fehler, 0, fmax, was);
    if (!r) { k = ap(fehler, k, fmax, ": "); char t[160]; if (http_fehler_text(t, sizeof t) > 0) ap(fehler, k, fmax, t); else ap(fehler, k, fmax, "Netzwerkfehler."); }
    else { k = ap(fehler, k, fmax, ": Der Server antwortet mit Status "); ap_zahl(fehler, k, fmax, ant->status_code); }
    return 1;
}

int vq_aufloesen(struct netdev* dev, const char* seiten_url, struct vq_ergebnis* e, char* fehler, int fmax, char* arbeit, uint32_t cap) {
    struct http_antwort ant;
    fehler[0] = 0; memset(e, 0, sizeof *e);
    cfg_laden();
    char id[16];
    if (vq_ist_mediendatei(seiten_url)) {
        ap(e->url, 0, sizeof e->url, seiten_url);
        char h[96]; host_von(seiten_url, h, sizeof h); ap(e->quelle, 0, sizeof e->quelle, h);
        const char* l = seiten_url; for (const char* p = seiten_url; *p && *p != '?'; p++) if (*p == '/') l = p + 1;
        int n = 0; while (l[n] && l[n] != '?' && n < (int)sizeof e->titel - 1) { e->titel[n] = l[n]; n++; } e->titel[n] = 0;
        ap(e->format, 0, sizeof e->format, "Videodatei");
        return 0;
    }
    if (vq_youtube_id(seiten_url, id, sizeof id)) {
        static char body[1100];
        int k = ap(body, 0, sizeof body, "{\"context\":{\"client\":{\"clientName\":\"");
        k = ap(body, k, sizeof body, c_name); k = ap(body, k, sizeof body, "\",\"clientVersion\":\"");
        k = ap(body, k, sizeof body, c_version); k = ap(body, k, sizeof body, "\",");
        if (c_extra[0]) { k = ap(body, k, sizeof body, c_extra); k = ap(body, k, sizeof body, ","); }
        k = ap(body, k, sizeof body, "\"hl\":\"de\",\"gl\":\"DE\"}},\"videoId\":\"");
        k = ap(body, k, sizeof body, id);
        k = ap(body, k, sizeof body, "\",\"contentCheckOk\":true,\"racyCheckOk\":true}");
        static char zus[300];
        int z = ap(zus, 0, sizeof zus, "X-YouTube-Client-Name: "); z = ap(zus, z, sizeof zus, c_id);
        z = ap(zus, z, sizeof zus, "\r\nX-YouTube-Client-Version: "); z = ap(zus, z, sizeof zus, c_version);
        z = ap(zus, z, sizeof zus, "\r\nOrigin: https://www.youtube.com\r\n");
        http_zusatz_setzen(zus);
        http_ua_setzen(c_ua);
        int r = http_post(dev, "https://www.youtube.com/youtubei/v1/player?prettyPrint=false", "application/json", body, (uint32_t)k, (uint8_t*)arbeit, cap - 1, &ant);
        if (!r || ant.status_code != 200) return fehler_http(fehler, fmax, "YouTube-Abfrage fehlgeschlagen", &ant, r);
        arbeit[ant.body_len] = 0;
        if (vq_json_streams(arbeit, ant.body_len, e, fehler, fmax) != 0) return 1;
        ap(e->quelle, 0, sizeof e->quelle, "YouTube");
        return 0;
    }
    int r = http_get(dev, seiten_url, (uint8_t*)arbeit, cap - 1, &ant);
    if (!r || ant.status_code != 200) return fehler_http(fehler, fmax, "Die Seite konnte nicht geladen werden", &ant, r);
    arbeit[ant.body_len] = 0;
    const char* fin = http_letzte_url(); if (!fin || !fin[0]) fin = seiten_url;
    static char basis[1100]; ap(basis, 0, sizeof basis, fin);
    if (!vq_html_video(arbeit, ant.body_len, basis, e)) {
        int k = ap(fehler, 0, fmax, "Auf der Seite wurde keine Videodatei (mp4/webm) gefunden.");
        if (suche_ci(arbeit, arbeit + ant.body_len, ".m3u8")) ap(fehler, k, fmax, " Die Seite nutzt vermutlich HLS (.m3u8); das wird nicht unterstuetzt.");
        return 1;
    }
    return 0;
}

unsigned vq_seite_erzeugen(struct netdev* dev, const char* ziel, char* out, uint32_t cap) {
    static struct vq_ergebnis erg;
    static char fehler[400];
    /* out dient zuerst als Arbeitspuffer fuer die Antwort; erg haelt danach alle Ergebnisse als Kopie, die Seite wird erst dann hineingeschrieben. */
    int r = vq_aufloesen(dev, ziel, &erg, fehler, sizeof fehler, out, cap);
    if (r == 0) vq_strom_setzen(erg.url); else vq_strom_setzen("");
    return vq_seite_html(&erg, ziel, r ? fehler : 0, out, cap);
}
#endif
