/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "html.h"
#include "canvas.h"
#include "webgl.h"
extern void gl_knoten_frei(struct dom_node* n) __attribute__((weak));   /* Host-Tests ohne WebGL */
#include "svg.h"
#include "browserbild.h"
#include "heap.h"
#include "cssanim.h"
#include "css.h"
#include "string.h"
#include "utf8.h"
#include "console.h"
#include "hoeflich.h"
extern void render_highlight_knoten_frei(struct dom_node* t);

/* ─── Kleine, lokale String-Helfer ───
 * string.h hat kein strncmp/strcasecmp — hier nur das Noetigste,
 * genau zugeschnitten auf das, was der Tokenizer braucht. */

static int ist_leerraum(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static char klein(char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c - 'A' + 'a');
    return c;
}

/* Wie strcmp, aber ohne Gross-/Kleinschreibung — fuer Tag-/
 * Attributnamen (HTML ist dort nicht case-sensitiv). */
static int cmp_ohne_gross(const char* a, const char* b) {
    while (*a && *b) {
        char ca = klein(*a), cb = klein(*b);
        if (ca != cb) return (int)ca - (int)cb;
        a++; b++;
    }
    return (int)klein(*a) - (int)klein(*b);
}

static void kopiere_klein(char* ziel, const char* quelle, int max) {
    int i = 0;
    while (quelle[i] && i < max - 1) {
        ziel[i] = klein(quelle[i]);
        i++;
    }
    ziel[i] = 0;
}

/* ─── Void-Elemente (schliessen nie einen Block, egal ob "/>" oder
 * ">" geschrieben wurde) — siehe html.h. ─── */
static const char* const VOID_TAGS[] = {
    "area", "base", "br", "col", "embed", "hr", "img", "input",
    "link", "meta", "param", "source", "track", "wbr", 0
};

static int ist_void_tag(const char* tag) {
    for (int i = 0; VOID_TAGS[i]; i++) {
        if (cmp_ohne_gross(tag, VOID_TAGS[i]) == 0) return 1;
    }
    return 0;
}

/* Tags, deren Inhalt bis zum passenden End-Tag als REINER TEXT
 * gelesen wird, ohne ihn als HTML zu interpretieren — sonst wuerde
 * z.B. ein "<" in JavaScript-Code faelschlich als Tag-Beginn
 * gedeutet. */
static int ist_rohtext_tag(const char* tag) {
    return cmp_ohne_gross(tag, "script") == 0 || cmp_ohne_gross(tag, "style") == 0;
}

/* ─── Entity-Aufloesung und Zeichensatz ───
 * Nov 2026: der DOM-Baum haelt Text als UTF-8 (vorher Latin-1). Der Quelltext ist beim Parsen schon UTF-8
 * (zeichensatz.c setzt Altzeichensaetze vorher um); Entities werden als UTF-8 eingesetzt.
 * html_unicode_nach_latin1 bleibt fuer die Grenze zur System-Oberflaeche (Bitmap-Schrift, Zwischenablage). */
/* Unicode-Codepoint -> Zeichen der Bitmap-Schrift (Latin-1, 0x80 = Euro).
 * Rueckgabe -1: Zeichen weglassen (unsichtbar/Kombinationszeichen/Emoji). */
int html_unicode_nach_latin1(unsigned long cp) {
    if (cp < 0x100) return (int)cp;
    switch (cp) {
        case 0x20AC: return 0x80;
        case 0x2018: case 0x2019: case 0x201A: case 0x2032: case 0x2035: return '\'';
        case 0x201C: case 0x201D: case 0x201E: case 0x2033: case 0x2036: return '"';
        case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2015: case 0x2212: return '-';
        case 0x2022: case 0x25CF: case 0x2219: case 0x25AA: case 0x2023: case 0x25E6: return 0xB7;
        case 0x2026: return '.';
        case 0x2190: case 0x2039: case 0x25C0: case 0x2770: case 0x276E: return '<';
        case 0x2192: case 0x203A: case 0x25B6: case 0x2771: case 0x276F: case 0x25BA: return '>';
        case 0x2191: case 0x25B2: case 0x2303: return '^';
        case 0x2193: case 0x25BC: return 'v';
        case 0x2122: return 'T';
        case 0x0152: return 'O'; case 0x0153: return 'o';
        case 0x0160: return 'S'; case 0x0161: return 's';
        case 0x0178: return 'Y'; case 0x017D: return 'Z'; case 0x017E: return 'z';
        case 0x0131: return 'i'; case 0x0141: return 'L'; case 0x0142: return 'l';
        case 0x0100: case 0x0102: case 0x0104: return 'A'; case 0x0101: case 0x0103: case 0x0105: return 'a';
        case 0x0106: case 0x010C: return 'C'; case 0x0107: case 0x010D: return 'c';
        case 0x010E: return 'D'; case 0x010F: return 'd';
        case 0x0118: case 0x011A: return 'E'; case 0x0119: case 0x011B: return 'e';
        case 0x0143: case 0x0147: return 'N'; case 0x0144: case 0x0148: return 'n';
        case 0x0158: return 'R'; case 0x0159: return 'r';
        case 0x015A: case 0x0218: return 'S'; case 0x015B: case 0x0219: return 's';
        case 0x0164: case 0x021A: return 'T'; case 0x0165: case 0x021B: return 't';
        case 0x016E: return 'U'; case 0x016F: return 'u';
        case 0x0179: case 0x017B: return 'Z'; case 0x017A: case 0x017C: return 'z';
        case 0x2713: case 0x2714: return 'v'; case 0x2717: case 0x2718: case 0x2715: case 0x2716: return 'x';
        case 0x2605: case 0x2606: return '*';
        case 0x200B: case 0x200C: case 0x200D: case 0x200E: case 0x200F: case 0x202A: case 0x202B: case 0x202C: case 0x202D: case 0x202E:
        case 0x2060: case 0xFEFF: case 0xFE0E: case 0xFE0F: case 0x00AD:
            return -1;
        default: break;
    }
    if (cp >= 0x0300 && cp <= 0x036F) return -1;   /* Kombinationszeichen */
    if (cp >= 0x10000) return -1;                   /* Emoji u.a. */
    if (cp >= 0x2000 && cp <= 0x200A) return ' ';   /* Leerzeichen-Varianten */
    if (cp == 0x202F || cp == 0x205F || cp == 0x3000) return ' ';
    if (cp >= 0xE000 && cp <= 0xF8FF) return -1;    /* Symbolschriften (Icon-Fonts) */
    if (cp >= 0xFF01 && cp <= 0xFF5E) return (int)(cp - 0xFF01 + '!');   /* Vollbreite Zeichen */
    return '?';
}

