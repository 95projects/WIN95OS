/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VFS_H
#define VFS_H

#include <stdint.h>
#include <stddef.h>
#include "exfat.h"
#include "rofs.h"

struct netdev;   /* nur als Zeigertyp gebraucht (vfs_netzlaufwerk_mounten()), siehe netdev.h */

/*
 * Virtual File System
 *
 * Abstraktionsschicht für Dateisystem-Zugriffe.
 * Pfade im Win95-Stil: "C:\ORDNER\DATEI.TXT"
 *
 * In Phase 3 ist nur FAT32 implementiert,
 * aber das VFS erlaubt später weitere Dateisysteme.
 */

#define VFS_MAX_PATH    260
#define VFS_MAX_NAME    256
/* Offene Dateien/Verzeichnisse im GANZEN System (Kern, Windows- und Linux-Programme zusammen). Vorher 32 bzw. 8:
 * Chromium/Electron haelt allein Dutzende Dateien offen (Caches, leveldb, .pak) - danach scheiterte jedes Oeffnen. */
#define VFS_MAX_OPEN    512
#define VFS_MAX_DIRS    128
#define VFS_MAX_LAUFWERKE 8   /* Laufwerksbuchstaben gleichzeitig (vorher 4) */

/* Datei-Attribute (kompatibel mit FAT) */
#define VFS_ATTR_READONLY  0x01
#define VFS_ATTR_HIDDEN    0x02
#define VFS_ATTR_SYSTEM    0x04
#define VFS_ATTR_VOLUME    0x08
#define VFS_ATTR_DIRECTORY 0x10
#define VFS_ATTR_ARCHIVE   0x20

/* Seek-Modi */
#define VFS_SEEK_SET 0
#define VFS_SEEK_CUR 1
#define VFS_SEEK_END 2

/* Verzeichniseintrag */
struct vfs_dirent {
    char     name[VFS_MAX_NAME];
    uint32_t size;           /* Groesse, bei ueber 4 GB (nur exFAT) 0xFFFFFFFF - vollstaendig in groesse */
    uint8_t  attributes;
    uint16_t date;           /* FAT Datum */
    uint16_t time;           /* FAT Uhrzeit */
    /* Nur im Kern: bis hier (VFS_DIRENT_BENUTZER Byte) ist der Aufbau fuer eigene Programme fest (SYS_READDIR/SYS_STAT) */
    uint64_t groesse;        /* volle Groesse (64 Bit) */
    uint32_t erstellt;       /* Erstellzeit (Datum << 16 | Zeit, FAT-Format), 0 = unbekannt */
    uint16_t zugriff;        /* letzter Zugriff (Datum, FAT-Format), 0 = unbekannt */
};
#define VFS_DIRENT_BENUTZER 268

/* Datei-Handle */
struct vfs_file {
    int      in_use;
    uint32_t first_cluster;  /* Erster Cluster der Datei */
    uint64_t size;           /* Dateigröße in Bytes (64 Bit: exFAT kennt Dateien ueber 4 GB) */
    uint64_t position;       /* Aktuelle Lese/Schreib-Position */
    uint32_t current_cluster;
    uint8_t  attributes;
    int      drive;          /* ATA-Laufwerk */
    char     path[VFS_MAX_PATH];
    struct exfat_obj ex;     /* nur auf exFAT-Laufwerken */
    struct rofs_obj ro;      /* nur auf NTFS/ext-Laufwerken (nur lesend) */
    uint8_t  geschrieben;    /* beim Schliessen: Explorer-Fenster neu lesen */
};

/* Verzeichnis-Handle */
struct vfs_dir {
    int      in_use;
    uint32_t cluster;        /* Aktueller Cluster im Verzeichnis */
    uint32_t entry_index;    /* Aktueller Eintrag */
    int      drive;
    struct exfat_obj ex;     /* nur auf exFAT-Laufwerken */
    struct rofs_obj ro;      /* nur auf NTFS/ext-Laufwerken (nur lesend) */
};

/* ─── API ─── */

void vfs_init(void);

