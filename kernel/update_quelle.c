/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "update_quelle.h"
#include "vfs.h"
#include "string.h"
#include "netdev.h"
#include "http.h"
#include "heap.h"

/*
 * Siehe update_quelle.h fuer die Einordnung.
 */

#define UPDATE_QUELLE_LOKAL_MAX_PFAD 64

/* Nur EINE lokale Quelle gleichzeitig aktiv (siehe update_quelle.h —
 * das reicht fuer diesen Anwendungsfall vollkommen, ein Nutzer waehlt
 * einen Update-Ordner aus, nicht mehrere gleichzeitig). */
static char lokal_ordner_pfad[UPDATE_QUELLE_LOKAL_MAX_PFAD];

/* Namen von Verzeichnis und Signatur in der Quelle: Update (UPDATE.DAT/.SIG) oder Programmkatalog fuer 95get (KATALOG.DAT/.SIG,
 * gleiches Format). Jedes *_einrichten() stellt wieder auf das Update. */
static char g_dat_name[16] = "UPDATE.DAT", g_sig_name[16] = "UPDATE.SIG";
static void namen_setzen(const char* dat, const char* sig) {
    int i = 0; for (; dat[i] && i < 15; i++) g_dat_name[i] = dat[i]; g_dat_name[i] = 0;
    i = 0; for (; sig[i] && i < 15; i++) g_sig_name[i] = sig[i]; g_sig_name[i] = 0;
}
void update_quelle_katalog(void) { namen_setzen("KATALOG.DAT", "KATALOG.SIG"); }
/* ordner + "\" + name in out (Platz fuer UPDATE_QUELLE_LOKAL_MAX_PFAD + 16) */
static void lokal_pfad(char* out, const char* name) {
    int plen = strlen(lokal_ordner_pfad);
    memcpy(out, lokal_ordner_pfad, (uint32_t)plen);
    out[plen] = '\\';
    int n = strlen(name);
    memcpy(out + plen + 1, name, (uint32_t)n + 1);
}

static int lokal_manifest_laden(void* kontext, struct manifest* out) {
    (void)kontext;

    char pfad[UPDATE_QUELLE_LOKAL_MAX_PFAD + 16];
    lokal_pfad(pfad, g_dat_name);

    return manifest_laden_von(pfad, out);
}

static int lokal_datei_kopieren(void* kontext, const char* relativer_pfad, const char* ziel_voller_pfad, uint32_t groesse) {
    (void)kontext; (void)groesse;

    char quelle[UPDATE_QUELLE_LOKAL_MAX_PFAD + MANIFEST_PFAD_LAENGE + 2];
    int plen = strlen(lokal_ordner_pfad);
    int rlen = strlen(relativer_pfad);
    if (plen + 1 + rlen >= (int)sizeof(quelle)) return -1;
    memcpy(quelle, lokal_ordner_pfad, (uint32_t)plen);
    quelle[plen] = '\\';
    memcpy(quelle + plen + 1, relativer_pfad, (uint32_t)rlen);
    quelle[plen + 1 + rlen] = 0;

    return manifest_datei_kopieren(quelle, ziel_voller_pfad);
}

static int lokal_signatur_laden(void* kontext, char* puffer, uint32_t max) {
    (void)kontext;
    char pfad[UPDATE_QUELLE_LOKAL_MAX_PFAD + 16];
    lokal_pfad(pfad, g_sig_name);
    int fd = vfs_open(pfad);
    if (fd < 0) return -1;
    int n = vfs_read(fd, puffer, max);
    vfs_close(fd);
    if (n <= 0 || (uint32_t)n >= max) return -1;   /* leer oder zu gross: wie "keine da" */
    return n;
}

