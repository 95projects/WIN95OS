/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "virenscan.h"
#include "string.h"
#include "../boot/pruefsumme.h"

#define VS_QORDNER  "C:\\QUARANTAENE"
#define VS_QINDEX   "C:\\QUARANTAENE\\INDEX.TXT"
#define VS_SIGDATEI "C:\\WIN95OS\\VIRENSIG.TXT"

#define VS_MAX_SIG   128
#define VS_MUSTER_MAX 48      /* laengste Bytefolge in VIRENSIG.TXT */
#define VS_CHUNK     32768
#define VS_DIRQ      96
#define VS_SCHRITT_EINHEITEN 6

struct sig {
    char     name[32];
    int      typ;                 /* 0 Bytefolge, 1 ganze Datei (Groesse + CRC-32) */
    uint8_t  muster[80];          /* >= 68 (EICAR); Eintraege aus der Liste sind auf VS_MUSTER_MAX begrenzt */
    int      len;
    uint32_t groesse;
    uint32_t crc;
};

static struct sig sigs[VS_MAX_SIG];
static int sig_n, sig_eingebaut, sig_benutzer, sig_ungueltig;

/* Der EICAR-Testsatz (68 Byte) liegt hier verschluesselt (XOR 0x5A). Im Klartext wuerde er im Kernel
 * selbst stehen, und jeder Scanner, der den Kernel prueft, meldete einen Treffer. */
static const uint8_t eicar_x[68] = { 0x02,0x6F,0x15,0x7B,0x0A,0x7F,0x1A,0x1B,0x0A,0x01,0x6E,0x06,0x0A,0x00,0x02,0x6F,0x6E,0x72,0x0A,0x04,0x73,0x6D,0x19,0x19,0x73,0x6D,0x27,0x7E,0x1F,0x13,0x19,0x1B,0x08,0x77,0x09,0x0E,0x1B,0x14,0x1E,0x1B,0x08,0x1E,0x77,0x1B,0x14,0x0E,0x13,0x0C,0x13,0x08,0x0F,0x09,0x77,0x0E,0x1F,0x09,0x0E,0x77,0x1C,0x13,0x16,0x1F,0x7B,0x7E,0x12,0x71,0x12,0x70 };

