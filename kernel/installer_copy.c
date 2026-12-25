/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "installer_copy.h"
#include "installer.h"   /* INSTALLER_LIVEMEDIUM_PFAD */
#include "string.h"

/* Klein/Gross-unabhaengiger Vergleich — fuer den Vergleich gegen
 * INSTALLER_LIVEMEDIUM_PFAD gebraucht: FAT32-Pfade sind bei uns
 * durchgehend klein/gross-unempfindlich (siehe fat32.c, 8.3-Namen
 * werden beim Vergleich hochgesetzt), Quellpfade koennen hier aber in
 * beliebiger Schreibweise ankommen. Keine vorhandene strcasecmp() im
 * Projekt (string.h/string.c) — deshalb hier lokal, statt eine neue
 * projektweite libc-Funktion nur fuer diesen einen Vergleich
 * einzufuehren. */
static int gleich_ohne_gross_klein(const char* a, const char* b) {
    int i = 0;
    for (;;) {
        char ca = a[i], cb = b[i];
        if (ca >= 'a' && ca <= 'z') ca -= 32;
        if (cb >= 'a' && cb <= 'z') cb -= 32;
        if (ca != cb) return 0;
        if (ca == 0) return 1;
        i++;
    }
}

/* Die Live-Medium-Markerdatei wird NIE mitkopiert (PHASE9_PLAN.md
 * Abschnitt 8 zaehlt sie nicht auf, PHASE9_STATUS.md haelt es explizit
 * fest) — sonst wuerde eine frisch installierte Platte faelschlich
 * wieder als Live-Medium erkannt (kernel.c Schritt 19). */
static int ist_livemedium_marker(const char* pfad) {
    if (gleich_ohne_gross_klein(pfad, INSTALLER_LIVEMEDIUM_PFAD)) return 1;
    /* Die TLS-Server-Identitaet (privater Schluessel, tls.c) gehoert zu genau EINEM System: eine Installation erzeugt beim ersten
     * Gebrauch ihre eigene, statt die des Live-Mediums zu uebernehmen. */
    if (pfad[0] && pfad[1] == ':' && gleich_ohne_gross_klein(pfad + 2, "\\WIN95OS\\SYSTEM\\TLS")) return 1;
    if (pfad[0] && pfad[1] == ':' && gleich_ohne_gross_klein(pfad + 2, "\\WIN95OS\\TLS")) return 1;   /* Ort bis v0.3.1 */
    return 0;
}

/* Ersetzt nur den Laufwerksbuchstaben+Doppelpunkt am Anfang eines
 * Pfads ("C:\WIN95OS\X.DAT" -> "Z:\WIN95OS\X.DAT"), Rest unveraendert.
 * Erwartet einen Pfad der Form "<Buchstabe>:\..." wie ueberall sonst
 * im Projekt (siehe VFS-Kommentar in vfs.h). */
static void laufwerk_pfad_ersetzen(const char* quelle, char neues_laufwerk, char* out) {
    int p = 0;
    out[p++] = neues_laufwerk;
    int i = 1; /* ':' und Rest unveraendert uebernehmen, ':' selbst am Index 1 */
    while (quelle[i] && p < VFS_MAX_PATH - 1) { out[p++] = quelle[i]; i++; }
    out[p] = 0;
}

/* Wie vfs.c:vfs_baum_unterpfad() (nicht exportiert, deshalb hier
 * dupliziert statt eine neue vfs.h-Abhaengigkeit einzufuehren) —
 * "ordner" + "\" + "name" von Hand zusammensetzen (kein sprintf() in
 * diesem Freestanding-Kernel). */
static void unterpfad(const char* ordner, const char* name, char* out) {
    int p = 0;
    while (ordner[p] && p < VFS_MAX_PATH - 2) { out[p] = ordner[p]; p++; }
    if (p > 0 && out[p - 1] != '\\') out[p++] = '\\';
    int i = 0;
    while (name[i] && p < VFS_MAX_PATH - 2) out[p++] = name[i++];
    out[p] = 0;
}

/* Rekursiv: Groesse/Anzahl EINER Quelle (Datei oder Ordner) aufaddieren. */
/* "bekannt": Angaben zu "quelle", die vfs_readdir() schon geliefert hat (Aufruf aus der Ordnerschleife). Ohne sie
 * (0) wird vfs_stat() gefragt - nur fuer die oberste Quelle. Ein vfs_stat() je Eintrag suchte den Namen jedes Mal
 * im ganzen Ordner: bei einem Ordner mit ~7000 Dateien rechnete der Installer minutenlang, ohne Fortschritt. */