/* UTF-8 -> Latin-1 an Ort und Stelle (Ergebnis nie laenger). Nur wenn der ganze Puffer gueltiges
 * UTF-8 ist und Mehrbytezeichen enthaelt; sonst unveraendert (dann ist es meist schon Latin-1). */
static int html_tag_an(const char* b, int i, int len, const char* name, int schliessend) {
    if (b[i] != '<') return 0;
    int j = i + 1;
    if (schliessend) { if (j >= len || b[j] != '/') return 0; j++; }
    for (int k = 0; name[k]; k++, j++) { if (j >= len) return 0; char c = b[j]; if (c >= 'A' && c <= 'Z') c = (char)(c + 32); if (c != name[k]) return 0; }
    if (j >= len) return 0;
    char e = b[j];
    return e == '>' || e == '/' || e == ' ' || e == '\t' || e == '\n' || e == '\r' || e == '\f';
}

/* Wie html_utf8_nach_latin1; skript = 1: der ganze Puffer ist JavaScript. Innerhalb von Skripten (auch <script> in HTML)
 * duerfen aus Nicht-ASCII-Zeichen keine Anfuehrungszeichen werden (typografische Anfuehrungszeichen wie die deutschen
 * im Text einer Zeichenkette wuerden sonst die Zeichenkette beenden und das Skript bricht mit einem Syntaxfehler ab): dort '?'. */
int html_utf8_nach_latin1_ex(char* b, int len, int skript) {
    int mehr = 0;
    for (int i = 0; i < len; ) {
        unsigned char c = (unsigned char)b[i];
        int n = c < 0x80 ? 0 : (c >= 0xC2 && c <= 0xDF) ? 1 : (c >= 0xE0 && c <= 0xEF) ? 2 : (c >= 0xF0 && c <= 0xF4) ? 3 : -1;
        if (n < 0 || i + n > len - 1) return len;   /* ungueltig oder abgeschnitten -> kein UTF-8 */
        for (int k = 1; k <= n; k++) if (((unsigned char)b[i + k] & 0xC0) != 0x80) return len;
        if (n) mehr = 1;
        i += n + 1;
    }
    if (!mehr) return len;
    int o = 0, im_skript = skript;
    for (int i = 0; i < len; ) {
        unsigned char c = (unsigned char)b[i];
        if (c == '<' && !skript) {
            if (!im_skript && html_tag_an(b, i, len, "script", 0)) im_skript = 1;
            else if (im_skript && html_tag_an(b, i, len, "script", 1)) im_skript = 0;
        }
        if (c < 0x80) { b[o++] = (char)c; i++; continue; }
        int n = c < 0xE0 ? 1 : c < 0xF0 ? 2 : 3;
        unsigned long cp = c & (n == 1 ? 0x1F : n == 2 ? 0x0F : 0x07);
        for (int k = 1; k <= n; k++) cp = (cp << 6) | ((unsigned char)b[i + k] & 0x3F);
        i += n + 1;
        int r = html_unicode_nach_latin1(cp);
        if (im_skript && (r == '"' || r == '\'' || r == '`' || r == '\\')) r = '?';
        if (r >= 0) b[o++] = (char)r;
    }
    b[o] = 0;
    return o;
}
int html_utf8_nach_latin1(char* b, int len) { return html_utf8_nach_latin1_ex(b, len, 0); }

/* Benannte Entities: HTML-4-Latin-1-Namen (Codepoint 160 + Index) und haeufige weitere */
static const char* const LATIN1_NAMEN[96] = {
    "nbsp","iexcl","cent","pound","curren","yen","brvbar","sect","uml","copy","ordf","laquo","not","shy","reg","macr",
    "deg","plusmn","sup2","sup3","acute","micro","para","middot","cedil","sup1","ordm","raquo","frac14","frac12","frac34","iquest",
    "Agrave","Aacute","Acirc","Atilde","Auml","Aring","AElig","Ccedil","Egrave","Eacute","Ecirc","Euml","Igrave","Iacute","Icirc","Iuml",
    "ETH","Ntilde","Ograve","Oacute","Ocirc","Otilde","Ouml","times","Oslash","Ugrave","Uacute","Ucirc","Uuml","Yacute","THORN","szlig",
    "agrave","aacute","acirc","atilde","auml","aring","aelig","ccedil","egrave","eacute","ecirc","euml","igrave","iacute","icirc","iuml",
    "eth","ntilde","ograve","oacute","ocirc","otilde","ouml","divide","oslash","ugrave","uacute","ucirc","uuml","yacute","thorn","yuml"
};
struct entity_eintrag { const char* name; unsigned short cp; };
static const struct entity_eintrag ENTITIES[] = {
    { "amp", '&' }, { "lt", '<' }, { "gt", '>' }, { "quot", '"' }, { "apos", '\'' },
    { "ndash", 0x2013 }, { "mdash", 0x2014 }, { "lsquo", 0x2018 }, { "rsquo", 0x2019 }, { "sbquo", 0x201A },
    { "ldquo", 0x201C }, { "rdquo", 0x201D }, { "bdquo", 0x201E }, { "dagger", 0x2020 }, { "Dagger", 0x2021 },
    { "bull", 0x2022 }, { "hellip", 0x2026 }, { "permil", 0x2030 }, { "lsaquo", 0x2039 }, { "rsaquo", 0x203A },
    { "euro", 0x20AC }, { "trade", 0x2122 }, { "larr", 0x2190 }, { "uarr", 0x2191 }, { "rarr", 0x2192 }, { "darr", 0x2193 },
    { "harr", 0x2194 }, { "minus", 0x2212 }, { "ensp", 0x2002 }, { "emsp", 0x2003 }, { "thinsp", 0x2009 },
    { "zwnj", 0x200C }, { "zwj", 0x200D }, { "lrm", 0x200E }, { "rlm", 0x200F }, { "hearts", 0x2665 },
    { "OElig", 0x152 }, { "oelig", 0x153 }, { "Scaron", 0x160 }, { "scaron", 0x161 }, { "Yuml", 0x178 }, { "fnof", 0x192 },
    { "circ", 0x2C6 }, { "tilde", 0x2DC }, { "infin", 0x221E }, { "ne", 0x2260 }, { "le", 0x2264 }, { "ge", 0x2265 },
    { "check", 0x2713 }, { "star", 0x2606 }, { "starf", 0x2605 }, { "rang", 0x203A }, { "lang", 0x2039 },
    { "lsqb", '[' }, { "rsqb", ']' }, { "lbrace", '{' }, { "rbrace", '}' }, { "lpar", '(' }, { "rpar", ')' }, { "comma", ',' },
    { "period", '.' }, { "colon", ':' }, { "semi", ';' }, { "excl", '!' }, { "quest", '?' }, { "num", '#' }, { "percnt", '%' },
    { "plus", '+' }, { "equals", '=' }, { "sol", '/' }, { "bsol", '\\' }, { "lowbar", '_' }, { "verbar", '|' }, { "vert", '|' },
    { "grave", '`' }, { "commat", '@' }, { "dollar", '$' }, { "ast", '*' }, { "hyphen", '-' }, { "NewLine", '\n' }, { "Tab", '\t' },
    { 0, 0 }
};