static int hexw(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int ist_leer(char c) { return c == ' ' || c == '\t'; }

/* Eine Zeile (ohne Zeilenende) auswerten. 1 = Eintrag, 0 = Leer/Kommentar, -1 = nicht lesbar. */
static int zeile_lesen(const char* z, struct sig* s) {
    while (ist_leer(*z)) z++;
    if (*z == 0 || *z == '#') return 0;
    int n = 0;
    while (*z && !ist_leer(*z) && n < 31) s->name[n++] = *z++;
    s->name[n] = 0;
    if (*z && !ist_leer(*z)) return -1;           /* Name zu lang */
    while (ist_leer(*z)) z++;
    char art[8]; int a = 0;
    while (*z && !ist_leer(*z) && a < 7) art[a++] = *z++;
    art[a] = 0;
    while (ist_leer(*z)) z++;
    if (strcmp(art, "muster") == 0) {
        int l = 0;
        while (hexw(z[0]) >= 0 && hexw(z[1]) >= 0 && l < VS_MUSTER_MAX) {
            s->muster[l++] = (uint8_t)(hexw(z[0]) * 16 + hexw(z[1]));
            z += 2;
        }
        while (ist_leer(*z) || *z == '\r') z++;
        if (l == 0 || *z != 0) return -1;
        s->typ = 0; s->len = l;
        return 1;
    }
    if (strcmp(art, "datei") == 0) {
        uint64_t g = 0; int stellen = 0;
        while (*z >= '0' && *z <= '9' && stellen < 10) { g = g * 10 + (uint64_t)(*z - '0'); z++; stellen++; }
        if (stellen == 0 || g > 0xFFFFFFFFull || !ist_leer(*z)) return -1;
        while (ist_leer(*z)) z++;
        uint32_t c = 0; int h = 0;
        while (hexw(*z) >= 0 && h < 8) { c = (c << 4) | (uint32_t)hexw(*z); z++; h++; }
        while (ist_leer(*z) || *z == '\r') z++;
        if (h != 8 || *z != 0) return -1;
        s->typ = 1; s->groesse = (uint32_t)g; s->crc = c; s->len = 0;
        return 1;
    }
    return -1;
}

/* Weitere eingebaute Muster (Oktober 2026). Alle liegen wie der EICAR-Satz verschluesselt (XOR 0x5A) im Kernel,
 * sonst wuerde jeder Scan des Kernels selbst Treffer melden. "Verdaechtig:" = Textmuster, wie sie in typischen
 * Schadskripten vorkommen (Reverse-Shells, Downloader, Webshells ...). Sie koennen auch in harmlosen Dateien
 * stehen (Dokumentation, Sicherheitswerkzeuge) - ein Treffer ist ein Hinweis, kein Urteil. Nichts wird
 * automatisch veraendert; der Nutzer entscheidet pro Treffer. */
struct sig_eingebaut_t { const char* name; uint8_t len; uint8_t x[72]; };
static const struct sig_eingebaut_t sig_extra[] = {
    { "GTUBE-Spam-Testsatz (harmlos)", 68, { 0x02,0x10,0x09,0x70,0x19,0x6E,0x10,0x1E,0x18,0x0B,0x1B,0x1E,0x14,0x6B,0x74,0x14,0x09,0x18,0x14,0x69,0x70,0x68,0x13,0x1E,0x14,0x1F,0x14,0x70,0x1D,0x0E,0x0F,0x18,0x1F,0x77,0x09,0x0E,0x1B,0x14,0x1E,0x1B,0x08,0x1E,0x77,0x1B,0x14,0x0E,0x13,0x77,0x0F,0x18,0x1F,0x77,0x0E,0x1F,0x09,0x0E,0x77,0x1F,0x17,0x1B,0x13,0x16,0x70,0x19,0x74,0x69,0x6E,0x02 } },
    { "Verdaechtig: bash-Reverse-Shell", 20, { 0x38,0x3B,0x29,0x32,0x7A,0x77,0x33,0x7A,0x64,0x7C,0x7A,0x75,0x3E,0x3F,0x2C,0x75,0x2E,0x39,0x2A,0x75 } },
    { "Verdaechtig: netcat-Shell (sh)", 13, { 0x34,0x39,0x7A,0x77,0x3F,0x7A,0x75,0x38,0x33,0x34,0x75,0x29,0x32 } },
    { "Verdaechtig: netcat-Shell (bash", 15, { 0x34,0x39,0x7A,0x77,0x3F,0x7A,0x75,0x38,0x33,0x34,0x75,0x38,0x3B,0x29,0x32 } },
    { "Verdaechtig: Forkbombe", 13, { 0x60,0x72,0x73,0x21,0x7A,0x60,0x26,0x60,0x7C,0x7A,0x27,0x61,0x60 } },
    { "Verdaechtig: rm -rf auf Wurzel", 27, { 0x28,0x37,0x7A,0x77,0x28,0x3C,0x7A,0x77,0x77,0x34,0x35,0x77,0x2A,0x28,0x3F,0x29,0x3F,0x28,0x2C,0x3F,0x77,0x28,0x35,0x35,0x2E,0x7A,0x75 } },
    { "Verdaechtig: PS-Downloader", 30, { 0x14,0x3F,0x2E,0x74,0x0D,0x3F,0x38,0x19,0x36,0x33,0x3F,0x34,0x2E,0x73,0x74,0x1E,0x35,0x2D,0x34,0x36,0x35,0x3B,0x3E,0x09,0x2E,0x28,0x33,0x34,0x3D,0x72 } },
    { "Verdaechtig: PS-versteckt (1)", 35, { 0x77,0x0D,0x33,0x34,0x3E,0x35,0x2D,0x09,0x2E,0x23,0x36,0x3F,0x7A,0x12,0x33,0x3E,0x3E,0x3F,0x34,0x7A,0x77,0x1F,0x34,0x39,0x35,0x3E,0x3F,0x3E,0x19,0x35,0x37,0x37,0x3B,0x34,0x3E } },
    { "Verdaechtig: PS-versteckt (2)", 19, { 0x77,0x14,0x35,0x0A,0x7A,0x77,0x0D,0x7A,0x12,0x33,0x3E,0x3E,0x3F,0x34,0x7A,0x77,0x1F,0x34,0x39 } },
    { "Verdaechtig: Mimikatz (1)", 24, { 0x29,0x3F,0x31,0x2F,0x28,0x36,0x29,0x3B,0x60,0x60,0x36,0x35,0x3D,0x35,0x34,0x2A,0x3B,0x29,0x29,0x2D,0x35,0x28,0x3E,0x29 } },
    { "Verdaechtig: Mimikatz (2)", 15, { 0x13,0x34,0x2C,0x35,0x31,0x3F,0x77,0x17,0x33,0x37,0x33,0x31,0x3B,0x2E,0x20 } },
    { "Verdaechtig: PHP-Webshell (1)", 13, { 0x1A,0x3F,0x2C,0x3B,0x36,0x72,0x7E,0x05,0x0A,0x15,0x09,0x0E,0x01 } },
    { "Verdaechtig: PHP-Webshell (2)", 21, { 0x3F,0x2C,0x3B,0x36,0x72,0x38,0x3B,0x29,0x3F,0x6C,0x6E,0x05,0x3E,0x3F,0x39,0x35,0x3E,0x3F,0x72,0x7E,0x05 } },
};
#define VS_EXTRA_N ((int)(sizeof(sig_extra) / sizeof(sig_extra[0])))

static uint8_t sigbuf[16384];

void vs_signaturen_laden(void) {
    sig_n = 0; sig_benutzer = 0; sig_ungueltig = 0;

    struct sig* e = &sigs[sig_n++];
    memset(e, 0, sizeof(*e));
    strcpy(e->name, "EICAR-Testdatei");
    e->typ = 0; e->len = 68;
    for (int i = 0; i < 68; i++) e->muster[i] = (uint8_t)(eicar_x[i] ^ 0x5A);
    sig_eingebaut = 1;
    for (int k = 0; k < VS_EXTRA_N && sig_n < VS_MAX_SIG; k++) {
        struct sig* x = &sigs[sig_n++];
        memset(x, 0, sizeof(*x));
        strcpy(x->name, sig_extra[k].name);
        x->typ = 0; x->len = sig_extra[k].len;
        for (int i = 0; i < x->len; i++) x->muster[i] = (uint8_t)(sig_extra[k].x[i] ^ 0x5A);
        sig_eingebaut++;
    }

    int fd = vfs_open(VS_SIGDATEI);
    if (fd < 0) return;
    int n = vfs_read(fd, sigbuf, sizeof(sigbuf) - 1);
    vfs_close(fd);
    if (n <= 0) return;
    sigbuf[n] = 0;

    char zeile[160];
    int zl = 0;
    for (int i = 0; i <= n; i++) {
        char c = (i < n) ? (char)sigbuf[i] : '\n';
        if (c == '\n') {
            zeile[zl] = 0;
            struct sig tmp;
            memset(&tmp, 0, sizeof(tmp));
            int r = zeile_lesen(zeile, &tmp);
            if (r == 1) {
                if (sig_n < VS_MAX_SIG) { sigs[sig_n++] = tmp; sig_benutzer++; }
                else sig_ungueltig++;
            } else if (r < 0) sig_ungueltig++;
            zl = 0;
        } else if (zl < (int)sizeof(zeile) - 1) {
            zeile[zl++] = c;
        } else {
            zl = (int)sizeof(zeile);   /* zu lange Zeile: Rest ignorieren, am Ende als ungueltig zaehlen */
            zeile[0] = '!'; zeile[1] = 0;
        }
    }
}

int vs_sig_eingebaut(void) { return sig_eingebaut; }
int vs_sig_benutzer(void)  { return sig_benutzer; }
int vs_sig_ungueltig(void) { return sig_ungueltig; }

/* ───────────── Scan ───────────── */

static struct {
    int aktiv, abgebrochen;
    char dirq[VS_DIRQ][VFS_MAX_PATH];
    int  dq_n;
    int  dh;
    char dirpfad[VFS_MAX_PATH];
    int  fd;
    char fpfad[VFS_MAX_PATH];
    uint64_t fgroesse, fgelesen;   /* 64 Bit: exFAT-Dateien ueber 4 GB */
    uint32_t fcrc, fverbleibend_carry;
    int  fund_in_datei;
    int  ist_elf, elf_wort;      /* ELF-Pruefung: ist_elf = Datei wird als Programm geprueft, elf_wort = Befund ist ein Verweis (hat Vorrang) */
    char elf_name[32];
    uint32_t elf_pos;
    char aktuell[VFS_MAX_PATH];
    uint32_t dateien, unlesbar, uebersprungen, verworfen;
} st;

static struct vs_fund funde[VS_MAX_FUNDE];
static int fund_n;
#define VS_CHUNK_LUFT 128      /* mindestens laengstes Muster (EICAR: 68 Byte) */
static uint8_t chunk[VS_CHUNK + VS_CHUNK_LUFT];
static int carry;

static int ci_gleich(const char* a, const char* b) {
    for (;; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'a' && x <= 'z') x -= 32;
        if (y >= 'a' && y <= 'z') y -= 32;
        if (x != y) return 0;
        if (!x) return 1;
    }
}