int update_quelle_lokal_einrichten(struct update_quelle* out, const char* ordner_pfad) {
    namen_setzen("UPDATE.DAT", "UPDATE.SIG");
    if (!vfs_exists(ordner_pfad)) return -1;

    int plen = strlen(ordner_pfad);
    if (plen >= UPDATE_QUELLE_LOKAL_MAX_PFAD) return -1;
    memcpy(lokal_ordner_pfad, ordner_pfad, (uint32_t)(plen + 1));

    out->manifest_laden = lokal_manifest_laden;
    out->datei_kopieren = lokal_datei_kopieren;
    out->signatur_laden = lokal_signatur_laden;
    out->kontext = 0;   /* ungenutzt — der Zustand liegt in
                         * lokal_ordner_pfad (siehe Kommentar dort:
                         * nur eine lokale Quelle gleichzeitig) */

    /* Beschreibung fuer die Anzeige zusammensetzen — kein sprintf()
     * verfuegbar (freestanding), einfaches memcpy reicht hier. */
    const char* praefix = "Lokaler Ordner: ";
    int praefix_len = strlen(praefix);
    int gesamt = praefix_len + plen;
    if (gesamt >= (int)sizeof(out->beschreibung)) gesamt = (int)sizeof(out->beschreibung) - 1;
    memcpy(out->beschreibung, praefix, (uint32_t)praefix_len);
    int rest = gesamt - praefix_len;
    if (rest > 0) memcpy(out->beschreibung + praefix_len, ordner_pfad, (uint32_t)rest);
    out->beschreibung[gesamt] = 0;

    return 0;
}

/* ─── Netzwerk-Quelle — siehe update_quelle.h fuer die Einordnung ─── */

#define UPDATE_QUELLE_NETZWERK_MAX_URL 96
#define UPDATE_QUELLE_NETZWERK_DATEI_MAX (40u * 1024u * 1024u)   /* 40 MB — kernel.bin war 7,4 MB, ist inzwischen ~15 MB (frueher 12 MB Grenze: ein Kernel-Update ueber das Netz schlug fehl); eine groessere Datei wird als abgeschnitten abgelehnt, nie halb installiert */
#define UPDATE_QUELLE_NETZWERK_TEMP_MANIFEST "C:\\WIN95OS\\SYSTEM\\UPDATE_NETZ_TMP.DAT"

/* Nur EINE Netzwerk-Quelle gleichzeitig aktiv — dieselbe Begruendung
 * wie bei lokal_ordner_pfad oben. */
static char netzwerk_basis_url[UPDATE_QUELLE_NETZWERK_MAX_URL];

/* Baut "<basis_url>/<relativer_pfad>", wobei jedes "\" im relativen
 * Pfad zu "/" wird — Manifest-Pfade sind intern immer mit "\"
 * gespeichert (wie ueberall sonst in diesem Projekt), HTTP-URLs
 * brauchen aber "/". Gibt 0 bei Erfolg, -1 wenn der Puffer zu klein
 * ist (kein stillschweigendes Abschneiden einer URL — eine
 * abgeschnittene URL wuerde eine VOELLIG ANDERE, falsche Datei vom
 * Server anfordern, das ist gefaehrlicher als ein klarer Fehlschlag). */
static int netzwerk_url_bauen(char* out, int out_max, const char* relativer_pfad) {
    int blen = strlen(netzwerk_basis_url);
    int rlen = strlen(relativer_pfad);
    if (blen + 1 + rlen >= out_max) return -1;

    memcpy(out, netzwerk_basis_url, (uint32_t)blen);
    out[blen] = '/';
    for (int i = 0; i < rlen; i++) {
        char c = relativer_pfad[i];
        out[blen + 1 + i] = (c == '\\') ? '/' : c;
    }
    out[blen + 1 + rlen] = 0;
    return 0;
}

