/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "manifest.h"
#include "vfs.h"
#include "crc32.h"
#include "heap.h"
#include "string.h"
#include "rtc.h"

/*
 * Siehe manifest.h fuer die Einordnung.
 */

/* Sicherheitsgrenze gegen zu tiefe Verzeichnisbaeume — dieselbe
 * Lektion wie bei fat32_create_entry() diese Session schon einmal
 * gelernt (siehe dort): lieber eine klare Fehlermeldung als ein
 * Risiko fuer sehr tiefe/zirkulaere Strukturen. In der Praxis wird
 * diese Tiefe in diesem Dateisystem nie annaehernd erreicht. */
#define MANIFEST_MAX_TIEFE 32

static uint32_t manifest_eigenen_hash_berechnen(const struct manifest* m) {
    return crc32_berechnen((const void*)m->eintraege,
                           m->eintrag_anzahl * (uint32_t)sizeof(struct manifest_eintrag));
}

int manifest_laden_von(const char* pfad, struct manifest* out) {
    int fd = vfs_open(pfad);
    if (fd < 0) return -1;

    int n = vfs_read(fd, out, sizeof(struct manifest));
    vfs_close(fd);
    if (n != (int)sizeof(struct manifest)) return -1;

    if (out->eintrag_anzahl > MANIFEST_MAX_EINTRAEGE) return -1;   /* eindeutig beschaedigt */

    uint32_t echter_hash = manifest_eigenen_hash_berechnen(out);
    if (echter_hash != out->eigener_hash) return -2;   /* siehe manifest.h: Aufrufer MUSS das anders behandeln */

    return 0;
}

int manifest_laden(struct manifest* out) {
    return manifest_laden_von(MANIFEST_PFAD, out);
}

int manifest_speichern(struct manifest* m) {
    if (m->eintrag_anzahl > MANIFEST_MAX_EINTRAEGE) return -1;

    /* C:\SYSTEM\ existiert vermutlich schon (SYSTEM.DAT liegt dort),
     * aber sicherheitshalber anlegen — vfs_mkdir() auf einen
     * existierenden Ordner ist ein harmloser Fehlschlag, kein Grund
     * zum Abbrechen. */
    vfs_mkdir("C:\\SYSTEM");

    m->eigener_hash = manifest_eigenen_hash_berechnen(m);

    vfs_delete(MANIFEST_PFAD);   /* falls schon vorhanden — siehe
        * vfs_create()-Konvention anderswo in diesem Projekt (z.B.
        * konten_speichern() fuer SYSTEM.DAT), einfacher als ein
        * bestehendes File in-place zu ueberschreiben */
    if (vfs_create(MANIFEST_PFAD) != 0) return -1;

    int fd = vfs_open(MANIFEST_PFAD);
    if (fd < 0) return -1;

    int n = vfs_write(fd, m, sizeof(struct manifest));
    vfs_close(fd);
    return (n == (int)sizeof(struct manifest)) ? 0 : -1;
}

/* Ein Verzeichnis rekursiv durchsuchen und jede gefundene Datei in
 * m eintragen. wurzel_praefix ist das, was VOR dem aktuellen
 * relativen Pfad steht (z.B. "C:\" beim allerersten Aufruf) —
 * relativer_pfad_puffer sammelt den Pfad OHNE dieses Praefix (genau
 * das, was am Ende im Manifest-Eintrag landet, siehe manifest.h). */
/* CRC32 ueber eine Datei, in 64-KB-Stuecken gelesen (kein Puffer in
 * Dateigroesse -> kein Speicherleck/Heap-Ueberlauf bei grossen Dateien). */