static void pfad_zusammen(const char* dir, const char* name, char* out) {
    int p = 0;
    while (dir[p] && p < VFS_MAX_PATH - 2) { out[p] = dir[p]; p++; }
    if (p > 0 && out[p - 1] != '\\') out[p++] = '\\';
    for (int i = 0; name[i] && p < VFS_MAX_PATH - 1; i++) out[p++] = name[i];
    out[p] = 0;
}

static void datei_schliessen(void) {
    if (st.fd >= 0) { vfs_close(st.fd); st.fd = -1; }
}

void vs_start(const char* wurzel) {
    if (st.fd >= 0) vfs_close(st.fd);
    if (st.dh >= 0 && st.aktiv) vfs_closedir(st.dh);
    memset(&st, 0, sizeof(st));
    st.fd = -1; st.dh = -1;
    fund_n = 0;
    vs_signaturen_laden();
    strcpy(st.dirq[0], wurzel);
    st.dq_n = 1;
    st.aktiv = 1;
    strcpy(st.aktuell, wurzel);
}

static void fund_melden(const char* name, uint32_t pos) {
    st.fund_in_datei = 1;
    if (fund_n >= VS_MAX_FUNDE) { st.verworfen++; return; }
    struct vs_fund* f = &funde[fund_n++];
    memset(f, 0, sizeof(*f));
    strcpy(f->pfad, st.fpfad);
    int i = 0; while (name[i] && i < 31) { f->name[i] = name[i]; i++; }
    f->name[i] = 0;
    f->pos = pos; f->status = VS_FUND_OFFEN;
}