static int netzwerk_manifest_laden(void* kontext, struct manifest* out) {
    (void)kontext;

    struct netdev* dev = netdev_default();
    if (!dev) return -1;

    char url[UPDATE_QUELLE_NETZWERK_MAX_URL + 16];
    if (netzwerk_url_bauen(url, sizeof(url), g_dat_name) != 0) return -1;

    /* Groesse ist bei einem Manifest im Voraus GENAU bekannt (feste
     * Struktur, siehe manifest.h) — anders als bei den einzelnen
     * Update-Dateien unten reicht hier ein exakt passender Puffer,
     * keine willkuerliche Obergrenze noetig. */
    uint32_t puffer_groesse = (uint32_t)sizeof(struct manifest);
    uint8_t* puffer = (uint8_t*)kmalloc(puffer_groesse);
    if (!puffer) return -1;

    struct http_antwort antwort;
    int ok = http_get(dev, url, puffer, puffer_groesse, &antwort);

    /* Exakte Groesse erwartet, nicht nur "irgendwas Grosses" — ein
     * Server, der etwas anderes als eine echte UPDATE.DAT ausliefert
     * (z.B. eine HTML-Fehlerseite), soll hier klar durchfallen, nicht
     * als scheinbar gueltiges, aber sinnloses Manifest interpretiert
     * werden (das wuerde manifest_laden_von() zwar ueber den
     * eigener_hash-Vergleich sehr wahrscheinlich AUCH noch abfangen,
     * aber diese Pruefung hier ist die ehrlichere erste Verteidigungslinie). */
    if (!ok || antwort.status_code != 200 || antwort.body_abgeschnitten ||
        antwort.body_len != puffer_groesse) {
        kfree(puffer);
        return -1;
    }

    /* manifest_laden_von() erwartet einen VFS-Pfad (liest selbst per
     * vfs_read) — deshalb der Umweg ueber eine temporaere Datei statt
     * den Puffer direkt zu interpretieren. Spart eine zweite,
     * parallele Implementierung der eigener_hash-Pruefung: die aus
     * manifest.c wird hier unveraendert wiederverwendet. */
    vfs_delete(UPDATE_QUELLE_NETZWERK_TEMP_MANIFEST);
    if (!vfs_exists("C:\\WIN95OS\\SYSTEM")) { vfs_mkdir("C:\\WIN95OS"); vfs_mkdir("C:\\WIN95OS\\SYSTEM"); }   /* Dez 2026: fehlt auf dem Live-Medium -> Netz-Katalog/-Update schlug dort immer fehl */
    int erg = -1;
    if (vfs_create(UPDATE_QUELLE_NETZWERK_TEMP_MANIFEST) == 0) {
        int fd = vfs_open(UPDATE_QUELLE_NETZWERK_TEMP_MANIFEST);
        if (fd >= 0) {
            int geschrieben = vfs_write(fd, puffer, puffer_groesse);
            vfs_close(fd);
            if ((uint32_t)geschrieben == puffer_groesse) {
                erg = manifest_laden_von(UPDATE_QUELLE_NETZWERK_TEMP_MANIFEST, out);
            }
        }
    }

    kfree(puffer);
    return erg;
}

/* Datei in Teilen laden (siehe UPDATE_QUELLE_TEIL_SCHWELLE): Teil fuer Teil anhaengen, nie die ganze Datei im Speicher. */
static int netzwerk_datei_in_teilen(struct netdev* dev, const char* relativer_pfad, const char* ziel_voller_pfad, uint32_t groesse) {
    int rl = strlen(relativer_pfad);
    char teilpfad[MANIFEST_PFAD_LAENGE + 16];
    if (rl + 12 >= (int)sizeof(teilpfad)) return -1;
    memcpy(teilpfad, relativer_pfad, (uint32_t)rl);
    char url[UPDATE_QUELLE_NETZWERK_MAX_URL + MANIFEST_PFAD_LAENGE + 16];
    uint8_t* puffer = (uint8_t*)kmalloc(UPDATE_QUELLE_TEIL_GROESSE);
    if (!puffer) return -1;
    vfs_delete(ziel_voller_pfad);
    if (vfs_create(ziel_voller_pfad) != 0) { kfree(puffer); return -1; }
    int fd = vfs_open(ziel_voller_pfad);
    if (fd < 0) { kfree(puffer); return -1; }
    int erg = 0;
    uint32_t fertig = 0;
    for (uint32_t nr = 0; fertig < groesse; nr++) {
        uint32_t soll = groesse - fertig; if (soll > UPDATE_QUELLE_TEIL_GROESSE) soll = UPDATE_QUELLE_TEIL_GROESSE;
        char* z = teilpfad + rl;
        memcpy(z, ".TEIL", 5); z += 5;
        z[0] = (char)('0' + (nr / 1000) % 10); z[1] = (char)('0' + (nr / 100) % 10); z[2] = (char)('0' + (nr / 10) % 10); z[3] = (char)('0' + nr % 10); z[4] = 0;
        if (netzwerk_url_bauen(url, sizeof(url), teilpfad) != 0) { erg = -1; break; }
        struct http_antwort antwort;
        int geladen = 0;
        for (int versuch = 0; versuch < 4 && !geladen; versuch++) {   /* ein Teil darf bis zu 3x wiederholt werden */
            int ok = http_get(dev, url, puffer, UPDATE_QUELLE_TEIL_GROESSE, &antwort);
            /* Genau die erwartete Teilgroesse, sonst nochmal (nie eine unvollstaendige Datei als fertig behandeln) */
            geladen = ok && antwort.status_code == 200 && !antwort.body_abgeschnitten && antwort.body_len == soll;
        }
        if (!geladen) { erg = -1; break; }
        if (vfs_write(fd, puffer, antwort.body_len) != (int)antwort.body_len) { erg = -1; break; }
        fertig += soll;
    }
    vfs_close(fd);
    kfree(puffer);
    if (erg != 0) vfs_delete(ziel_voller_pfad);   /* keine halbe Datei zuruecklassen */
    return erg;
}