static int ist_alnum(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }

/* Legacy-Namen, die auch ohne ';' gelten (nur im Text, nicht in Attributen) */
static int entity_ohne_semikolon_ok(const char* name, int len) {
    static const char* const L[] = { "amp", "lt", "gt", "quot", "nbsp", "copy", "reg", "auml", "ouml", "uuml", "Auml", "Ouml", "Uuml", "szlig", "eacute", "egrave", "agrave", "middot", "laquo", "raquo", "deg", "times", "plusmn", "sect", "para", "micro", "cent", "pound", "yen", "frac12", 0 };
    for (int i = 0; L[i]; i++) { int l = (int)strlen(L[i]); if (l == len && memcmp(L[i], name, (size_t)len) == 0) return 1; }
    return 0;
}

/* Eine Entity nach dem '&' aufloesen. Gibt Codepoint (>=0) und verbrauchte Zeichen (*n) zurueck, sonst -1. */
static long entity_cp(const char* q, int rest, int text_modus, int* n) {
    if (rest <= 0) return -1;
    if (q[0] == '#') {
        int i = 1, hex = 0;
        if (i < rest && (q[i] == 'x' || q[i] == 'X')) { hex = 1; i++; }
        long wert = 0; int start = i;
        while (i < rest) {
            char c = q[i]; int d;
            if (c >= '0' && c <= '9') d = c - '0';
            else if (hex && c >= 'a' && c <= 'f') d = 10 + c - 'a';
            else if (hex && c >= 'A' && c <= 'F') d = 10 + c - 'A';
            else break;
            wert = wert * (hex ? 16 : 10) + d;
            if (wert > 0x10FFFF) wert = 0x110000;
            i++;
        }
        if (i == start) return -1;
        if (i < rest && q[i] == ';') i++;
        else if (!text_modus) return -1;
        if (wert == 0 || wert > 0x10FFFF) wert = 0xFFFD;
        if (wert >= 0x80 && wert <= 0x9F) {   /* Windows-1252-Zeichen */
            static const unsigned short W[32] = { 0x20AC, 0x81, 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021, 0x2C6, 0x2030, 0x160, 0x2039, 0x152, 0x8D, 0x17D, 0x8F,
                                                  0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x2DC, 0x2122, 0x161, 0x203A, 0x153, 0x9D, 0x17E, 0x178 };
            wert = W[wert - 0x80];
        }
        *n = i; return wert;
    }
    int len = 0;
    while (len < rest && len < 12 && ist_alnum(q[len])) len++;
    if (len == 0) return -1;
    int mit_semi = (len < rest && q[len] == ';');
    for (int l = len; l >= 2; l--) {
        int semi = (l == len) && mit_semi;
        if (!semi && !(text_modus && entity_ohne_semikolon_ok(q, l))) continue;
        if (!semi && text_modus && l == len && len < rest && q[len] == '=') continue;
        for (int k = 0; k < 96; k++) if ((int)strlen(LATIN1_NAMEN[k]) == l && memcmp(LATIN1_NAMEN[k], q, (size_t)l) == 0) { *n = l + (semi ? 1 : 0); return 160 + k; }
        for (int e = 0; ENTITIES[e].name; e++) if ((int)strlen(ENTITIES[e].name) == l && memcmp(ENTITIES[e].name, q, (size_t)l) == 0) { *n = l + (semi ? 1 : 0); return ENTITIES[e].cp; }
        if (!semi) break;
    }
    return -1;
}

/* Quelltext -> Text (UTF-8). modus 0: Textknoten (Entities), 1: Anzeige-Attribut (Entities nur mit ';'),
 * 2: Roh-Attribut (Entities nur mit ';'), 3: Rohtext unveraendert. Das Ergebnis ist nie laenger als die Eingabe
 * (die kuerzeste Entity "&lt" ist 3 Byte lang, ihr laengstes Ergebnis 4 Byte bei 8+ Byte Quelltext).
 * out braucht len + 1 Byte. Gibt die Laenge zurueck. */
static int text_dekodieren(const char* s, int len, char* out, int modus) {
    int o = 0;
    if (modus == 3) { memcpy(out, s, (size_t)len); out[len] = 0; return len; }
    for (int i = 0; i < len; ) {
        unsigned char c = (unsigned char)s[i];
        if (c == '&') {
            int n = 0; long cp = entity_cp(s + i + 1, len - i - 1, modus == 0, &n);
            if (cp >= 0) {
                i += 1 + n;
                o += utf8_schreiben((uint32_t)cp, out + o);
                continue;
            }
            out[o++] = '&'; i++; continue;
        }
        out[o++] = (char)c; i++;
    }
    out[o] = 0;
    return o;
}

/* ─── Attribut-Liste anhaengen (in Quellreihenfolge, erstes gleichnamiges gewinnt) ─── */
static int attr_anzeige(const char* n, int l) {
    return (l == 3 && !memcmp(n, "alt", 3)) || (l == 5 && !memcmp(n, "title", 5)) || (l == 5 && !memcmp(n, "value", 5)) ||
           (l == 11 && !memcmp(n, "placeholder", 11)) || (l == 5 && !memcmp(n, "label", 5)) || (l == 10 && !memcmp(n, "aria-label", 10));
}