/* Sperre gegen den Nebenlaeufigkeits-Bug in fs.sector_buf/
 * fs.cluster_buf (siehe vfs.c). Alle oeffentlichen vfs_*-Funktionen
 * nehmen sie automatisch. Wer wie cmd_rawdir() (Debug-Befehl in
 * shell.c) direkt an vfs.c vorbei fat32.c aufruft, muss sie manuell
 * nehmen. */
void vfs_lock(void);
void vfs_unlock(void);

/* Dateien */
int     vfs_open(const char* path);             /* Gibt FD zurück (-1 bei Fehler) */
void    vfs_close(int fd);
int     vfs_read(int fd, void* buf, size_t count);
int     vfs_write(int fd, const void* buf, size_t count);
int     vfs_seek(int fd, int64_t offset, int whence);   /* 0 = ok; hinter das Ende nur bis zur Dateigroesse */
int64_t vfs_tell(int fd);
int64_t vfs_groesse(int fd);                           /* -1 = ungueltig */
/* Datei auf neue_laenge kuerzen (nur kuerzer; laenger geht durch Schreiben). 0 = ok */
int     vfs_kuerzen(int fd, uint64_t neue_laenge);
/* Laenge setzen (kuerzer oder laenger; laenger: Nullen). FAT32 hoechstens 4 GB - 1. 0 = ok */
int     vfs_groesse_setzen(int fd, uint64_t neue_laenge);
/* Attribute setzen: 0x01 schreibgeschuetzt, 0x02 versteckt, 0x04 System, 0x20 Archiv (Ordner-Bit bleibt) */
int     vfs_attribute_setzen(const char* path, uint8_t attr);
/* Zeitstempel (Datum << 16 | Zeit im FAT-Format, 0 = unveraendert; zugriff: Datum << 16 | Zeit, FAT32 nutzt nur das Datum) */
int     vfs_zeiten_setzen(const char* path, uint32_t schreib, uint32_t erstellt, uint32_t zugriff);
/* Verschieben auf demselben Laufwerk (anderer Ordner und/oder neuer Name), ohne die Daten zu kopieren.
 * -1 = geht nicht (anderes Laufwerk, Ziel vorhanden, Ordner in sich selbst, Netzlaufwerk ...) - dann kopieren+loeschen. */
int     vfs_verschieben(const char* alt_pfad, const char* neu_pfad);
/* Nach vfs_verschieben() einer geoeffneten Datei: Pfad des Handles nachziehen (FAT32 schreibt Laenge/Zeit ueber den Pfad) */
void    vfs_pfad_setzen(int fd, const char* pfad);

/* Verzeichnisse */
int     vfs_opendir(const char* path);          /* Gibt Dir-Handle zurück */
int     vfs_readdir(int dir_handle, struct vfs_dirent* entry);
void    vfs_closedir(int dir_handle);

/* Datei-Operationen */
int     vfs_create(const char* path);
int     vfs_delete(const char* path);   /* -2 = Ordner nicht leer */

/* Umbenennen im selben Verzeichnis. Aendert nur den Eintrag,
 * funktioniert deshalb auch bei Ordnern. */
int     vfs_rename(const char* alt_pfad, const char* neuer_name);
int     vfs_mkdir(const char* path);
int     vfs_exists(const char* path);
int     vfs_stat(const char* path, struct vfs_dirent* entry);

/* Ganze Baeume kopieren/loeschen (Datei ODER Ordner, rekursiv) —
 * fuer Explorer-Kopieren/Ausschneiden/Einfuegen. Siehe vfs.c fuer
 * Details. 0 = Erfolg, -1 = Fehler. */
int     vfs_kopieren_baum(const char* quelle, const char* ziel);

/* Kopien nach dem Schreiben zuruecklesen und vergleichen (Vorgabe 0 = aus). Bei Abweichung: Kopie
 * entfernt, vfs_kopieren_baum() liefert -1, vfs_pruef_fehler_datei/-anzahl nennen Datei und Anzahl. */