static int datei_crc_streamen(int fd, uint32_t* out_crc, uint32_t* out_bytes) {
    enum { STUECK = 65536 };
    uint8_t* puffer = (uint8_t*)kmalloc(STUECK);
    if (!puffer) return -1;
    uint32_t crc = 0, gesamt = 0;
    for (;;) {
        int n = vfs_read(fd, puffer, STUECK);
        if (n <= 0) break;
        crc = crc32_weiter(crc, puffer, (uint32_t)n);
        gesamt += (uint32_t)n;
    }
    kfree(puffer);
    *out_crc = crc; *out_bytes = gesamt;
    return 0;
}

static int ordner_durchsuchen(struct manifest* out, const char* voller_pfad,
                              char* relativer_pfad_puffer, int tiefe) {
    if (tiefe > MANIFEST_MAX_TIEFE) return -1;

    int dh = vfs_opendir(voller_pfad);
    if (dh < 0) return 0;   /* nicht vorhanden/kein Ordner — kein Fehler, einfach nichts zu tun */

    struct vfs_dirent entry;
    while (vfs_readdir(dh, &entry) == 0) {
        if (strcmp(entry.name, ".") == 0 || strcmp(entry.name, "..") == 0) continue;

        int basis_laenge = strlen(relativer_pfad_puffer);
        int name_laenge = strlen(entry.name);
        if (basis_laenge + 1 + name_laenge >= MANIFEST_PFAD_LAENGE) {
            vfs_closedir(dh);
            return -1;   /* Pfad zu lang fuer unser Format — lieber
                          * ehrlich abbrechen als abschneiden */
        }

        char neuer_relativer_pfad[MANIFEST_PFAD_LAENGE];
        memcpy(neuer_relativer_pfad, relativer_pfad_puffer, (uint32_t)basis_laenge);
        int p = basis_laenge;
        if (p > 0) neuer_relativer_pfad[p++] = '\\';
        memcpy(neuer_relativer_pfad + p, entry.name, (uint32_t)name_laenge);
        neuer_relativer_pfad[p + name_laenge] = 0;

        char neuer_voller_pfad[260];
        int vplen = strlen(voller_pfad);
        if (vplen + 1 + name_laenge >= (int)sizeof(neuer_voller_pfad)) {
            vfs_closedir(dh);
            return -1;
        }
        memcpy(neuer_voller_pfad, voller_pfad, (uint32_t)vplen);
        p = vplen;
        if (neuer_voller_pfad[p - 1] != '\\') neuer_voller_pfad[p++] = '\\';
        memcpy(neuer_voller_pfad + p, entry.name, (uint32_t)name_laenge);
        neuer_voller_pfad[p + name_laenge] = 0;

        if (entry.attributes & VFS_ATTR_DIRECTORY) {
            if (ordner_durchsuchen(out, neuer_voller_pfad, neuer_relativer_pfad, tiefe + 1) != 0) {
                vfs_closedir(dh);
                return -1;
            }
            continue;
        }

        /* Manifest/Sicherungen NICHT ins Manifest selbst mit
         * aufnehmen — waere sonst zirkulaer (das Manifest muesste
         * sich selbst beschreiben, dessen Hash aendert sich aber mit
         * jedem neuen Eintrag). */
        if (strcmp(neuer_relativer_pfad, "SYSTEM\\MANIFEST.DAT") == 0) continue;

        if (out->eintrag_anzahl >= MANIFEST_MAX_EINTRAEGE) {
            vfs_closedir(dh);
            return -1;
        }

        int fd = vfs_open(neuer_voller_pfad);
        if (fd < 0) continue;   /* zwischen readdir und open verschwunden o.ae. — ueberspringen */

        uint32_t crc_neu = 0, bytes_neu = 0;
        int crc_ok = datei_crc_streamen(fd, &crc_neu, &bytes_neu);
        vfs_close(fd);
        if (crc_ok != 0) continue;

        struct manifest_eintrag* e = &out->eintraege[out->eintrag_anzahl];
        memset(e->pfad, 0, sizeof(e->pfad));
        memcpy(e->pfad, neuer_relativer_pfad, (uint32_t)strlen(neuer_relativer_pfad));
        e->groesse = bytes_neu;
        e->crc32 = crc_neu;
        e->version = 1;
        out->eintrag_anzahl++;
    }
    vfs_closedir(dh);
    return 0;
}