static int groesse_baum(const char* quelle, const struct vfs_dirent* bekannt, uint64_t* bytes, int* dateien) {
    struct vfs_dirent info;
    if (bekannt) info = *bekannt;
    else if (vfs_stat(quelle, &info) != 0) return -1;

    if (!(info.attributes & VFS_ATTR_DIRECTORY)) {
        *bytes += info.groesse ? info.groesse : info.size;
        *dateien += 1;
        return 0;
    }

    int dh = vfs_opendir(quelle);
    if (dh < 0) return -1;

    struct vfs_dirent e;
    int fehler = 0;
    while (vfs_readdir(dh, &e) == 0) {
        if (strcmp(e.name, ".") == 0 || strcmp(e.name, "..") == 0) continue;
        char unter[VFS_MAX_PATH];
        unterpfad(quelle, e.name, unter);
        if (ist_livemedium_marker(unter)) continue;   /* nie mitzaehlen */
        if (groesse_baum(unter, &e, bytes, dateien) != 0) { fehler = 1; break; }
    }
    vfs_closedir(dh);
    return fehler ? -1 : 0;
}

int installer_kopie_groesse_ermitteln(const char* quellen[], int anzahl,
                                       uint64_t* bytes_gesamt_out,
                                       int* dateien_gesamt_out) {
    uint64_t bytes = 0;
    int dateien = 0;
    for (int i = 0; i < anzahl; i++) {
        if (groesse_baum(quellen[i], 0, &bytes, &dateien) != 0) return -1;
    }
    *bytes_gesamt_out = bytes;
    *dateien_gesamt_out = dateien;
    return 0;
}

/* Eine einzelne Datei kopieren, mit Fortschritts-Callback nach jedem
 * Block. Rueckgabe 0 = Erfolg, -1 = Fehler (status->fehler/fehler_datei
 * bereits gesetzt). */
static int kopiere_datei(const char* quelle, const char* ziel,
                          struct installer_kopier_status* status,
                          installer_kopie_callback fortschritt) {
    int fd_in = vfs_open(quelle);
    if (fd_in < 0) goto fehlgeschlagen;

    if (vfs_create(ziel) != 0) { vfs_close(fd_in); goto fehlgeschlagen; }

    int fd_out = vfs_open(ziel);
    if (fd_out < 0) { vfs_close(fd_in); goto fehlgeschlagen; }

    int j = 0;
    while (quelle[j] && j < VFS_MAX_PATH - 1) { status->datei[j] = quelle[j]; j++; }
    status->datei[j] = 0;

    /* 16 KB statt frueher 512 Byte pro Block: vfs_kopieren_baum() (die
     * Explorer-Variante, vfs.c) benutzt 512 Byte, weil Explorer-Kopien
     * meist kleine Dateien betreffen — hier kopiert der Installer aber
     * u.a. KERNEL.BIN (mehrere MB), und 512-Byte-Bloecke bedeuten
     * dafuer tausende einzelne Sektor-Schreibaufrufe mit jeweils
     * eigenem Aufrufoverhead, in QEMU beim Testen dieses Schritts
     * spuerbar langsam. Dieselbe Lektion wie schon bei
     * fat32_update_fsinfo()/mkfs_fat32.c's nullen_schreiben() (siehe
     * PHASE9_STATUS.md): groessere Bloecke statt vieler kleiner. Bleibt
     * unterhalb des 4-KB-Cluster-Limits kein Problem, da
     * fat32_read_file()/fat32_write_file() intern ohnehin clusterweise
     * schleifen, unabhaengig von der hier uebergebenen Blockgroesse. */
    uint8_t puffer[16384];
    int n;
    int fehler = 0;
    while ((n = vfs_read(fd_in, puffer, sizeof(puffer))) > 0) {
        if (vfs_write(fd_out, puffer, (size_t)n) != n) { fehler = 1; break; }
        status->bytes_kopiert += (uint64_t)n;
        if (fortschritt) fortschritt(status);
    }
    if (n < 0) fehler = 1;

    vfs_close(fd_in);
    vfs_close(fd_out);

    if (fehler) goto fehlgeschlagen;

    status->dateien_kopiert++;
    if (fortschritt) fortschritt(status);
    return 0;

fehlgeschlagen:
    status->fehler = 1;
    int k = 0;
    while (quelle[k] && k < VFS_MAX_PATH - 1) { status->fehler_datei[k] = quelle[k]; k++; }
    status->fehler_datei[k] = 0;
    return -1;
}

