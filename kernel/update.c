/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "config.h"
#include "../boot/pruefsumme.h"
#include "update.h"
#include "crc32.h"
#include "vfs.h"
#include "heap.h"
#include "string.h"
#include "update_signatur.h"
#include "programme.h"
#include "timer.h"
#include "wm.h"

/*
 * Siehe update.h fuer die Einordnung.
 */

/* Eintrag mit passendem Pfad in einem Manifest suchen, 0 wenn nicht
 * gefunden. Lineare Suche — bei hoechstens MANIFEST_MAX_EINTRAEGE
 * (512) Eintraegen kein Problem, kommt hier nur beim Update-Vergleich
 * vor (nicht in einer heissen Schleife). */
/* Pfadvergleich ohne Beachtung der Gross-/Kleinschreibung (FAT32 unterscheidet sie nicht; je nach
 * Anlegeweg steht "kernel.bin" oder "KERNEL.BIN" im Manifest). */
static int pfad_gleich(const char* a, const char* b) {
    for (;; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'a' && x <= 'z') x = (char)(x - 32);
        if (y >= 'a' && y <= 'z') y = (char)(y - 32);
        if (x != y) return 0;
        if (!x) return 1;
    }
}

static const struct manifest_eintrag* eintrag_finden(const struct manifest* m, const char* pfad) {
    for (uint32_t i = 0; i < m->eintrag_anzahl; i++) {
        if (pfad_gleich(m->eintraege[i].pfad, pfad)) return &m->eintraege[i];
    }
    return 0;
}

static struct manifest_eintrag* eintrag_finden_veraenderbar(struct manifest* m, const char* pfad) {
    for (uint32_t i = 0; i < m->eintrag_anzahl; i++) {
        if (pfad_gleich(m->eintraege[i].pfad, pfad)) return &m->eintraege[i];
    }
    return 0;
}

/* Endet text (ohne Pfad) ohne Beachtung der Gross-/Kleinschreibung genau auf ende? (ganzer Name) */
static int endet_auf_ci(const char* text, const char* ende) {
    int tl = (int)strlen(text), el = (int)strlen(ende);
    if (tl != el) return 0;
    for (int i = 0; i < el; i++) {
        char a = text[i], b = ende[i];
        if (a >= 'a' && a <= 'z') a = (char)(a - 32);
        if (b >= 'a' && b <= 'z') b = (char)(b - 32);
        if (a != b) return 0;
    }
    return 1;
}

/* ─── Protokoll eines laufenden Austauschs (Nov 2026) ───
 * Vor jeder Datei steht ihr Zielpfad in UPDATE_LAUF_PFAD, nach dem Update wird die Datei geloescht. Bricht das Update ab
 * (Strom weg), findet update_reste_tick() beim naechsten Start genau diesen Ordner und fragt, was mit den Resten
 * (~UPDNEU.TMP, ~UPDALT.TMP) passiert. */
#define UPDATE_LAUF_PFAD "C:\\WIN95OS\\UPDATE.LAUF"
static void lauf_merken(const char* ziel) {
    vfs_delete(UPDATE_LAUF_PFAD);
    if (vfs_create(UPDATE_LAUF_PFAD) != 0) return;
    int fd = vfs_open(UPDATE_LAUF_PFAD);
    if (fd < 0) return;
    vfs_write(fd, ziel, (size_t)strlen(ziel));
    vfs_close(fd);
}

int update_vergleichen(const struct manifest* aktuell, const struct manifest* update,
                       struct update_eintrag* out_eintraege, int max_eintraege) {
    int gefunden = 0;

    for (uint32_t i = 0; i < update->eintrag_anzahl; i++) {
        const struct manifest_eintrag* u = &update->eintraege[i];
        const struct manifest_eintrag* a = eintrag_finden(aktuell, u->pfad);
        uint32_t installierte_version = a ? a->version : 0;

        if (u->version <= installierte_version) continue;   /* nichts Neueres */

        if (gefunden < max_eintraege) {
            struct update_eintrag* e = &out_eintraege[gefunden];
            memset(e, 0, sizeof(*e));
            memcpy(e->pfad, u->pfad, sizeof(e->pfad));
            e->installierte_version = installierte_version;
            e->update_version = u->version;
            e->neue_groesse = u->groesse;
        }
        gefunden++;
    }

    return gefunden;
}