int manifest_erzeugen_aus_ordner(struct manifest* out, const char* wurzel) {
    memset(out, 0, sizeof(struct manifest));

    char relativer_pfad_puffer[MANIFEST_PFAD_LAENGE];
    relativer_pfad_puffer[0] = 0;

    if (ordner_durchsuchen(out, wurzel, relativer_pfad_puffer, 0) != 0) return -1;
    return (int)out->eintrag_anzahl;
}

int manifest_pruefen(const struct manifest* m, struct manifest_pruefergebnis* out_ergebnisse,
                     int max_ergebnisse) {
    int abweichungen = 0;

    for (uint32_t i = 0; i < m->eintrag_anzahl; i++) {
        const struct manifest_eintrag* e = &m->eintraege[i];

        char voller_pfad[260];
        int elen = strlen(e->pfad);
        if (elen + 4 >= (int)sizeof(voller_pfad)) continue;   /* sollte durch
            * MANIFEST_PFAD_LAENGE-Grenze beim Erzeugen nie vorkommen */
        memcpy(voller_pfad, "C:\\", 3);
        memcpy(voller_pfad + 3, e->pfad, (uint32_t)elen);
        voller_pfad[3 + elen] = 0;

        struct vfs_dirent info;
        if (vfs_stat(voller_pfad, &info) != 0) {
            if (abweichungen < max_ergebnisse) {
                struct manifest_pruefergebnis* r = &out_ergebnisse[abweichungen];
                memset(r, 0, sizeof(*r));
                memcpy(r->pfad, e->pfad, (uint32_t)elen);
                r->zustand = MANIFEST_FEHLT;
                r->erwartete_groesse = e->groesse;
                r->erwarteter_crc32 = e->crc32;
            }
            abweichungen++;
            continue;
        }

        int stimmt_ueberein = 1;
        uint32_t tatsaechlicher_crc32 = 0;

        if (info.size != e->groesse) {
            stimmt_ueberein = 0;
        } else {
            int fd = vfs_open(voller_pfad);
            if (fd < 0) {
                stimmt_ueberein = 0;
            } else {
                uint32_t bytes_neu = 0;
                int ok = datei_crc_streamen(fd, &tatsaechlicher_crc32, &bytes_neu);
                vfs_close(fd);
                if (ok != 0 || bytes_neu != info.size || tatsaechlicher_crc32 != e->crc32) stimmt_ueberein = 0;
            }
        }

        if (!stimmt_ueberein) {
            if (abweichungen < max_ergebnisse) {
                struct manifest_pruefergebnis* r = &out_ergebnisse[abweichungen];
                memset(r, 0, sizeof(*r));
                memcpy(r->pfad, e->pfad, (uint32_t)elen);
                r->zustand = MANIFEST_VERAENDERT;
                r->erwartete_groesse = e->groesse;
                r->tatsaechliche_groesse = info.size;
                r->erwarteter_crc32 = e->crc32;
                r->tatsaechlicher_crc32 = tatsaechlicher_crc32;
            }
            abweichungen++;
        }
    }

    return abweichungen;
}

static int pfad_im_manifest(const struct manifest* m, const char* pfad) {
    for (uint32_t i = 0; i < m->eintrag_anzahl; i++) {
        if (strcmp(m->eintraege[i].pfad, pfad) == 0) return 1;
    }
    return 0;
}

/* Dieselbe rekursive Baumdurchsuchung wie ordner_durchsuchen() oben,
 * aber mit umgekehrtem Zweck: nicht ins Manifest EINTRAGEN, sondern
 * gegen ein BESTEHENDES Manifest PRUEFEN, welche Dateien dort fehlen —
 * siehe manifest_zusaetzliche_suchen() in manifest.h fuer die
 * Begruendung, warum das eine eigene Funktion ist. */
