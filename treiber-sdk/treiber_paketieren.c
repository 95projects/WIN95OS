/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * treiber_paketieren — verpackt eine mit
 *   gcc -fpic -shared -nostdlib ... -o treiber.so treiber.c
 * gebaute Shared-Object-Datei in Win95OS' eigenes Treiberdatei-
 * Format (siehe kernel/w95treiber.h).
 *
 * WICHTIG: das hier ist ein HOST-Werkzeug — laeuft auf der
 * Build-Maschine (normales Linux, mit dem System-libc gebaut), NICHT
 * Teil des freestanding Win95OS-Kernels. Bauen mit dem normalen
 * System-Compiler:
 *   gcc -O2 -Wall -Wextra -o treiber_paketieren treiber_paketieren.c
 *
 * Verwendung:
 *   ./treiber_paketieren <eingabe.so> <ausgabe.W95D> <name> <version> [init-symbol]
 *   init-symbol ist optional, Standard: "init"
 *
 * Was hier passiert:
 *   1. ELF64-Programheader lesen, alle PT_LOAD-Segmente zu EINEM
 *      flachen Speicherabbild zusammensetzen (Adresse 0 bis
 *      max(vaddr+memsz) — BSS-Anteil (memsz > filesz) wird genullt)
 *   2. .rela.dyn durchsuchen, alle R_X86_64_RELATIVE-Eintraege in
 *      unser eigenes, viel einfacheres Tabellenformat uebertragen
 *      (siehe struct w95treiber_reloc_eintrag in w95treiber.h fuer
 *      die Begruendung, warum kein voller ELF-Loader noetig ist)
 *   3. Das <init-symbol> in .dynsym suchen, seinen Wert als
 *      Einstiegspunkt-Offset uebernehmen
 *   4. Alles zusammen mit unserem Header + CRC32 in die Ausgabedatei
 *      schreiben
 *
 * Bewusst NICHT unterstuetzt (siehe w95treiber.h): jede andere
 * Relocation-Art als R_X86_64_RELATIVE (z.B. Aufrufe externer,
 * dynamisch aufzuloesender Symbole) — ein Treiber darf nur ueber die
 * explizit mitgegebene Kernel-Funktionstabelle zurueckrufen. Taucht
 * eine andere Relocation-Art auf, bricht dieses Werkzeug mit einer
 * Fehlermeldung ab, statt stillschweigend eine falsche Datei zu
 * erzeugen.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* ─── Minimaler ELF64-Header-Nachbau — nur das, was wir brauchen ─── */

struct elf64_ehdr {
    unsigned char e_ident[16];
    uint16_t e_type, e_machine;
    uint32_t e_version;
    uint64_t e_entry, e_phoff, e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize, e_phentsize, e_phnum;
    uint16_t e_shentsize, e_shnum, e_shstrndx;
};

struct elf64_phdr {
    uint32_t p_type, p_flags;
    uint64_t p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_align;
};

struct elf64_shdr {
    uint32_t sh_name, sh_type;
    uint64_t sh_flags, sh_addr, sh_offset, sh_size;
    uint32_t sh_link, sh_info;
    uint64_t sh_addralign, sh_entsize;
};

struct elf64_sym {
    uint32_t st_name;
    unsigned char st_info, st_other;
    uint16_t st_shndx;
    uint64_t st_value, st_size;
};

struct elf64_rela {
    uint64_t r_offset, r_info;
    int64_t  r_addend;
};

#define PT_LOAD 1
#define SHT_RELA 4
#define R_X86_64_RELATIVE 8

/* ─── Unser eigenes Treiberdatei-Format (Kopie aus w95treiber.h —
 * bewusst hier dupliziert statt den Kernel-Header einzubinden, damit
 * dieses Host-Werkzeug KEINE Abhaengigkeit von den freestanding-
 * Kernel-Headern hat und mit jedem normalen System-Compiler baut) ─── */

#pragma pack(push, 1)
struct w95treiber_header {
    char     magic[8];
    uint32_t abi_version;
    uint32_t geraeteklasse;
    char     name[32];
    char     version[16];
    uint32_t einstiegspunkt;
    uint32_t reloc_tabelle_offset;
    uint32_t reloc_anzahl;
    uint32_t crc32;
};
struct w95treiber_reloc_eintrag {
    uint32_t offset;
};
#pragma pack(pop)

#define W95TREIBER_ABI_VERSION 1u
#define TREIBERKLASSE_EINGABE 1u
#define TREIBERKLASSE_BLOCK   2u

/* CRC32 — dieselbe Tabelle/derselbe Algorithmus wie kernel/crc32.c,
 * damit Host-Werkzeug und Kernel-Lader garantiert dasselbe Ergebnis
 * berechnen. */