int update_anwenden(struct update_quelle* quelle, const struct manifest* update,
                    const char* const* ausgewaehlte_pfade, int ausgewaehlte_anzahl,
                    struct manifest* system_manifest_inout, const struct update_signatur* sig) {
    int erfolgreich = 0;
    int signiert = sig && sig->zustand == USIG_OK;

    for (int i = 0; i < ausgewaehlte_anzahl; i++) {
        const char* pfad = ausgewaehlte_pfade[i];
        const struct manifest_eintrag* u = eintrag_finden(update, pfad);
        if (!u) continue;   /* sollte nicht vorkommen — Pfad kam ja aus update_vergleichen() */

        char ziel_voller_pfad[260];
        int plen = strlen(pfad);
        if (plen + 4 >= (int)sizeof(ziel_voller_pfad)) continue;
        memcpy(ziel_voller_pfad, "C:\\", 3);
        memcpy(ziel_voller_pfad + 3, pfad, (uint32_t)plen);
        ziel_voller_pfad[3 + plen] = 0;
        lauf_merken(ziel_voller_pfad);

        /* Fehlende Ordner anlegen (z.B. C:\WIN95OS\SCHRIFTEN bei neuen Dateien); schon vorhandene bleiben unberuehrt (Fehler wird ignoriert). */
        for (int k = 4; k < 3 + plen; k++) {
            if (ziel_voller_pfad[k] != '\\') continue;
            char teil[260];
            memcpy(teil, ziel_voller_pfad, (uint32_t)k);
            teil[k] = 0;
            vfs_mkdir(teil);
        }

        const struct update_sig_eintrag* se_sig = 0;
        if (signiert) {
            se_sig = update_signatur_eintrag(sig, pfad);
            if (!se_sig || se_sig->groesse != u->groesse) continue;   /* nicht signiert: nicht einspielen */
        }

        /* Erst in eine temporaere Datei im selben Ordner laden (vfs_rename geht nur innerhalb
         * eines Ordners), pruefen, dann austauschen. */
        char neu_pfad[260], alt_pfad[260];
        {
            int ordner_ende = 3 + plen;
            while (ordner_ende > 3 && ziel_voller_pfad[ordner_ende - 1] != '\\') ordner_ende--;
            if (ordner_ende + 12 >= (int)sizeof(neu_pfad)) continue;
            memcpy(neu_pfad, ziel_voller_pfad, (uint32_t)ordner_ende);
            memcpy(alt_pfad, ziel_voller_pfad, (uint32_t)ordner_ende);
            memcpy(neu_pfad + ordner_ende, "~UPDNEU.TMP", 12);
            memcpy(alt_pfad + ordner_ende, "~UPDALT.TMP", 12);
        }
        vfs_delete(neu_pfad);
        if (quelle->datei_kopieren(quelle->kontext, pfad, neu_pfad, u->groesse) != 0) { vfs_delete(neu_pfad); continue; }

        /* Sofort verifizieren — siehe update.h: "verhindert, dass ein
         * Kopierfehler unbemerkt bleibt". Ein Kopierfehler, der die
         * Groesse aendert, waere schon in manifest_datei_kopieren()
         * selbst aufgefallen (Rueckgabewert != 0) — hier geht es vor
         * allem um stille Bitfehler beim Schreiben, die eine reine
         * Erfolg/Fehler-Rueckgabe nicht erkennen wuerde. */
        struct vfs_dirent info;
        if (vfs_stat(neu_pfad, &info) != 0 || info.size != u->groesse) { vfs_delete(neu_pfad); continue; }

        int fd = vfs_open(neu_pfad);
        if (fd < 0) { vfs_delete(neu_pfad); continue; }
        /* CRC fortlaufend in 1-MB-Stuecken (auch fuer Dateien von 256 MB: nie die ganze Datei im Speicher) */
        uint8_t* puffer = (uint8_t*)kmalloc(1024 * 1024);
        if (!puffer) { vfs_close(fd); continue; }
        uint32_t tatsaechlicher_crc32 = 0; uint32_t gesamt = 0; int lesefehler = 0;
        for (;;) {
            int gelesen = vfs_read(fd, puffer, 1024 * 1024);
            if (gelesen < 0) { lesefehler = 1; break; }
            if (gelesen == 0) break;
            tatsaechlicher_crc32 = crc32_weiter(tatsaechlicher_crc32, puffer, (uint32_t)gelesen);
            gesamt += (uint32_t)gelesen;
        }
        vfs_close(fd);
        kfree(puffer);
        if (lesefehler || gesamt != u->groesse) { vfs_delete(neu_pfad); continue; }
        if (tatsaechlicher_crc32 != u->crc32) { vfs_delete(neu_pfad); continue; }   /* verifiziert NICHT —
            * alte Datei bleibt, Manifest wird nicht aktualisiert */

        if (se_sig) {
            uint8_t ist[32]; uint32_t ist_groesse = 0;
            if (update_datei_sha256(neu_pfad, ist, &ist_groesse) != 0 || ist_groesse != u->groesse ||
                memcmp(ist, se_sig->sha256, 32) != 0) {
                vfs_delete(neu_pfad);   /* passt nicht zur Signatur: nie einspielen */
                continue;
            }
        }

        /* Austauschen: alt -> ~UPDALT.TMP, neu -> Zielname, dann alt loeschen. Misslingt der
         * zweite Schritt, kommt die alte Datei zurueck. */
        {
            const char* zielname = ziel_voller_pfad + 3 + plen;
            while (zielname > ziel_voller_pfad && zielname[-1] != '\\') zielname--;
            int hatte_alte = vfs_exists(ziel_voller_pfad);
            vfs_delete(alt_pfad);
            if (hatte_alte && vfs_rename(ziel_voller_pfad, "~UPDALT.TMP") != 0) { vfs_delete(neu_pfad); continue; }
            if (vfs_rename(neu_pfad, zielname) != 0) {
                if (hatte_alte) vfs_rename(alt_pfad, zielname);
                vfs_delete(neu_pfad);
                continue;
            }
            if (hatte_alte) vfs_delete(alt_pfad);
        }

        /* Wurde der Kernel oder der Loader erneuert, passt die alte Begleit-Pruefsumme
         * (KERNEL.SUM / BOOTX64.SUM, siehe boot/pruefsumme.h) nicht mehr: aus dem eben gegen das
         * Manifest verifizierten Stand (Groesse + CRC-32) neu schreiben, sonst zeigte der Start
         * die Pruefsummen-Warnung. Gilt fuer jede Fundstelle (C:\KERNEL.BIN, C:\EFI\WIN95OS\BOOTX64.EFI,
         * C:\EFI\BOOT\BOOTX64.EFI). BOOTMGR.EFI: eine schon vorhandene BOOTMGR.SUM wird mit erneuert;
         * gibt es keine, wird auch keine angelegt (es prueft sie niemand). */
        {
            int pl = plen;
            int basis = pl; while (basis > 0 && pfad[basis - 1] != '\\' && pfad[basis - 1] != '/') basis--;
            const char* name = pfad + basis;
            int summe_noetig = 0, nur_wenn_vorhanden = 0;
            if (endet_auf_ci(name, "KERNEL.BIN") || endet_auf_ci(name, "BOOTX64.EFI")) summe_noetig = 1;
            else if (endet_auf_ci(name, "BOOTMGR.EFI")) { summe_noetig = 1; nur_wenn_vorhanden = 1; }
            if (summe_noetig) {
                char sum_pfad[260];
                int zl = 3 + pl;
                memcpy(sum_pfad, ziel_voller_pfad, (uint32_t)zl);
                sum_pfad[zl - 3] = 'S'; sum_pfad[zl - 2] = 'U'; sum_pfad[zl - 1] = 'M'; sum_pfad[zl] = 0;
                if (!nur_wenn_vorhanden || vfs_exists(sum_pfad)) {
                    struct ps_summe ps = { (unsigned long long)u->groesse, u->crc32 };
                    char zeile[64];
                    int n = ps_format(&ps, zeile);
                    vfs_delete(sum_pfad);
                    if (vfs_create(sum_pfad) == 0) {
                        int sfd = vfs_open(sum_pfad);
                        if (sfd >= 0) { vfs_write(sfd, zeile, (size_t)n); vfs_close(sfd); }
                    }
                    /* Die Systempruefung ueberwacht auch die .SUM-Datei selbst (das Manifest entsteht aus
                     * dem ganzen Laufwerk): ihren Eintrag nachziehen, sonst meldete sie danach "veraendert".
                     * Nur wenn es schon einen Eintrag gibt - es wird keiner neu angelegt. */
                    {
                        char rel_sum[MANIFEST_PFAD_LAENGE];
                        if (pl < (int)sizeof(rel_sum)) {
                            memcpy(rel_sum, pfad, (uint32_t)pl);
                            rel_sum[pl - 3] = 'S'; rel_sum[pl - 2] = 'U'; rel_sum[pl - 1] = 'M'; rel_sum[pl] = 0;
                            struct manifest_eintrag* se = eintrag_finden_veraenderbar(system_manifest_inout, rel_sum);
                            if (se) { se->groesse = (uint32_t)n; se->crc32 = crc32_berechnen(zeile, (uint32_t)n); }
                        }
                    }
                }
            }
        }

        /* Erfolgreich kopiert und verifiziert — System-Manifest
         * aktualisieren (bestehenden Eintrag ersetzen oder, falls die
         * Komponente neu ist, anhaengen). */
        struct manifest_eintrag* bestehender = eintrag_finden_veraenderbar(system_manifest_inout, pfad);
        if (bestehender) {
            *bestehender = *u;
        } else if (system_manifest_inout->eintrag_anzahl < MANIFEST_MAX_EINTRAEGE) {
            system_manifest_inout->eintraege[system_manifest_inout->eintrag_anzahl] = *u;
            system_manifest_inout->eintrag_anzahl++;
        } else {
            continue;   /* Manifest voll — Datei ist zwar jetzt korrekt
                        * auf der Platte, wird aber nicht mehr
                        * ueberwacht. Selten genug (512 Eintraege), um
                        * das hinzunehmen statt die ganze Operation
                        * daran scheitern zu lassen. */
        }

        erfolgreich++;
    }

    vfs_delete(UPDATE_LAUF_PFAD);   /* Update zu Ende: nichts mehr offen */
    return erfolgreich;
}