static int zusaetzliche_durchsuchen(const struct manifest* m, const char* voller_pfad,
                                    char* relativer_pfad_puffer, int tiefe,
                                    struct manifest_pruefergebnis* out_ergebnisse,
                                    int max_ergebnisse, int* gefunden) {
    if (tiefe > MANIFEST_MAX_TIEFE) return -1;

    int dh = vfs_opendir(voller_pfad);
    if (dh < 0) return 0;

    struct vfs_dirent entry;
    while (vfs_readdir(dh, &entry) == 0) {
        if (strcmp(entry.name, ".") == 0 || strcmp(entry.name, "..") == 0) continue;

        int basis_laenge = strlen(relativer_pfad_puffer);
        int name_laenge = strlen(entry.name);
        if (basis_laenge + 1 + name_laenge >= MANIFEST_PFAD_LAENGE) {
            vfs_closedir(dh);
            return -1;
        }

        char neuer_relativer_pfad[MANIFEST_PFAD_LAENGE];
        memcpy(neuer_relativer_pfad, relativer_pfad_puffer, (uint32_t)basis_laenge);
        int p = basis_laenge;
        if (p > 0) neuer_relativer_pfad[p++] = '\\';
        memcpy(neuer_relativer_pfad + p, entry.name, (uint32_t)name_laenge);
        neuer_relativer_pfad[p + name_laenge] = 0;

        char neuer_voller_pfad[260];
        int vplen = strlen(voller_pfad);
        if (vplen + 1 + name_laenge >= (int)sizeof(neuer_voller_pfad)) {
            vfs_closedir(dh);
            return -1;
        }
        memcpy(neuer_voller_pfad, voller_pfad, (uint32_t)vplen);
        p = vplen;
        if (neuer_voller_pfad[p - 1] != '\\') neuer_voller_pfad[p++] = '\\';
        memcpy(neuer_voller_pfad + p, entry.name, (uint32_t)name_laenge);
        neuer_voller_pfad[p + name_laenge] = 0;

        if (entry.attributes & VFS_ATTR_DIRECTORY) {
            /* Sicherungs-Ordner NICHT mit durchsuchen — das sind
             * interne Schnappschuss-Kopien, keine "zusaetzlichen"
             * Nutzerdateien, siehe manifest.h. Jede andere
             * Ordnerstruktur (auch selbst angelegte) wird normal
             * durchsucht, genau wie bei ordner_durchsuchen(). */
            if (strcmp(neuer_relativer_pfad, "SYSTEM\\SICHERUNG") == 0) continue;
            if (zusaetzliche_durchsuchen(m, neuer_voller_pfad, neuer_relativer_pfad, tiefe + 1,
                                         out_ergebnisse, max_ergebnisse, gefunden) != 0) {
                vfs_closedir(dh);
                return -1;
            }
            continue;
        }

        /* Manifest selbst ist keine "zusaetzliche" Datei — dasselbe
         * Ausklammern wie in ordner_durchsuchen(). */
        if (strcmp(neuer_relativer_pfad, "SYSTEM\\MANIFEST.DAT") == 0) continue;

        if (pfad_im_manifest(m, neuer_relativer_pfad)) continue;

        if (*gefunden < max_ergebnisse) {
            struct manifest_pruefergebnis* r = &out_ergebnisse[*gefunden];
            memset(r, 0, sizeof(*r));
            memcpy(r->pfad, neuer_relativer_pfad, (uint32_t)strlen(neuer_relativer_pfad));
            r->zustand = MANIFEST_ZUSAETZLICH;
            r->tatsaechliche_groesse = entry.size;
        }
        (*gefunden)++;
    }
    vfs_closedir(dh);
    return 0;
}