static uint32_t crc32_berechnen(const unsigned char* daten, size_t laenge) {
    static uint32_t tabelle[256];
    static int bereit = 0;
    if (!bereit) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int bit = 0; bit < 8; bit++) {
                c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            tabelle[i] = c;
        }
        bereit = 1;
    }
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < laenge; i++) {
        crc = tabelle[(crc ^ daten[i]) & 0xFF] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

static unsigned char* datei_einlesen(const char* pfad, size_t* out_groesse) {
    FILE* f = fopen(pfad, "rb");
    if (!f) { perror(pfad); exit(1); }
    fseek(f, 0, SEEK_END);
    long groesse = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char* puffer = malloc((size_t)groesse);
    if (!puffer || fread(puffer, 1, (size_t)groesse, f) != (size_t)groesse) {
        fprintf(stderr, "Fehler beim Lesen von %s\n", pfad);
        exit(1);
    }
    fclose(f);
    *out_groesse = (size_t)groesse;
    return puffer;
}

int main(int argc, char** argv) {
    if (argc < 6) {
        fprintf(stderr,
            "Verwendung: %s <eingabe.so> <ausgabe.W95D> <name> <version> <klasse> [init-symbol]\n"
            "  <klasse>: 1 = Eingabegeraet, 2 = Blockgeraet\n",
            argv[0]);
        return 1;
    }
    const char* eingabe_pfad = argv[1];
    const char* ausgabe_pfad = argv[2];
    const char* name = argv[3];
    const char* version = argv[4];
    uint32_t geraeteklasse = (uint32_t)atoi(argv[5]);
    const char* init_symbol = (argc >= 7) ? argv[6] : "init";

    if (geraeteklasse != TREIBERKLASSE_EINGABE && geraeteklasse != TREIBERKLASSE_BLOCK) {
        fprintf(stderr, "Fehler: Klasse muss 1 (Eingabegeraet) oder 2 (Blockgeraet) sein.\n");
        return 1;
    }

    size_t datei_groesse;
    unsigned char* datei = datei_einlesen(eingabe_pfad, &datei_groesse);

    if (datei_groesse < sizeof(struct elf64_ehdr) ||
        memcmp(datei, "\x7f""ELF", 4) != 0) {
        fprintf(stderr, "Fehler: %s ist keine gueltige ELF-Datei.\n", eingabe_pfad);
        return 1;
    }
    struct elf64_ehdr* eh = (struct elf64_ehdr*)datei;
    if (eh->e_machine != 0x3E) {   /* EM_X86_64 */
        fprintf(stderr, "Fehler: keine x86-64-Datei.\n");
        return 1;
    }

    /* 1. Flaches Speicherabbild aus allen PT_LOAD-Segmenten bauen. */
    uint64_t max_ende = 0;
    struct elf64_phdr* ph = (struct elf64_phdr*)(datei + eh->e_phoff);
    for (int i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD) continue;
        uint64_t ende = ph[i].p_vaddr + ph[i].p_memsz;
        if (ende > max_ende) max_ende = ende;
    }
    if (max_ende == 0) {
        fprintf(stderr, "Fehler: keine PT_LOAD-Segmente gefunden.\n");
        return 1;
    }

    unsigned char* blob = calloc(1, max_ende);
    for (int i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD) continue;
        memcpy(blob + ph[i].p_vaddr, datei + ph[i].p_offset, ph[i].p_filesz);
        /* Rest (memsz - filesz) ist BSS — durch calloc() schon genullt. */
    }

    /* 2. Sektionen durchsuchen: .rela.dyn (Relocations), .dynsym +
     * .dynstr (fuer das init-Symbol). */
    struct elf64_shdr* sh = (struct elf64_shdr*)(datei + eh->e_shoff);
    struct elf64_shdr* sh_strtab = &sh[eh->e_shstrndx];
    const char* shstrtab = (const char*)(datei + sh_strtab->sh_offset);

    struct elf64_rela* rela = 0;
    int rela_anzahl = 0;
    struct elf64_sym* dynsym = 0;
    int dynsym_anzahl = 0;
    const char* dynstr = 0;

    for (int i = 0; i < eh->e_shnum; i++) {
        const char* sname = shstrtab + sh[i].sh_name;
        if (sh[i].sh_type == SHT_RELA) {
            rela = (struct elf64_rela*)(datei + sh[i].sh_offset);
            rela_anzahl = (int)(sh[i].sh_size / sizeof(struct elf64_rela));
        } else if (strcmp(sname, ".dynsym") == 0) {
            dynsym = (struct elf64_sym*)(datei + sh[i].sh_offset);
            dynsym_anzahl = (int)(sh[i].sh_size / sizeof(struct elf64_sym));
        } else if (strcmp(sname, ".dynstr") == 0) {
            dynstr = (const char*)(datei + sh[i].sh_offset);
        }
    }

    /* 3. Relocations validieren + uebertragen. */
    struct w95treiber_reloc_eintrag* reloc_tabelle =
        malloc(sizeof(struct w95treiber_reloc_eintrag) * (rela_anzahl > 0 ? (size_t)rela_anzahl : 1));
    int reloc_anzahl_ausgabe = 0;

    for (int i = 0; i < rela_anzahl; i++) {
        uint32_t typ = (uint32_t)(rela[i].r_info & 0xFFFFFFFFu);
        if (typ != R_X86_64_RELATIVE) {
            fprintf(stderr,
                "Fehler: Relocation-Typ %u an Offset 0x%lx wird nicht unterstuetzt "
                "(nur R_X86_64_RELATIVE=%d) — siehe w95treiber.h: ein Treiber darf "
                "nur ueber die Kernel-Funktionstabelle zurueckrufen, keine externen "
                "Symbole direkt referenzieren.\n",
                typ, (unsigned long)rela[i].r_offset, R_X86_64_RELATIVE);
            return 1;
        }
        reloc_tabelle[reloc_anzahl_ausgabe].offset = (uint32_t)rela[i].r_offset;
        reloc_anzahl_ausgabe++;
    }

    /* 4. init-Symbol finden. */
    uint64_t init_adresse = (uint64_t)-1;
    if (dynsym && dynstr) {
        for (int i = 0; i < dynsym_anzahl; i++) {
            const char* symname = dynstr + dynsym[i].st_name;
            if (strcmp(symname, init_symbol) == 0) {
                init_adresse = dynsym[i].st_value;
                break;
            }
        }
    }
    if (init_adresse == (uint64_t)-1) {
        fprintf(stderr, "Fehler: Symbol \"%s\" nicht gefunden (bzw. nicht exportiert — "
                        "war es als \"static\" deklariert?).\n", init_symbol);
        return 1;
    }

    /* 5. Alles zusammenschreiben: Header, Blob, Relocation-Tabelle. */
    struct w95treiber_header hdr;
    memset(&hdr, 0, sizeof(hdr));
    memcpy(hdr.magic, "W95TRB1", 8);
    hdr.abi_version = W95TREIBER_ABI_VERSION;
    hdr.geraeteklasse = geraeteklasse;
    /* strncpy() warnt hier zurecht (kein garantierter Nullterminator
     * bei exakt passender Laenge) — genau das ist aber gewollt: das
     * Feld ist bewusst NICHT nullterminiert garantiert (siehe
     * w95treiber.h), der Kernel-Lader schneidet beim Anzeigen selbst
     * sicher ab. Deshalb hier explizit per memcpy mit Laengenbegrenzung
     * statt strncpy, um die (in diesem Fall falsche) Warnung zu
     * vermeiden, ohne das Verhalten zu aendern. */
    {
        size_t nlen = strlen(name);
        if (nlen > sizeof(hdr.name)) nlen = sizeof(hdr.name);
        memcpy(hdr.name, name, nlen);
        size_t vlen = strlen(version);
        if (vlen > sizeof(hdr.version)) vlen = sizeof(hdr.version);
        memcpy(hdr.version, version, vlen);
    }
    hdr.einstiegspunkt = (uint32_t)init_adresse;
    hdr.reloc_tabelle_offset = (uint32_t)max_ende;   /* direkt hinter dem Blob */
    hdr.reloc_anzahl = (uint32_t)reloc_anzahl_ausgabe;

    /* Pruefsumme ueber Blob + Relocation-Tabelle (= "alles nach dem
     * Header", siehe w95treiber.h). */
    size_t rest_groesse = max_ende + (size_t)reloc_anzahl_ausgabe * sizeof(struct w95treiber_reloc_eintrag);
    unsigned char* rest_puffer = malloc(rest_groesse);
    memcpy(rest_puffer, blob, max_ende);
    memcpy(rest_puffer + max_ende, reloc_tabelle,
          (size_t)reloc_anzahl_ausgabe * sizeof(struct w95treiber_reloc_eintrag));
    hdr.crc32 = crc32_berechnen(rest_puffer, rest_groesse);

    FILE* out = fopen(ausgabe_pfad, "wb");
    if (!out) { perror(ausgabe_pfad); return 1; }
    fwrite(&hdr, sizeof(hdr), 1, out);
    fwrite(rest_puffer, rest_groesse, 1, out);
    fclose(out);

    printf("OK: %s geschrieben (%zu Byte Code/Daten, %d Relocation(s), "
          "Einstiegspunkt=0x%x)\n",
          ausgabe_pfad, max_ende, reloc_anzahl_ausgabe, hdr.einstiegspunkt);
    return 0;
}