extern int  vfs_kopie_pruefen;
extern char vfs_pruef_fehler_datei[VFS_MAX_PATH];
extern int  vfs_pruef_fehler_anzahl;
int     vfs_dateien_vergleichen(const char* a, const char* b);
int     vfs_loeschen_baum(const char* pfad);
/* Zugriffe auf "neu" (und darunter) gehen bis zum Neustart an "alt" (beide "C:\\..."), siehe umzug.c */
void    vfs_umleitung_setzen(const char* neu, const char* alt);
/* 1 = eine Kopie scheiterte, weil die Datei groesser als 4 GB und das Ziel FAT32 ist (Aufrufer setzt es vorher auf 0) */
extern int vfs_zu_gross_fuer_ziel;

/* ─── Mehrere Laufwerke (C:, D:, ...) ───
 * Siehe vfs.c fuer die Funktionsweise (ein fat32_fs-Zustand pro
 * Laufwerk, umgeschaltet vor jeder Operation). buchstabe ist immer
 * gross ('C', nicht 'c'). */

/* Laufwerk unter buchstabe mounten. ata_drive ist die Nummer, die
 * ata_read_sectors()/ata_write_sectors() versteht (0-3 echtes ATA,
 * 4+ USB, siehe ata.h). Gibt 0 bei Erfolg zurueck, -1 wenn der
 * Buchstabe schon vergeben ist, kein Platz mehr frei ist
 * (VFS_MAX_LAUFWERKE) oder das Mounten selbst fehlschlaegt (kein
 * gueltiges FAT32 an dieser Stelle). */
int     vfs_laufwerk_mounten(char buchstabe, int ata_drive, uint64_t partition_lba);

/* Macht buchstabe zum aktiven Laufwerk im globalen fat32-Zustand (fuer scandisk). 0 = ok. */
/* 0 = ok, -1 = nicht gemountet, -2 = kein FAT32 (exFAT/Netz) - dann wird nichts umgeschaltet */
int     vfs_laufwerk_fat32_aktivieren(char buchstabe);
/* Schreiben erlaubt (exFAT je Datentraeger, FAT32 gemeinsamer Treiberschalter, Netz 1) / Schreibschutz setzen */
int     vfs_laufwerk_beschreibbar(char buchstabe);
int     vfs_laufwerk_offene(char buchstabe);      /* offene Dateien auf dem Laufwerk */
int     vfs_trim(char buchstabe, uint64_t* sektoren);   /* SSD-TRIM auf Befehl: 0 ok, -1 Fehler, -2 kein TRIM, -3 verschluesselt, -4 Schreiben gesperrt */
int     vfs_laufwerk_schreibschutz(char buchstabe, int an);
int     vfs_selbsttest_schreiben(char buchstabe);
struct exfat_vol;
struct exfat_vol* vfs_laufwerk_exfat(char buchstabe);   /* 0 = kein exFAT */
int     vfs_ex_offen(struct exfat_vol* v, uint32_t p_erster, uint32_t index);   /* 0 = Anlegen/Schreiben/Lesen/Loeschen klappt */

/* Netzwerklaufwerk mounten (Netzwerkordner-Plan, Schritt C) — Ziel
 * ist der Netzwerkordner-Server aus netzwerkordner.c auf einem
 * ANDEREN Win95OS-Rechner, nicht ein lokales Laufwerk. Alle
 * ata_drive-spezifischen Felder aus vfs_laufwerk_mounten() entfallen
 * dafuer; stattdessen Netzkarte + Server-IP + Port. Derselbe
 * Buchstabe kann nicht gleichzeitig lokal UND per Netz gemountet
 * sein (dieselbe laufwerke[]-Tabelle, siehe vfs.c). 0 = Erfolg,
 * -1 = Buchstabe schon vergeben oder kein Platz mehr frei. */
int     vfs_netzlaufwerk_mounten(char buchstabe, struct netdev* dev, const uint8_t server_ip[4], uint16_t server_port);

/* Fuer die Einhaenge-UI (Netzwerkordner-Plan, Schritt E): ist
 * buchstabe aktuell als Netzlaufwerk gemountet? Wenn ja, ip_out/
 * port_out gefuellt, Rueckgabe 1. Sonst 0 (nicht gemountet ODER ein
 * lokales Laufwerk). */
int     vfs_netzlaufwerk_info(char buchstabe, uint8_t ip_out[4], uint16_t* port_out);