int manifest_zusaetzliche_suchen(const struct manifest* m, const char* wurzel,
                                 struct manifest_pruefergebnis* out_ergebnisse, int max_ergebnisse) {
    char relativer_pfad_puffer[MANIFEST_PFAD_LAENGE];
    relativer_pfad_puffer[0] = 0;

    int gefunden = 0;
    if (zusaetzliche_durchsuchen(m, wurzel, relativer_pfad_puffer, 0,
                                 out_ergebnisse, max_ergebnisse, &gefunden) != 0) {
        return -1;
    }
    return gefunden;
}

/* Zwei Stellen mit fuehrender Null — kein sprintf() verfuegbar
 * (freestanding), also von Hand. */
static void zwei_stellen(char* ziel, uint32_t wert) {
    ziel[0] = (char)('0' + (wert / 10) % 10);
    ziel[1] = (char)('0' + wert % 10);
}

/* "\" durch "_" ersetzen — fuer den flachen Sicherungs-Dateinamen,
 * siehe manifest.h. */
static void pfad_abflachen(const char* relativer_pfad, char* out, size_t out_groesse) {
    size_t i = 0;
    for (; relativer_pfad[i] && i + 1 < out_groesse; i++) {
        out[i] = (relativer_pfad[i] == '\\') ? '_' : relativer_pfad[i];
    }
    out[i] = 0;
}

/* Jüngsten (lexikographisch letzten — funktioniert, weil unser
 * Datumsformat JJJJMMTT_HHMMSS von selbst chronologisch sortiert)
 * Sicherungsordner finden. Schreibt den vollen Pfad nach out, gibt 0
 * bei Erfolg zurueck, -1 wenn keine einzige Sicherung existiert. */
static int juengste_sicherung_finden(char* out, size_t out_groesse) {
    int dh = vfs_opendir(MANIFEST_SICHERUNG_ORDNER);
    if (dh < 0) return -1;

    char juengster_name[64];
    juengster_name[0] = 0;

    struct vfs_dirent entry;
    while (vfs_readdir(dh, &entry) == 0) {
        if (strcmp(entry.name, ".") == 0 || strcmp(entry.name, "..") == 0) continue;
        if (!(entry.attributes & VFS_ATTR_DIRECTORY)) continue;
        if (strcmp(entry.name, juengster_name) > 0) {
            size_t nlen = strlen(entry.name);
            if (nlen < sizeof(juengster_name)) {
                memcpy(juengster_name, entry.name, nlen + 1);
            }
        }
    }
    vfs_closedir(dh);

    if (juengster_name[0] == 0) return -1;

    int plen = strlen(MANIFEST_SICHERUNG_ORDNER);
    int nlen = strlen(juengster_name);
    if (plen + 1 + nlen >= (int)out_groesse) return -1;
    memcpy(out, MANIFEST_SICHERUNG_ORDNER, (uint32_t)plen);
    out[plen] = '\\';
    memcpy(out + plen + 1, juengster_name, (uint32_t)nlen);
    out[plen + 1 + nlen] = 0;
    return 0;
}

int manifest_datei_kopieren(const char* quelle, const char* ziel) {
    int fd_quelle = vfs_open(quelle);
    if (fd_quelle < 0) return -1;

    struct vfs_dirent info;
    if (vfs_stat(quelle, &info) != 0) { vfs_close(fd_quelle); return -1; }

    /* Stueckweise (4 MB): auch sehr grosse Dateien (Linux-Abbild, 256 MB) brauchen keinen Puffer in Dateigroesse */
    const uint32_t STUECK = 4u * 1024u * 1024u;
    uint8_t* puffer = (uint8_t*)kmalloc(STUECK);
    if (!puffer) { vfs_close(fd_quelle); return -1; }

    vfs_delete(ziel);   /* falls schon vorhanden */
    if (vfs_create(ziel) != 0) { kfree(puffer); vfs_close(fd_quelle); return -1; }
    int fd_ziel = vfs_open(ziel);
    if (fd_ziel < 0) { kfree(puffer); vfs_close(fd_quelle); return -1; }

    int ok = 1; uint32_t fertig = 0;
    while (fertig < info.size) {
        uint32_t n = info.size - fertig; if (n > STUECK) n = STUECK;
        int gelesen = vfs_read(fd_quelle, puffer, n);
        if (gelesen != (int)n) { ok = 0; break; }
        if (vfs_write(fd_ziel, puffer, n) != (int)n) { ok = 0; break; }
        fertig += n;
    }
    vfs_close(fd_ziel);
    vfs_close(fd_quelle);
    kfree(puffer);
    return ok ? 0 : -1;
}