/* ─── Reste eines abgebrochenen Updates (beim Start) ─── */
static char reste_ziel[260], reste_neu[260], reste_alt[260];
static int reste_fehlt;   /* 1 = Zieldatei fehlt, ~UPDALT.TMP ist die alte Fassung */

static void reste_antwort(int ja) {
    if (ja) {
        if (reste_fehlt) {
            const char* name = reste_ziel + strlen(reste_ziel);
            while (name > reste_ziel && name[-1] != '\\') name--;
            if (vfs_rename(reste_alt, name) != 0) {
                programm_hinweis_open("Update", "Die alte Fassung liess sich nicht", "zurueckholen. Sie liegt weiter als", reste_alt);
                vfs_delete(UPDATE_LAUF_PFAD);
                return;
            }
        } else vfs_delete(reste_alt);
        vfs_delete(reste_neu);
    }
    /* Nein: Dateien bleiben liegen (Systempruefung zeigt sie unter "Zusaetzlich"), es wird nicht bei jedem Start erneut gefragt */
    vfs_delete(UPDATE_LAUF_PFAD);
}

void update_reste_tick(void) {
    static int erledigt = 0;
    if (erledigt || timer_get_ticks() < 1500 || wm_modal_aktiv()) return;   /* erst wenn die Oberflaeche steht */
    erledigt = 1;
    int fd = vfs_open(UPDATE_LAUF_PFAD);
    if (fd < 0) return;
    int n = vfs_read(fd, reste_ziel, sizeof(reste_ziel) - 1);
    vfs_close(fd);
    if (n <= 3) { vfs_delete(UPDATE_LAUF_PFAD); return; }
    reste_ziel[n] = 0;
    int ordner = n;
    while (ordner > 3 && reste_ziel[ordner - 1] != '\\') ordner--;
    if (ordner + 12 >= (int)sizeof(reste_neu)) { vfs_delete(UPDATE_LAUF_PFAD); return; }
    memcpy(reste_neu, reste_ziel, (size_t)ordner); memcpy(reste_neu + ordner, "~UPDNEU.TMP", 12);
    memcpy(reste_alt, reste_ziel, (size_t)ordner); memcpy(reste_alt + ordner, "~UPDALT.TMP", 12);
    int hat_neu = vfs_exists(reste_neu), hat_alt = vfs_exists(reste_alt);
    reste_fehlt = !vfs_exists(reste_ziel) && hat_alt;
    if (!hat_neu && !hat_alt) { vfs_delete(UPDATE_LAUF_PFAD); return; }   /* nichts liegen geblieben */
    /* Zeile 2: Zielpfad, bei Bedarf vorne gekuerzt (die Warnung zeigt hoechstens ~40 Zeichen) */
    static char z2[48];
    const char* zp = reste_ziel; int zl = (int)strlen(zp);
    if (zl > 40) { z2[0] = z2[1] = z2[2] = '.'; memcpy(z2 + 3, zp + zl - 37, 38); } else memcpy(z2, zp, (size_t)zl + 1);
    warnung_pruefen(2, "Update unterbrochen", "Ein Update wurde unterbrochen bei:", z2,
                    reste_fehlt ? "Alte Fassung zurueck, Reste loeschen?" : "Liegen gebliebene Reste loeschen?",
                    reste_antwort);
}