static void attribut_anhaengen(struct dom_attribut** liste, const char* name, int name_len,
                               const char* wert, int wert_len) {
    struct dom_attribut** ende = liste;
    for (struct dom_attribut* a = *liste; a; a = a->naechstes) {
        int gleich = (int)strlen(a->name) == name_len;
        for (int i = 0; gleich && i < name_len; i++) if (a->name[i] != klein(name[i])) gleich = 0;
        if (gleich) return;
        ende = &a->naechstes;
    }
    struct dom_attribut* a = (struct dom_attribut*)kmalloc(sizeof(struct dom_attribut));
    if (!a) return;   /* Speicher knapp — Attribut faellt einfach weg, kein Absturz */

    a->name = (char*)kmalloc((size_t)name_len + 1);
    a->wert = (char*)kmalloc((size_t)wert_len + 1);
    if (!a->name || !a->wert) {
        if (a->name) kfree(a->name);
        if (a->wert) kfree(a->wert);
        kfree(a);
        return;
    }
    for (int i = 0; i < name_len; i++) a->name[i] = klein(name[i]);
    a->name[name_len] = 0;
    text_dekodieren(wert, wert_len, a->wert, attr_anzeige(a->name, name_len) ? 1 : 2);
    a->naechstes = 0;
    *ende = a;
}

const char* dom_attribut_holen(struct dom_node* element, const char* name) {
    if (!element) return 0;
    for (struct dom_attribut* a = element->attribute; a; a = a->naechstes) {
        if (cmp_ohne_gross(a->name, name) == 0) return a->wert;
    }
    return 0;
}

/* ─── Knoten-Erzeugung/Anhaengen ─── */
static struct dom_node* knoten_erzeugen(enum dom_node_typ typ) {
    /* Text- und Kommentarknoten ohne Stil-Feld (letztes Feld der Struktur), siehe html.h */
    size_t groesse = (typ == DOM_ELEMENT || typ == DOM_DOKUMENT) ? sizeof(struct dom_node) : (size_t)DOM_KNOTEN_KURZ;
    struct dom_node* n = (struct dom_node*)kmalloc(groesse);
    if (!n) return 0;
    memset(n, 0, groesse);
    n->typ = typ;
    n->bl = n->bl2 = -1;
    n->minc = n->maxc = -1;
    return n;
}

static void kind_anhaengen(struct dom_node* eltern, struct dom_node* kind) {
    kind->eltern = eltern;
    kind->naechstes_geschwister = 0;
    if (eltern->letztes_kind) {
        eltern->letztes_kind->naechstes_geschwister = kind;
    } else {
        eltern->erstes_kind = kind;
    }
    eltern->letztes_kind = kind;
}

/* Text anhaengen (modus siehe text_dekodieren). Zwei TEXT-Knoten direkt hintereinander werden vermieden, indem an
 * einen schon vorhandenen Text-Knoten drangehaengt wird. */
static void text_anhaengen_modus(struct dom_node* eltern, const char* start, int len, int modus) {
    if (len <= 0) return;
    char* puffer = (char*)kmalloc((size_t)len + 1);
    if (!puffer) return;
    int p = text_dekodieren(start, len, puffer, modus);
    if (p == 0) { kfree(puffer); return; }

    if (eltern->letztes_kind && eltern->letztes_kind->typ == DOM_TEXT) {
        struct dom_node* alt = eltern->letztes_kind;
        int alt_len = (int)strlen(alt->text);
        char* neu = (char*)kmalloc((size_t)(alt_len + p + 1));
        if (neu) {
            memcpy(neu, alt->text, (size_t)alt_len);
            memcpy(neu + alt_len, puffer, (size_t)p);
            neu[alt_len + p] = 0;
            kfree(alt->text);
            alt->text = neu;
        }
        kfree(puffer);
        return;
    }

    struct dom_node* t = knoten_erzeugen(DOM_TEXT);
    if (!t) { kfree(puffer); return; }
    t->text = puffer;
    kind_anhaengen(eltern, t);
}
static void text_anhaengen(struct dom_node* eltern, const char* start, int len) { text_anhaengen_modus(eltern, start, len, 0); }

/* ─── Der eigentliche Parser ───
 * Ein-Durchlauf, rekursions-frei ueber einen expliziten Eltern-Stapel. Bei Ueberlauf wird einfach nicht tiefer
 * verschachtelt, kein Absturz. */
#define DOM_STAPEL_MAX 400

struct html_parser_zustand {
    const char* s;      /* aktuelle Position im Eingabetext */
    struct dom_node* stapel[DOM_STAPEL_MAX];
    int stapel_tiefe;
};

static struct dom_node* stapel_oben(struct html_parser_zustand* z) {
    return z->stapel_tiefe > 0 ? z->stapel[z->stapel_tiefe - 1] : 0;
}

static void stapel_push(struct html_parser_zustand* z, struct dom_node* n) {
    if (z->stapel_tiefe < DOM_STAPEL_MAX) {
        z->stapel[z->stapel_tiefe++] = n;
    }
}

static int tag_in(const char* t, const char* const* liste) {
    for (int i = 0; liste[i]; i++) if (cmp_ohne_gross(t, liste[i]) == 0) return 1;
    return 0;
}

/* Grenzen, die ein End-Tag nicht ueberschreiten darf */
static const char* const GRENZEN[] = { "td", "th", "table", "caption", "object", "template", "html", "marquee", "applet", 0 };

/* Schliesst Elemente vom Stapel, bis (einschliesslich) eines mit passendem Tag-Namen gefunden und entfernt wurde.
 * Kein Treffer oder eine Grenze (Tabellenzelle ...) davor? Dann bleibt der Stapel unveraendert. */
static void stapel_schliessen_bis(struct html_parser_zustand* z, const char* tag) {
    int ist_grenze = tag_in(tag, GRENZEN);
    for (int i = z->stapel_tiefe - 1; i >= 1; i--) {
        if (cmp_ohne_gross(z->stapel[i]->tag, tag) == 0) {
            z->stapel_tiefe = i;
            return;
        }
        if (!ist_grenze && tag_in(z->stapel[i]->tag, GRENZEN)) return;
    }
}

/* Attribute eines Start-Tags parsen, z.B. `href="/x" class='a' disabled`.
 * *s zeigt beim Aufruf auf das erste Zeichen nach dem Tag-Namen,
 * beim Verlassen auf "/" (falls selbstschliessend markiert) oder ">". */