static void chunk_pruefen(uint32_t basis, int gesamt) {
    for (int s = 0; s < sig_n && !st.fund_in_datei; s++) {
        if (sigs[s].typ != 0) continue;
        int l = sigs[s].len;
        const uint8_t* m = sigs[s].muster;
        for (int p = 0; p + l <= gesamt; p++) {
            if (chunk[p] != m[0]) continue;
            if (memcmp(chunk + p, m, (size_t)l) == 0) { fund_melden(sigs[s].name, basis + (uint32_t)p); break; }
        }
    }
}

/* ───────────── ELF-Pruefung ─────────────
 * Zusaetzlich zu den Mustern, nur fuer Dateien mit ELF-Kennung (Win95OS-Programme):
 *  1. Aufbau: Kopf/Segmente (Vorgaben des Programmladers, siehe elf.c).
 *  2. Verweise auf geschuetzte Systemdateien im Programmtext.
 * Beides sind Hinweise, kein Beweis fuer Schadcode: ein Programm darf legitim Dateien anfassen. Die mitgelieferten
 * Programme loesen keine dieser Pruefungen aus. KERNEL.BIN (selbst ein ELF) wird nicht so geprueft. */
static const char* const elf_ziele[] = {
    "SYSTEM.DAT", "KERNEL.BIN", "KERNEL.SUM", "BOOTX64.EFI", "BOOTX64.SUM",
    "BOOTMGR.EFI", "BOOTMGR.SUM", "VIRENSIG.TXT", "QUARANTAENE", 0
};

static uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint64_t rd64(const uint8_t* p) { return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32); }

static void elf_befund(const char* name, uint32_t pos) {
    if (st.elf_name[0]) return;          /* der erste Aufbau-Befund genuegt */
    int i = 0; while (name[i] && i < 31) { st.elf_name[i] = name[i]; i++; }
    st.elf_name[i] = 0;
    st.elf_pos = pos;
}