int update_einstellungen_laden(struct update_einstellungen* out) {
    config_datei_verlegen(UPDATE_EINSTELLUNGEN_PFAD, UPDATE_EINSTELLUNGEN_PFAD_ALT);
    int fd = vfs_open(UPDATE_EINSTELLUNGEN_PFAD);
    if (fd < 0) {
        /* Kein Fehler — siehe update.h: ganz normaler Zustand vor der
         * ersten Einrichtung. */
        memset(out, 0, sizeof(*out));
        out->automatisch_pruefen = 1;
        return 0;
    }
    int n = vfs_read(fd, out, sizeof(*out));
    vfs_close(fd);
    if (n != (int)sizeof(*out)) {
        memset(out, 0, sizeof(*out));
        out->automatisch_pruefen = 1;
    }
    return 0;
}

int update_einstellungen_speichern(const struct update_einstellungen* e) {
    vfs_mkdir("C:\\WIN95OS");
    vfs_delete(UPDATE_EINSTELLUNGEN_PFAD);
    if (vfs_create(UPDATE_EINSTELLUNGEN_PFAD) != 0) return -1;

    int fd = vfs_open(UPDATE_EINSTELLUNGEN_PFAD);
    if (fd < 0) return -1;
    int n = vfs_write(fd, e, sizeof(*e));
    vfs_close(fd);
    return (n == (int)sizeof(*e)) ? 0 : -1;
}
