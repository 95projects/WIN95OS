/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "config.h"
#include "../boot/pruefsumme.h"
#include "update.h"
#include "installer_boot.h"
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
#define UPDATE_LAUF_PFAD "C:\\WIN95OS\\SYSTEM\\UPDATE.LAUF"
static void lauf_merken(const char* ziel) {
    vfs_delete(UPDATE_LAUF_PFAD);
    if (vfs_create(UPDATE_LAUF_PFAD) != 0) return;
    int fd = vfs_open(UPDATE_LAUF_PFAD);
    if (fd < 0) return;
    vfs_write(fd, ziel, (size_t)strlen(ziel));
    vfs_close(fd);
}

/* FAT-Datum/-Zeit als Unix-Zeit (Zeitzone unbeachtet: auf ein paar Stunden kommt es hier nicht an) */
static uint32_t fat_zu_unix(uint16_t datum, uint16_t zeit) {
    int y = 1980 + (datum >> 9), m = (datum >> 5) & 15, d = datum & 31;
    if (!m || !d) return 0;
    y -= m <= 2;
    int era = y / 400, yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    uint32_t tage = (uint32_t)(era * 146097 + doe - 719468);
    return tage * 86400u + (uint32_t)(zeit >> 11) * 3600u + (uint32_t)((zeit >> 5) & 63) * 60u + (uint32_t)(zeit & 31) * 2u;
}

/* CRC32 der Datei in 1-MB-Stuecken. 0 = ok */
static int datei_crc(const char* pfad, uint32_t* crc) {
    int fd = vfs_open(pfad);
    if (fd < 0) return -1;
    uint8_t* puffer = (uint8_t*)kmalloc(1024 * 1024);
    if (!puffer) { vfs_close(fd); return -1; }
    uint32_t c = 0; int n;
    while ((n = vfs_read(fd, puffer, 1024 * 1024)) > 0) c = crc32_weiter(c, puffer, (uint32_t)n);
    vfs_close(fd);
    kfree(puffer);
    *crc = c;
    return n < 0 ? -1 : 0;
}

/* ─── Loader am Firmware-Standardpfad (EFI\BOOT\BOOTX64.EFI) ─── */
#define BOOTKOPIE_ZIEL   "C:\\" UPDATE_BOOTKOPIE
#define BOOTKOPIE_QUELLE "C:\\" UPDATE_LADER

/* 0 = nichts zu tun, 1 = dort liegt ein veralteter Loader, 2 = dort liegt noch der Bootmanager. */
static int bootkopie_stand(const struct manifest* update) {
    if (!vfs_exists(BOOTKOPIE_ZIEL) || !vfs_exists(BOOTKOPIE_QUELLE)) return 0;
    int art = win95os_efi_art(BOOTKOPIE_ZIEL);
    if (art == WIN95OS_EFI_FREMD) return 0;
    const struct manifest_eintrag* u = update ? eintrag_finden(update, UPDATE_LADER) : 0;
    /* Den Bootmanager ersetzt nur ein Loader, der Win95OS danach auch an die erste Stelle der Firmware setzt. */
    if (art == WIN95OS_EFI_MANAGER) return (u || win95os_lader_setzt_reihenfolge(BOOTKOPIE_QUELLE)) ? 2 : 0;
    uint32_t kopie = 0, quelle = 0;
    if (datei_crc(BOOTKOPIE_ZIEL, &kopie) != 0 || datei_crc(BOOTKOPIE_QUELLE, &quelle) != 0) return 0;
    return (kopie != quelle || (u && u->crc32 != kopie)) ? 1 : 0;
}

/* Installierten Loader an den Standardpfad schreiben (erst daneben, pruefen, dann tauschen). 0 = ok. Lag dort der
 * Bootmanager, bekommt der Loader den Auftrag SETBOOT.REQ: Eintrag "Win95OS" (Bootmanager) an die erste Stelle. */
