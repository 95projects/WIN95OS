/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Test des exFAT-Treibers am Rechner: gcc -DEXFAT_HOST -Ikernel tools/exfat_test.c kernel/exfat.c */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "exfat.h"
#include <dirent.h>
#include <sys/stat.h>
static FILE* f;
int ex_host_lesen(int d, uint64_t lba, uint32_t n, void* b) { (void)d; fseeko(f, (off_t)lba*512, SEEK_SET); return fread(b,512,n,f)==n?0:-1; }
int ex_host_schreiben(int d, uint64_t lba, uint32_t n, const void* b) { (void)d; fseeko(f, (off_t)lba*512, SEEK_SET); return fwrite(b,512,n,f)==n?0:-1; }
/* Host-Ordner rekursiv in den exFAT-Ordner ziel kopieren */
static int baum(struct exfat_vol* v, struct exfat_obj* ziel, const char* quelle) {
  DIR* d = opendir(quelle); if (!d) return -1; struct dirent* e; int fehler = 0;
  static unsigned char puf[1 << 20];
  while ((e = readdir(d))) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
    char p[1024]; snprintf(p, sizeof p, "%s/%s", quelle, e->d_name); struct stat st; if (stat(p, &st)) continue;
    struct exfat_obj o;
    if (S_ISDIR(st.st_mode)) { if (exfat_anlegen(v, ziel, e->d_name, 1, &o)) { printf("mkdir %s fehlgeschlagen\n", p); fehler++; continue; } fehler += baum(v, &o, p) != 0; }
    else {
      if (exfat_anlegen(v, ziel, e->d_name, 0, &o)) { printf("anlegen %s fehlgeschlagen\n", p); fehler++; continue; }
      FILE* q = fopen(p, "rb"); uint64_t pos = 0; size_t n;
      while ((n = fread(puf, 1, sizeof puf, q)) > 0) { if (exfat_schreiben(v, &o, pos, puf, (uint32_t)n) != (int)n) { printf("schreiben %s fehlgeschlagen\n", p); fehler++; break; } pos += n; }
      fclose(q);
    }
  }
  closedir(d); return fehler ? -1 : 0;
}
int main(int c, char** a) {
  if (c < 3) return 2;
  f = fopen(a[2], "r+b"); if (!f) return 3;
  fseeko(f,0,SEEK_END); uint64_t sek = (uint64_t)ftello(f)/512;
  if (!strcmp(a[1],"format")) { int r = exfat_formatieren(0,0,sek,"WIN95OS",0); printf("format %d\n",r); return r?1:0; }
  struct exfat_vol* v; if (exfat_mounten(0,0,&v)) { printf("mount fehlgeschlagen\n"); return 1; }
  uint64_t g,fr; exfat_platz(v,&g,&fr); char bz[32]; exfat_bezeichnung(v,bz,32);
  printf("mount ok: '%s' gesamt %llu frei %llu cl %u\n", bz,(unsigned long long)g,(unsigned long long)fr, exfat_cluster_bytes(v));
  if (!strcmp(a[1],"baum") && c > 3) { struct exfat_obj w; exfat_stammordner(v,&w); int r = baum(v,&w,a[3]); exfat_freigeben(v); printf("baum %d\n", r); return r ? 1 : 0; }
  if (!strcmp(a[1],"write")) {
    struct exfat_obj w,d,x; exfat_stammordner(v,&w);
    printf("mkdir %d\n", exfat_anlegen(v,&w,"Programme",1,&d));
    for (int i=0;i<40;i++){ char n[64]; sprintf(n,"Datei mit langem Namen Nummer %02d.txt",i); exfat_anlegen(v,&d,n,0,&x); char t[100]; int l=sprintf(t,"Hallo %d\n",i); exfat_schreiben(v,&x,0,t,l); }
    exfat_anlegen(v,&w,"GROSS.BIN",0,&x);
    unsigned char* buf = malloc(1<<20); for (int i=0;i<(1<<20);i++) buf[i]=(unsigned char)(i*7);
    for (int i=0;i<5;i++) exfat_schreiben(v,&x,(uint64_t)i<<20,buf,1<<20);
    struct exfat_obj y; exfat_anlegen(v,&w,"zwei.bin",0,&y); exfat_schreiben(v,&y,0,buf,100000);
    exfat_schreiben(v,&x,5<<20,buf,300000); /* Fortsetzung: Kette umwandeln */
    exfat_anlegen(v,&w,"weg.txt",0,&y); exfat_schreiben(v,&y,0,"x",1);
    printf("loeschen %d\n", exfat_loeschen(v,&y));
    exfat_suchen(v,"\\zwei.bin",&y); printf("umbenennen %d\n", exfat_umbenennen(v,&w,&y,"Zwei Umbenannt.bin"));
    exfat_suchen(v,"GROSS.BIN",&y); exfat_kuerzen(v,&y,3000000);
    exfat_freigeben(v); return 0;
  }
  if (!strcmp(a[1],"ls")) {
    struct exfat_obj o,k; if (exfat_suchen(v, c>3?a[3]:"", &o)) { printf("nicht gefunden\n"); return 1; }
    uint32_t z=0; char n[256]; while (!exfat_naechster(v,&o,&z,n,256,&k)) printf("%s %s %llu\n", k.attr&0x10?"D":"F", n,(unsigned long long)k.laenge);
    if (c>4) { struct exfat_obj q; exfat_suchen(v,a[4],&q); unsigned char b[64]; int r=exfat_lesen(v,&q,1000,b,16); printf("lesen %d:",r); for(int i=0;i<r;i++)printf(" %02x",b[i]); printf("\n"); }
  }
  exfat_freigeben(v); return 0;
}