int manifest_sicherung_erstellen(const struct manifest* m) {
    vfs_mkdir("C:\\SYSTEM");                    /* existiert vermutlich schon */
    vfs_mkdir(MANIFEST_SICHERUNG_ORDNER);       /* existiert vielleicht schon */

    struct rtc_time jetzt;
    rtc_read(&jetzt);

    char ordnername[32];
    int p = 0;
    /* Jahr ist bereits vierstellig (siehe rtc.h: uint16_t year) —
     * hier absichtlich keine zwei-stellige Kuerzung wie beim
     * Rest, sonst waere JJJJMMTT nicht mehr eindeutig sortierbar
     * ueber Jahrzehnte hinweg. */
    ordnername[p++] = (char)('0' + (jetzt.year / 1000) % 10);
    ordnername[p++] = (char)('0' + (jetzt.year / 100) % 10);
    ordnername[p++] = (char)('0' + (jetzt.year / 10) % 10);
    ordnername[p++] = (char)('0' + jetzt.year % 10);
    zwei_stellen(ordnername + p, jetzt.month); p += 2;
    zwei_stellen(ordnername + p, jetzt.day); p += 2;
    ordnername[p++] = '_';
    zwei_stellen(ordnername + p, jetzt.hours); p += 2;
    zwei_stellen(ordnername + p, jetzt.minutes); p += 2;
    zwei_stellen(ordnername + p, jetzt.seconds); p += 2;
    ordnername[p] = 0;

    char sicherungs_ordner[80];
    int slen = strlen(MANIFEST_SICHERUNG_ORDNER);
    memcpy(sicherungs_ordner, MANIFEST_SICHERUNG_ORDNER, (uint32_t)slen);
    sicherungs_ordner[slen] = '\\';
    memcpy(sicherungs_ordner + slen + 1, ordnername, (uint32_t)(p + 1));

    if (vfs_mkdir(sicherungs_ordner) != 0) return -1;

    /* Index sammeln (Original-Pfade der TATSAECHLICH gesicherten
     * Dateien, siehe manifest.h) — am Ende in eine Datei im
     * Sicherungsordner geschrieben. Ueber kmalloc statt auf dem
     * Stack, das koennen bei voller Belegung ueber 100 KB werden. */
    char (*index)[MANIFEST_PFAD_LAENGE] = (char (*)[MANIFEST_PFAD_LAENGE])
        kmalloc((size_t)m->eintrag_anzahl * MANIFEST_PFAD_LAENGE);
    uint32_t index_anzahl = 0;

    for (uint32_t i = 0; i < m->eintrag_anzahl; i++) {
        const struct manifest_eintrag* e = &m->eintraege[i];

        char quelle[260];
        int elen = strlen(e->pfad);
        if (elen + 4 >= (int)sizeof(quelle)) return -1;
        memcpy(quelle, "C:\\", 3);
        memcpy(quelle + 3, e->pfad, (uint32_t)elen);
        quelle[3 + elen] = 0;

        /* Datei kann fehlen (genau das, was eine Sicherung u.U. spaeter
         * beheben soll) — das ist beim SICHERN selbst kein Fehler,
         * einfach ueberspringen. */
        if (!vfs_exists(quelle)) continue;

        char flacher_name[MANIFEST_PFAD_LAENGE];
        pfad_abflachen(e->pfad, flacher_name, sizeof(flacher_name));

        char ziel[340];
        int solen = strlen(sicherungs_ordner);
        int flen = strlen(flacher_name);
        if (solen + 1 + flen >= (int)sizeof(ziel)) return -1;
        memcpy(ziel, sicherungs_ordner, (uint32_t)solen);
        ziel[solen] = '\\';
        memcpy(ziel + solen + 1, flacher_name, (uint32_t)flen);
        ziel[solen + 1 + flen] = 0;

        if (manifest_datei_kopieren(quelle, ziel) != 0) return -1;

        memset(index[index_anzahl], 0, MANIFEST_PFAD_LAENGE);
        memcpy(index[index_anzahl], e->pfad, (uint32_t)elen);
        index_anzahl++;
    }

    /* Index-Datei schreiben: Anzahl (uint32_t) gefolgt von
     * index_anzahl festgroessen Pfad-Eintraegen. */
    char index_pfad[100];
    int solen = strlen(sicherungs_ordner);
    memcpy(index_pfad, sicherungs_ordner, (uint32_t)solen);
    memcpy(index_pfad + solen, "\\SICHERUNG_INDEX.DAT", 22);   /* inkl. Nullterminierung */

    vfs_delete(index_pfad);
    if (vfs_create(index_pfad) != 0) return -1;
    int fd = vfs_open(index_pfad);
    if (fd < 0) return -1;
    int ok = 1;
    if (vfs_write(fd, &index_anzahl, sizeof(index_anzahl)) != (int)sizeof(index_anzahl)) ok = 0;
    if (ok && index_anzahl > 0) {
        int schreib_groesse = (int)(index_anzahl * MANIFEST_PFAD_LAENGE);
        if (vfs_write(fd, index, (uint32_t)schreib_groesse) != schreib_groesse) ok = 0;
    }
    vfs_close(fd);

    return ok ? 0 : -1;
}

