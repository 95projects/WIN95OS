/* SPDX-License-Identifier: MPL-2.0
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

extern void shell_ausgabe(const char* t);
extern void shell_ausgabe_zeile(const char* t);
extern void programm_software_aktualisieren(void);
#define A shell_ausgabe
#define Z shell_ausgabe_zeile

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
    char quelle_text[UPDATE_QUELLORDNER_LAENGE];
    int katalog;                  /* 1 = KATALOG.DAT, 0 = nur UPDATE.DAT */
};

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

static struct katalog* katalog_laden(int still) {
    struct katalog* k = (struct katalog*)kmalloc(sizeof(struct katalog));
    if (!k) { Z("Zu wenig Speicher."); return 0; }
    memset(k, 0, sizeof *k);
    int art = quelle_lesen(k->quelle_text, sizeof k->quelle_text);
    if (!art) {
        Z("Keine Quelle eingerichtet. Entweder im Update-Programm eine Quelle waehlen oder:");
        Z("  95get quelle <ordner|http://...>");
        katalog_frei(k); return 0;
    }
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
    if (!still) { A("Quelle: "); Z(qt); }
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
    update_signatur_pruefen(n > 0 ? st : 0, n > 0 ? (uint32_t)n : 0, k->um, k->sig);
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
        case USIG_FALSCH:          a = "Signatur passt nicht zum eingebauten Pruefschluessel"; break;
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
    if (unsigniert) { Z("Wird trotzdem geladen (Zusatz \"unsigniert\")."); return 1; }
    Z("Nicht geladen. Mit dem Zusatz \"unsigniert\" trotzdem laden.");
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

static void cmd_suche(const char* text) {
    struct katalog* k = katalog_laden(0);
    if (!k) return;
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
    katalog_frei(k);
}

static void cmd_zeige(const char* name) {
    if (!name[0]) { Z("Syntax: 95get zeige <name>"); return; }
    struct katalog* k = katalog_laden(1);
    if (!k) return;
    int i = finden(k, name);
    if (i == -2) { Z("Mehrdeutig: es gibt ein Paket und ein portables Programm dieses Namens. Bitte mit Endung, z. B. NAME.PKG."); katalog_frei(k); return; }
    if (i < 0) { A("Nicht in der Quelle: "); Z(name); katalog_frei(k); return; }
    struct eintrag* e = &k->e[i];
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
    if (!name[0]) { Z("Syntax: 95get install <name> [unsigniert]"); return; }
    struct katalog* k = katalog_laden(1);
    if (!k) return;
    int i = finden(k, name);
    if (i == -2) { Z("Mehrdeutig: es gibt ein Paket und ein portables Programm dieses Namens. Bitte mit Endung, z. B. NAME.PKG."); katalog_frei(k); return; }
    if (i < 0) { A("Nicht in der Quelle: "); A(name); Z(" (95get suche zeigt, was es gibt)"); katalog_frei(k); return; }
    struct eintrag* e = &k->e[i];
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

static void cmd_aktualisieren(int alle, int unsigniert) {
    struct katalog* k = katalog_laden(0);
    if (!k) return;
    int idx[KAT_MAX], n = 0;
    for (int i = 0; i < k->n; i++) if (zustand(k, &k->e[i]) == 2) idx[n++] = i;
    if (!n) { Z("Alles aktuell."); katalog_frei(k); return; }
    Z("Neuere Fassungen:");
    for (int j = 0; j < n; j++) {
        struct eintrag* e = &k->e[idx[j]];
        const struct manifest_eintrag* s = sys_eintrag(k, e->m->pfad);
        A("  "); spalte(e->name, 16); art_text(e); if (s) version(s->version); else A("?"); A(" -> "); version(e->m->version); Z("");
    }
    if (!alle) { Z("Laden mit: 95get aktualisieren alle   (einzeln: 95get install <name>)"); katalog_frei(k); return; }
    if (!signatur_ok(k, unsigniert)) { katalog_frei(k); return; }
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
    katalog_frei(k);
}

static void cmd_quelle(const char* arg) {
    if (!arg[0]) {
        char q[UPDATE_QUELLORDNER_LAENGE];
        int art = quelle_lesen(q, sizeof q);
        if (!art) { Z("Keine Quelle eingerichtet."); return; }
        A("Quelle: "); A(q); Z(art == 1 ? "   (eigene Einstellung fuer 95get)" : "   (die Update-Quelle)");
        return;
    }
    if (gleich_ci(arg, "update")) {
        vfs_delete(CFG_PFAD);
        Z("95get nutzt wieder die Update-Quelle.");
        return;
    }
    int netz = beginnt_ci(arg, "http://") || beginnt_ci(arg, "https://");
    if (!netz && !vfs_exists(arg)) { A("Ordner nicht gefunden: "); Z(arg); return; }
    if (strlen(arg) >= UPDATE_QUELLORDNER_LAENGE) { Z("Zu lang."); return; }
    vfs_delete(CFG_PFAD);
    if (vfs_create(CFG_PFAD) != 0) { Z("Konnte C:\\WIN95OS\\95GET.CFG nicht anlegen."); return; }
    int fd = vfs_open(CFG_PFAD);
    if (fd < 0) { Z("Konnte C:\\WIN95OS\\95GET.CFG nicht schreiben."); return; }
    vfs_write(fd, arg, (size_t)strlen(arg));
    vfs_close(fd);
    A("Quelle gesetzt: "); Z(arg);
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
    Z("  95get quelle [ordner|url|update]   Quelle zeigen oder setzen");
    Z("Ohne gueltige Signatur nur mit dem Zusatz \"unsigniert\".");
}

/* Einstieg aus shell.c: "95get <befehl> [argumente]" (englische Namen wie bei winget gehen auch) */
void get95_befehl(const char* arg) {
    char b[200]; int n = 0;
    while (arg && arg[n] && n < (int)sizeof b - 1) { b[n] = arg[n]; n++; }
    b[n] = 0;
    char* w = b; while (*w == ' ') w++;
    char* rest = w; while (*rest && *rest != ' ') rest++;
    if (*rest) { *rest++ = 0; while (*rest == ' ') rest++; }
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
    if (!w[0] || gleich_ci(w, "hilfe") || gleich_ci(w, "help") || gleich_ci(w, "/?") || gleich_ci(w, "-?")) { hilfe(); return; }
    if (gleich_ci(w, "suche") || gleich_ci(w, "search")) { cmd_suche(rest); return; }
    if (gleich_ci(w, "zeige") || gleich_ci(w, "show")) { cmd_zeige(rest); return; }
    if (gleich_ci(w, "install") || gleich_ci(w, "installieren")) { cmd_install(rest, unsigniert); return; }
    if (gleich_ci(w, "entfernen") || gleich_ci(w, "uninstall") || gleich_ci(w, "remove")) { cmd_entfernen(rest); return; }
    if (gleich_ci(w, "liste") || gleich_ci(w, "list")) { cmd_liste(); return; }
    if (gleich_ci(w, "aktualisieren") || gleich_ci(w, "upgrade")) { cmd_aktualisieren(gleich_ci(rest, "alle") || gleich_ci(rest, "--all"), unsigniert); return; }
    if (gleich_ci(w, "quelle") || gleich_ci(w, "source")) { cmd_quelle(rest); return; }
    A("Unbekannter Befehl: "); Z(w);
    hilfe();
}