static void elf_kopf_pruefen(const uint8_t* b, int n, uint32_t dateigroesse) {
    if (n < 64 || b[0] != 0x7F || b[1] != 'E' || b[2] != 'L' || b[3] != 'F') return;
    if (b[4] != 2 || b[5] != 1) return;                      /* nur ELF64, little endian */
    uint16_t typ = rd16(b + 16), masch = rd16(b + 18);
    if (typ != 2 || masch != 62) return;                     /* nur ausfuehrbar, x86-64 (wie elf_validate) */
    st.ist_elf = 1;
    uint64_t entry = rd64(b + 24), phoff = rd64(b + 32);
    uint16_t phes = rd16(b + 54), phn = rd16(b + 56);
    if (phn == 0) return;
    if (phes != 56 || phn > 64) { elf_befund("ELF: Programmkopf ungueltig", 0); return; }
    if (phoff > dateigroesse || phoff + (uint64_t)phn * 56 > dateigroesse) { elf_befund("ELF: Datei abgeschnitten", 32); return; }
    if (phoff + (uint64_t)phn * 56 > (uint64_t)n) return;    /* Tabelle nicht im ersten Block: nicht weiter pruefbar */
    int einstieg_ok = 0, hat_load = 0;
    for (int i = 0; i < phn; i++) {
        const uint8_t* ph = b + phoff + (uint64_t)i * 56;
        if (rd32(ph) != 1) continue;                          /* nur PT_LOAD */
        hat_load = 1;
        uint32_t fl = rd32(ph + 4);
        uint64_t off = rd64(ph + 8), va = rd64(ph + 16), fs = rd64(ph + 32), ms = rd64(ph + 40);
        uint32_t pos = (uint32_t)(phoff + (uint64_t)i * 56);
        if (fs > ms || off > dateigroesse || fs > dateigroesse - off) { elf_befund("ELF: Datei abgeschnitten", pos); continue; }
        if (va < 0x1000 || va + ms < va || va + ms > 0x00007FFFFFFFFFFFULL) { elf_befund("ELF: Segment ausser Bereich", pos); continue; }
        if ((fl & 1) && (fl & 2)) elf_befund("ELF: Segment schreibbar+Code", pos);
        if ((fl & 1) && entry >= va && entry < va + ms) einstieg_ok = 1;
    }
    if (hat_load && !einstieg_ok) elf_befund("ELF: Einstieg nicht im Code", 24);
}

static char gross(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }

static void elf_ziele_pruefen(uint32_t basis, int gesamt) {
    if (st.elf_wort) return;
    for (int t = 0; elf_ziele[t]; t++) {
        const char* z = elf_ziele[t];
        int l = (int)strlen(z);
        for (int p = 0; p + l <= gesamt; p++) {
            if (gross((char)chunk[p]) != z[0]) continue;
            int ok = 1;
            for (int k = 1; k < l; k++) if (gross((char)chunk[p + k]) != z[k]) { ok = 0; break; }
            if (!ok) continue;
            char nm[32] = "ELF nennt ";
            int q = 10; for (int k = 0; k < l && q < 31; k++) nm[q++] = z[k];
            nm[q] = 0;
            st.elf_name[0] = 0;                               /* Verweis hat Vorrang vor Aufbau-Befund */
            elf_befund(nm, basis + (uint32_t)p);
            st.elf_wort = 1;
            return;
        }
    }
}

static int ist_kernel_datei(const char* pfad) {
    int s = -1;
    for (int i = 0; pfad[i]; i++) if (pfad[i] == '\\') s = i;
    return ci_gleich(pfad + s + 1, "KERNEL.BIN");
}

static void datei_fertig(void) {
    if (!st.fund_in_datei && st.elf_name[0]) fund_melden(st.elf_name, st.elf_pos);
    if (!st.fund_in_datei) {
        for (int s = 0; s < sig_n; s++) {
            if (sigs[s].typ == 1 && (uint64_t)sigs[s].groesse == st.fgelesen && sigs[s].crc == ~st.fcrc) {
                fund_melden(sigs[s].name, 0);
                break;
            }
        }
    }
    datei_schliessen();
}

