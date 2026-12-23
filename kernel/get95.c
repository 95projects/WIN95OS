/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* 95get - Paketverwaltung fuer die Eingabeaufforderung (Nov 2026), angelehnt an winget.
 *
 *   95get suche [text]          Programme der Quelle (installierbare Pakete und portable Programme)
 *   95get zeige <name>          Angaben zu einem Programm
 *   95get install <name>        Paket: nach C:\Pakete laden, dann den Installer oeffnen
 *                               portables Programm (.ELF): nach C:\Programme laden - fertig
 *   95get entfernen <name>      Paket: Fenster "Programm entfernen"; portabel: Datei aus C:\Programme loeschen
 *   95get liste                 was installiert ist (Pakete und portable Programme)
 *   95get aktualisieren [alle]  neuere Fassungen zeigen / alle laden
 *   95get quelle [ordner|url]   Quelle zeigen oder setzen ("quelle update" = wieder die Update-Quelle)
 *
 * Nichts davon ist neu gebaut, alles kommt aus vorhandenen Teilen:
 *  - Quelle = die Update-Quelle (Ordner oder http(s)-Adresse, update_quelle.c). Darin liegt neben UPDATE.DAT ein Katalog
 *    KATALOG.DAT im selben Format: jede Datei unter Pakete\ und Programme\ mit Groesse, CRC32 und Versionsnummer, alle
 *    Programme statt nur der geaenderten (tools/erstelle_update.py schreibt ihn mit). Fehlt er, gilt UPDATE.DAT.
 *  - Echtheit = KATALOG.SIG (Format und Pruefung wie UPDATE.SIG, update_signatur.c): signierte SHA-256 je Datei. Ohne gueltige
 *    Signatur laedt 95get nur mit dem Zusatz "unsigniert" (wie "update einspielen").
 *  - Laden, Pruefen (Groesse, CRC32, SHA-256), Austauschen und Eintrag im System-Manifest = update_anwenden() fuer genau
 *    diese eine Datei. Die Systempruefung kennt die Datei danach.
 *  - Installieren = der vorhandene Installer (paket_dialog_oeffnen): er zeigt Rechte und fragt, fuer wen. Der Nutzer hat das
 *    letzte Wort; 95get installiert kein Paket still.
 *  - Entfernen = paket_entfernen_dialog_b (fragt nach den Daten).
 */
#include <stdint.h>
#include "string.h"
#include "vfs.h"
#include "heap.h"
#include "manifest.h"
#include "update.h"
#include "update_quelle.h"
#include "update_signatur.h"
#include "paket.h"
#include "wm.h"
#include "widgets.h"
#include "framebuffer.h"
#include "sprache.h"

extern void shell_ausgabe(const char* t);
extern void shell_ausgabe_zeile(const char* t);
extern void programm_software_aktualisieren(void);
/* Ausgabe: normal in die Eingabeaufforderung. Das Fenster "Paketquelle" (unten) leitet sie fuer die Dauer eines Befehls
 * in seine Meldungszeilen um - dieselben Befehle, nur eine andere Anzeige. */
static void (*aus_a)(const char*) = shell_ausgabe;
static void (*aus_z)(const char*) = shell_ausgabe_zeile;
#define A aus_a
#define Z aus_z
/* Laenge einer 95get-Quelle (eigene Einstellung 95GET.CFG). Laenger als die Update-Quelle (64), damit auch
 * Adressen wie https://raw.githubusercontent.com/<konto>/<projekt>/main passen; Grenze der Netz-Quelle: 96. */
#define GET95_QUELLE_MAX 96

#define CFG_PFAD "C:\\WIN95OS\\95GET.CFG"

/* ─── kleine Hilfen ─── */
static char gross(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
static int gleich_ci(const char* a, const char* b) { while (*a && *b) { if (gross(*a) != gross(*b)) return 0; a++; b++; } return *a == *b; }
static int beginnt_ci(const char* s, const char* p) { while (*p) { if (gross(*s) != gross(*p)) return 0; s++; p++; } return 1; }
static int enthaelt_ci(const char* s, const char* t) {
    if (!t[0]) return 1;
    for (; *s; s++) if (beginnt_ci(s, t)) return 1;
    return 0;
}
static void zahl_text(uint64_t v, char* o) {
    char r[24]; int n = 0;
    if (!v) r[n++] = '0';
    while (v && n < 20) { r[n++] = (char)('0' + v % 10); v /= 10; }
    int p = 0; while (n) o[p++] = r[--n]; o[p] = 0;
}
static void zahl(uint64_t v) { char o[24]; zahl_text(v, o); A(o); }
/* Versionsnummer: erstelle_update.py nimmt die Unix-Zeit des Updates -> als Datum JJJJ-MM-TT zeigen; 1 = Stand der Installation */
static void version_text(uint32_t v, char* o) {
    if (v < 1000000000u) { zahl_text(v, o); return; }
    int64_t z = (int64_t)(v / 86400u) + 719468;   /* Tage -> Kalenderdatum (Verfahren von H. Hinnant) */
    int64_t era = z / 146097, doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = yoe + era * 400, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    int64_t d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2) y++;
    o[0] = (char)('0' + y / 1000 % 10); o[1] = (char)('0' + y / 100 % 10); o[2] = (char)('0' + y / 10 % 10); o[3] = (char)('0' + y % 10);
    o[4] = '-'; o[5] = (char)('0' + m / 10); o[6] = (char)('0' + m % 10); o[7] = '-'; o[8] = (char)('0' + d / 10); o[9] = (char)('0' + d % 10); o[10] = 0;
}
static void version(uint32_t v) { char o[16]; version_text(v, o); A(o); }
static void groesse(uint32_t b) {
    if (b >= 1024u * 1024u) { zahl(b / (1024u * 1024u)); A(","); zahl((b % (1024u * 1024u)) * 10 / (1024u * 1024u)); A(" MB"); }
    else { zahl((b + 1023) / 1024); A(" KB"); }
}
static void spalte(const char* t, int breite) {
    char b[48]; int n = 0;
    while (t[n] && n < breite && n < 47) { b[n] = t[n]; n++; }
    while (n < breite && n < 47) b[n++] = ' ';
    b[n] = 0; A(b);
}

/* ─── Katalog ─── */
enum { ART_PAKET = 0, ART_PORTABEL = 1 };
struct eintrag {
    const struct manifest_eintrag* m;
    int art;
    char name[40];         /* Dateiname ohne Endung, z. B. "VM" */
    char datei[48];        /* Dateiname, z. B. "VM.PKG" */
    char ziel[64];         /* C:\Pakete\VM.PKG bzw. C:\Programme\NOTEPAD.ELF */
};
#define KAT_MAX 256
struct katalog {
    struct update_quelle q;
    struct manifest* um;          /* UPDATE.DAT der Quelle */
    struct manifest* sm;          /* System-Manifest */
    struct update_signatur* sig;
    int n;
    struct eintrag e[KAT_MAX];
    char quelle_text[GET95_QUELLE_MAX];
    int katalog;                  /* 1 = KATALOG.DAT, 0 = nur UPDATE.DAT */
    char qname[24];               /* Name der Quelle (Quellenliste) */
    int qart;                     /* QA_STANDARD / QA_EIGENE / QA_FREMD */
};


/* ─── Mehrere Quellen, je Quelle ein eigener Schluessel (Dez 2026, "Weg 3") ───
 *
 * Quellenliste = (1) die Standardquelle 95projects (GitHub, fest eingebaut, geprueft mit dem im System eingebauten Zertifikat),
 * (2) die bisherige Einstellung "eigene" (95GET.CFG) bzw. die Update-Quelle, ebenfalls mit dem eingebauten Zertifikat,
 * (3) Quellen, die der Nutzer selbst hinzufuegt: Name + Adresse + oeffentlicher Schluessel (PEM) des Herausgebers.
 * Zu (3): C:\WIN95OS\QUELLEN.CFG (Zeilen "quelle|NAME|ADRESSE" und "aus|NAME") und je Quelle C:\WIN95OS\QUELLEN\NAME.PEM.
 * Eine Quelle gilt nur dann als bestaetigt, wenn ihre Signatur zu IHREM Schluessel passt - nie zum Schluessel einer anderen Quelle.
 * Das Hinzufuegen entscheidet allein der Nutzer; der Fingerabdruck wird angezeigt, damit er ihn mit dem des Herausgebers vergleichen kann. */
#define QU_MAX 10
#define QU_NAME_MAX 20
#define QUELLEN_CFG "C:\\WIN95OS\\QUELLEN.CFG"
#define QUELLEN_ORDNER "C:\\WIN95OS\\QUELLEN"
#define STANDARD_NAME "95projects"
#define STANDARD_URL "https://raw.githubusercontent.com/95Projects/WIN95OS-Pakete/main"
enum { QA_STANDARD = 0, QA_EIGENE = 1, QA_FREMD = 2 };
struct quelle { char name[QU_NAME_MAX]; char adresse[GET95_QUELLE_MAX]; int art; int an; };