int manifest_sicherungen_auflisten(char namen[][MANIFEST_SICHERUNG_NAME_LAENGE], int max_anzahl) {
    int dh = vfs_opendir(MANIFEST_SICHERUNG_ORDNER);
    if (dh < 0) return 0;

    int anzahl = 0;
    struct vfs_dirent entry;
    while (vfs_readdir(dh, &entry) == 0 && anzahl < max_anzahl) {
        if (strcmp(entry.name, ".") == 0 || strcmp(entry.name, "..") == 0) continue;
        if (!(entry.attributes & VFS_ATTR_DIRECTORY)) continue;

        size_t nlen = strlen(entry.name);
        if (nlen >= MANIFEST_SICHERUNG_NAME_LAENGE) continue;
        memcpy(namen[anzahl], entry.name, nlen + 1);
        anzahl++;
    }
    vfs_closedir(dh);

    /* Neueste zuerst — einfache Einfuegesortierung reicht bei
     * hoechstens MANIFEST_SICHERUNGEN_MAX (64) Eintraegen locker. */
    for (int i = 1; i < anzahl; i++) {
        char tmp[MANIFEST_SICHERUNG_NAME_LAENGE];
        memcpy(tmp, namen[i], sizeof(tmp));
        int j = i - 1;
        while (j >= 0 && strcmp(namen[j], tmp) < 0) {
            memcpy(namen[j + 1], namen[j], sizeof(tmp));
            j--;
        }
        memcpy(namen[j + 1], tmp, sizeof(tmp));
    }

    return anzahl;
}