/* Rekursiv: EINE Quelle (Datei oder Ordner) nach "ziel" kopieren. */
static int kopiere_baum(const char* quelle, const struct vfs_dirent* bekannt, const char* ziel,
                         struct installer_kopier_status* status,
                         installer_kopie_callback fortschritt) {
    struct vfs_dirent info;   /* "bekannt": siehe groesse_baum() */
    if (bekannt) info = *bekannt;
    else if (vfs_stat(quelle, &info) != 0) {
        status->fehler = 1;
        int k = 0;
        while (quelle[k] && k < VFS_MAX_PATH - 1) { status->fehler_datei[k] = quelle[k]; k++; }
        status->fehler_datei[k] = 0;
        return -1;
    }

    if (!(info.attributes & VFS_ATTR_DIRECTORY)) {
        return kopiere_datei(quelle, ziel, status, fortschritt);
    }

    /* Nur anlegen, wenn er nicht schon existiert (z.B. weil eine vorige
     * Quelle in der Liste denselben Zielordner teilweise schon angelegt
     * hat) — sonst waere ein "existiert schon" faelschlich ein Fehler. */
    if (!vfs_exists(ziel) && vfs_mkdir(ziel) != 0) {
        status->fehler = 1;
        int k = 0;
        while (ziel[k] && k < VFS_MAX_PATH - 1) { status->fehler_datei[k] = ziel[k]; k++; }
        status->fehler_datei[k] = 0;
        return -1;
    }

    int dh = vfs_opendir(quelle);
    if (dh < 0) {
        status->fehler = 1;
        int k = 0;
        while (quelle[k] && k < VFS_MAX_PATH - 1) { status->fehler_datei[k] = quelle[k]; k++; }
        status->fehler_datei[k] = 0;
        return -1;
    }

    struct vfs_dirent e;
    int fehler = 0;
    while (vfs_readdir(dh, &e) == 0) {
        if (strcmp(e.name, ".") == 0 || strcmp(e.name, "..") == 0) continue;
        char unterquelle[VFS_MAX_PATH];
        char unterziel[VFS_MAX_PATH];
        unterpfad(quelle, e.name, unterquelle);
        unterpfad(ziel, e.name, unterziel);
        if (ist_livemedium_marker(unterquelle)) continue;   /* nie mitkopieren */
        if (kopiere_baum(unterquelle, &e, unterziel, status, fortschritt) != 0) { fehler = 1; break; }
    }
    vfs_closedir(dh);
    return fehler ? -1 : 0;
}

int installer_kopie_ausfuehren(const char* quellen[], int anzahl, char ziel_laufwerk,
                                struct installer_kopier_status* status,
                                installer_kopie_callback fortschritt) {
    uint64_t bytes_gesamt = status->bytes_gesamt;
    int dateien_gesamt = status->dateien_gesamt;
    for (int i = 0; i < VFS_MAX_PATH; i++) status->datei[i] = 0;
    status->bytes_kopiert = 0;
    status->dateien_kopiert = 0;
    status->fehler = 0;
    status->fehler_datei[0] = 0;
    status->bytes_gesamt = bytes_gesamt;
    status->dateien_gesamt = dateien_gesamt;

    for (int i = 0; i < anzahl; i++) {
        char ziel[VFS_MAX_PATH];
        laufwerk_pfad_ersetzen(quellen[i], ziel_laufwerk, ziel);
        if (kopiere_baum(quellen[i], 0, ziel, status, fortschritt) != 0) return -1;
    }
    /* Dez 2026: Vollstaendigkeit pruefen. Endet eine Ordnerauflistung vorzeitig (Dateisystemfehler), meldete der
     * Installer frueher trotzdem Erfolg - ein Test fand 20 fehlende Dateien. Weniger Dateien/Bytes als beim Zaehlen
     * vorher = ehrlicher Fehler. (Mehr ist kein Fehler: auf dem Live-Medium kann inzwischen etwas dazugekommen sein.) */
    if (status->dateien_gesamt > 0 &&
        (status->dateien_kopiert < status->dateien_gesamt || status->bytes_kopiert < status->bytes_gesamt)) {
        status->fehler = 1;
        const char* t = "(Zahl der kopierten Dateien stimmt nicht)";
        int k = 0;
        while (t[k]) { status->fehler_datei[k] = t[k]; k++; }
        status->fehler_datei[k] = 0;
        return -1;
    }
    return 0;
}

int installer_leere_ordner_anlegen(char ziel_laufwerk) {
    static const char* namen[] = { "BENUTZER", "TEMP" };
    for (int i = 0; i < 2; i++) {
        char pfad[16];
        int p = 0;
        pfad[p++] = ziel_laufwerk;
        pfad[p++] = ':';
        pfad[p++] = '\\';
        int j = 0;
        while (namen[i][j]) pfad[p++] = namen[i][j++];
        pfad[p] = 0;
        if (!vfs_exists(pfad) && vfs_mkdir(pfad) != 0) return -1;
    }
    return 0;
}