static struct dom_attribut* attribute_parsen(struct html_parser_zustand* z, int* selbst_schliessend) {
    struct dom_attribut* liste = 0;
    *selbst_schliessend = 0;
    for (;;) {
        while (ist_leerraum(*z->s)) z->s++;

        if (*z->s == 0) return liste;
        if (*z->s == '>' ) return liste;
        if (z->s[0] == '/' && z->s[1] == '>') {
            *selbst_schliessend = 1;
            z->s++;   /* auf '>' zeigen lassen, vom Aufrufer konsumiert */
            return liste;
        }
        if (*z->s == '/') { z->s++; continue; }

        const char* name_start = z->s;
        while (*z->s && !ist_leerraum(*z->s) && *z->s != '=' && *z->s != '>' &&
               !(z->s[0] == '/' && z->s[1] == '>')) {
            z->s++;
        }
        int name_len = (int)(z->s - name_start);
        if (name_len == 0) { z->s++; continue; }   /* Absicherung gegen Endlosschleife bei kaputtem Markup */

        while (ist_leerraum(*z->s)) z->s++;

        if (*z->s == '=') {
            z->s++;
            while (ist_leerraum(*z->s)) z->s++;

            const char* wert_start;
            int wert_len;
            if (*z->s == '"' || *z->s == '\'') {
                char anf = *z->s;
                z->s++;
                wert_start = z->s;
                while (*z->s && *z->s != anf) z->s++;
                wert_len = (int)(z->s - wert_start);
                if (*z->s == anf) z->s++;
            } else {
                wert_start = z->s;
                while (*z->s && !ist_leerraum(*z->s) && *z->s != '>') z->s++;
                wert_len = (int)(z->s - wert_start);
            }
            attribut_anhaengen(&liste, name_start, name_len, wert_start, wert_len);
        } else {
            /* Attribut ohne Wert, z.B. "disabled" — als leerer String gespeichert. */
            attribut_anhaengen(&liste, name_start, name_len, "", 0);
        }
    }
}

/* Liest Rohtext bis zum passenden End-Tag, OHNE ihn als HTML zu interpretieren.
 * modus 3 = unveraendert (script, style), 0 = Text mit Entities (textarea, title). */
static void rohtext_lesen(struct html_parser_zustand* z, const char* tag, struct dom_node* eltern, int modus) {
    const char* start = z->s;
    char such_muster[DOM_TAG_MAX + 3];
    int p = 0;
    such_muster[p++] = '<'; such_muster[p++] = '/';
    for (int i = 0; tag[i] && p < (int)sizeof(such_muster) - 1; i++) such_muster[p++] = klein(tag[i]);
    such_muster[p] = 0;
    int muster_len = p;

    while (*z->s) {
        if (z->s[0] == '<' && z->s[1] == '/') {
            int treffer = 1;
            for (int i = 0; i < muster_len; i++) {
                if (klein(z->s[i]) != such_muster[i]) { treffer = 0; break; }
            }
            if (treffer) {
                char nach = z->s[muster_len];
                if (nach == '>' || nach == '/' || ist_leerraum(nach) || nach == 0) break;
            }
        }
        z->s++;
    }

    int len = (int)(z->s - start);
    if (len > 0 && html_xml_modus) {   /* XHTML: <![CDATA[ ... ]]> in <style>/<script> ist nur Verpackung */
        const char* a = start; const char* e = start + len;
        while (a < e && ist_leerraum(*a)) a++;
        if (e - a >= 9 && !memcmp(a, "<![CDATA[", 9)) {
            const char* b = e; while (b > a && ist_leerraum(b[-1])) b--;
            if (b - a >= 12 && !memcmp(b - 3, "]]>", 3)) { text_anhaengen_modus(eltern, a + 9, (int)(b - 3 - (a + 9)), modus); len = 0; }
        }
    }
    if (len > 0) {
        if (modus == 0 && start[0] == '\n') { start++; len--; }    /* erster Zeilenumbruch nach <textarea> zaehlt nicht */
        text_anhaengen_modus(eltern, start, len, modus);
    }

    /* Passendes End-Tag ueberspringen, falls vorhanden. */
    if (*z->s) {
        while (*z->s && *z->s != '>') z->s++;
        if (*z->s == '>') z->s++;
    }
}

static const char* const BLOCK_ENDET_P[] = {
    "address", "article", "aside", "blockquote", "center", "details", "dialog", "dir", "div", "dl", "fieldset", "figcaption", "figure", "footer",
    "form", "h1", "h2", "h3", "h4", "h5", "h6", "header", "hgroup", "hr", "main", "menu", "nav", "ol", "p", "pre", "section", "table", "ul",
    "li", "dd", "dt", "summary", "listing", "xmp", "optgroup", 0
};
static const char* const KOPF_TAGS[] = { "title", "meta", "link", "script", "style", "base", "noscript", "template", "bgsound", "basefont", 0 };
static const char* const TABELLEN_ABSCHN[] = { "tbody", "thead", "tfoot", 0 };
static const char* const UEBERSCHRIFTEN[] = { "h1", "h2", "h3", "h4", "h5", "h6", 0 };

/* Implizite Schliessungen aus der HTML5-Verarbeitung (die haeufigsten Faelle): <li> ohne </li>, <p> ohne </p>,
 * Tabellenzeilen/-zellen, <option>, <dt>/<dd>, ein noch offenes <head> usw. */