static void kopie(char* d, const char* s, int max) { int i = 0; while (s && s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }

/* ganze kleine Datei lesen; Rueckgabe Laenge oder -1 */
static int datei_lesen(const char* pfad, char* buf, int max) {
    int fd = vfs_open(pfad);
    if (fd < 0) return -1;
    int n = vfs_read(fd, buf, (size_t)(max - 1));
    vfs_close(fd);
    if (n < 0) return -1;
    buf[n] = 0;
    return n;
}
static int datei_schreiben(const char* pfad, const char* t, int n) {
    vfs_delete(pfad);
    if (vfs_create(pfad) != 0) return -1;
    int fd = vfs_open(pfad);
    if (fd < 0) return -1;
    int r = n ? vfs_write(fd, t, (size_t)n) : 0;
    vfs_close(fd);
    return r < 0 ? -1 : 0;
}

static char cfg_puffer[4096];
static int cfg_zeilen(int (*fn)(const char* z, int l, void* ctx), void* ctx) {
    int n = datei_lesen(QUELLEN_CFG, cfg_puffer, sizeof cfg_puffer);
    if (n <= 0) return 0;
    int a = 0, tot = 0;
    for (int i = 0; i <= n; i++) {
        if (i == n || cfg_puffer[i] == '\n') {
            int l = i - a; if (l && cfg_puffer[a + l - 1] == '\r') l--;
            if (l > 0) { tot += fn(cfg_puffer + a, l, ctx); }
            a = i + 1;
        }
    }
    return tot;
}
static int zeile_ist(const char* z, int l, const char* art, const char* name) {   /* "art|name" oder "art|name|..." */
    int al = strlen(art), nl = strlen(name);
    if (l < al + 1 + nl || memcmp(z, art, (uint32_t)al) != 0 || z[al] != '|') return 0;
    for (int i = 0; i < nl; i++) if (gross(z[al + 1 + i]) != gross(name[i])) return 0;
    return l == al + 1 + nl || z[al + 1 + nl] == '|';
}
static int ist_aus_cb(const char* z, int l, void* c) { return zeile_ist(z, l, "aus", (const char*)c); }
static int ist_aus(const char* name) { return cfg_zeilen(ist_aus_cb, (void*)name) > 0; }

struct qlese { struct quelle* q; int n; int max; };
static int quelle_cb(const char* z, int l, void* c) {
    struct qlese* ql = (struct qlese*)c;
    if (l < 8 || memcmp(z, "quelle|", 7) != 0 || ql->n >= ql->max) return 0;
    int a = 7, b = a; while (b < l && z[b] != '|') b++;
    if (b >= l || b - a < 1 || b - a >= QU_NAME_MAX || l - b - 1 < 1 || l - b - 1 >= GET95_QUELLE_MAX) return 0;
    struct quelle* q = &ql->q[ql->n++];
    memcpy(q->name, z + a, (uint32_t)(b - a)); q->name[b - a] = 0;
    memcpy(q->adresse, z + b + 1, (uint32_t)(l - b - 1)); q->adresse[l - b - 1] = 0;
    q->art = QA_FREMD;
    return 0;
}

/* Quelle: eigene Einstellung (95GET.CFG) oder die Update-Quelle; 0 = keine, 1 = eigene, 2 = Update-Quelle */
static int quelle_lesen(char* out, int max);

static int quellen_lesen(struct quelle* q, int max) {
    int n = 0;
    kopie(q[n].name, STANDARD_NAME, QU_NAME_MAX); kopie(q[n].adresse, STANDARD_URL, GET95_QUELLE_MAX); q[n].art = QA_STANDARD; n++;
    char l[GET95_QUELLE_MAX];
    int a = quelle_lesen(l, sizeof l);
    if (a) { kopie(q[n].name, a == 1 ? "eigene" : "update", QU_NAME_MAX); kopie(q[n].adresse, l, GET95_QUELLE_MAX); q[n].art = QA_EIGENE; n++; }
    struct qlese ql = { q + n, 0, max - n };
    cfg_zeilen(quelle_cb, &ql);
    n += ql.n;
    for (int i = 0; i < n; i++) q[i].an = !ist_aus(q[i].name);
    return n;
}
static int quelle_index(const struct quelle* q, int n, const char* name) {
    for (int i = 0; i < n; i++) if (gleich_ci(q[i].name, name)) return i;
    return -1;
}

static void pem_pfad(const char* name, char* out) {
    int p = 0; const char* b = QUELLEN_ORDNER "\\";
    while (*b) out[p++] = *b++;
    for (int i = 0; name[i] && p < 60; i++) out[p++] = gross(name[i]);
    memcpy(out + p, ".PEM", 5);
}
static char pem_puffer[8200];
/* Fingerabdruck des Schluessels der Quelle; 0 = keiner lesbar */
static int quelle_fp(const struct quelle* q, char* fp, int max) {
    fp[0] = 0;
    if (q->art != QA_FREMD) return update_schluessel_fingerabdruck(fp, max);
    char pf[80]; pem_pfad(q->name, pf);
    int n = datei_lesen(pf, pem_puffer, sizeof pem_puffer);
    return n > 0 && update_schluessel_pem_pruefen(pem_puffer, (uint32_t)n, fp, max) == 0;
}

/* Aenderung an QUELLEN.CFG: Zeilen der Art "quelle" bzw. "aus" zum Namen entfernen, dann "neu" anhaengen */
static int cfg_aendern(const char* name, int quelle_weg, int aus_weg, const char* neu) {
    static char aus[4096]; int p = 0;
    int n = datei_lesen(QUELLEN_CFG, cfg_puffer, sizeof cfg_puffer);
    if (n < 0) n = 0;
    int a = 0;
    for (int i = 0; i <= n; i++) {
        if (i == n || cfg_puffer[i] == '\n') {
            int l = i - a; if (l && cfg_puffer[a + l - 1] == '\r') l--;
            int weg = (quelle_weg && zeile_ist(cfg_puffer + a, l, "quelle", name)) || (aus_weg && zeile_ist(cfg_puffer + a, l, "aus", name));
            if (l > 0 && !weg && p + l + 1 < (int)sizeof aus) { memcpy(aus + p, cfg_puffer + a, (uint32_t)l); p += l; aus[p++] = '\n'; }
            a = i + 1;
        }
    }
    int nl = neu ? strlen(neu) : 0;
    if (nl && p + nl + 1 < (int)sizeof aus) { memcpy(aus + p, neu, (uint32_t)nl); p += nl; aus[p++] = '\n'; }
    if (!vfs_exists("C:\\WIN95OS")) vfs_mkdir("C:\\WIN95OS");
    return datei_schreiben(QUELLEN_CFG, aus, p);
}

static int name_gueltig(const char* n) {
    int l = strlen(n);
    if (l < 1 || l > 16) return 0;
    for (int i = 0; i < l; i++) { char c = n[i]; if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return 0; }
    static const char* res[] = { "eigene", "update", "hinzufuegen", "entfernen", "aus", "an", "alle", "liste", 0 };
    for (int i = 0; res[i]; i++) if (gleich_ci(n, res[i])) return 0;
    return 1;
}

/* "NAME:rest" -> Index der Quelle, rest hinter dem Doppelpunkt; ohne Praefix -1 (rest = arg); unbekannter Name -2 */
static int praefix(const struct quelle* q, int n, const char* arg, const char** rest) {
    *rest = arg;
    const char* c = arg; while (*c && *c != ':') c++;
    if (*c != ':' || c == arg || c - arg >= QU_NAME_MAX) return -1;
    char nm[QU_NAME_MAX]; int l = (int)(c - arg); memcpy(nm, arg, (uint32_t)l); nm[l] = 0;
    int i = quelle_index(q, n, nm);
    if (i < 0) { A("Unbekannte Quelle: "); Z(nm); return -2; }
    *rest = c + 1;
    return i;
}

/* Quelle: eigene Einstellung (95GET.CFG) oder die Update-Quelle */
static int quelle_lesen(char* out, int max) {
    out[0] = 0;
    int fd = vfs_open(CFG_PFAD);
    if (fd >= 0) {
        int n = vfs_read(fd, out, (size_t)(max - 1));
        vfs_close(fd);
        if (n < 0) n = 0;
        out[n] = 0;
        for (int i = 0; out[i]; i++) if (out[i] == '\r' || out[i] == '\n') { out[i] = 0; break; }
        if (out[0]) return 1;
    }
    struct update_einstellungen e;
    update_einstellungen_laden(&e);
    int i = 0; while (e.quellordner[i] && i < max - 1) { out[i] = e.quellordner[i]; i++; }
    out[i] = 0;
    return out[0] ? 2 : 0;
}

static void katalog_frei(struct katalog* k) {
    if (!k) return;
    if (k->um) kfree(k->um);
    if (k->sm) kfree(k->sm);
    if (k->sig) kfree(k->sig);
    kfree(k);
}

/* rel = "Pakete\X.PKG" / "Programme\X.ELF" (Gross/klein egal) -> Eintrag ausfuellen; 0 = gehoert nicht in den Katalog */
static int eintrag_aus_pfad(const struct manifest_eintrag* m, struct eintrag* e) {
    const char* p = m->pfad;
    int art;
    if (beginnt_ci(p, "PAKETE\\")) { art = ART_PAKET; p += 7; }
    else if (beginnt_ci(p, "PROGRAMME\\")) { art = ART_PORTABEL; p += 10; }
    else return 0;
    for (const char* c = p; *c; c++) if (*c == '\\') return 0;   /* nur direkt im Ordner */
    int l = strlen(p);
    if (l < 5 || l >= (int)sizeof e->datei) return 0;
    if (!gleich_ci(p + l - 4, art == ART_PAKET ? ".PKG" : ".ELF")) return 0;
    e->m = m; e->art = art;
    for (int i = 0; i <= l; i++) e->datei[i] = gross(p[i]);
    for (int i = 0; i < l - 4 && i < (int)sizeof e->name - 1; i++) { e->name[i] = e->datei[i]; e->name[i + 1] = 0; }
    const char* basis = art == ART_PAKET ? "C:\\Pakete\\" : "C:\\Programme\\";
    int b = strlen(basis);
    memcpy(e->ziel, basis, (uint32_t)b); memcpy(e->ziel + b, e->datei, (uint32_t)l + 1);
    return 1;
}

static struct katalog* katalog_laden(int still, const struct quelle* qe) {
    struct katalog* k = (struct katalog*)kmalloc(sizeof(struct katalog));
    if (!k) { Z("Zu wenig Speicher."); return 0; }
    memset(k, 0, sizeof *k);
    kopie(k->quelle_text, qe->adresse, sizeof k->quelle_text);
    kopie(k->qname, qe->name, sizeof k->qname);
    k->qart = qe->art;
    const char* qt = k->quelle_text;
    int netz = beginnt_ci(qt, "http://") || beginnt_ci(qt, "https://");
    if ((netz ? update_quelle_netzwerk_einrichten(&k->q, qt) : update_quelle_lokal_einrichten(&k->q, qt)) != 0) {
        A("Quelle nicht erreichbar: "); Z(qt); katalog_frei(k); return 0;
    }
    k->um = (struct manifest*)kmalloc(sizeof(struct manifest));
    k->sm = (struct manifest*)kmalloc(sizeof(struct manifest));
    k->sig = (struct update_signatur*)kmalloc(sizeof(struct update_signatur));
    char* st = (char*)kmalloc(UPDATE_SIG_MAX_GROESSE);
    if (!k->um || !k->sm || !k->sig || !st) { Z("Zu wenig Speicher."); if (st) kfree(st); katalog_frei(k); return 0; }
    if (!still) { A("Quelle "); A(qe->name); A(": "); Z(qt); }
    update_quelle_katalog();   /* KATALOG.DAT/.SIG: alle Programme der Quelle */
    k->katalog = 1;
    if (k->q.manifest_laden(k->q.kontext, k->um) != 0) {
        /* aeltere Quelle ohne Katalog: das Update-Verzeichnis nennt nur die zuletzt geaenderten Programme */
        if ((netz ? update_quelle_netzwerk_einrichten(&k->q, qt) : update_quelle_lokal_einrichten(&k->q, qt)) != 0 ||
            k->q.manifest_laden(k->q.kontext, k->um) != 0) {
            Z("In der Quelle liegt kein gueltiges Verzeichnis (KATALOG.DAT oder UPDATE.DAT)."); kfree(st); katalog_frei(k); return 0;
        }
        k->katalog = 0;
        if (!still) Z("(kein KATALOG.DAT in der Quelle: es zeigt nur, was das letzte Update geaendert hat)");
    }
    if (manifest_laden(k->sm) != 0) memset(k->sm, 0, sizeof(struct manifest));   /* ohne System-Manifest: alles gilt als nicht vorhanden */
    int n = k->q.signatur_laden ? k->q.signatur_laden(k->q.kontext, st, UPDATE_SIG_MAX_GROESSE) : -1;
    if (qe->art == QA_FREMD) {   /* eigener Schluessel dieser Quelle */
        char pf[80]; pem_pfad(qe->name, pf);
        int pl = datei_lesen(pf, pem_puffer, sizeof pem_puffer);
        update_signatur_pruefen_schluessel(n > 0 ? st : 0, n > 0 ? (uint32_t)n : 0, k->um, k->sig, pl > 0 ? pem_puffer : 0, pl > 0 ? (uint32_t)pl : 0);
    } else update_signatur_pruefen(n > 0 ? st : 0, n > 0 ? (uint32_t)n : 0, k->um, k->sig);
    kfree(st);
    for (uint32_t i = 0; i < k->um->eintrag_anzahl && k->n < KAT_MAX; i++)
        if (eintrag_aus_pfad(&k->um->eintraege[i], &k->e[k->n])) k->n++;
    return k;
}

static const struct manifest_eintrag* sys_eintrag(const struct katalog* k, const char* pfad) {
    for (uint32_t i = 0; i < k->sm->eintrag_anzahl; i++) if (gleich_ci(k->sm->eintraege[i].pfad, pfad)) return &k->sm->eintraege[i];
    return 0;
}

/* Kopf einer .PKG lesen: Name= und Version= (fuer "installiert?" und die Anzeige) */
static int pkg_kopf(const char* pfad, char* name, int nmax, char* ver, int vmax, char* beschr, int bmax) {
    name[0] = 0; if (ver) ver[0] = 0; if (beschr) beschr[0] = 0;
    int fd = vfs_open(pfad);
    if (fd < 0) return 0;
    uint8_t kopf[64];
    int r = vfs_read(fd, kopf, 64);
    if (r != 64 || memcmp(kopf, "W95PKG1", 8) != 0) { vfs_close(fd); return 0; }
    uint32_t ml = (uint32_t)kopf[16] | ((uint32_t)kopf[17] << 8) | ((uint32_t)kopf[18] << 16) | ((uint32_t)kopf[19] << 24);
    if (ml > 8192) ml = 8192;
    char* t = (char*)kmalloc(ml + 1);
    if (!t) { vfs_close(fd); return 0; }
    int g = vfs_read(fd, t, ml);
    vfs_close(fd);
    if (g < 0) g = 0;
    t[g] = 0;
    for (char* z = t; *z; ) {
        char* e = z; while (*e && *e != '\n') e++;
        char sp = *e; *e = 0;
        int l = (int)(e - z); if (l && z[l - 1] == '\r') z[l - 1] = 0;
        char* ziel = 0; int max = 0; int vl = 0;
        if (beginnt_ci(z, "Name=")) { ziel = name; max = nmax; vl = 5; }
        else if (ver && beginnt_ci(z, "Version=")) { ziel = ver; max = vmax; vl = 8; }
        else if (beschr && beginnt_ci(z, "Beschreibung=")) { ziel = beschr; max = bmax; vl = 13; }
        if (ziel) { int i = 0; while (z[vl + i] && i < max - 1) { ziel[i] = z[vl + i]; i++; } ziel[i] = 0; }
        *e = sp; z = *e ? e + 1 : e;
    }
    kfree(t);
    return name[0] != 0;
}

/* Ist das Paket (Name= aus der .PKG) installiert? Rueckgabe Bereich+1 (1 alle, 2 Benutzer) oder 0 */
static int paket_installiert(const char* paketname) {
    static paket_prog l[PAKET_MAX];
    int n = paket_programme(l, PAKET_MAX);
    for (int i = 0; i < n; i++) if (gleich_ci(l[i].paket, paketname)) return (int)l[i].bereich + 1;
    return 0;
}

/* Zustand eines Katalogeintrags auf diesem Rechner: 0 fehlt, 1 vorhanden (aktuell), 2 vorhanden, neuere Fassung in der Quelle.
 * Pakete: "vorhanden" heisst installiert (die .PKG allein in C:\Pakete zaehlt nicht). */
static int zustand(const struct katalog* k, const struct eintrag* e) {
    if (e->art == ART_PAKET) {
        char nm[40];
        if (!pkg_kopf(e->ziel, nm, sizeof nm, 0, 0, 0, 0) || !paket_installiert(nm)) return 0;
    } else if (!vfs_exists(e->ziel)) return 0;
    /* Gleicher Inhalt laut System-Manifest (Groesse + CRC32) = aktuell. Sonst entscheidet die Versionsnummer: im Katalog tragen
     * unveraenderte Dateien Version 1, geaenderte die des Updates. Eine selbst kopierte Datei (nicht im Manifest) gilt als
     * aktuell, wenn die Groesse stimmt. */
    const struct manifest_eintrag* s = sys_eintrag(k, e->m->pfad);
    if (s) return (s->crc32 == e->m->crc32 && s->groesse == e->m->groesse) || s->version >= e->m->version ? 1 : 2;
    struct vfs_dirent d;
    return vfs_stat(e->ziel, &d) == 0 && d.size == e->m->groesse ? 1 : 2;
}

/* Name -> Eintrag. Erlaubt "VM", "vm.pkg", "notepad.elf". Mehrdeutig (VM.PKG und VM.ELF): -2 */
static int finden(const struct katalog* k, const char* name) {
    int treffer = -1;
    for (int i = 0; i < k->n; i++) {
        if (gleich_ci(k->e[i].datei, name)) return i;
        if (gleich_ci(k->e[i].name, name)) { if (treffer >= 0) return -2; treffer = i; }
    }
    return treffer;
}

/* Zustand der Signatur in Worten - mit dem Namen der Datei, um die es geht (KATALOG.SIG oder UPDATE.SIG) */
static const char* sig_text(const struct katalog* k) {
    const char* sig = k->katalog ? "KATALOG.SIG" : "UPDATE.SIG";
    const char* dat = k->katalog ? "KATALOG.DAT" : "UPDATE.DAT";
    static char t[96]; int n = 0;
    const char* a; const char* b = ""; const char* c = "";
    switch (k->sig->zustand) {
        case USIG_OK:              a = "Signatur geprueft"; break;
        case USIG_FEHLT:           a = "nicht signiert (keine "; b = sig; c = " in der Quelle)"; break;
        case USIG_FORMAT:          b = sig; a = ""; c = " ist unlesbar"; break;
        case USIG_FALSCH:          a = k->qart == QA_FREMD ? "Signatur passt nicht zum Schluessel dieser Quelle" : "Signatur passt nicht zum eingebauten Pruefschluessel"; break;
        case USIG_KEIN_SCHLUESSEL: if (k->qart == QA_FREMD) { a = "Schluesseldatei dieser Quelle fehlt oder ist unlesbar"; break; } return update_signatur_text(k->sig->zustand);
        case USIG_MANIFEST_ANDERS: b = dat; a = ""; c = " passt nicht zur Signatur"; break;
        default:                   return update_signatur_text(k->sig->zustand);   /* z. B. kein Pruefschluessel eingebaut */
    }
    for (const char* p = a; *p && n < 94; p++) t[n++] = *p;
    for (const char* p = b; *p && n < 94; p++) t[n++] = *p;
    for (const char* p = c; *p && n < 94; p++) t[n++] = *p;
    t[n] = 0;
    return t;
}

static int signatur_ok(const struct katalog* k, int unsigniert) {
    if (k->sig->zustand == USIG_OK) return 1;
    A("Herkunft nicht bestaetigt: "); Z(sig_text(k));
    if (unsigniert) { Z(aus_z == shell_ausgabe_zeile ? "Wird trotzdem geladen (Zusatz \"unsigniert\")." : "Wird trotzdem geladen (Haekchen gesetzt)."); return 1; }
    if (aus_z == shell_ausgabe_zeile) Z("Nicht geladen. Mit dem Zusatz \"unsigniert\" trotzdem laden.");
    else Z("Nicht geladen. Mit dem Haekchen \"Auch ohne gueltige Signatur laden\" trotzdem laden.");
    return 0;
}

/* Eine Datei aus der Quelle holen (pruefen, austauschen, Manifest nachziehen). 1 = ok */
static int holen(struct katalog* k, const struct eintrag* e) {
    if (e->art == ART_PAKET && !vfs_exists("C:\\Pakete")) vfs_mkdir("C:\\Pakete");
    if (e->art == ART_PORTABEL && !vfs_exists("C:\\Programme")) vfs_mkdir("C:\\Programme");
    A("Lade "); A(e->datei); A(" ("); groesse(e->m->groesse); Z(") ...");
    const char* pf[1] = { e->m->pfad };
    int gut = update_anwenden(&k->q, k->um, pf, 1, k->sm, k->sig);
    if (gut != 1) {
        Z("Fehlgeschlagen: die Datei kam nicht vollstaendig an oder passt nicht zu ihrer Pruefsumme. Nichts wurde veraendert.");
        return 0;
    }
    manifest_speichern(k->sm);
    A("Geprueft und gespeichert: "); Z(e->ziel);
    return 1;
}

/* ─── Befehle ─── */
static void art_text(const struct eintrag* e) { A(e->art == ART_PAKET ? "Paket    " : "Portabel "); }

static void suche_in(struct katalog* k, const char* text) {
    int n = 0;
    Z("Name            Art      Version     Groesse   Zustand");
    for (int i = 0; i < k->n; i++) {
        struct eintrag* e = &k->e[i];
        if (!enthaelt_ci(e->name, text)) continue;
        spalte(e->name, 16); art_text(e);
        char t[24];
        version_text(e->m->version, t); spalte(t, 12);
        uint32_t kb = (e->m->groesse + 1023) / 1024; int mb = kb >= 10240;
        zahl_text(mb ? (kb + 512) / 1024 : kb, t);
        { int l = strlen(t); memcpy(t + l, mb ? " MB" : " KB", 4); }
        spalte(t, 10);
        int z = zustand(k, e);
        Z(z == 0 ? "-" : z == 1 ? (e->art == ART_PAKET ? "installiert" : "vorhanden") : "neuere Fassung");
        n++;
    }
    if (!n) Z(text[0] ? "Nichts gefunden." : "Die Quelle enthaelt keine Programme (Pakete\\*.PKG, Programme\\*.ELF).");
    else { zahl((uint64_t)n); Z(" Programm(e)."); }
    if (k->sig->zustand != USIG_OK) { A("Hinweis: Katalog "); Z(sig_text(k)); }
}
static void cmd_suche(const char* arg) {
    struct quelle q[QU_MAX]; int n = quellen_lesen(q, QU_MAX);
    const char* text; int pi = praefix(q, n, arg, &text);
    if (pi == -2) return;
    for (int i = 0; i < n; i++) {
        if (pi >= 0 ? i != pi : !q[i].an) continue;
        struct katalog* k = katalog_laden(0, &q[i]);
        if (!k) continue;
        suche_in(k, text);
        katalog_frei(k);
    }
}

/* Name (ggf. "QUELLE:name") in den Quellen suchen. Mit Praefix nur dort, sonst in allen eingeschalteten Quellen; der Name muss
 * eindeutig sein. Rueckgabe: Katalog der Fundstelle (vom Aufrufer freizugeben), *idx = Eintrag; 0 = nichts/mehrdeutig (Meldung ist ausgegeben) */
static struct katalog* katalog_fuer_name(const char* arg, int* idx) {
    struct quelle q[QU_MAX]; int n = quellen_lesen(q, QU_MAX);
    const char* name; int pi = praefix(q, n, arg, &name);
    if (pi == -2) return 0;
    struct katalog* best = 0; int bi = -1, treffer = 0; char namen[120], erste[QU_NAME_MAX]; namen[0] = 0; erste[0] = 0;
    for (int s = 0; s < n; s++) {
        if (pi >= 0 ? s != pi : !q[s].an) continue;
        struct katalog* k = katalog_laden(1, &q[s]);
        if (!k) continue;
        int i = finden(k, name);
        if (i == -2) { Z("Mehrdeutig: es gibt ein Paket und ein portables Programm dieses Namens. Bitte mit Endung, z. B. NAME.PKG."); katalog_frei(k); if (best) katalog_frei(best); return 0; }
        if (i < 0) { katalog_frei(k); continue; }
        treffer++;
        { int l = strlen(namen); if (l) { namen[l++] = ','; namen[l++] = ' '; } kopie(namen + l, q[s].name, (int)sizeof namen - l); }
        if (!best) { best = k; bi = i; kopie(erste, q[s].name, QU_NAME_MAX); } else katalog_frei(k);
    }
    if (treffer > 1) {
        A("In mehreren Quellen vorhanden: "); Z(namen);
        A("Eine waehlen mit QUELLE:name, z. B. "); A(erste); A(":"); Z(name);
        katalog_frei(best); return 0;
    }
    if (!treffer) { A("Nicht in der Quelle: "); A(name); Z(" (95get suche zeigt, was es gibt)"); return 0; }
    *idx = bi;
    return best;
}

static void cmd_zeige(const char* name) {
    if (!name[0]) { Z("Syntax: 95get zeige [quelle:]<name>"); return; }
    int i; struct katalog* k = katalog_fuer_name(name, &i);
    if (!k) return;
    struct eintrag* e = &k->e[i];
    A("Quelle:    "); Z(k->qname);
    A("Name:      "); Z(e->name);
    A("Art:       "); Z(e->art == ART_PAKET ? "installierbares Paket (.PKG)" : "portables Programm (.ELF)");
    A("Version:   "); version(e->m->version); Z(e->m->version == 1 ? " (Stand der Installation)" : "");
    A("Groesse:   "); groesse(e->m->groesse); Z("");
    A("Ziel:      "); Z(e->ziel);
    const struct update_sig_eintrag* se = k->sig->zustand == USIG_OK ? update_signatur_eintrag(k->sig, e->m->pfad) : 0;
    A("Signatur:  "); Z(se ? "signiert (SHA-256 in der Signaturdatei der Quelle)" : sig_text(k));
    if (e->art == ART_PAKET && vfs_exists(e->ziel)) {
        char nm[40], v[24], b[128];
        if (pkg_kopf(e->ziel, nm, sizeof nm, v, sizeof v, b, sizeof b)) {
            A("Paket:     "); A(nm); if (v[0]) { A(" "); A(v); } Z("");
            if (b[0]) { A("           "); Z(b); }
        }
    }
    int z = zustand(k, e);
    A("Zustand:   "); Z(z == 0 ? "nicht vorhanden" : z == 1 ? (e->art == ART_PAKET ? "installiert" : "vorhanden") : "neuere Fassung in der Quelle");
    katalog_frei(k);
}

static void cmd_install(const char* name, int unsigniert) {
    if (!name[0]) { Z("Syntax: 95get install [quelle:]<name> [unsigniert]"); return; }
    int i; struct katalog* k = katalog_fuer_name(name, &i);
    if (!k) return;
    struct eintrag* e = &k->e[i];
    A("Quelle: "); Z(k->qname);
    /* schon da und aktuell? Dann nicht neu laden */
    const struct manifest_eintrag* s = sys_eintrag(k, e->m->pfad);
    struct vfs_dirent d;
    int aktuell = vfs_exists(e->ziel) && s && s->crc32 == e->m->crc32 && vfs_stat(e->ziel, &d) == 0 && d.size == e->m->groesse;
    if (!aktuell) {
        if (!signatur_ok(k, unsigniert)) { katalog_frei(k); return; }
        if (!holen(k, e)) { katalog_frei(k); return; }
    } else { A("Schon aktuell vorhanden: "); Z(e->ziel); }
    if (e->art == ART_PAKET) {
        Z("Der Installer ist geoeffnet: dort Rechte ansehen, waehlen fuer wen, und installieren.");
        paket_dialog_oeffnen(e->ziel);
    } else {
        programm_software_aktualisieren();
        A("Fertig. Start > Programme > Portable Programme, oder in der Eingabeaufforderung: run "); Z(e->ziel);
    }
    katalog_frei(k);
}

/* Portables Programm aus dem System-Manifest austragen (sonst meldete die Systempruefung es als fehlend) */
static void manifest_austragen(const char* pfad_ohne_c) {
    struct manifest* sm = (struct manifest*)kmalloc(sizeof(struct manifest));
    if (!sm) return;
    if (manifest_laden(sm) == 0) {
        for (uint32_t i = 0; i < sm->eintrag_anzahl; i++) if (gleich_ci(sm->eintraege[i].pfad, pfad_ohne_c)) {
            sm->eintraege[i] = sm->eintraege[sm->eintrag_anzahl - 1];
            sm->eintrag_anzahl--;
            manifest_speichern(sm);
            break;
        }
    }
    kfree(sm);
}

static void cmd_entfernen(const char* name) {
    if (!name[0]) { Z("Syntax: 95get entfernen <name>"); return; }
    /* 1. installiertes Paket (Paketname oder Anzeigename) */
    static paket_prog l[PAKET_MAX];
    int n = paket_programme(l, PAKET_MAX);
    char nm[48]; int ln = strlen(name);
    if (ln >= (int)sizeof nm) ln = (int)sizeof nm - 1;
    memcpy(nm, name, (uint32_t)ln); nm[ln] = 0;
    if (ln > 4 && gleich_ci(nm + ln - 4, ".PKG")) nm[ln - 4] = 0;
    int portabel_gewuenscht = ln > 4 && gleich_ci(nm + ln - 4, ".ELF");
    if (!portabel_gewuenscht) {
        for (int i = 0; i < n; i++) if (gleich_ci(l[i].paket, nm) || gleich_ci(l[i].titel, nm)) {
            Z("Das Fenster \"Programm entfernen\" ist geoeffnet (dort: Daten behalten oder loeschen).");
            paket_entfernen_dialog_b(l[i].paket, (int)l[i].bereich);
            return;
        }
        /* Paketdatei C:\Pakete\<NAME>.PKG -> Name= */
        char pk[80] = "C:\\Pakete\\"; int p = 10;
        for (int i = 0; nm[i] && p < 70; i++) pk[p++] = nm[i];
        memcpy(pk + p, ".PKG", 5);
        char pn[40];
        if (pkg_kopf(pk, pn, sizeof pn, 0, 0, 0, 0)) {
            int b = paket_installiert(pn);
            if (b) {
                Z("Das Fenster \"Programm entfernen\" ist geoeffnet (dort: Daten behalten oder loeschen).");
                paket_entfernen_dialog_b(pn, b - 1);
                return;
            }
        }
    }
    /* 2. portables Programm C:\Programme\<NAME>.ELF */
    char el[80] = "C:\\Programme\\"; int p = 13;
    for (int i = 0; nm[i] && p < 70; i++) el[p++] = nm[i];
    if (!portabel_gewuenscht) { memcpy(el + p, ".ELF", 5); } else el[p] = 0;
    if (vfs_exists(el)) {
        if (vfs_delete(el) != 0) { A("Konnte nicht loeschen: "); Z(el); return; }
        manifest_austragen(el + 3);
        programm_software_aktualisieren();
        A("Geloescht: "); Z(el);
        return;
    }
    A("Nicht installiert: "); Z(name);
}

static void cmd_liste(void) {
    static paket_prog l[PAKET_MAX];
    int n = paket_programme(l, PAKET_MAX);
    Z("Installierte Pakete:");
    int z = 0;
    for (int i = 0; i < n; i++) {
        int doppelt = 0;
        for (int j = 0; j < i; j++) if (gleich_ci(l[j].paket, l[i].paket) && l[j].bereich == l[i].bereich) doppelt = 1;
        if (doppelt) continue;
        A("  "); spalte(l[i].paket, 24); spalte(l[i].version, 12);
        Z(l[i].bereich == PAKET_BEREICH_BENUTZER ? "nur aktueller Benutzer" : "alle Benutzer");
        z++;
    }
    if (!z) Z("  (keine)");
    Z("Portable Programme (C:\\Programme):");
    int d = vfs_opendir("C:\\Programme");
    z = 0;
    if (d >= 0) {
        struct vfs_dirent e;
        while (vfs_readdir(d, &e) == 0) {
            int l2 = strlen(e.name);
            if (l2 < 5 || !gleich_ci(e.name + l2 - 4, ".ELF")) continue;
            A("  "); spalte(e.name, 24); groesse(e.size); Z("");
            z++;
        }
        vfs_closedir(d);
    }
    if (!z) Z("  (keine)");
}

static void aktualisieren_in(struct katalog* k, int alle, int unsigniert) {
    int idx[KAT_MAX], n = 0;
    for (int i = 0; i < k->n; i++) if (zustand(k, &k->e[i]) == 2) idx[n++] = i;
    if (!n) { Z("Alles aktuell."); return; }
    Z("Neuere Fassungen:");
    for (int j = 0; j < n; j++) {
        struct eintrag* e = &k->e[idx[j]];
        const struct manifest_eintrag* s = sys_eintrag(k, e->m->pfad);
        A("  "); spalte(e->name, 16); art_text(e); if (s) version(s->version); else A("?"); A(" -> "); version(e->m->version); Z("");
    }
    if (!alle) { Z("Laden mit: 95get aktualisieren alle   (einzeln: 95get install <name>)"); return; }
    if (!signatur_ok(k, unsigniert)) { return; }
    int gut = 0, pakete = 0;
    for (int j = 0; j < n; j++) {
        struct eintrag* e = &k->e[idx[j]];
        if (!holen(k, e)) continue;
        gut++;
        if (e->art == ART_PAKET) { paket_dialog_oeffnen(e->ziel); pakete++; }
    }
    programm_software_aktualisieren();
    zahl((uint64_t)gut); A(" von "); zahl((uint64_t)n); Z(" geladen.");
    if (pakete) Z("Fuer jedes Paket ist der Installer geoeffnet: er zeigt alte und neue Version und ersetzt die Programmdateien; die Daten bleiben.");
}

static void cmd_aktualisieren(int alle, int unsigniert, int nur_quelle) {
    struct quelle q[QU_MAX]; int n = quellen_lesen(q, QU_MAX);
    for (int i = 0; i < n; i++) {
        if (nur_quelle >= 0 ? i != nur_quelle : !q[i].an) continue;
        struct katalog* k = katalog_laden(0, &q[i]);
        if (!k) continue;
        aktualisieren_in(k, alle, unsigniert);
        katalog_frei(k);
    }
}

/* Quelle hinzufuegen: Name, Adresse, Schluesseldatei (PEM). 1 = hinzugefuegt */
static int quelle_hinzufuegen(const char* name, const char* adresse, const char* schluesseldatei) {
    struct quelle q[QU_MAX]; int n = quellen_lesen(q, QU_MAX);
    if (!name[0] || !adresse[0] || !schluesseldatei[0]) { Z("Syntax: 95get quelle hinzufuegen <name> <adresse|ordner> <schluesseldatei.pem>"); return 0; }
    if (!name_gueltig(name)) { Z("Ungueltiger Name: erlaubt sind 1 bis 16 Zeichen A-Z, 0-9, _ und -; die Namen eigene, update, hinzufuegen, entfernen, aus, an, alle, liste sind belegt."); return 0; }
    if (quelle_index(q, n, name) >= 0) { A("Eine Quelle mit diesem Namen gibt es schon: "); Z(name); return 0; }
    if (n >= QU_MAX) { Z("Es sind schon zehn Quellen eingetragen; erst eine entfernen."); return 0; }
    int netz = beginnt_ci(adresse, "http://") || beginnt_ci(adresse, "https://");
    if (!netz && !vfs_exists(adresse)) { A("Ordner nicht gefunden: "); Z(adresse); return 0; }
    if (strlen(adresse) >= GET95_QUELLE_MAX) { Z("Adresse zu lang (hoechstens 95 Zeichen)."); return 0; }
    for (const char* c = adresse; *c; c++) if (*c == '|' || *c == '\n') { Z("Die Adresse darf kein | enthalten."); return 0; }
    int pl = datei_lesen(schluesseldatei, pem_puffer, sizeof pem_puffer);
    if (pl <= 0) { A("Schluesseldatei nicht lesbar: "); Z(schluesseldatei); return 0; }
    char fp[32];
    if (update_schluessel_pem_pruefen(pem_puffer, (uint32_t)pl, fp, sizeof fp) != 0) {
        Z("Das ist kein brauchbarer Schluessel: erwartet wird ein oeffentlicher RSA-Schluessel (-----BEGIN PUBLIC KEY-----) oder ein Zertifikat im PEM-Format.");
        return 0;
    }
    if (!vfs_exists(QUELLEN_ORDNER)) vfs_mkdir(QUELLEN_ORDNER);
    char pf[80]; pem_pfad(name, pf);
    if (datei_schreiben(pf, pem_puffer, pl) != 0) { A("Konnte nicht schreiben: "); Z(pf); return 0; }
    char zl[GET95_QUELLE_MAX + 40]; int p = 0;
    for (const char* c = "quelle|"; *c; c++) zl[p++] = *c;
    for (const char* c = name; *c; c++) zl[p++] = *c;
    zl[p++] = '|';
    for (const char* c = adresse; *c; c++) zl[p++] = *c;
    zl[p] = 0;
    if (cfg_aendern(name, 1, 1, zl) != 0) { Z("Konnte C:\\WIN95OS\\QUELLEN.CFG nicht schreiben."); vfs_delete(pf); return 0; }
    A("Quelle hinzugefuegt: "); A(name); A("  "); Z(adresse);
    A("Fingerabdruck des Schluessels: "); Z(fp);
    Z("Bei dieser Quelle gilt nur als bestaetigt, was mit genau diesem Schluessel signiert ist.");
    return 1;
}

static void cmd_quelle(const char* arg) {
    char b[200]; kopie(b, arg, sizeof b);
    char* w = b; while (*w == ' ') w++;
    char* a1 = w; while (*a1 && *a1 != ' ') a1++;
    if (*a1) { *a1++ = 0; while (*a1 == ' ') a1++; }
    char* a2 = a1; while (*a2 && *a2 != ' ') a2++;
    if (*a2) { *a2++ = 0; while (*a2 == ' ') a2++; }
    char* a3 = a2; while (*a3 && *a3 != ' ') a3++;
    if (*a3) { *a3++ = 0; while (*a3 == ' ') a3++; }
    for (int l = strlen(a3); l && a3[l - 1] == ' '; ) a3[--l] = 0;
    if (!w[0] || gleich_ci(w, "liste") || gleich_ci(w, "list")) {
        struct quelle q[QU_MAX]; int n = quellen_lesen(q, QU_MAX);
        Z("Quellen (Name, Zustand, Adresse, Schluessel):");
        for (int i = 0; i < n; i++) {
            char fp[32]; int fo = quelle_fp(&q[i], fp, sizeof fp);
            A("  "); spalte(q[i].name, 18); spalte(q[i].an ? "an" : "aus", 5); Z(q[i].adresse);
            A("      "); A(q[i].art == QA_STANDARD ? "Standardquelle, " : q[i].art == QA_EIGENE ? "eigene Einstellung, " : "eigener Schluessel, ");
            if (fo) { A("Fingerabdruck "); Z(fp); } else Z(q[i].art == QA_FREMD ? "Schluesseldatei fehlt oder ist unlesbar" : "kein Pruefschluessel im System eingebaut");
        }
        Z("Aendern: 95get quelle hinzufuegen|entfernen|aus|an <name> ...   Eigene Einstellung: 95get quelle <ordner|url|update>");
        return;
    }
    if (gleich_ci(w, "hinzufuegen") || gleich_ci(w, "add")) { quelle_hinzufuegen(a1, a2, a3); return; }
    if (gleich_ci(w, "aus") || gleich_ci(w, "an") || gleich_ci(w, "off") || gleich_ci(w, "on")) {
        int an = gleich_ci(w, "an") || gleich_ci(w, "on");
        struct quelle q[QU_MAX]; int n = quellen_lesen(q, QU_MAX);
        int i = quelle_index(q, n, a1);
        if (!a1[0] || i < 0) { A("Unbekannte Quelle: "); Z(a1); return; }
        char zl[40]; int zp = 0; for (const char* c = "aus|"; *c; c++) zl[zp++] = *c; for (const char* c = q[i].name; *c; c++) zl[zp++] = *c; zl[zp] = 0;
        if (cfg_aendern(q[i].name, 0, 1, an ? 0 : zl) != 0) { Z("Konnte C:\\WIN95OS\\QUELLEN.CFG nicht schreiben."); return; }
        A("Quelle "); A(q[i].name); Z(an ? " ist eingeschaltet." : " ist ausgeschaltet (95get fragt sie nicht mehr; QUELLE:name geht weiterhin).");
        return;
    }
    if (gleich_ci(w, "entfernen") || gleich_ci(w, "remove")) {
        struct quelle q[QU_MAX]; int n = quellen_lesen(q, QU_MAX);
        int i = quelle_index(q, n, a1);
        if (!a1[0] || i < 0) { A("Unbekannte Quelle: "); Z(a1); return; }
        if (q[i].art == QA_STANDARD) { Z("Die Standardquelle ist fest eingebaut und laesst sich nur ausschalten: 95get quelle aus 95projects"); return; }
        if (q[i].art == QA_EIGENE) { Z("Die eigene Einstellung wird mit \"95get quelle update\" zurueckgenommen."); return; }
        char pf[80]; pem_pfad(q[i].name, pf);
        cfg_aendern(q[i].name, 1, 1, 0);
        vfs_delete(pf);
        A("Quelle entfernt: "); Z(q[i].name);
        return;
    }
    /* sonst: die bisherige "eigene Einstellung" (Ordner oder Adresse; geprueft mit dem im System eingebauten Zertifikat) */
    arg = arg ? arg : "";
    while (*arg == ' ') arg++;
    if (gleich_ci(arg, "update")) {
        vfs_delete(CFG_PFAD);
        Z("95get nutzt wieder die Update-Quelle (und die Standardquelle).");
        return;
    }
    int netz = beginnt_ci(arg, "http://") || beginnt_ci(arg, "https://");
    if (!netz && !vfs_exists(arg)) { A("Ordner nicht gefunden: "); Z(arg); return; }
    if (strlen(arg) >= GET95_QUELLE_MAX) { Z("Zu lang (hoechstens 95 Zeichen)."); return; }
    if (datei_schreiben(CFG_PFAD, arg, strlen(arg)) != 0) { Z("Konnte C:\\WIN95OS\\95GET.CFG nicht schreiben."); return; }
    A("Eigene Quelle gesetzt: "); Z(arg);
    Z("Sie wird mit dem im System eingebauten Zertifikat geprueft. Fuer eine Quelle mit eigenem Schluessel: 95get quelle hinzufuegen");
}

static void hilfe(void) {
    Z("95get - Programme aus der Quelle holen (Pakete .PKG, portable .ELF)");
    Z("  95get suche [text]         was es gibt");
    Z("  95get zeige <name>         Angaben zu einem Programm");
    Z("  95get install <name>       Paket -> C:\\Pakete + Installer,");
    Z("                             portabel -> C:\\Programme");
    Z("  95get entfernen <name>     Paket entfernen / portables loeschen");
    Z("  95get liste                was installiert ist");
    Z("  95get aktualisieren [alle] neuere Fassungen zeigen / laden");
    Z("  95get quelle               alle Quellen mit Schluessel zeigen");
    Z("  95get quelle hinzufuegen <name> <adresse> <schluessel.pem>");
    Z("  95get quelle entfernen|aus|an <name>");
    Z("  95get quelle <ordner|url|update>   eigene Einstellung setzen");
    Z("Bei mehreren Quellen: QUELLE:name waehlt eine, z. B. 95get install meine:vm");
    Z("Ohne gueltige Signatur nur mit dem Zusatz \"unsigniert\".");
    Z("Dasselbe mit Fenster: Systemsteuerung > Software > Paketquelle... (oder 95get fenster)");
}

/* Einstieg aus shell.c: "95get <befehl> [argumente]" (englische Namen wie bei winget gehen auch) */
void get95_befehl(const char* arg) {
    char b[200]; int n = 0;
    while (arg && arg[n] && n < (int)sizeof b - 1) { b[n] = arg[n]; n++; }
    b[n] = 0;
    char* w = b; while (*w == ' ') w++;
    char* rest = w; while (*rest && *rest != ' ') rest++;
    if (*rest) { *rest++ = 0; while (*rest == ' ') rest++; }
    char rest_roh[200]; kopie(rest_roh, rest, sizeof rest_roh);   /* "quelle" braucht das Ende unveraendert ("unsigniert" ist dort kein Zusatz) */
    /* abschliessendes "unsigniert" abtrennen */
    int unsigniert = 0;
    {
        int l = strlen(rest);
        while (l && rest[l - 1] == ' ') rest[--l] = 0;
        if (l >= 10 && gleich_ci(rest + l - 10, "unsigniert") && (l == 10 || rest[l - 11] == ' ')) {
            unsigniert = 1; rest[l - 10] = 0; l -= 10;
            while (l && rest[l - 1] == ' ') rest[--l] = 0;
        }
    }
    if (gleich_ci(w, "quelle") || gleich_ci(w, "source")) { cmd_quelle(rest_roh); return; }
    if (gleich_ci(w, "fenster") || gleich_ci(w, "window")) { extern void get95_fenster_oeffnen(void); get95_fenster_oeffnen(); return; }
    if (!w[0] || gleich_ci(w, "hilfe") || gleich_ci(w, "help") || gleich_ci(w, "/?") || gleich_ci(w, "-?")) { hilfe(); return; }
    if (gleich_ci(w, "suche") || gleich_ci(w, "search")) { cmd_suche(rest); return; }
    if (gleich_ci(w, "zeige") || gleich_ci(w, "show")) { cmd_zeige(rest); return; }
    if (gleich_ci(w, "install") || gleich_ci(w, "installieren")) { cmd_install(rest, unsigniert); return; }
    if (gleich_ci(w, "entfernen") || gleich_ci(w, "uninstall") || gleich_ci(w, "remove")) { cmd_entfernen(rest); return; }
    if (gleich_ci(w, "liste") || gleich_ci(w, "list")) { cmd_liste(); return; }
    if (gleich_ci(w, "aktualisieren") || gleich_ci(w, "upgrade")) { cmd_aktualisieren(gleich_ci(rest, "alle") || gleich_ci(rest, "--all"), unsigniert, -1); return; }
    A("Unbekannter Befehl: "); Z(w);
    hilfe();
}

/* ═══════════════════════════════════════════
 * Fenster "Paketquelle" (Dez 2026): der GUI-Weg zu 95get.
 * Systemsteuerung > Software > "Paketquelle...". Jeder Knopf ruft genau den Befehl auf, den es auch in der
 * Eingabeaufforderung gibt (cmd_install, cmd_entfernen, cmd_aktualisieren, cmd_quelle); nur die Ausgabe landet
 * hier in den Meldungszeilen. Laden aus dem Netz haelt die Oberflaeche an, solange es dauert (wie "95get suche").
 * ═══════════════════════════════════════════ */
#define PQ_W 520
#define PQ_VS 30   /* Platz fuer die Zeile "Quelle:" oben */
#define PQ_H (430 + PQ_VS)
#define PQ_LISTE_Y (110 + PQ_VS)
#define PQ_LISTE_H 144
#define PQ_KNOPF_Y (PQ_LISTE_Y + PQ_LISTE_H + 8)
#define PQ_HAKEN_Y (PQ_KNOPF_Y + WG_KNOPF_H + 8)
#define PQ_MELD_Y  (PQ_HAKEN_Y + 22)
#define PQ_MELD_N  5
#define PQ_MELD_ZEICHEN ((PQ_W - 22) / 8)   /* Zeichen je Meldungszeile, danach Umbruch */

struct pq_zeile { char datei[48]; int art; int zustand; };
static struct pq_zeile pq_z[KAT_MAX];
static char pq_text[KAT_MAX][72];
static const char* pq_zeiger[KAT_MAX];
static int pq_n;
static struct wg_liste pq_liste;
static struct wg_textfeld pq_feld;
static int pq_unsigniert;          /* Haekchen "Auch ohne gueltige Signatur laden" - nie vorbelegt */
static char pq_sig[100];           /* Zustand der Signatur in Worten */
static char pq_herkunft[64];       /* "eigene Einstellung" / "die Update-Quelle" */
static char pq_meld[PQ_MELD_N][100];
static int pq_meld_zeile;          /* Zeile, an die gerade angehaengt wird */
static int pq_qi;                  /* gewaehlte Quelle (Index in der Quellenliste) */
static struct quelle pq_q[QU_MAX];
static int pq_qn;
/* Meldungsziel: das Hauptfenster oder das Fenster "Quelle hinzufuegen" (pa_*) */
#define PA_MELD_N 3
static char pa_meld[PA_MELD_N][100];
static int pa_meld_zeile;
static char (*mb)[100] = pq_meld;
static int* mzp = &pq_meld_zeile;
static int mn = PQ_MELD_N;
static int pq_win = -1;
WM_ID_REG(pq_win)

/* Ausgabe der Befehle -> Meldungszeilen (rollend, die neuesten unten) */
static void pq_neue_zeile(void) {
    if (*mzp < mn - 1) { (*mzp)++; return; }
    for (int i = 0; i < mn - 1; i++) memcpy(mb[i], mb[i + 1], 100);
    mb[mn - 1][0] = 0;
}
/* Anhaengen mit Umbruch am letzten Leerzeichen, wenn die Zeile breiter als das Fenster wuerde */
static void pq_a(const char* t) {
    t = tr(t);   /* Systemsprache (sprache_tab.c), vor dem Umbruch */
    while (*t) {
        char* z = mb[*mzp];
        int n = strlen(z);
        if (n >= PQ_MELD_ZEICHEN) {
            int sp = n - 1; while (sp > 20 && z[sp] != ' ') sp--;
            char rest[100] = "  "; int r = 2;
            if (sp > 20) { for (int i = sp + 1; i < n && r < 98; i++) rest[r++] = z[i]; z[sp] = 0; }
            rest[r] = 0;
            pq_neue_zeile();
            memcpy(mb[*mzp], rest, (uint32_t)r + 1);
            continue;
        }
        z[n++] = *t++; z[n] = 0;
    }
}
static void pq_zl(const char* t) { pq_a(t); pq_neue_zeile(); }
static void pq_meld_leeren(void) { memset(pq_meld, 0, sizeof pq_meld); pq_meld_zeile = 0; }
static void pq_umleiten(void) { aus_a = pq_a; aus_z = pq_zl; }
static void pq_zurueck(void) { aus_a = shell_ausgabe; aus_z = shell_ausgabe_zeile; }

static void pq_kopie(char* d, const char* s, int max) { int i = 0; while (s && s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static int pq_spalte(char* o, int p, const char* t, int breite) {
    int i = 0; while (t[i] && i < breite - 1) o[p++] = t[i++];
    while (i++ < breite) o[p++] = ' ';
    return p;
}

/* Fenster sofort zeigen (vor einem Laden, das die Oberflaeche anhaelt) - wie setup_jetzt_zeichnen() */
static void pq_jetzt_zeichnen(void) { wm_mark_dirty(); wm_update(); fb_present(); }

static void pq_neu_laden(void) {
    pq_n = 0; pq_sig[0] = 0; pq_herkunft[0] = 0;
    pq_zl("Katalog wird geladen ...");
    pq_jetzt_zeichnen();
    pq_meld_leeren();
    pq_qn = quellen_lesen(pq_q, QU_MAX);
    if (pq_qi >= pq_qn) pq_qi = pq_qn - 1;
    if (pq_qi < 0) pq_qi = 0;
    char q[GET95_QUELLE_MAX];
    quelle_lesen(q, sizeof q);   /* Feld = eigene Einstellung (leer = keine) */
    {   char fp[32]; int fo = quelle_fp(&pq_q[pq_qi], fp, sizeof fp);
        int p = 0; const char* t = pq_q[pq_qi].art == QA_STANDARD ? "Standardquelle, Schluessel " : pq_q[pq_qi].art == QA_EIGENE ? "eigene Einstellung, Schluessel " : "eigener Schluessel ";
        while (*t && p < (int)sizeof pq_herkunft - 1) pq_herkunft[p++] = *t++;
        const char* f = fo ? fp : "nicht lesbar"; while (*f && p < (int)sizeof pq_herkunft - 1) pq_herkunft[p++] = *f++;
        pq_herkunft[p] = 0; }
    wg_textfeld_init(&pq_feld, q);
    pq_feld.aktiv = 1;
    if (!pq_q[pq_qi].an) {
        pq_zl("Diese Quelle ist ausgeschaltet: 95get fragt sie nicht ab. Mit \"An\" wieder einschalten.");
        wg_liste_init(&pq_liste, pq_zeiger, 0);
        wm_mark_dirty();
        return;
    }
    pq_umleiten();
    struct katalog* k = katalog_laden(1, &pq_q[pq_qi]);
    pq_zurueck();
    if (k) {
        for (int i = 0; i < k->n && pq_n < KAT_MAX; i++) {
            struct eintrag* e = &k->e[i];
            struct pq_zeile* z = &pq_z[pq_n];
            pq_kopie(z->datei, e->datei, sizeof z->datei);
            z->art = e->art;
            z->zustand = zustand(k, e);
            char* o = pq_text[pq_n]; int p = 0; char t[24];
            p = pq_spalte(o, p, e->name, 16);
            p = pq_spalte(o, p, e->art == ART_PAKET ? "Paket" : "Portabel", 9);
            version_text(e->m->version, t); p = pq_spalte(o, p, t, 12);
            uint32_t kb = (e->m->groesse + 1023) / 1024; int mb = kb >= 10240;
            zahl_text(mb ? (kb + 512) / 1024 : kb, t);
            { int l = strlen(t); memcpy(t + l, mb ? " MB" : " KB", 4); }
            p = pq_spalte(o, p, t, 9);
            const char* zt = z->zustand == 0 ? "-" : z->zustand == 1 ? (e->art == ART_PAKET ? "installiert" : "vorhanden") : "neuere Fassung";
            int i2 = 0; while (zt[i2] && p < (int)sizeof pq_text[0] - 1) o[p++] = zt[i2++];
            o[p] = 0;
            pq_zeiger[pq_n] = pq_text[pq_n];
            pq_n++;
        }
        pq_kopie(pq_sig, k->sig->zustand == USIG_OK ? "Signatur geprueft (Herkunft bestaetigt)" : sig_text(k), sizeof pq_sig);
        if (!pq_n) pq_zl("Die Quelle enthaelt keine Programme (Pakete\\*.PKG, Programme\\*.ELF).");
        katalog_frei(k);
    }
    wg_liste_init(&pq_liste, pq_zeiger, pq_n);
    wm_mark_dirty();
}

static int pq_auswahl(void) { return pq_liste.ausgewaehlt >= 0 && pq_liste.ausgewaehlt < pq_n ? pq_liste.ausgewaehlt : -1; }
static int pq_neuere(void) { for (int i = 0; i < pq_n; i++) if (pq_z[i].zustand == 2) return 1; return 0; }

static void pq_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    {   /* Zeile "Quelle:" - welche der Quellen gezeigt wird */
        char nm[48]; int p = 0; const struct quelle* qq = &pq_q[pq_qi < pq_qn ? pq_qi : 0];
        for (const char* c = pq_qn ? qq->name : ""; *c && p < 30; c++) nm[p++] = *c;
        if (pq_qn && !qq->an) for (const char* c = " (aus)"; *c; c++) nm[p++] = *c;
        nm[p] = 0;
        wg_text(x + 8, y + 10, "Quelle:", 0);
        wg_knopf(x + 64, y + 4, 24, WG_KNOPF_H, "<", 0, pq_qn > 1);
        wg_text(x + 94, y + 10, nm, 0);
        wg_knopf(x + 276, y + 4, 24, WG_KNOPF_H, ">", 0, pq_qn > 1);
        wg_knopf(x + 306, y + 4, 56, WG_KNOPF_H, pq_qn && qq->an ? "Aus" : "An", 0, pq_qn > 0);
        wg_knopf(x + 368, y + 4, 60, WG_KNOPF_H, "Neu...", 0, 1);
        wg_knopf(x + 434, y + 4, w - 442, WG_KNOPF_H, "Entf.", 0, pq_qn && qq->art == QA_FREMD);
    }
    wg_text(x + 8, y + 6 + PQ_VS, "Eigene Quelle (Ordner oder Adresse, leer = Update-Quelle):", 0);
    wg_textfeld_zeichnen(&pq_feld, x + 8, y + 24 + PQ_VS, w - 16 - 118);
    wg_knopf(x + w - 118, y + 22 + PQ_VS, 110, WG_KNOPF_H, "Uebernehmen", 0, 1);
    /* Beschriftung und Wert getrennt gezeichnet, damit beide uebersetzt werden koennen (sprache_tab.c) */
    wg_text(x + 8, y + 52 + PQ_VS, "Herkunft:", 0);
    wg_text(x + 8 + 11 * 8, y + 52 + PQ_VS, pq_sig[0] ? pq_sig : "-", 0);
    if (pq_herkunft[0]) {
        wg_text(x + 8, y + 70 + PQ_VS, "Quelle:", 1);
        wg_text(x + 8 + 11 * 8, y + 70 + PQ_VS, pq_herkunft, 1);
    }
    wg_text(x + 12, y + PQ_LISTE_Y - 16 + 2, "Name            Art      Stand       Groesse  Zustand", 1);
    wg_liste_zeichnen(&pq_liste, x + 8, y + PQ_LISTE_Y + 2, w - 16, PQ_LISTE_H - 2);

    int s = pq_auswahl();
    wg_knopf(x + 8,   y + PQ_KNOPF_Y, 110, WG_KNOPF_H, "Installieren", 0, s >= 0 && pq_z[s].zustand != 1);
    wg_knopf(x + 126, y + PQ_KNOPF_Y, 100, WG_KNOPF_H, "Entfernen",    0, s >= 0 && pq_z[s].zustand != 0);
    wg_knopf(x + 234, y + PQ_KNOPF_Y, 170, WG_KNOPF_H, "Alle aktualisieren", 0, pq_neuere());
    wg_knopf(x + 412, y + PQ_KNOPF_Y, w - 420, WG_KNOPF_H, "Neu laden", 0, 1);
    wg_haekchen(x + 8, y + PQ_HAKEN_Y, "Auch ohne gueltige Signatur laden", pq_unsigniert, 1);
    for (int i = 0; i < PQ_MELD_N; i++) if (pq_meld[i][0]) wg_text(x + 8, y + PQ_MELD_Y + i * 16, pq_meld[i], 0);
    wg_knopf(x + (w - 100) / 2, y + h - 10 - WG_KNOPF_H, 100, WG_KNOPF_H, "Schliessen", 0, 1);
}

static void pq_schliessen(int id) { wm_destroy_window(id); pq_win = -1; }

/* Einen 95get-Befehl mit Ausgabe in die Meldungszeilen ausfuehren */
static void pq_befehl(int welcher, const char* arg) {
    pq_meld_leeren();
    pq_zl(welcher == 0 ? "Wird geladen ..." : "Einen Moment ...");
    pq_jetzt_zeichnen();
    pq_meld_leeren();
    pq_umleiten();
    if (welcher == 0) { char a[100]; int p = 0; for (const char* c = pq_q[pq_qi].name; *c; c++) a[p++] = *c; a[p++] = ':'; for (const char* c = arg; *c && p < 98; c++) a[p++] = *c; a[p] = 0; cmd_install(a, pq_unsigniert); }
    else if (welcher == 1) cmd_entfernen(arg);
    else if (welcher == 2) cmd_aktualisieren(1, pq_unsigniert, pq_qi);
    pq_zurueck();
    /* Zustand neu ermitteln, Meldungen des Befehls behalten */
    char m[PQ_MELD_N][100]; int mz = pq_meld_zeile;
    memcpy(m, pq_meld, sizeof m);
    int alt = pq_liste.ausgewaehlt, oben = pq_liste.erster;
    pq_neu_laden();
    memcpy(pq_meld, m, sizeof m); pq_meld_zeile = mz;
    if (alt < pq_n) { pq_liste.ausgewaehlt = alt; pq_liste.erster = oben; }
    wm_mark_dirty();
}

static void pa_oeffnen(void);
static void pq_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { pq_schliessen(id); return; }
    if (type == WM_EVENT_KEY) {
        int r = wg_textfeld_taste(&pq_feld, (char)p1);
        if (r == 2) { pq_meld_leeren(); pq_umleiten(); cmd_quelle(pq_feld.text[0] ? pq_feld.text : "update"); pq_zurueck(); pq_neu_laden(); }
        else if (r == 1) wm_mark_dirty();
        return;
    }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    (void)cx; (void)cy;

    {   /* Zeile "Quelle:" */
        const char* ein = pq_qn ? pq_q[pq_qi].name : "";
        if (pq_qn > 1 && wg_knopf_getroffen(64, 4, 24, WG_KNOPF_H, rx, ry)) { pq_qi = (pq_qi + pq_qn - 1) % pq_qn; pq_meld_leeren(); pq_neu_laden(); return; }
        if (pq_qn > 1 && wg_knopf_getroffen(276, 4, 24, WG_KNOPF_H, rx, ry)) { pq_qi = (pq_qi + 1) % pq_qn; pq_meld_leeren(); pq_neu_laden(); return; }
        if (pq_qn && wg_knopf_getroffen(306, 4, 56, WG_KNOPF_H, rx, ry)) {
            char a[40]; int p = 0; for (const char* c = pq_q[pq_qi].an ? "aus " : "an "; *c; c++) a[p++] = *c; for (const char* c = ein; *c && p < 38; c++) a[p++] = *c; a[p] = 0;
            pq_meld_leeren(); pq_umleiten(); cmd_quelle(a); pq_zurueck();
            char m[PQ_MELD_N][100]; memcpy(m, pq_meld, sizeof m); int mz = pq_meld_zeile;
            pq_neu_laden(); memcpy(pq_meld, m, sizeof m); pq_meld_zeile = mz; wm_mark_dirty();
            return;
        }
        if (wg_knopf_getroffen(368, 4, 60, WG_KNOPF_H, rx, ry)) { pa_oeffnen(); return; }
        if (pq_qn && pq_q[pq_qi].art == QA_FREMD && wg_knopf_getroffen(434, 4, (int32_t)cw - 442, WG_KNOPF_H, rx, ry)) {
            char a[40]; int p = 0; for (const char* c = "entfernen "; *c; c++) a[p++] = *c; for (const char* c = ein; *c && p < 38; c++) a[p++] = *c; a[p] = 0;
            pq_meld_leeren(); pq_umleiten(); cmd_quelle(a); pq_zurueck();
            char m[PQ_MELD_N][100]; memcpy(m, pq_meld, sizeof m); int mz = pq_meld_zeile;
            pq_qi = 0; pq_neu_laden(); memcpy(pq_meld, m, sizeof m); pq_meld_zeile = mz; wm_mark_dirty();
            return;
        }
    }
    if (wg_knopf_getroffen((int32_t)cw - 118, 22 + PQ_VS, 110, WG_KNOPF_H, rx, ry)) {
        pq_meld_leeren(); pq_umleiten();
        cmd_quelle(pq_feld.text[0] ? pq_feld.text : "update");
        pq_zurueck();
        char m[PQ_MELD_N][100]; memcpy(m, pq_meld, sizeof m);
        pq_neu_laden();
        if (!pq_meld[0][0]) memcpy(pq_meld, m, sizeof m);
        return;
    }
    if (wg_liste_klick(&pq_liste, 8, PQ_LISTE_Y + 2, cw - 16, PQ_LISTE_H - 2, rx, ry) >= 0) { wm_mark_dirty(); return; }
    int s = pq_auswahl();
    if (s >= 0 && pq_z[s].zustand != 1 && wg_knopf_getroffen(8, PQ_KNOPF_Y, 110, WG_KNOPF_H, rx, ry)) { pq_befehl(0, pq_z[s].datei); return; }
    if (s >= 0 && pq_z[s].zustand != 0 && wg_knopf_getroffen(126, PQ_KNOPF_Y, 100, WG_KNOPF_H, rx, ry)) { pq_befehl(1, pq_z[s].datei); return; }
    if (pq_neuere() && wg_knopf_getroffen(234, PQ_KNOPF_Y, 170, WG_KNOPF_H, rx, ry)) { pq_befehl(2, ""); return; }
    if (wg_knopf_getroffen(412, PQ_KNOPF_Y, cw - 420, WG_KNOPF_H, rx, ry)) { pq_meld_leeren(); pq_neu_laden(); return; }
    if (wg_haekchen_getroffen(8, PQ_HAKEN_Y, "Auch ohne gueltige Signatur laden", rx, ry)) {
        pq_unsigniert = !pq_unsigniert;
        pq_meld_leeren();
        if (pq_unsigniert) {
            pq_zl("Ohne gueltige Signatur ist nicht bestaetigt, von wem eine Datei stammt.");
            pq_zl("Groesse und Pruefsumme werden weiter geprueft. Pakete zeigen vor dem");
            pq_zl("Installieren ihre Rechte im Installer.");
        }
        wm_mark_dirty();
        return;
    }
    if (wg_knopf_getroffen((int32_t)(cw - 100) / 2, (int32_t)ch - 10 - WG_KNOPF_H, 100, WG_KNOPF_H, rx, ry)) { pq_schliessen(id); return; }
}

/* ═══════════════════════════════════════════
 * Fenster "Quelle hinzufuegen": derselbe Weg wie "95get quelle hinzufuegen <name> <adresse> <schluessel.pem>".
 * ═══════════════════════════════════════════ */
#define PA_W 520
#define PA_H 262
static int pa_win = -1;
WM_ID_REG(pa_win)
static struct wg_textfeld pa_f[3];
static int pa_fokus;

static void pa_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    wg_text(x + 8, y + 8, "Name der Quelle (A-Z, 0-9, _ und -, bis 16 Zeichen):", 0);
    wg_textfeld_zeichnen(&pa_f[0], x + 8, y + 26, w - 16);
    wg_text(x + 8, y + 56, "Adresse (https://... oder Ordner):", 0);
    wg_textfeld_zeichnen(&pa_f[1], x + 8, y + 74, w - 16);
    wg_text(x + 8, y + 104, "Schluesseldatei des Herausgebers (PEM, oeffentlich):", 0);
    wg_textfeld_zeichnen(&pa_f[2], x + 8, y + 122, w - 16);
    wg_knopf(x + 8, y + 156, 120, WG_KNOPF_H, "Hinzufuegen", 0, 1);
    wg_knopf(x + 136, y + 156, 100, WG_KNOPF_H, "Abbrechen", 0, 1);
    for (int i = 0; i < PA_MELD_N; i++) if (pa_meld[i][0]) wg_text(x + 8, y + 188 + i * 16, pa_meld[i], 0);
}
static void pa_schliessen(int id) { wm_destroy_window(id); pa_win = -1; }
static void pa_fokus_setzen(int f) { pa_fokus = f; for (int i = 0; i < 3; i++) pa_f[i].aktiv = (i == f); wm_mark_dirty(); }
static void pa_hinzufuegen(void) {
    memset(pa_meld, 0, sizeof pa_meld); pa_meld_zeile = 0;
    mb = pa_meld; mzp = &pa_meld_zeile; mn = PA_MELD_N;
    pq_umleiten();
    int ok = quelle_hinzufuegen(pa_f[0].text, pa_f[1].text, pa_f[2].text);
    pq_zurueck();
    mb = pq_meld; mzp = &pq_meld_zeile; mn = PQ_MELD_N;
    if (!ok) { wm_mark_dirty(); return; }
    char m[PA_MELD_N][100]; memcpy(m, pa_meld, sizeof m);
    char name[QU_NAME_MAX]; kopie(name, pa_f[0].text, sizeof name);
    pa_schliessen(pa_win);
    if (pq_win >= 0) {
        struct quelle q[QU_MAX]; int n = quellen_lesen(q, QU_MAX); int i = quelle_index(q, n, name);
        if (i >= 0) pq_qi = i;
        pq_neu_laden();
        pq_meld_leeren();
        for (int k = 0; k < PA_MELD_N && k < PQ_MELD_N; k++) memcpy(pq_meld[k], m[k], 100);
        pq_meld_zeile = PA_MELD_N < PQ_MELD_N ? PA_MELD_N : PQ_MELD_N - 1;
        wm_mark_dirty();
    }
}
static void pa_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { pa_schliessen(id); return; }
    if (type == WM_EVENT_KEY) {
        if (p1 == '\t') { pa_fokus_setzen((pa_fokus + 1) % 3); return; }
        int r = wg_textfeld_taste(&pa_f[pa_fokus], (char)p1);
        if (r == 2) { if (pa_fokus < 2) pa_fokus_setzen(pa_fokus + 1); else pa_hinzufuegen(); }
        else if (r == 1) wm_mark_dirty();
        return;
    }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    (void)cx; (void)cy; (void)ch;
    if (wg_textfeld_getroffen(8, 26, cw - 16, rx, ry)) { pa_fokus_setzen(0); return; }
    if (wg_textfeld_getroffen(8, 74, cw - 16, rx, ry)) { pa_fokus_setzen(1); return; }
    if (wg_textfeld_getroffen(8, 122, cw - 16, rx, ry)) { pa_fokus_setzen(2); return; }
    if (wg_knopf_getroffen(8, 156, 120, WG_KNOPF_H, rx, ry)) { pa_hinzufuegen(); return; }
    if (wg_knopf_getroffen(136, 156, 100, WG_KNOPF_H, rx, ry)) { pa_schliessen(id); return; }
}
static void pa_oeffnen(void) {
    if (pa_win >= 0) { wm_focus_window(pa_win); return; }
    for (int i = 0; i < 3; i++) wg_textfeld_init(&pa_f[i], "");
    memset(pa_meld, 0, sizeof pa_meld); pa_meld_zeile = 0;
    pa_win = wm_create_window("Quelle hinzufuegen", 170, 110, PA_W, PA_H, 0);
    if (pa_win < 0) return;
    pa_fokus_setzen(0);
    wm_set_paint_callback(pa_win, pa_paint);
    wm_set_event_callback(pa_win, pa_event);
}

void get95_fenster_oeffnen(void) {
    if (pq_win >= 0) { wm_focus_window(pq_win); return; }
    pq_unsigniert = 0;
    pq_qi = 0;
    pq_meld_leeren();
    pq_n = 0;
    wg_liste_init(&pq_liste, pq_zeiger, 0);
    char q[GET95_QUELLE_MAX];
    quelle_lesen(q, sizeof q);
    wg_textfeld_init(&pq_feld, q);
    pq_feld.aktiv = 1;
    pq_win = wm_create_window("Paketquelle", 140, 50, PQ_W, PQ_H, 0);
    if (pq_win < 0) return;
    wm_set_paint_callback(pq_win, pq_paint);
    wm_set_event_callback(pq_win, pq_event);
    pq_neu_laden();
}