/* Laufwerk wieder aushaengen (z.B. USB-Stick entfernt) — macht den
 * Buchstaben fuer ein neues vfs_laufwerk_mounten() wieder frei.
 * Bereits offene Dateien/Verzeichnisse auf diesem Laufwerk werden
 * NICHT automatisch geschlossen (bewusste Vereinfachung — ein darauf
 * folgender Zugriff liefert dann einfach einen Fehler). */
void    vfs_laufwerk_aushaengen(char buchstabe);

int     vfs_laufwerk_gemountet(char buchstabe);

/* Fuer den Installer (Phase 9, Schritt 2): welche ata_drive-Nummer
 * (siehe vfs_laufwerk_mounten() oben) steckt hinter Laufwerk
 * "buchstabe"? Gibt -1 zurueck, wenn der Buchstabe nicht gemountet
 * ist ODER ein Netzlaufwerk ist (das hat keine ata_drive-Nummer,
 * siehe vfs_netzlaufwerk_mounten()). Damit laesst sich z.B. C: auf
 * seine zugrundeliegende Platte zurueckfuehren, um sie im Installer
 * als "aktuelles Boot-Medium" auszuschliessen — eine eigene globale
 * "Boot-Laufwerk"-Variable braucht es dafuer nicht, weil C: in
 * kernel.c ohnehin immer genau mit der Boot-Platten-Nummer gemountet
 * wird. */
int     vfs_laufwerk_ata_drive(char buchstabe);

/* Startsektor der Partition hinter Laufwerk "buchstabe" (wie bei vfs_laufwerk_mounten()
 * uebergeben), -1 bei Netzlaufwerk/nicht gemountet. Fuer diskpart ("ist eingehaengt"). */
int64_t vfs_laufwerk_partition_lba(char buchstabe);

/* Alle aktuell gemounteten Laufwerksbuchstaben in out schreiben (max
 * begrenzt die Anzahl) — fuer den Explorer ("Arbeitsplatz"-Ansicht).
 * Gibt die tatsaechliche Anzahl zurueck. */
int     vfs_laufwerke_auflisten(char* out, int max);

/* Platz auf Laufwerk buchstabe (nur Datenbereich, in Bytes). 0 = ok, -1 = nicht ermittelbar
 * (Netzlaufwerk, nicht gemountet, Lesefehler). */
int     vfs_laufwerk_platz(char buchstabe, uint64_t* gesamt, uint64_t* frei);

/* Platz auf dem Laufwerk, zu dem path gehoert (ohne Buchstabe: C:). 0 = ok, -1 = unbekannt. */
int     vfs_platz_fuer_pfad(const char* path, uint64_t* frei);

/* Platz, den eine Kopie von path (Datei oder Ordner, rekursiv) auf einem FAT32-Laufwerk mit
 * Clustergroesse cluster belegen wuerde. */
uint64_t vfs_baum_bedarf(const char* path, uint32_t cluster);
int     vfs_laufwerk_cluster(char buchstabe);   /* Bytes pro Cluster, -1 = unbekannt */

/* Bezeichnung (leer = keine) und Seriennummer eines lokalen Laufwerks; 0 = ok */
int vfs_laufwerk_bezeichnung(char buchstabe, char* bez, int max, uint32_t* seriennr);
/* Dateisystem eines Laufwerks: "FAT32", "exFAT", "NETZ" oder 0 (nicht gemountet) */
const char* vfs_laufwerk_dateisystem(char buchstabe);
/* Groesste Datei, die das Laufwerk von path aufnehmen kann (FAT32: 4 GB - 1, exFAT/Netz: unbegrenzt = UINT64_MAX).
 * Grundlage fuer das Aufteilen grosser Dateien in Teile: nur noetig, wenn die Datei groesser ist. */
uint64_t vfs_max_dateigroesse(const char* path);

/* Installationsart "EFI + exFAT": Pfade "C:\EFI\..." auf die EFI-Systempartition (buchstabe) umleiten; 0 = aus */
void vfs_esp_umleitung_setzen(char buchstabe);
char vfs_esp_umleitung(void);

#endif /* VFS_H */