static void implizit_schliessen_falls_noetig(struct html_parser_zustand* z, const char* neuer_tag) {
    for (int runde = 0; runde < 8; runde++) {
        struct dom_node* oben = stapel_oben(z);
        if (!oben || oben->typ != DOM_ELEMENT) return;
        const char* t = oben->tag;
        int schliessen = 0;
        if (!cmp_ohne_gross(t, "p")) schliessen = tag_in(neuer_tag, BLOCK_ENDET_P);
        else if (!cmp_ohne_gross(t, "li")) schliessen = !cmp_ohne_gross(neuer_tag, "li");
        else if (!cmp_ohne_gross(t, "dt") || !cmp_ohne_gross(t, "dd")) schliessen = !cmp_ohne_gross(neuer_tag, "dt") || !cmp_ohne_gross(neuer_tag, "dd");
        else if (!cmp_ohne_gross(t, "option")) schliessen = !cmp_ohne_gross(neuer_tag, "option") || !cmp_ohne_gross(neuer_tag, "optgroup");
        else if (!cmp_ohne_gross(t, "optgroup")) schliessen = !cmp_ohne_gross(neuer_tag, "optgroup");
        else if (!cmp_ohne_gross(t, "td") || !cmp_ohne_gross(t, "th"))
            schliessen = !cmp_ohne_gross(neuer_tag, "td") || !cmp_ohne_gross(neuer_tag, "th") || !cmp_ohne_gross(neuer_tag, "tr") || tag_in(neuer_tag, TABELLEN_ABSCHN);
        else if (!cmp_ohne_gross(t, "tr")) schliessen = !cmp_ohne_gross(neuer_tag, "tr") || tag_in(neuer_tag, TABELLEN_ABSCHN);
        else if (tag_in(t, TABELLEN_ABSCHN)) schliessen = tag_in(neuer_tag, TABELLEN_ABSCHN);
        else if (!cmp_ohne_gross(t, "caption")) schliessen = !cmp_ohne_gross(neuer_tag, "tr") || tag_in(neuer_tag, TABELLEN_ABSCHN) || !cmp_ohne_gross(neuer_tag, "td") || !cmp_ohne_gross(neuer_tag, "th") || !cmp_ohne_gross(neuer_tag, "colgroup");
        else if (!cmp_ohne_gross(t, "colgroup")) schliessen = cmp_ohne_gross(neuer_tag, "col") != 0;
        else if (tag_in(t, UEBERSCHRIFTEN)) schliessen = tag_in(neuer_tag, UEBERSCHRIFTEN);
        else if (!cmp_ohne_gross(t, "a")) schliessen = !cmp_ohne_gross(neuer_tag, "a");
        else if (!cmp_ohne_gross(t, "button")) schliessen = !cmp_ohne_gross(neuer_tag, "button");
        else if (!cmp_ohne_gross(t, "head")) schliessen = !tag_in(neuer_tag, KOPF_TAGS) && cmp_ohne_gross(neuer_tag, "head") != 0;
        if (!schliessen) return;
        z->stapel_tiefe--;
    }
}

static int im_fremdbereich(struct html_parser_zustand* z) {
    for (int i = z->stapel_tiefe - 1; i >= 1; i--)
        if (!cmp_ohne_gross(z->stapel[i]->tag, "svg") || !cmp_ohne_gross(z->stapel[i]->tag, "math")) return 1;
    return 0;
}

struct dom_node* html_parsen(const char* text) {
    if (!text) return 0;

    struct dom_node* wurzel = knoten_erzeugen(DOM_DOKUMENT);
    if (!wurzel) return 0;

    struct html_parser_zustand* zp = (struct html_parser_zustand*)kmalloc(sizeof *zp);
    if (!zp) { kfree(wurzel); return 0; }
    struct html_parser_zustand* Z = zp;
    Z->s = text;
    Z->stapel_tiefe = 0;
    stapel_push(Z, wurzel);