int manifest_sicherung_dateien_auflisten(const char* sicherungs_name,
                                         char pfade[][MANIFEST_PFAD_LAENGE], int max_anzahl) {
    char index_pfad[100];
    int plen = strlen(MANIFEST_SICHERUNG_ORDNER);
    int nlen = strlen(sicherungs_name);
    if (plen + 1 + nlen + 22 >= (int)sizeof(index_pfad)) return -1;
    memcpy(index_pfad, MANIFEST_SICHERUNG_ORDNER, (uint32_t)plen);
    index_pfad[plen] = '\\';
    memcpy(index_pfad + plen + 1, sicherungs_name, (uint32_t)nlen);
    memcpy(index_pfad + plen + 1 + nlen, "\\SICHERUNG_INDEX.DAT", 22);

    int fd = vfs_open(index_pfad);
    if (fd < 0) return -1;

    uint32_t index_anzahl = 0;
    if (vfs_read(fd, &index_anzahl, sizeof(index_anzahl)) != (int)sizeof(index_anzahl)) {
        vfs_close(fd);
        return -1;
    }

    int gelesen_anzahl = (int)index_anzahl;
    if (gelesen_anzahl > max_anzahl) gelesen_anzahl = max_anzahl;

    if (gelesen_anzahl > 0) {
        int lese_groesse = gelesen_anzahl * MANIFEST_PFAD_LAENGE;
        if (vfs_read(fd, pfade, (uint32_t)lese_groesse) != lese_groesse) {
            vfs_close(fd);
            return -1;
        }
    }
    vfs_close(fd);
    return gelesen_anzahl;
}

int manifest_datei_wiederherstellen_aus(const char* sicherungs_name, const char* relativer_pfad) {
    char flacher_name[MANIFEST_PFAD_LAENGE];
    pfad_abflachen(relativer_pfad, flacher_name, sizeof(flacher_name));

    char quelle[340];
    int plen = strlen(MANIFEST_SICHERUNG_ORDNER);
    int slen = strlen(sicherungs_name);
    int flen = strlen(flacher_name);
    if (plen + 1 + slen + 1 + flen >= (int)sizeof(quelle)) return -1;
    memcpy(quelle, MANIFEST_SICHERUNG_ORDNER, (uint32_t)plen);
    quelle[plen] = '\\';
    memcpy(quelle + plen + 1, sicherungs_name, (uint32_t)slen);
    quelle[plen + 1 + slen] = '\\';
    memcpy(quelle + plen + 1 + slen + 1, flacher_name, (uint32_t)flen);
    quelle[plen + 1 + slen + 1 + flen] = 0;

    if (!vfs_exists(quelle)) return -1;

    char ziel[260];
    int elen = strlen(relativer_pfad);
    if (elen + 4 >= (int)sizeof(ziel)) return -1;
    memcpy(ziel, "C:\\", 3);
    memcpy(ziel + 3, relativer_pfad, (uint32_t)elen);
    ziel[3 + elen] = 0;

    return manifest_datei_kopieren(quelle, ziel);
}

int manifest_datei_wiederherstellen(const char* relativer_pfad) {
    char sicherungs_ordner[80];
    if (juengste_sicherung_finden(sicherungs_ordner, sizeof(sicherungs_ordner)) != 0) return -1;

    char flacher_name[MANIFEST_PFAD_LAENGE];
    pfad_abflachen(relativer_pfad, flacher_name, sizeof(flacher_name));

    char quelle[340];
    int solen = strlen(sicherungs_ordner);
    int flen = strlen(flacher_name);
    if (solen + 1 + flen >= (int)sizeof(quelle)) return -1;
    memcpy(quelle, sicherungs_ordner, (uint32_t)solen);
    quelle[solen] = '\\';
    memcpy(quelle + solen + 1, flacher_name, (uint32_t)flen);
    quelle[solen + 1 + flen] = 0;

    if (!vfs_exists(quelle)) return -1;

    char ziel[260];
    int elen = strlen(relativer_pfad);
    if (elen + 4 >= (int)sizeof(ziel)) return -1;
    memcpy(ziel, "C:\\", 3);
    memcpy(ziel + 3, relativer_pfad, (uint32_t)elen);
    ziel[3 + elen] = 0;

    return manifest_datei_kopieren(quelle, ziel);
}