int vs_schritt(void) {
    int einheiten = VS_SCHRITT_EINHEITEN;
    while (st.aktiv && einheiten-- > 0) {
        if (st.fd >= 0) {
            int n = vfs_read(st.fd, chunk + carry, VS_CHUNK);
            if (n < 0) { st.unlesbar++; datei_schliessen(); carry = 0; continue; }
            if (n == 0) { datei_fertig(); carry = 0; continue; }
            int gesamt = carry + n;
            if (st.fgelesen == 0) {                      /* erster Block: ELF-Kopf pruefen */
                st.ist_elf = 0; st.elf_wort = 0; st.elf_name[0] = 0;
                if (!ist_kernel_datei(st.fpfad)) elf_kopf_pruefen(chunk + carry, n, st.fgroesse > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)st.fgroesse);
            }
            chunk_pruefen((uint32_t)(st.fgelesen - (uint64_t)carry), gesamt);   /* Fundstelle ueber 4 GB wird modulo 4 GB gemeldet */
            if (st.ist_elf) elf_ziele_pruefen((uint32_t)(st.fgelesen - (uint64_t)carry), gesamt);
            st.fcrc = ps_crc_teil(st.fcrc, chunk + carry, (unsigned long long)n);
            st.fgelesen += (uint64_t)n;
            int maxl = 0;
            for (int s = 0; s < sig_n; s++) if (sigs[s].typ == 0 && sigs[s].len > maxl) maxl = sigs[s].len;
            carry = (maxl > 1) ? ((maxl - 1 < gesamt) ? maxl - 1 : gesamt) : 0;
            if (carry) memmove(chunk, chunk + gesamt - carry, (size_t)carry);
            if (st.fund_in_datei) { datei_schliessen(); carry = 0; }   /* ein Treffer je Datei genuegt */
            continue;
        }
        if (st.dh >= 0) {
            static struct vfs_dirent de;
            if (vfs_readdir(st.dh, &de) != 0) { vfs_closedir(st.dh); st.dh = -1; continue; }
            if (strcmp(de.name, ".") == 0 || strcmp(de.name, "..") == 0) continue;
            if (de.attributes & VFS_ATTR_VOLUME) continue;
            char voll[VFS_MAX_PATH];
            pfad_zusammen(st.dirpfad, de.name, voll);
            if (de.attributes & VFS_ATTR_DIRECTORY) {
                if (ci_gleich(voll, VS_QORDNER)) continue;      /* der Quarantaene-Ordner wird nicht geprueft */
                if (st.dq_n >= VS_DIRQ) { st.uebersprungen++; continue; }
                strcpy(st.dirq[st.dq_n++], voll);
                continue;
            }
            if (de.groesse == 0) { st.dateien++; continue; }
            strcpy(st.aktuell, voll);
            strcpy(st.fpfad, voll);
            st.fd = vfs_open(voll);
            if (st.fd < 0) { st.unlesbar++; continue; }
            st.dateien++;
            st.fgroesse = de.groesse; st.fgelesen = 0; st.fcrc = 0xFFFFFFFFu;
            st.fund_in_datei = 0; carry = 0;
            continue;
        }
        if (st.dq_n > 0) {
            st.dq_n--;
            strcpy(st.dirpfad, st.dirq[st.dq_n]);
            strcpy(st.aktuell, st.dirpfad);
            /* Ist der Startpfad eine einzelne Datei (Explorer-Kontextmenue), wird genau diese geprueft. */
            {
                static struct vfs_dirent sd;
                if (vfs_stat(st.dirpfad, &sd) == 0 && !(sd.attributes & VFS_ATTR_DIRECTORY)) {
                    st.dateien++;
                    if (sd.groesse == 0) continue;
                    strcpy(st.fpfad, st.dirpfad);
                    st.fd = vfs_open(st.dirpfad);
                    if (st.fd < 0) { st.unlesbar++; continue; }
                    st.fgroesse = sd.groesse; st.fgelesen = 0; st.fcrc = 0xFFFFFFFFu;
                    st.fund_in_datei = 0; carry = 0;
                    continue;
                }
            }
            st.dh = vfs_opendir(st.dirpfad);
            if (st.dh < 0) st.unlesbar++;
            continue;
        }
        st.aktiv = 0;
    }
    return st.aktiv;
}

void vs_abbrechen(void) {
    if (!st.aktiv) return;
    datei_schliessen();
    if (st.dh >= 0) { vfs_closedir(st.dh); st.dh = -1; }
    st.aktiv = 0; st.abgebrochen = 1;
}

int vs_laeuft(void)             { return st.aktiv; }
int vs_wurde_abgebrochen(void)  { return st.abgebrochen; }
const char* vs_aktuell(void)    { return st.aktuell; }
uint32_t vs_dateien(void)       { return st.dateien; }
uint32_t vs_unlesbar(void)      { return st.unlesbar; }
uint32_t vs_uebersprungen(void) { return st.uebersprungen; }
int  vs_fund_anzahl(void)       { return fund_n; }
struct vs_fund* vs_fund(int i)  { return (i >= 0 && i < fund_n) ? &funde[i] : 0; }
uint32_t vs_funde_verworfen(void) { return st.verworfen; }