    while (*Z->s) {
        bg_hoeflich();
        if (Z->s[0] == '<') {
            /* Kommentar: <!-- ... --> */
            if (Z->s[1] == '!' && Z->s[2] == '-' && Z->s[3] == '-') {
                Z->s += 4;
                const char* start = Z->s;
                while (*Z->s && !(Z->s[0] == '-' && Z->s[1] == '-' && Z->s[2] == '>')) Z->s++;
                int len = (int)(Z->s - start);
                struct dom_node* k = knoten_erzeugen(DOM_KOMMENTAR);
                if (k) {
                    k->text = (char*)kmalloc((size_t)len + 1);
                    if (k->text) { memcpy(k->text, start, (size_t)len); k->text[len] = 0; }
                    kind_anhaengen(stapel_oben(Z), k);
                }
                if (*Z->s) Z->s += 3;   /* "-->" ueberspringen */
                continue;
            }

            /* <![CDATA[ ... ]]> (in SVG) : Inhalt als Text */
            if (Z->s[1] == '!' && Z->s[2] == '[') {
                while (*Z->s && !(Z->s[0] == ']' && Z->s[1] == ']' && Z->s[2] == '>')) Z->s++;
                if (*Z->s) Z->s += 3;
                continue;
            }

            /* Doctype/sonstige "<!...>"- und "<?...>"-Deklarationen — ignorieren. */
            if (Z->s[1] == '!' || Z->s[1] == '?') {
                while (*Z->s && *Z->s != '>') Z->s++;
                if (*Z->s) Z->s++;
                continue;
            }

            /* End-Tag: </tag> */
            if (Z->s[1] == '/') {
                if (!((Z->s[2] >= 'a' && Z->s[2] <= 'z') || (Z->s[2] >= 'A' && Z->s[2] <= 'Z'))) {
                    /* "</" ohne Namen: bis '>' als Kommentar verwerfen */
                    while (*Z->s && *Z->s != '>') Z->s++;
                    if (*Z->s) Z->s++;
                    continue;
                }
                Z->s += 2;
                const char* name_start = Z->s;
                while (*Z->s && *Z->s != '>' && !ist_leerraum(*Z->s) && *Z->s != '/') Z->s++;
                int name_len = (int)(Z->s - name_start);
                while (*Z->s && *Z->s != '>') Z->s++;   /* ueberzaehligen Leerraum/kaputtes Markup ueberspringen */
                if (*Z->s) Z->s++;   /* '>' */

                if (name_len > 0) {
                    char tag[DOM_TAG_MAX];
                    int n = name_len < DOM_TAG_MAX - 1 ? name_len : DOM_TAG_MAX - 1;
                    for (int i = 0; i < n; i++) tag[i] = klein(name_start[i]);
                    tag[n] = 0;
                    if (!cmp_ohne_gross(tag, "br")) {
                        struct dom_node* br = knoten_erzeugen(DOM_ELEMENT);
                        if (br) { kopiere_klein(br->tag, "br", DOM_TAG_MAX); kind_anhaengen(stapel_oben(Z), br); }
                    } else if (!cmp_ohne_gross(tag, "p")) {
                        /* </p> ohne offenes <p> erzeugt ein leeres <p> */
                        int offen = 0;
                        for (int i = Z->stapel_tiefe - 1; i >= 1; i--) { if (!cmp_ohne_gross(Z->stapel[i]->tag, "p")) { offen = 1; break; } if (tag_in(Z->stapel[i]->tag, GRENZEN)) break; }
                        if (offen) stapel_schliessen_bis(Z, tag);
                        else { struct dom_node* pe = knoten_erzeugen(DOM_ELEMENT); if (pe) { kopiere_klein(pe->tag, "p", DOM_TAG_MAX); kind_anhaengen(stapel_oben(Z), pe); } }
                    } else {
                        stapel_schliessen_bis(Z, tag);
                    }
                }
                continue;
            }

            /* Start-Tag: <tag attr="wert" ...> oder <tag .../> */
            if ((Z->s[1] >= 'a' && Z->s[1] <= 'z') || (Z->s[1] >= 'A' && Z->s[1] <= 'Z')) {
                Z->s++;
                const char* name_start = Z->s;
                while (*Z->s && !ist_leerraum(*Z->s) && *Z->s != '>' &&
                       !(Z->s[0] == '/' && Z->s[1] == '>')) {
                    Z->s++;
                }
                int name_len = (int)(Z->s - name_start);
                if (name_len <= 0) {
                    text_anhaengen(stapel_oben(Z), "<", 1);
                    continue;
                }
                /* Lange Namen (Custom Elements) werden gekuerzt; Start- und Ende-Tag werden gleich gekuerzt. */
                if (name_len > DOM_TAG_MAX - 1) name_len = DOM_TAG_MAX - 1;

                char tag[DOM_TAG_MAX];
                int n = name_len;
                for (int i = 0; i < n; i++) tag[i] = klein(name_start[i]);
                tag[n] = 0;

                int selbst_schliessend = 0;
                struct dom_attribut* attribute = attribute_parsen(Z, &selbst_schliessend);

                if (*Z->s == '>') Z->s++;

                implizit_schliessen_falls_noetig(Z, tag);

                /* <td>/<th> direkt in <table>/<tbody>: Tabellenzeile ergaenzen (wie HTML5) */
                if (!cmp_ohne_gross(tag, "td") || !cmp_ohne_gross(tag, "th")) {
                    struct dom_node* ob = stapel_oben(Z);
                    if (ob && ob->typ == DOM_ELEMENT && (!cmp_ohne_gross(ob->tag, "table") || tag_in(ob->tag, TABELLEN_ABSCHN))) {
                        struct dom_node* tr = knoten_erzeugen(DOM_ELEMENT);
                        if (tr) { kopiere_klein(tr->tag, "tr", DOM_TAG_MAX); kind_anhaengen(ob, tr); stapel_push(Z, tr); }
                    }
                }

                struct dom_node* elem = knoten_erzeugen(DOM_ELEMENT);
                if (!elem) continue;
                kopiere_klein(elem->tag, tag, DOM_TAG_MAX);
                elem->attribute = attribute;
                kind_anhaengen(stapel_oben(Z), elem);

                if (ist_rohtext_tag(tag)) {
                    rohtext_lesen(Z, tag, elem, 3);
                } else if (!cmp_ohne_gross(tag, "textarea") || !cmp_ohne_gross(tag, "title")) {
                    if (!selbst_schliessend) rohtext_lesen(Z, tag, elem, 0);
                } else if (ist_void_tag(tag)) {
                    /* Void-Element: nie auf den Stapel */
                } else if (selbst_schliessend && (html_xml_modus || im_fremdbereich(Z) || !cmp_ohne_gross(tag, "svg") || !cmp_ohne_gross(tag, "math"))) {
                    /* "<path .../>" in SVG/MathML: geschlossen */
                } else {
                    /* in HTML bleibt auch "<div/>" offen (der Schraegstrich wird ignoriert) */
                    stapel_push(Z, elem);
                }
                continue;
            }

            /* "<" ohne gueltigen Tag-Namen danach — als woertliches Zeichen behandeln. */
            text_anhaengen(stapel_oben(Z), "<", 1);
            Z->s++;
            continue;
        }

        /* Text bis zum naechsten "<" */
        const char* start = Z->s;
        while (*Z->s && *Z->s != '<') Z->s++;
        text_anhaengen(stapel_oben(Z), start, (int)(Z->s - start));
    }

    kfree(zp);
    return wurzel;
}

/* ─── Dokumentgeruest ergaenzen ─── */
static struct dom_node* kind_mit_tag(struct dom_node* eltern, const char* tag) {
    for (struct dom_node* k = eltern->erstes_kind; k; k = k->naechstes_geschwister)
        if (k->typ == DOM_ELEMENT && !cmp_ohne_gross(k->tag, tag)) return k;
    return 0;
}

static void kind_loesen(struct dom_node* eltern, struct dom_node* kind) {
    struct dom_node* v = 0;
    for (struct dom_node* k = eltern->erstes_kind; k; v = k, k = k->naechstes_geschwister) {
        if (k != kind) continue;
        if (v) v->naechstes_geschwister = k->naechstes_geschwister; else eltern->erstes_kind = k->naechstes_geschwister;
        if (eltern->letztes_kind == k) eltern->letztes_kind = v;
        k->naechstes_geschwister = 0;
        return;
    }
}

static int nur_leerraum(struct dom_node* k) {
    if (k->typ == DOM_KOMMENTAR) return 1;
    if (k->typ != DOM_TEXT) return 0;
    for (const char* s = k->text; s && *s; s++) if (!ist_leerraum(*s)) return 0;
    return 1;
}

int html_xml_modus = 0;   /* XHTML (application/xhtml+xml, .xht/.xhtml): "<div/>" ist geschlossen wie in XML */
int html_xml_url(const char* u) {
    if (!u) return 0;
    int n = 0; while (u[n] && u[n] != '?' && u[n] != '#') n++;
    if (n >= 4 && klein(u[n - 4]) == '.' && klein(u[n - 3]) == 'x' && klein(u[n - 2]) == 'h' && klein(u[n - 1]) == 't') return 1;
    if (n >= 6 && klein(u[n - 6]) == '.' && klein(u[n - 5]) == 'x' && klein(u[n - 4]) == 'h' && klein(u[n - 3]) == 't' && klein(u[n - 2]) == 'm' && klein(u[n - 1]) == 'l') return 1;
    return 0;
}