static int netzwerk_datei_kopieren(void* kontext, const char* relativer_pfad, const char* ziel_voller_pfad, uint32_t groesse) {
    (void)kontext;

    struct netdev* dev = netdev_default();
    if (!dev) return -1;

    if (groesse > UPDATE_QUELLE_TEIL_SCHWELLE) return netzwerk_datei_in_teilen(dev, relativer_pfad, ziel_voller_pfad, groesse);

    char url[UPDATE_QUELLE_NETZWERK_MAX_URL + MANIFEST_PFAD_LAENGE + 2];
    if (netzwerk_url_bauen(url, sizeof(url), relativer_pfad) != 0) return -1;

    uint8_t* puffer = (uint8_t*)kmalloc(UPDATE_QUELLE_NETZWERK_DATEI_MAX);
    if (!puffer) return -1;

    struct http_antwort antwort;
    int ok = http_get(dev, url, puffer, UPDATE_QUELLE_NETZWERK_DATEI_MAX, &antwort);

    /* body_abgeschnitten explizit als Fehlschlag behandeln — eine
     * abgeschnittene Datei stillschweigend zu installieren waere
     * schlimmer, als gar nicht zu aktualisieren (Design-Regel 5/7). */
    if (!ok || antwort.status_code != 200 || antwort.body_abgeschnitten) {
        kfree(puffer);
        return -1;
    }

    vfs_delete(ziel_voller_pfad);   /* falls schon vorhanden */
    int erg = -1;
    if (vfs_create(ziel_voller_pfad) == 0) {
        int fd = vfs_open(ziel_voller_pfad);
        if (fd >= 0) {
            int geschrieben = vfs_write(fd, puffer, antwort.body_len);
            vfs_close(fd);
            erg = ((uint32_t)geschrieben == antwort.body_len) ? 0 : -1;
        }
    }

    kfree(puffer);
    return erg;
}

static int netzwerk_signatur_laden(void* kontext, char* puffer, uint32_t max) {
    (void)kontext;
    struct netdev* dev = netdev_default();
    if (!dev) return -1;
    char url[UPDATE_QUELLE_NETZWERK_MAX_URL + 16];
    if (netzwerk_url_bauen(url, sizeof(url), g_sig_name) != 0) return -1;
    struct http_antwort antwort;
    int ok = http_get(dev, url, (uint8_t*)puffer, max, &antwort);
    if (!ok || antwort.status_code != 200 || antwort.body_abgeschnitten || antwort.body_len == 0) return -1;
    return (int)antwort.body_len;
}

int update_quelle_netzwerk_einrichten(struct update_quelle* out, const char* basis_url) {
    namen_setzen("UPDATE.DAT", "UPDATE.SIG");
    int blen = strlen(basis_url);
    if (blen == 0 || blen >= UPDATE_QUELLE_NETZWERK_MAX_URL) return -1;

    /* "https://" wird nicht extra abgefangen — http_get() erkennt und
     * lehnt das schon selbst mit einer klaren Fehlermeldung ab, siehe
     * http.h. Keine doppelte Pruefung noetig. */
    memcpy(netzwerk_basis_url, basis_url, (uint32_t)(blen + 1));

    out->manifest_laden = netzwerk_manifest_laden;
    out->datei_kopieren = netzwerk_datei_kopieren;
    out->signatur_laden = netzwerk_signatur_laden;
    out->kontext = 0;   /* ungenutzt — Zustand liegt in netzwerk_basis_url, siehe dort */

    const char* praefix = "Netzwerk: ";
    int praefix_len = strlen(praefix);
    int gesamt = praefix_len + blen;
    if (gesamt >= (int)sizeof(out->beschreibung)) gesamt = (int)sizeof(out->beschreibung) - 1;
    memcpy(out->beschreibung, praefix, (uint32_t)praefix_len);
    int rest = gesamt - praefix_len;
    if (rest > 0) memcpy(out->beschreibung + praefix_len, basis_url, (uint32_t)rest);
    out->beschreibung[gesamt] = 0;

    return 0;
}