static int bootkopie_erneuern(struct manifest* sm) {
    int art = win95os_efi_art(BOOTKOPIE_ZIEL);
    if (art == WIN95OS_EFI_FREMD || win95os_efi_art(BOOTKOPIE_QUELLE) != WIN95OS_EFI_LADER) return -1;
    if (art == WIN95OS_EFI_MANAGER) {
        /* Erst der Auftrag, dann der Tausch: ohne Auftrag stuende der Bootmanager danach nicht mehr vorn. */
        static const char auftrag[] = "C:\\EFI\\WIN95OS\\SETBOOT.REQ";
        if (!win95os_lader_setzt_reihenfolge(BOOTKOPIE_QUELLE)) return -1;
        if (!vfs_exists(auftrag) && vfs_create(auftrag) != 0) return -1;
    }
    static const char neu[] = "C:\\EFI\\BOOT\\~UPDNEU.TMP";
    static const char alt[] = "C:\\EFI\\BOOT\\~UPDALT.TMP";
    struct vfs_dirent d;
    uint32_t soll = 0, ist = 0;
    if (vfs_stat(BOOTKOPIE_QUELLE, &d) != 0 || datei_crc(BOOTKOPIE_QUELLE, &soll) != 0) return -1;
    uint8_t* puffer = (uint8_t*)kmalloc(64 * 1024);
    if (!puffer) return -1;
    vfs_delete(neu);
    int ok = 0, q = vfs_open(BOOTKOPIE_QUELLE);
    if (q >= 0 && vfs_create(neu) == 0) {
        int z = vfs_open(neu);
        if (z >= 0) {
            int n; ok = 1;
            while ((n = vfs_read(q, puffer, 64 * 1024)) > 0)
                if (vfs_write(z, puffer, (size_t)n) != n) { ok = 0; break; }
            if (n < 0) ok = 0;
            vfs_close(z);
        }
    }
    if (q >= 0) vfs_close(q);
    kfree(puffer);
    if (!ok || datei_crc(neu, &ist) != 0 || ist != soll) { vfs_delete(neu); return -1; }
    vfs_delete(alt);
    if (vfs_rename(BOOTKOPIE_ZIEL, "~UPDALT.TMP") != 0) { vfs_delete(neu); return -1; }
    if (vfs_rename(neu, "BOOTX64.EFI") != 0) { vfs_rename(alt, "BOOTX64.EFI"); vfs_delete(neu); return -1; }
    vfs_delete(alt);

    static const char sum[] = "C:\\EFI\\BOOT\\BOOTX64.SUM";
    if (vfs_exists(sum)) {
        struct ps_summe ps = { (unsigned long long)d.size, soll };
        char zeile[64];
        int n = ps_format(&ps, zeile);
        vfs_delete(sum);
        if (vfs_create(sum) == 0) {
            int sfd = vfs_open(sum);
            if (sfd >= 0) { vfs_write(sfd, zeile, (size_t)n); vfs_close(sfd); }
        }
        struct manifest_eintrag* se = eintrag_finden_veraenderbar(sm, "EFI\\BOOT\\BOOTX64.SUM");
        if (se) { se->groesse = (uint32_t)n; se->crc32 = crc32_berechnen(zeile, (uint32_t)n); }
    }
    struct manifest_eintrag* e = eintrag_finden_veraenderbar(sm, UPDATE_BOOTKOPIE);
    if (e) { e->groesse = d.size; e->crc32 = soll; }
    return 0;
}

void update_stand_laden(struct manifest* out) {
    if (manifest_laden_von(UPDATE_STAND_PFAD, out) != 0) memset(out, 0, sizeof(*out));
}

uint32_t update_installierte_version(const struct manifest* sm, const struct manifest* stand, const char* pfad, const char* ziel) {
    const struct manifest_eintrag* s = eintrag_finden(sm, pfad);
    const struct manifest_eintrag* b = eintrag_finden(stand, pfad);
    uint32_t v = s && s->version > 1 ? s->version : 0;   /* 1 = "aus der Installation", kein Datum */
    if (b && b->version > v) v = b->version;
    struct vfs_dirent d;
    if (!v && vfs_stat(ziel, &d) == 0) v = fat_zu_unix(d.date, d.time);
    return v;
}

/* Bis zu dieser Groesse wird die installierte Datei selbst geprueft. Groesser (Linux-Abbild, je 256 MB): jede Suche
 * laese sonst Gigabytes - dort gelten die Angaben aus Manifest und STAND.DAT. */
#define UPDATE_PRUEF_MAX (64u * 1024u * 1024u)

