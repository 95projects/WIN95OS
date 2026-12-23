/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef LINUX_EXT_H
#define LINUX_EXT_H
#include <stdint.h>

/* Linux-Dateisystem fuer die Linux-Laufzeit: ext2 (4-KB-Bloecke) in einer "Platte", die aus Teildateien
 * <Basis>.000, <Basis>.001, ... (je 256 MB) auf dem normalen FAT32-Laufwerk besteht. FAT32 selbst bleibt unveraendert;
 * dieses Dateisystem sehen nur Linux-Programme. Es bietet Symlinks, Rechte, Gross-/Kleinschreibung und Dateien > 4 GB.
 * Images entstehen mit Linux-Werkzeugen (mke2fs -t ext2 -b 4096 -d Ordner ...) und werden in Teile zerlegt (tools/rootfs). */

struct lx;

struct lx_stat {
    uint32_t ino, mode, uid, gid, nlink, atime, mtime, ctime, blocks512;
    uint64_t size;
};

#define LX_ROOT 2

struct lx* lx_mount(const char* basis);            /* 0 = nicht vorhanden / nicht lesbar */
void lx_umount(struct lx* l);
void lx_sync(struct lx* l);

/* Pfade: absolut ("/a/b") ab Wurzel oder relativ zum Ordner cwd. folge: letzten Symlink verfolgen.
 * Rueckgabe 0 oder -errno (Linux-Zahlen). parent/name (name >= 256 Byte) liefern den Ordner und den letzten Namen, auch wenn das Ziel fehlt. */
int lx_aufloesen(struct lx* l, uint32_t cwd, const char* pfad, int folge, uint32_t* ino, uint32_t* parent, char* name);
int lx_stat(struct lx* l, uint32_t ino, struct lx_stat* st);
int64_t lx_lesen(struct lx* l, uint32_t ino, uint64_t pos, void* buf, uint64_t n);
int64_t lx_schreiben(struct lx* l, uint32_t ino, uint64_t pos, const void* buf, uint64_t n);
int lx_kuerzen(struct lx* l, uint32_t ino, uint64_t groesse);
/* Verzeichnis lesen: *pos = Byte-Position (0 am Anfang). 1 = Eintrag, 0 = Ende, <0 = Fehler. typ: 4 Ordner, 8 Datei, 10 Symlink, ... */
int lx_verz_lesen(struct lx* l, uint32_t dino, uint64_t* pos, char* name, uint32_t* ino, uint8_t* typ);
int lx_erzeugen(struct lx* l, uint32_t dino, const char* name, uint32_t mode, uint32_t uid, uint32_t gid, uint32_t* ino);   /* normale Datei (mode = Typ+Rechte) */
int lx_mkdir(struct lx* l, uint32_t dino, const char* name, uint32_t mode, uint32_t uid, uint32_t gid, uint32_t* ino);
int lx_knoten(struct lx* l, uint32_t dino, const char* name, uint32_t mode, uint32_t uid, uint32_t gid, uint32_t* ino);
int lx_symlink(struct lx* l, uint32_t dino, const char* name, const char* ziel, uint32_t uid, uint32_t gid, uint32_t* ino);
int lx_link(struct lx* l, uint32_t dino, const char* name, uint32_t ino);
int lx_unlink(struct lx* l, uint32_t dino, const char* name);
int lx_rmdir(struct lx* l, uint32_t dino, const char* name);
int lx_ordner_leeren(struct lx* l, uint32_t dino, int tiefe);   /* Inhalt rekursiv loeschen; Anzahl oder -errno */
int lx_rename(struct lx* l, uint32_t odir, const char* oname, uint32_t ndir, const char* nname);
int lx_readlink(struct lx* l, uint32_t ino, char* buf, uint32_t max);
int lx_chmod(struct lx* l, uint32_t ino, uint32_t mode);
int lx_chown(struct lx* l, uint32_t ino, int64_t uid, int64_t gid);
int lx_zeiten(struct lx* l, uint32_t ino, int64_t atime, int64_t mtime);   /* -1 = nicht aendern */
int lx_statfs(struct lx* l, uint64_t* blocks, uint64_t* frei, uint64_t* inodes, uint64_t* inodes_frei);
int lx_wachsen(struct lx* l, int max);   /* Blockgruppen anhaengen, bis wieder 512 MB frei sind; Anzahl neuer Gruppen */
/* Offene Dateien: eine geloeschte Datei lebt weiter, bis sie geschlossen wird */
void lx_ref(struct lx* l, uint32_t ino);
void lx_unref(struct lx* l, uint32_t ino);

#endif