struct dom_node* html_dokument_parsen(const char* text) {
    struct dom_node* doc = html_parsen(text);
    if (!doc) return 0;
    struct dom_node* html = kind_mit_tag(doc, "html");
    if (!html) {
        html = knoten_erzeugen(DOM_ELEMENT);
        if (!html) return doc;
        kopiere_klein(html->tag, "html", DOM_TAG_MAX);
        /* alle Kinder des Dokuments unter <html> */
        html->erstes_kind = doc->erstes_kind; html->letztes_kind = doc->letztes_kind;
        for (struct dom_node* k = html->erstes_kind; k; k = k->naechstes_geschwister) k->eltern = html;
        doc->erstes_kind = doc->letztes_kind = 0;
        kind_anhaengen(doc, html);
    } else {
        /* Inhalt neben <html> (z.B. nach </html>) hinein verschieben */
        for (struct dom_node* k = doc->erstes_kind; k; ) {
            struct dom_node* nx = k->naechstes_geschwister;
            if (k != html && !(k->typ == DOM_KOMMENTAR) && !nur_leerraum(k)) { kind_loesen(doc, k); kind_anhaengen(html, k); }
            k = nx;
        }
    }
    struct dom_node* head = kind_mit_tag(html, "head");
    struct dom_node* body = kind_mit_tag(html, "body");
    if (!body) {
        body = knoten_erzeugen(DOM_ELEMENT);
        if (!body) return doc;
        kopiere_klein(body->tag, "body", DOM_TAG_MAX);
        if (!head) {
            head = knoten_erzeugen(DOM_ELEMENT);
            if (head) {
                kopiere_klein(head->tag, "head", DOM_TAG_MAX);
                /* fuehrende Kopf-Elemente in den Kopf */
                struct dom_node* k = html->erstes_kind;
                while (k) {
                    struct dom_node* nx = k->naechstes_geschwister;
                    if (nur_leerraum(k) || (k->typ == DOM_ELEMENT && tag_in(k->tag, KOPF_TAGS))) { kind_loesen(html, k); kind_anhaengen(head, k); k = nx; }
                    else break;
                }
                /* <head> an den Anfang von <html> */
                head->naechstes_geschwister = html->erstes_kind; head->eltern = html;
                html->erstes_kind = head; if (!html->letztes_kind) html->letztes_kind = head;
            }
        }
        /* Rest in <body> */
        struct dom_node* k = html->erstes_kind;
        while (k) {
            struct dom_node* nx = k->naechstes_geschwister;
            if (k != head) { kind_loesen(html, k); kind_anhaengen(body, k); }
            k = nx;
        }
        kind_anhaengen(html, body);
    }
    return doc;
}

static void ibox_freigeben(struct ibox* b) {
    while (b) { struct ibox* n = b->naechstes; kfree(b); b = n; }
}

void (*html_schatten_haken)(struct dom_node* wurzel) = 0;   /* js: ein Schattenbaum (Frame-Inhalt) wird gleich freigegeben */
void html_baum_freigeben(struct dom_node* knoten) {
    if (!knoten) return;
    if (knoten->typ == DOM_ELEMENT) css_zustand_vergessen(knoten);
    if (knoten->bild) { browserbild_freigeben(knoten->bild); knoten->bild = 0; }
    if (knoten->bgbild) { browserbild_freigeben(knoten->bgbild); knoten->bgbild = 0; }
    if (knoten->typ == DOM_TEXT) render_highlight_knoten_frei(knoten);
    if (knoten->curbild) { browserbild_freigeben(knoten->curbild); knoten->curbild = 0; }
    if (knoten->cvz) { if (gl_knoten_frei) gl_knoten_frei(knoten); cv_knoten_frei(knoten); }
    if (knoten->anim) anim_knoten_frei(knoten);
    if ((knoten->sflag & SF_HOST) && knoten->shadow) { struct dom_node* r = knoten->shadow; knoten->shadow = 0; r->shadow = 0; if (html_schatten_haken) html_schatten_haken(r); html_baum_freigeben(r); }
    if (knoten->sflag & SF_ROOT) { if (knoten->ssheet) css_stylesheet_freigeben((struct css_stylesheet*)knoten->ssheet); knoten->ssheet = 0; if (knoten->sadopt) kfree(knoten->sadopt); knoten->sadopt = 0; }
    if (knoten->svgz) svg_knoten_frei(knoten);
    if (knoten->svgcss) { kfree(knoten->svgcss); knoten->svgcss = 0; }
    if (knoten->br) { kfree(knoten->br); knoten->br = 0; knoten->br_n = 0; }

    struct dom_node* kind = knoten->erstes_kind;
    while (kind) {
        struct dom_node* naechstes = kind->naechstes_geschwister;
        html_baum_freigeben(kind);
        kind = naechstes;
    }
    if (knoten->before) { knoten->before->eltern = 0; html_baum_freigeben(knoten->before); knoten->before = 0; }
    if (knoten->after) { knoten->after->eltern = 0; html_baum_freigeben(knoten->after); knoten->after = 0; }
    if (knoten->senk) { knoten->senk->eltern = 0; html_baum_freigeben(knoten->senk); knoten->senk = 0; }

    struct dom_attribut* a = knoten->attribute;
    while (a) {
        struct dom_attribut* naechstes = a->naechstes;
        kfree(a->name);
        kfree(a->wert);
        kfree(a);
        a = naechstes;
    }

    struct text_fragment* f = knoten->fragmente;
    while (f) {
        struct text_fragment* naechstes = f->naechstes;
        kfree(f);
        f = naechstes;
    }
    ibox_freigeben(knoten->ibox);

    if (knoten->form) { if (knoten->form->wert) kfree(knoten->form->wert); kfree(knoten->form); knoten->form = 0; }
    if (knoten->text) kfree(knoten->text);
    kfree(knoten);
}

void html_baum_ausgeben(struct dom_node* knoten, int tiefe) {
    if (!knoten) return;

    for (int i = 0; i < tiefe; i++) console_print("  ");

    switch (knoten->typ) {
        case DOM_DOKUMENT:
            console_print("#dokument\n");
            break;
        case DOM_ELEMENT:
            console_print("<");
            console_print(knoten->tag);
            for (struct dom_attribut* a = knoten->attribute; a; a = a->naechstes) {
                console_print(" ");
                console_print(a->name);
                console_print("=\"");
                console_print(a->wert);
                console_print("\"");
            }
            console_print(">\n");
            break;
        case DOM_TEXT:
            console_print("\"");
            console_print(knoten->text ? knoten->text : "");
            console_print("\"\n");
            break;
        case DOM_KOMMENTAR:
            console_print("<!--");
            console_print(knoten->text ? knoten->text : "");
            console_print("-->\n");
            break;
    }

    for (struct dom_node* k = knoten->erstes_kind; k; k = k->naechstes_geschwister) {
        html_baum_ausgeben(k, tiefe + 1);
    }
}