/* ───────────── Quarantaene ───────────── */

static struct vs_quar quar[VS_MAX_QUAR];
static int quar_n;
static uint8_t qbuf[VS_MAX_QUAR * (VFS_MAX_PATH + 24)];

int vs_quar_laden(void) {
    quar_n = 0;
    int fd = vfs_open(VS_QINDEX);
    if (fd < 0) return 0;
    int n = vfs_read(fd, qbuf, (int)sizeof(qbuf) - 1);
    vfs_close(fd);
    if (n <= 0) return 0;
    qbuf[n] = 0;
    char* p = (char*)qbuf;
    while (*p && quar_n < VS_MAX_QUAR) {
        char* ende = p;
        while (*ende && *ende != '\n') ende++;
        char* trenn = p;
        while (trenn < ende && *trenn != '|') trenn++;
        if (trenn < ende && trenn - p > 0 && trenn - p < 16) {
            struct vs_quar* q = &quar[quar_n];
            memset(q, 0, sizeof(*q));
            memcpy(q->qname, p, (size_t)(trenn - p));
            int l = (int)(ende - trenn - 1);
            if (l > 0 && trenn[l] == '\r') l--;
            if (l > VFS_MAX_PATH - 1) l = VFS_MAX_PATH - 1;
            if (l > 0) { memcpy(q->orig, trenn + 1, (size_t)l); quar_n++; }
        }
        p = *ende ? ende + 1 : ende;
    }
    return quar_n;
}

struct vs_quar* vs_quar_eintrag(int i) { return (i >= 0 && i < quar_n) ? &quar[i] : 0; }

static int quar_speichern(void) {
    if (vfs_exists(VS_QINDEX)) { if (vfs_delete(VS_QINDEX) != 0) return -1; }
    if (quar_n == 0) return 0;
    if (vfs_create(VS_QINDEX) != 0) return -1;
    int fd = vfs_open(VS_QINDEX);
    if (fd < 0) return -1;
    int ok = 1;
    for (int i = 0; i < quar_n && ok; i++) {
        char z[VFS_MAX_PATH + 24];
        int p = 0;
        for (int k = 0; quar[i].qname[k]; k++) z[p++] = quar[i].qname[k];
        z[p++] = '|';
        for (int k = 0; quar[i].orig[k]; k++) z[p++] = quar[i].orig[k];
        z[p++] = '\r'; z[p++] = '\n';
        if (vfs_write(fd, z, (size_t)p) != p) ok = 0;
    }
    vfs_close(fd);
    return ok ? 0 : -1;
}

/* Kopie pruefen: gleiche Groesse wie die Quelle */
static int kopie_ok(const char* quelle, const char* ziel) {
    struct vfs_dirent a, b;
    if (vfs_stat(quelle, &a) != 0 || vfs_stat(ziel, &b) != 0) return 0;
    return a.groesse == b.groesse;
}