int update_datei_zustand(const struct manifest* sm, const struct manifest* stand, const struct manifest_eintrag* u, const char* ziel) {
    struct vfs_dirent d;
    if (vfs_stat(ziel, &d) != 0) return UPDATE_DATEI_FEHLT;
    if (d.size == u->groesse) {
        if (u->groesse <= UPDATE_PRUEF_MAX) {
            uint32_t c = 0;
            if (datei_crc(ziel, &c) == 0 && c == u->crc32) return UPDATE_DATEI_AKTUELL;
        } else {
            const struct manifest_eintrag* s = eintrag_finden(sm, u->pfad);
            const struct manifest_eintrag* b = eintrag_finden(stand, u->pfad);
            if ((s && s->groesse == u->groesse && s->crc32 == u->crc32) ||
                (b && b->groesse == u->groesse && b->crc32 == u->crc32)) return UPDATE_DATEI_AKTUELL;
        }
    }
    /* anderer Inhalt: nur eine nachweislich juengere Fassung ist "neuer" (Version 1 im Angebot hat kein Datum) */
    if (u->version <= 1) return UPDATE_DATEI_AKTUELL;
    return u->version > update_installierte_version(sm, stand, u->pfad, ziel) ? UPDATE_DATEI_NEUER : UPDATE_DATEI_AKTUELL;
}

/* Version als Text: Bauzeitpunkte (Sekunden seit 1970) als JJJJ-MM-TT, kleine Zahlen unveraendert. o: >= 16 Zeichen */
void update_version_text(uint32_t v, char* o) {
    if (v < 1000000000u) { int n = 0; char r[12]; do { r[n++] = (char)('0' + v % 10); v /= 10; } while (v); while (n) *o++ = r[--n]; *o = 0; return; }
    int64_t z = (int64_t)(v / 86400u) + 719468;   /* Tage -> Kalenderdatum (Verfahren von H. Hinnant) */
    int64_t era = z / 146097, doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = yoe + era * 400, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    int64_t d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2) y++;
    o[0] = (char)('0' + y / 1000 % 10); o[1] = (char)('0' + y / 100 % 10); o[2] = (char)('0' + y / 10 % 10); o[3] = (char)('0' + y % 10);
    o[4] = '-'; o[5] = (char)('0' + m / 10); o[6] = (char)('0' + m % 10); o[7] = '-'; o[8] = (char)('0' + d / 10); o[9] = (char)('0' + d % 10); o[10] = 0;
}

static int g_nur_im_release;
int update_nur_im_release(void) { return g_nur_im_release; }