int vs_quarantaene(struct vs_fund* f, const char** fehler) {
    static char dst[VFS_MAX_PATH];
    if (!f || f->status != VS_FUND_OFFEN) { *fehler = "Dieser Treffer wurde schon bearbeitet."; return -1; }
    if (!vfs_exists(f->pfad)) { *fehler = "Die Datei gibt es nicht mehr."; return -1; }
    vs_quar_laden();
    if (quar_n >= VS_MAX_QUAR) { *fehler = "Die Quarantaene ist voll (64 Dateien)."; return -1; }
    if (!vfs_exists(VS_QORDNER) && vfs_mkdir(VS_QORDNER) != 0) {
        *fehler = "Der Ordner C:\\QUARANTAENE liess sich nicht anlegen (Schreiben gesperrt oder kein Platz?)."; return -1;
    }
    char qname[16];
    int n;
    for (n = 1; n < 10000; n++) {
        qname[0] = 'Q';
        qname[1] = (char)('0' + n / 1000 % 10); qname[2] = (char)('0' + n / 100 % 10);
        qname[3] = (char)('0' + n / 10 % 10);   qname[4] = (char)('0' + n % 10);
        qname[5] = '.'; qname[6] = 'Q'; qname[7] = 'U'; qname[8] = 'A'; qname[9] = 0;
        pfad_zusammen(VS_QORDNER, qname, dst);
        if (!vfs_exists(dst)) break;
    }
    if (n >= 10000) { *fehler = "Kein freier Name in der Quarantaene."; return -1; }

    if (vfs_kopieren_baum(f->pfad, dst) != 0 || !kopie_ok(f->pfad, dst)) {
        if (vfs_exists(dst)) vfs_delete(dst);
        *fehler = "Kopieren in die Quarantaene schlug fehl (Platz?). Die Originaldatei blieb unveraendert.";
        return -1;
    }
    /* Erst den Index schreiben, dann das Original entfernen: bricht etwas ab, geht keine Herkunftsangabe verloren. */
    struct vs_quar* q = &quar[quar_n++];
    memset(q, 0, sizeof(*q));
    strcpy(q->qname, qname);
    strcpy(q->orig, f->pfad);
    if (quar_speichern() != 0) {
        quar_n--;
        vfs_delete(dst);
        *fehler = "Der Quarantaene-Index liess sich nicht schreiben. Die Originaldatei blieb unveraendert.";
        return -1;
    }
    if (vfs_delete(f->pfad) != 0) {
        quar_n--; quar_speichern(); vfs_delete(dst);
        *fehler = "Die Originaldatei liess sich nicht entfernen (schreibgeschuetzt?). Sie blieb unveraendert.";
        return -1;
    }
    f->status = VS_FUND_QUARANTAENE;
    return 0;
}

int vs_fund_loeschen(struct vs_fund* f, const char** fehler) {
    if (!f || f->status != VS_FUND_OFFEN) { *fehler = "Dieser Treffer wurde schon bearbeitet."; return -1; }
    if (!vfs_exists(f->pfad)) { *fehler = "Die Datei gibt es nicht mehr."; return -1; }
    if (vfs_delete(f->pfad) != 0) { *fehler = "Die Datei liess sich nicht loeschen (schreibgeschuetzt oder Schreiben gesperrt?)."; return -1; }
    f->status = VS_FUND_GELOESCHT;
    return 0;
}

static void quar_entfernen(int i) {
    for (int k = i; k + 1 < quar_n; k++) quar[k] = quar[k + 1];
    quar_n--;
}

int vs_quar_zurueck(int i, const char** fehler) {
    static char src[VFS_MAX_PATH];
    if (i < 0 || i >= quar_n) { *fehler = "Eintrag nicht gefunden."; return -1; }
    pfad_zusammen(VS_QORDNER, quar[i].qname, src);
    if (!vfs_exists(src)) { *fehler = "Die Datei fehlt in der Quarantaene."; return -1; }
    if (vfs_exists(quar[i].orig)) { *fehler = "Am alten Ort liegt schon eine Datei. Es wurde nichts ueberschrieben."; return -1; }
    if (vfs_kopieren_baum(src, quar[i].orig) != 0 || !kopie_ok(src, quar[i].orig)) {
        if (vfs_exists(quar[i].orig)) vfs_delete(quar[i].orig);
        *fehler = "Zurueckkopieren schlug fehl (Zielordner fehlt oder kein Platz?). Die Datei bleibt in der Quarantaene.";
        return -1;
    }
    vfs_delete(src);
    for (int k = 0; k < fund_n; k++)      /* Treffer-Liste: die Datei liegt wieder an ihrem Ort */
        if (funde[k].status == VS_FUND_QUARANTAENE && ci_gleich(funde[k].pfad, quar[i].orig)) funde[k].status = VS_FUND_OFFEN;
    quar_entfernen(i);
    if (quar_speichern() != 0) { *fehler = "Zurueckgeholt, aber der Quarantaene-Index liess sich nicht aktualisieren."; return -1; }
    return 0;
}

int vs_quar_loeschen(int i, const char** fehler) {
    static char src[VFS_MAX_PATH];
    if (i < 0 || i >= quar_n) { *fehler = "Eintrag nicht gefunden."; return -1; }
    pfad_zusammen(VS_QORDNER, quar[i].qname, src);
    if (vfs_exists(src) && vfs_delete(src) != 0) { *fehler = "Die Datei liess sich nicht loeschen."; return -1; }
    quar_entfernen(i);
    if (quar_speichern() != 0) { *fehler = "Geloescht, aber der Quarantaene-Index liess sich nicht aktualisieren."; return -1; }
    return 0;
}