int update_vergleichen(const struct manifest* aktuell, const struct manifest* update,
                       struct update_eintrag* out_eintraege, int max_eintraege) {
    int gefunden = 0;
    g_nur_im_release = 0;
    struct manifest* stand = (struct manifest*)kmalloc(sizeof(struct manifest));
    if (!stand) return 0;
    update_stand_laden(stand);

    for (uint32_t i = 0; i < update->eintrag_anzahl; i++) {
        struct manifest_eintrag u = update->eintraege[i];
        u.pfad[MANIFEST_PFAD_LAENGE - 1] = 0;
        int nur_release = 0, pl = (int)strlen(u.pfad), nl = (int)strlen(UPDATE_NUR_IM_RELEASE);
        if (pl > nl && memcmp(u.pfad, UPDATE_NUR_IM_RELEASE, (uint32_t)nl) == 0) {
            memmove(u.pfad, u.pfad + nl, (uint32_t)(pl - nl + 1));
            pl -= nl;
            nur_release = 1;
        }
        char ziel[MANIFEST_PFAD_LAENGE + 4];
        memcpy(ziel, "C:\\", 3); memcpy(ziel + 3, u.pfad, (uint32_t)pl + 1);

        int z = update_datei_zustand(aktuell, stand, &u, ziel);
        if (nur_release) {   /* nichts zum Einspielen: nur melden, und nur wenn die Datei hier ueberhaupt vorhanden ist */
            if (z == UPDATE_DATEI_NEUER) g_nur_im_release++;
            continue;
        }
        if (z == UPDATE_DATEI_AKTUELL) continue;

        if (gefunden < max_eintraege) {
            struct update_eintrag* e = &out_eintraege[gefunden];
            memset(e, 0, sizeof(*e));
            memcpy(e->pfad, u.pfad, sizeof(e->pfad));
            e->installierte_version = z == UPDATE_DATEI_FEHLT ? 0 : update_installierte_version(aktuell, stand, u.pfad, ziel);
            e->update_version = u.version;
            e->neue_groesse = u.groesse;
        }
        gefunden++;
    }

    /* Standardpfad: als eigene, letzte Zeile anbieten (Quelle ist der installierte Loader, also erst nach ihm). */
    if (gefunden < max_eintraege && !eintrag_finden(update, UPDATE_BOOTKOPIE)) {
        int stand_kopie = bootkopie_stand(update);
        if (stand_kopie) {
            struct update_eintrag* e = &out_eintraege[gefunden++];
            memset(e, 0, sizeof(*e));
            memcpy(e->pfad, UPDATE_BOOTKOPIE, sizeof(UPDATE_BOOTKOPIE));
            e->installierte_version = stand_kopie == 2;
        }
    }

    kfree(stand);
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
        if (!u && pfad_gleich(pfad, UPDATE_BOOTKOPIE)) {   /* nichts zu laden: aus dem installierten Bootmanager */
            if (bootkopie_erneuern(system_manifest_inout) == 0) erfolgreich++;
            continue;
        }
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

        /* Der Loader wurde erneuert: liegt am Standardpfad schon ein Loader, zieht er mit. Misslingt das, bietet
         * die naechste Suche die Zeile an. Den Tausch Bootmanager -> Loader gibt es nur ueber die eigene Zeile. */
        if (pfad_gleich(pfad, UPDATE_LADER) && win95os_efi_art(BOOTKOPIE_ZIEL) == WIN95OS_EFI_LADER)
            bootkopie_erneuern(system_manifest_inout);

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

int update_quelle_wirksam(const struct update_einstellungen* e, const char** adresse) {
    if (!e->quellordner[0]) { *adresse = UPDATE_STANDARD_URL; return 1; }
    *adresse = e->quellordner;
    return e->quelle_typ == UPDATE_QUELLE_NETZWERK;
}

/* Aufbau bis v0.3.0 (kuerzeres Adressfeld) */
struct update_einstellungen_alt {
    char quellordner[UPDATE_QUELLORDNER_LAENGE_ALT];
    enum update_quelle_typ quelle_typ;
    int  automatisch_pruefen;
    int  updates_deaktiviert;
};

int update_einstellungen_laden(struct update_einstellungen* out) {
    config_datei_verlegen(UPDATE_EINSTELLUNGEN_PFAD, UPDATE_EINSTELLUNGEN_PFAD_ALT);
    memset(out, 0, sizeof(*out));
    out->automatisch_pruefen = 1;
    int fd = vfs_open(UPDATE_EINSTELLUNGEN_PFAD);
    if (fd < 0) return 0;   /* Kein Fehler — siehe update.h: ganz normaler Zustand vor der ersten Einrichtung. */
    union { struct update_einstellungen neu; struct update_einstellungen_alt alt; } u;
    int n = vfs_read(fd, &u, sizeof(u));
    vfs_close(fd);
    if (n == (int)sizeof(u.neu)) *out = u.neu;
    else if (n == (int)sizeof(u.alt)) {
        memcpy(out->quellordner, u.alt.quellordner, sizeof(u.alt.quellordner));
        out->quelle_typ = u.alt.quelle_typ;
        out->automatisch_pruefen = u.alt.automatisch_pruefen;
        out->updates_deaktiviert = u.alt.updates_deaktiviert;
    }
    out->quellordner[UPDATE_QUELLORDNER_LAENGE - 1] = 0;
    return 0;
}

int update_einstellungen_speichern(const struct update_einstellungen* e) {
    vfs_mkdir("C:\\WIN95OS"); vfs_mkdir("C:\\WIN95OS\\SYSTEM");
    vfs_delete(UPDATE_EINSTELLUNGEN_PFAD);
    if (vfs_create(UPDATE_EINSTELLUNGEN_PFAD) != 0) return -1;

    int fd = vfs_open(UPDATE_EINSTELLUNGEN_PFAD);
    if (fd < 0) return -1;
    int n = vfs_write(fd, e, sizeof(*e));
    vfs_close(fd);
    return (n == (int)sizeof(*e)) ? 0 : -1;
}
