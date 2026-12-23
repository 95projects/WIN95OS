/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* vmpc_bios.h - eingebautes BIOS: Interrupt-Dienste werden vom Programm selbst ausgefuehrt (von vmpc.h eingebunden)
 *
 * Jeder Interrupt-Vektor zeigt auf einen Stub F000:E200+4*n, der im ROM nur ein IRET enthaelt. Vor jedem Befehl fragt die CPU
 * vm_bios_hle(): steht der Befehlszaehler auf einem Stub, erledigt die Funktion hier den Dienst (Register und das gerettete
 * Flag-Wort auf dem Stapel werden geaendert) und der IRET kehrt zurueck. Wartende Dienste (Taste, Zeit) bleiben auf dem Stub stehen.
 */
#define BIOS_STUB 0xE200u
#define BIOS_SEG  0xF000u
#define BIOS_FONT16 0x1000u
#define BIOS_FONT8  0x2000u
#define BIOS_DPT_DISK 0x3000u
#define BIOS_DPT_HDD  0x3020u
#define BIOS_CONFIG   0x3100u
#define BIOS_EKT      0x3200u      /* Tabelle fuer INT 1Fh (Zeichen 128..255 in 8x8): leer */

/* ---------------------------------------------------------------- Speicherzugriff (physisch) */
static inline uint8_t vm_b_r8(vm_pc* pc, uint32_t a) {
    if (a >= 0xA0000 && a < 0xC0000) return (uint8_t)vm_mmio_lesen(pc, a, 1);
    return a < pc->ram_groesse ? pc->ram[a] : 0xFF;
}
static inline void vm_b_w8(vm_pc* pc, uint32_t a, uint8_t v) {
    if (a >= 0xA0000 && a < 0xC0000) { vm_mmio_schreiben(pc, a, v, 1); return; }
    if (a < pc->ram_groesse) pc->ram[a] = v;
}
static inline uint16_t vm_b_r16(vm_pc* pc, uint32_t a) { return (uint16_t)(vm_b_r8(pc, a) | (vm_b_r8(pc, a + 1) << 8)); }
static inline void vm_b_w16(vm_pc* pc, uint32_t a, uint16_t v) { vm_b_w8(pc, a, (uint8_t)v); vm_b_w8(pc, a + 1, (uint8_t)(v >> 8)); }
static inline uint32_t vm_b_r32(vm_pc* pc, uint32_t a) { return vm_b_r16(pc, a) | ((uint32_t)vm_b_r16(pc, a + 2) << 16); }
static inline void vm_b_w32(vm_pc* pc, uint32_t a, uint32_t v) { vm_b_w16(pc, a, (uint16_t)v); vm_b_w16(pc, a + 2, (uint16_t)(v >> 16)); }
#define BDA8(o)  (pc->ram[0x400 + (o)])
static inline uint16_t vm_bda16(vm_pc* pc, uint32_t o) { return (uint16_t)(pc->ram[0x400 + o] | (pc->ram[0x401 + o] << 8)); }
static inline void vm_bda16w(vm_pc* pc, uint32_t o, uint16_t v) { pc->ram[0x400 + o] = (uint8_t)v; pc->ram[0x401 + o] = (uint8_t)(v >> 8); }

/* ---------------------------------------------------------------- Register */
#define R_AX 0
#define R_CX 1
#define R_DX 2
#define R_BX 3
#define R_SI 6
#define R_DI 7
static inline uint32_t vm_rw(vm_pc* pc, int n) { return pc->cpu.r[n] & 0xFFFF; }
static inline void vm_ww(vm_pc* pc, int n, uint32_t v) { pc->cpu.r[n] = (pc->cpu.r[n] & 0xFFFF0000u) | (v & 0xFFFF); }
static inline uint32_t vm_rl(vm_pc* pc, int n) { return pc->cpu.r[n] & 0xFF; }
static inline uint32_t vm_rh(vm_pc* pc, int n) { return (pc->cpu.r[n] >> 8) & 0xFF; }
static inline void vm_wl(vm_pc* pc, int n, uint32_t v) { pc->cpu.r[n] = (pc->cpu.r[n] & 0xFFFFFF00u) | (v & 0xFF); }
static inline void vm_wh(vm_pc* pc, int n, uint32_t v) { pc->cpu.r[n] = (pc->cpu.r[n] & 0xFFFF00FFu) | ((v & 0xFF) << 8); }
#define AL_ vm_rl(pc, R_AX)
#define AH_ vm_rh(pc, R_AX)
#define AX_ vm_rw(pc, R_AX)
#define CX_ vm_rw(pc, R_CX)
#define DX_ vm_rw(pc, R_DX)
#define BX_ vm_rw(pc, R_BX)
#define SEG_ES(pc) ((uint32_t)pc->cpu.s[VM_ES].sel)
#define SEG_DS(pc) ((uint32_t)pc->cpu.s[VM_DS].sel)

/* Flags im IRET-Rahmen (ab dem Stub: IP, CS, FLAGS) */
static uint32_t vm_rahmen_flags_adresse(vm_pc* pc) { return pc->cpu.s[VM_SS].base + ((pc->cpu.r[VM_ESP] + 4) & 0xFFFF); }
static void vm_flags_im_rahmen(vm_pc* pc, uint32_t setzen, uint32_t loeschen) {
    uint32_t a = vm_rahmen_flags_adresse(pc);
    uint16_t f = vm_b_r16(pc, a);
    f = (uint16_t)((f & ~loeschen) | setzen);
    vm_b_w16(pc, a, f);
}
static inline void vm_cf(vm_pc* pc, int c) { if (c) vm_flags_im_rahmen(pc, VMF_CF, 0); else vm_flags_im_rahmen(pc, 0, VMF_CF); }
static inline void vm_zf(vm_pc* pc, int z) { if (z) vm_flags_im_rahmen(pc, VMF_ZF, 0); else vm_flags_im_rahmen(pc, 0, VMF_ZF); }

/* ---------------------------------------------------------------- Tastatur: Scancode -> ASCII (US-Belegung) */
static const char vm_scan_normal[0x3A] = { 0,27,'1','2','3','4','5','6','7','8','9','0','-','=',8,9,'q','w','e','r','t','y','u','i','o','p','[',']',13,0,'a','s','d','f','g','h','j','k','l',';','\'','`',0,'\\','z','x','c','v','b','n','m',',','.','/',0,'*',0,' ' };
static const char vm_scan_shift[0x3A]  = { 0,27,'!','@','#','$','%','^','&','*','(',')','_','+',8,9,'Q','W','E','R','T','Y','U','I','O','P','{','}',13,0,'A','S','D','F','G','H','J','K','L',':','"','~',0,'|','Z','X','C','V','B','N','M','<','>','?',0,'*',0,' ' };

static void vm_kbd_puffer_ein(vm_pc* pc, uint8_t ascii, uint8_t scan) {
    uint16_t ende = vm_bda16(pc, 0x82), anf = vm_bda16(pc, 0x80);
    uint16_t tail = vm_bda16(pc, 0x1C), head = vm_bda16(pc, 0x1A);
    uint16_t nt = (uint16_t)(tail + 2); if (nt >= ende) nt = anf;
    if (nt == head) return;                                /* voll */
    vm_b_w16(pc, 0x400 + tail, (uint16_t)(ascii | (scan << 8)));
    vm_bda16w(pc, 0x1C, nt);
}

static void vm_int9(vm_pc* pc) {
    uint8_t sc;
    if (pc->kbc_gelesen) { sc = pc->kbc_latch; pc->kbc_gelesen = 0; }   /* Treiber hat es schon gelesen und reicht weiter */
    else sc = vm_kbc_pop(pc);
    if (sc == 0xE0) { pc->e0_prefix = 1; return; }
    if (sc == 0xE1 || sc == 0xFA || sc == 0xFE) return;   /* 0xAA ist auch "linke Umschalttaste losgelassen" - nicht verwerfen */
    int e0 = pc->e0_prefix; pc->e0_prefix = 0;
    int brk = sc & 0x80; uint8_t mk = sc & 0x7F;
    uint8_t fl = BDA8(0x17), fl2 = BDA8(0x18);
    switch (mk) {
    case 0x2A: if (brk) fl &= ~2; else fl |= 2; BDA8(0x17) = fl; return;
    case 0x36: if (brk) fl &= ~1; else fl |= 1; BDA8(0x17) = fl; return;
    case 0x1D: if (brk) { fl &= ~4; fl2 &= ~1; } else { fl |= 4; fl2 |= 1; } BDA8(0x17) = fl; BDA8(0x18) = fl2; return;
    case 0x38: if (brk) fl &= ~8; else fl |= 8; BDA8(0x17) = fl; return;
    case 0x3A: if (!brk) { fl ^= 0x40; BDA8(0x17) = fl; } return;
    case 0x45: if (!brk && !e0) { fl ^= 0x20; BDA8(0x17) = fl; } return;
    case 0x46: if (!brk) { fl ^= 0x10; BDA8(0x17) = fl; } return;
    case 0x52: if (!brk && !(fl & 0x0C)) { fl ^= 0x80; BDA8(0x17) = fl; } if (!(e0 || 1)) return; break;
    default: break;
    }
    if (brk) return;
    int shift = (fl & 3) != 0, strg = (fl & 4) != 0, alt = (fl & 8) != 0;
    if (strg && alt && mk == 0x53) { pc->neustart_angefordert = 2; return; }     /* Strg+Alt+Entf */
    uint8_t asc = 0;
    if (mk < 0x3A && !(e0 && mk != 0x35 && mk != 0x1C)) {
        char c = shift ? vm_scan_shift[mk] : vm_scan_normal[mk];
        int caps = (fl & 0x40) != 0;
        if (caps && c >= 'a' && c <= 'z' && !shift) c = (char)(c - 32);
        else if (caps && c >= 'A' && c <= 'Z' && shift) c = (char)(c + 32);
        asc = (uint8_t)c;
        if (strg && c >= 'a' && c <= 'z') asc = (uint8_t)(c - 96);
        else if (strg && c >= 'A' && c <= 'Z') asc = (uint8_t)(c - 64);
        else if (strg && mk == 0x1C) asc = 10;
        else if (strg && mk == 0x0E) asc = 127;
        if (alt) asc = 0;
        if (mk == 0x39) asc = ' ';
        if (mk == 0x0F && shift) { vm_kbd_puffer_ein(pc, 0, 0x0F); return; }
        if (asc == 0 && mk != 0x39 && !alt && !strg) { /* Zeichen ohne ASCII (z.B. Strg+2) */ }
    }
    if (mk >= 0x3B && mk <= 0x44) { if (shift) mk += 0x19; else if (strg) mk += 0x23; else if (alt) mk += 0x2D; asc = 0; }
    else if (mk == 0x57 || mk == 0x58) { asc = 0; if (shift) mk += 2; else if (strg) mk += 4; else if (alt) mk += 6; mk = (uint8_t)(mk + 0); }
    else if (mk >= 0x47 && mk <= 0x53 && mk != 0x4A && mk != 0x4E) {
        int numlock = (fl & 0x20) != 0;
        if (!e0 && ((numlock && !shift) || (!numlock && shift))) {
            static const char num[] = { '7','8','9',0,'4','5','6',0,'1','2','3','0','.' };
            if (mk <= 0x53 && num[mk - 0x47]) asc = (uint8_t)num[mk - 0x47];
        } else asc = e0 ? 0xE0 : 0;
    }
    else if (mk == 0x4A) asc = '-'; else if (mk == 0x4E) asc = '+';
    if (mk == 0x35 && e0) asc = '/';
    if (mk == 0x1C && e0) asc = 13;
    vm_kbd_puffer_ein(pc, asc, mk);
}

/* ---------------------------------------------------------------- Bildschirm: Text- und Grafikhilfen */
static uint32_t vm_v_cols(vm_pc* pc) { return vm_bda16(pc, 0x4A); }
static uint32_t vm_v_rows(vm_pc* pc) { return (uint32_t)BDA8(0x84) + 1; }
static int vm_v_text(vm_pc* pc) { uint8_t m = BDA8(0x49) & 0x7F; return m <= 3 || m == 7; }
static uint32_t vm_v_seite_zeichen(vm_pc* pc) { return vm_bda16(pc, 0x4C) / 2; }     /* Zeichen je Seite */
static uint32_t vm_v_zelle(vm_pc* pc, int seite, int zeile, int spalte) {
    return ((uint32_t)seite * vm_v_seite_zeichen(pc) + (uint32_t)zeile * vm_v_cols(pc) + (uint32_t)spalte) & 0xFFFF;
}
static void vm_v_zelle_setzen(vm_pc* pc, int seite, int zeile, int spalte, uint8_t ch, int attr) {
    uint32_t i = vm_v_zelle(pc, seite, zeile, spalte);
    pc->plane[0][i] = ch; if (attr >= 0) pc->plane[1][i] = (uint8_t)attr;
    pc->video_ver++;
}

static void vm_v_cursor_setzen(vm_pc* pc, int seite, int zeile, int spalte) {
    vm_bda16w(pc, 0x50 + (uint32_t)seite * 2, (uint16_t)((zeile << 8) | spalte));
    if (seite == BDA8(0x62)) {
        uint32_t p = vm_v_zelle(pc, seite, zeile, spalte);
        pc->crtc[0xE] = (uint8_t)(p >> 8); pc->crtc[0xF] = (uint8_t)p; pc->video_ver++;
    }
}

static void vm_v_scroll(vm_pc* pc, int hoch, int n, int attr, int z1, int s1, int z2, int s2) {
    if (!vm_v_text(pc)) {
        if (n == 0) { /* Fenster leeren (Grafik): einfach mit Farbe fuellen */ }
        return;
    }
    int seite = BDA8(0x62);
    int rows = (int)vm_v_rows(pc), cols = (int)vm_v_cols(pc);
    if (z2 >= rows) z2 = rows - 1; if (s2 >= cols) s2 = cols - 1;
    if (z1 > z2 || s1 > s2) return;
    int hoehe = z2 - z1 + 1;
    if (n == 0 || n > hoehe) n = hoehe;
    if (hoch) {
        for (int z = z1; z <= z2 - n; z++) for (int s = s1; s <= s2; s++) {
            uint32_t d = vm_v_zelle(pc, seite, z, s), q = vm_v_zelle(pc, seite, z + n, s);
            pc->plane[0][d] = pc->plane[0][q]; pc->plane[1][d] = pc->plane[1][q];
        }
        for (int z = z2 - n + 1; z <= z2; z++) for (int s = s1; s <= s2; s++) vm_v_zelle_setzen(pc, seite, z, s, ' ', attr);
    } else {
        for (int z = z2; z >= z1 + n; z--) for (int s = s1; s <= s2; s++) {
            uint32_t d = vm_v_zelle(pc, seite, z, s), q = vm_v_zelle(pc, seite, z - n, s);
            pc->plane[0][d] = pc->plane[0][q]; pc->plane[1][d] = pc->plane[1][q];
        }
        for (int z = z1; z < z1 + n; z++) for (int s = s1; s <= s2; s++) vm_v_zelle_setzen(pc, seite, z, s, ' ', attr);
    }
    pc->video_ver++;
}

/* Grafik: ein Punkt in den Modi 13h / planar */
static void vm_g_punkt(vm_pc* pc, int x, int y, int farbe, int xor_) {
    uint8_t m = BDA8(0x49) & 0x7F;
    if (m == 0x13) {
        if (x < 0 || y < 0 || x >= 320 || y >= 200) return;
        uint32_t lin = (uint32_t)(y * 320 + x);
        uint8_t* p = &pc->plane[lin & 3][lin >> 2];
        *p = xor_ ? (uint8_t)(*p ^ farbe) : (uint8_t)farbe;
    } else if (m == 0x12 || m == 0x10 || m == 0x0E || m == 0x0D) {
        int w = (m == 0x0D) ? 320 : 640, h = m == 0x12 ? 480 : (m == 0x10 ? 350 : 200);
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        uint32_t o = (uint32_t)(y * (w / 8) + (x >> 3)); int bit = 7 - (x & 7);
        for (int p = 0; p < 4; p++) {
            uint8_t* b = &pc->plane[p][o];
            int v = (farbe >> p) & 1;
            if (xor_) { if (v) *b ^= (uint8_t)(1 << bit); }
            else *b = (uint8_t)((*b & ~(1 << bit)) | (v << bit));
        }
    }
    pc->video_ver++;
}
static int vm_g_punkt_lesen(vm_pc* pc, int x, int y) {
    uint8_t m = BDA8(0x49) & 0x7F;
    if (m == 0x13) { if (x < 0 || y < 0 || x >= 320 || y >= 200) return 0; uint32_t lin = (uint32_t)(y * 320 + x); return pc->plane[lin & 3][lin >> 2]; }
    int w = (m == 0x0D) ? 320 : 640;
    uint32_t o = (uint32_t)(y * (w / 8) + (x >> 3)); int bit = 7 - (x & 7), v = 0;
    for (int p = 0; p < 4; p++) v |= ((pc->plane[p][o] >> bit) & 1) << p;
    return v;
}
static void vm_g_zeichen(vm_pc* pc, int zeile, int spalte, uint8_t ch, int farbe, int xor_) {
    int zh = BDA8(0x85); if (zh < 8) zh = 8;
    const uint8_t* gl = pc->ram + 0xF0000 + BIOS_FONT16 + (uint32_t)ch * 16;
    for (int l = 0; l < zh; l++) {
        uint8_t bits = gl[(l * 16) / zh];
        for (int k = 0; k < 8; k++) if ((bits >> (7 - k)) & 1) vm_g_punkt(pc, spalte * 8 + k, zeile * zh + l, farbe, xor_);
    }
}

static void vm_v_fernschreiber(vm_pc* pc, uint8_t ch, int farbe_gfx) {
    int seite = BDA8(0x62);
    uint16_t cp = vm_bda16(pc, 0x50 + (uint32_t)seite * 2);
    int zeile = cp >> 8, spalte = cp & 0xFF;
    int cols = (int)vm_v_cols(pc), rows = (int)vm_v_rows(pc);
    int attr = vm_v_text(pc) ? -1 : 0;
    switch (ch) {
    case 7: break;
    case 8: if (spalte > 0) spalte--; break;
    case 10: zeile++; break;
    case 13: spalte = 0; break;
    default:
        if (vm_v_text(pc)) vm_v_zelle_setzen(pc, seite, zeile, spalte, ch, attr);
        else vm_g_zeichen(pc, zeile, spalte, ch, farbe_gfx, 0);
        spalte++;
        if (spalte >= cols) { spalte = 0; zeile++; }
        break;
    }
    if (zeile >= rows) {
        int at = 0x07;
        if (vm_v_text(pc)) { uint32_t i = vm_v_zelle(pc, seite, rows - 1, 0); at = pc->plane[1][i]; vm_v_scroll(pc, 1, 1, at, 0, 0, rows - 1, cols - 1); }
        zeile = rows - 1;
    }
    vm_v_cursor_setzen(pc, seite, zeile, spalte);
}

static void vm_v_text_ausgabe(vm_pc* pc, const char* s) { while (*s) vm_v_fernschreiber(pc, (uint8_t)*s++, 7); }

/* BDA nach Moduswechsel */
static void vm_v_modus(vm_pc* pc, int modus, int loeschen) {
    int art = 0, cols = 80, rows = 25, zh = 16, seitengr = 0x1000;
    switch (modus & 0x7F) {
    case 0: case 1: art = 1; cols = 40; seitengr = 0x800; break;
    case 2: case 3: case 7: art = 0; break;
    case 0x0D: art = 6; cols = 40; zh = 8; seitengr = 0x2000; break;
    case 0x0E: art = 5; zh = 8; seitengr = 0x4000; break;
    case 0x10: art = 4; zh = 14; seitengr = 0x8000; break;
    case 0x12: art = 3; rows = 30; zh = 16; seitengr = 0x9600; break;
    case 0x13: art = 2; cols = 40; zh = 8; seitengr = 0x4000; break;
    default: return;
    }
    vm_vga_modus_setzen(pc, art, loeschen);
    BDA8(0x49) = (uint8_t)modus; vm_bda16w(pc, 0x4A, (uint16_t)cols); vm_bda16w(pc, 0x4C, (uint16_t)seitengr);
    vm_bda16w(pc, 0x4E, 0); for (int i = 0; i < 8; i++) vm_bda16w(pc, 0x50 + (uint32_t)i * 2, 0);
    vm_bda16w(pc, 0x60, 0x0D0E); BDA8(0x62) = 0; vm_bda16w(pc, 0x63, 0x3D4);
    BDA8(0x84) = (uint8_t)(rows - 1); vm_bda16w(pc, 0x85, (uint16_t)zh);
    BDA8(0x65) = 0x29; BDA8(0x66) = 0x30;
    pc->crtc[0xA] = 0x0D; pc->crtc[0xB] = 0x0E;
}

/* ---------------------------------------------------------------- INT 10h */
static void vm_int10(vm_pc* pc) {
    uint32_t ah = AH_, al = AL_;
    int seite = BDA8(0x62);
    switch (ah) {
    case 0x00: vm_v_modus(pc, (int)al, !(al & 0x80)); break;
    case 0x01: pc->crtc[0xA] = (uint8_t)(vm_rh(pc, R_CX)); pc->crtc[0xB] = (uint8_t)vm_rl(pc, R_CX); vm_bda16w(pc, 0x60, (uint16_t)CX_); pc->video_ver++; break;
    case 0x02: { int pg = (int)(vm_rh(pc, R_BX) & 7); vm_v_cursor_setzen(pc, pg, (int)vm_rh(pc, R_DX), (int)vm_rl(pc, R_DX)); break; }
    case 0x03: { int pg = (int)(vm_rh(pc, R_BX) & 7); vm_ww(pc, R_DX, vm_bda16(pc, 0x50 + (uint32_t)pg * 2)); vm_ww(pc, R_CX, vm_bda16(pc, 0x60)); break; }
    case 0x05: {
        int pg = (int)(al & 7); BDA8(0x62) = (uint8_t)pg; vm_bda16w(pc, 0x4E, (uint16_t)(pg * vm_bda16(pc, 0x4C)));
        uint32_t st = (uint32_t)pg * vm_v_seite_zeichen(pc);
        pc->crtc[0xC] = (uint8_t)(st >> 8); pc->crtc[0xD] = (uint8_t)st;
        uint16_t cp = vm_bda16(pc, 0x50 + (uint32_t)pg * 2); vm_v_cursor_setzen(pc, pg, cp >> 8, cp & 0xFF);
        pc->video_ver++; break; }
    case 0x06: vm_v_scroll(pc, 1, (int)al, (int)vm_rh(pc, R_BX), (int)vm_rh(pc, R_CX), (int)vm_rl(pc, R_CX), (int)vm_rh(pc, R_DX), (int)vm_rl(pc, R_DX)); break;
    case 0x07: vm_v_scroll(pc, 0, (int)al, (int)vm_rh(pc, R_BX), (int)vm_rh(pc, R_CX), (int)vm_rl(pc, R_CX), (int)vm_rh(pc, R_DX), (int)vm_rl(pc, R_DX)); break;
    case 0x08: {
        int pg = (int)(vm_rh(pc, R_BX) & 7);
        uint16_t cp = vm_bda16(pc, 0x50 + (uint32_t)pg * 2);
        if (vm_v_text(pc)) { uint32_t i = vm_v_zelle(pc, pg, cp >> 8, cp & 0xFF); vm_ww(pc, R_AX, (uint32_t)(pc->plane[0][i] | (pc->plane[1][i] << 8))); }
        else vm_ww(pc, R_AX, 0x0700);
        break; }
    case 0x09: case 0x0A: {
        int pg = (int)(vm_rh(pc, R_BX) & 7), n = (int)CX_;
        uint16_t cp = vm_bda16(pc, 0x50 + (uint32_t)pg * 2);
        int zeile = cp >> 8, spalte = cp & 0xFF, cols = (int)vm_v_cols(pc);
        for (int k = 0; k < n; k++) {
            if (spalte >= cols) break;
            if (vm_v_text(pc)) vm_v_zelle_setzen(pc, pg, zeile, spalte, (uint8_t)al, ah == 9 ? (int)vm_rl(pc, R_BX) : -1);
            else vm_g_zeichen(pc, zeile, spalte, (uint8_t)al, (int)vm_rl(pc, R_BX) & 0x7F, (int)(vm_rl(pc, R_BX) & 0x80));
            spalte++;
        }
        break; }
    case 0x0B: break;
    case 0x0C: vm_g_punkt(pc, (int)CX_, (int)DX_, (int)(al & 0x7F), (int)(al & 0x80)); break;
    case 0x0D: vm_wl(pc, R_AX, (uint32_t)vm_g_punkt_lesen(pc, (int)CX_, (int)DX_)); break;
    case 0x0E: vm_v_fernschreiber(pc, (uint8_t)al, (int)vm_rl(pc, R_BX) ? (int)vm_rl(pc, R_BX) : 15); break;
    case 0x0F: vm_ww(pc, R_AX, (uint32_t)((BDA8(0x4A) << 8) | BDA8(0x49))); vm_wh(pc, R_BX, (uint32_t)BDA8(0x62)); break;
    case 0x10:
        switch (al) {
        case 0x00: if (vm_rl(pc, R_BX) < 16) pc->ac[vm_rl(pc, R_BX)] = (uint8_t)vm_rh(pc, R_BX) & 0x3F; pc->video_ver++; break;
        case 0x01: pc->ac[0x11] = (uint8_t)vm_rh(pc, R_BX); pc->video_ver++; break;
        case 0x02: { uint32_t a = SEG_ES(pc) * 16 + DX_; for (int i = 0; i < 16; i++) pc->ac[i] = vm_b_r8(pc, a + (uint32_t)i) & 0x3F; pc->ac[0x11] = vm_b_r8(pc, a + 16); pc->video_ver++; break; }
        case 0x03: if (vm_rl(pc, R_BX) & 1) pc->ac[0x10] |= 8; else pc->ac[0x10] &= (uint8_t)~8; pc->video_ver++; break;
        case 0x07: vm_wh(pc, R_BX, pc->ac[vm_rl(pc, R_BX) & 15]); break;
        case 0x08: vm_wh(pc, R_BX, pc->ac[0x11]); break;
        case 0x09: { uint32_t a = SEG_ES(pc) * 16 + DX_; for (int i = 0; i < 16; i++) vm_b_w8(pc, a + (uint32_t)i, pc->ac[i]); vm_b_w8(pc, a + 16, pc->ac[0x11]); break; }
        case 0x10: { int i = (int)BX_ & 255; pc->dac[i][0] = (uint8_t)vm_rh(pc, R_DX) & 0x3F; pc->dac[i][1] = (uint8_t)vm_rh(pc, R_CX) & 0x3F; pc->dac[i][2] = (uint8_t)vm_rl(pc, R_CX) & 0x3F; pc->video_ver++; break; }
        case 0x12: { uint32_t a = SEG_ES(pc) * 16 + DX_; int i0 = (int)BX_, n = (int)CX_;
            for (int k = 0; k < n; k++) for (int j = 0; j < 3; j++) pc->dac[(i0 + k) & 255][j] = vm_b_r8(pc, a + (uint32_t)(k * 3 + j)) & 0x3F;
            pc->video_ver++; break; }
        case 0x13: break;
        case 0x15: { int i = (int)BX_ & 255; vm_wh(pc, R_DX, pc->dac[i][0]); vm_wh(pc, R_CX, pc->dac[i][1]); vm_wl(pc, R_CX, pc->dac[i][2]); break; }
        case 0x17: { uint32_t a = SEG_ES(pc) * 16 + DX_; int i0 = (int)BX_, n = (int)CX_;
            for (int k = 0; k < n; k++) for (int j = 0; j < 3; j++) vm_b_w8(pc, a + (uint32_t)(k * 3 + j), pc->dac[(i0 + k) & 255][j]);
            break; }
        case 0x1A: vm_ww(pc, R_BX, 0); break;
        case 0x1B: { int i0 = (int)BX_, n = (int)CX_;
            for (int k = 0; k < n; k++) { int i = (i0 + k) & 255; int g = (pc->dac[i][0] * 77 + pc->dac[i][1] * 151 + pc->dac[i][2] * 28) >> 8; pc->dac[i][0] = pc->dac[i][1] = pc->dac[i][2] = (uint8_t)(g > 63 ? 63 : g); }
            pc->video_ver++; break; }
        default: break;
        }
        break;
    case 0x11:
        switch (al) {
        case 0x30: {
            uint32_t bh = vm_rh(pc, R_BX); uint32_t off = (bh == 3 || bh == 4) ? BIOS_FONT8 : BIOS_FONT16;
            vm_ww(pc, R_CX, BDA8(0x85)); vm_wl(pc, R_DX, BDA8(0x84));
            pc->cpu.s[VM_ES].sel = BIOS_SEG; pc->cpu.s[VM_ES].base = BIOS_SEG << 4;
            pc->cpu.r[VM_EBP] = (pc->cpu.r[VM_EBP] & 0xFFFF0000u) | off; break; }
        case 0x00: case 0x10: {                            /* eigene Schrift laden */
            uint32_t a = SEG_ES(pc) * 16 + (pc->cpu.r[VM_EBP] & 0xFFFF); int h = (int)vm_rh(pc, R_BX), n = (int)CX_, st = (int)DX_;
            for (int k = 0; k < n; k++) for (int l = 0; l < 32; l++) pc->plane[2][((st + k) & 255) * 32 + l] = l < h ? vm_b_r8(pc, a + (uint32_t)(k * h + l)) : 0;
            pc->video_ver++; break; }
        case 0x04: case 0x14: case 0x01: case 0x11: vm_vga_schrift_laden(pc); pc->video_ver++; break;
        case 0x02: case 0x12: {                            /* 8x8-Schrift: 50 Zeilen */
            for (int c = 0; c < 256; c++) for (int l = 0; l < 32; l++) pc->plane[2][c * 32 + l] = l < 8 ? pc->ram[0xF0000 + BIOS_FONT16 + (uint32_t)c * 16 + (uint32_t)l * 2] : 0;
            pc->crtc[9] = (uint8_t)((pc->crtc[9] & 0xE0) | 7); BDA8(0x84) = 49; vm_bda16w(pc, 0x85, 8);
            vm_bda16w(pc, 0x60, 0x0607); pc->crtc[0xA] = 6; pc->crtc[0xB] = 7; pc->video_ver++; break; }
        default: break;
        }
        break;
    case 0x12:
        switch (vm_rl(pc, R_BX)) {
        case 0x10: vm_wh(pc, R_BX, 0); vm_wl(pc, R_BX, 3); vm_ww(pc, R_CX, 0x0009); break;
        case 0x30: break;
        default: break;
        }
        vm_wl(pc, R_AX, 0x12);
        break;
    case 0x13: {
        int pg = (int)(vm_rh(pc, R_BX) & 7), attr = (int)vm_rl(pc, R_BX), n = (int)CX_;
        uint32_t a = SEG_ES(pc) * 16 + (pc->cpu.r[VM_EBP] & 0xFFFF);
        int zeile = (int)vm_rh(pc, R_DX), spalte = (int)vm_rl(pc, R_DX);
        uint16_t alt = vm_bda16(pc, 0x50 + (uint32_t)pg * 2);
        int cols = (int)vm_v_cols(pc), rows = (int)vm_v_rows(pc);
        for (int k = 0; k < n; k++) {
            uint8_t ch = vm_b_r8(pc, a++); int at = attr;
            if (al & 2) at = vm_b_r8(pc, a++);
            if (ch == 13) { spalte = 0; continue; } if (ch == 10) { zeile++; continue; } if (ch == 8) { if (spalte) spalte--; continue; } if (ch == 7) continue;
            if (zeile >= rows) { vm_v_scroll(pc, 1, 1, 0x07, 0, 0, rows - 1, cols - 1); zeile = rows - 1; }
            if (vm_v_text(pc)) vm_v_zelle_setzen(pc, pg, zeile, spalte, ch, at);
            else vm_g_zeichen(pc, zeile, spalte, ch, at & 0x7F, 0);
            if (++spalte >= cols) { spalte = 0; zeile++; }
        }
        if (al & 1) vm_v_cursor_setzen(pc, pg, zeile, spalte); else vm_v_cursor_setzen(pc, pg, alt >> 8, alt & 0xFF);
        break; }
    case 0x1A:
        if (al == 0) { vm_wl(pc, R_AX, 0x1A); vm_ww(pc, R_BX, 0x0008); }
        break;
    case 0x1B: {
        uint32_t a = SEG_ES(pc) * 16 + vm_rw(pc, R_DI);
        for (int i = 0; i < 64; i++) vm_b_w8(pc, a + (uint32_t)i, 0);
        vm_b_w8(pc, a + 4, BDA8(0x49)); vm_b_w16(pc, a + 5, vm_bda16(pc, 0x4A)); vm_b_w8(pc, a + 0x22, BDA8(0x84)); vm_b_w16(pc, a + 0x23, vm_bda16(pc, 0x85));
        vm_wl(pc, R_AX, 0x1B); break; }
    case 0x4F: vm_ww(pc, R_AX, 0x014F); break;                 /* VESA: nicht vorhanden */
    default: break;
    }
    (void)seite;
}

/* ---------------------------------------------------------------- Laufwerke / INT 13h */
static void vm_laufwerk_geometrie(vm_pc* pc, int lw) {
    vm_laufwerk* d = &pc->lw[lw];
    uint32_t s = d->sektoren;
    if (d->diskette) {
        static const struct { uint32_t sek, z, k, spt; } t[] = {
            {320,40,1,8},{360,40,1,9},{640,40,2,8},{720,40,2,9},{1440,80,2,9},{2400,80,2,15},{2880,80,2,18},{5760,80,2,36} };
        d->zyl = 80; d->koepfe = 2; d->spt = 18;
        for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) if (t[i].sek == s) { d->zyl = t[i].z; d->koepfe = t[i].k; d->spt = t[i].spt; }
        return;
    }
    uint32_t koepfe = 16, spt = 63;
    uint8_t mbr[512];
    if (pc->disk_lesen && pc->disk_lesen(pc->host, lw, 0, 1, mbr) && mbr[510] == 0x55 && mbr[511] == 0xAA) {   /* Geometrie aus der Partitionstabelle ableiten */
        for (int i = 0; i < 4; i++) {
            const uint8_t* e = mbr + 446 + i * 16;
            if (e[4] == 0) continue;
            uint32_t h = (uint32_t)e[5] + 1, sp = e[6] & 0x3F;
            if (h >= 1 && h <= 255 && sp >= 1 && sp <= 63) { koepfe = h; spt = sp; break; }
        }
    }
    uint32_t z = s / (koepfe * spt);
    if (z > 1024 && koepfe == 16) { koepfe = 255; z = s / (koepfe * spt); }
    if (z > 1024) z = 1024;
    if (z < 1) z = 1;
    d->zyl = z; d->koepfe = koepfe; d->spt = spt;
}

static int vm_lw_index(int dl) { if (dl == 0xE0) return 5; if (dl == 0 || dl == 1) return dl; if (dl >= 0x80 && dl < 0x84) return 2 + (dl - 0x80); return -1; }

/* Lesen mit Beruecksichtigung einer El-Torito-Emulation (A:/C: liegt im CD-Abbild) */
static int vm_lwlesen(vm_pc* pc, int lw, uint32_t lba, uint32_t n, void* p) {
    if (pc->emu_aktiv && lw == pc->emu_lw) { lw = 5; lba += pc->emu_versatz; }
    return pc->disk_lesen && pc->disk_lesen(pc->host, lw, lba, n, p);
}

static void vm_int13(vm_pc* pc) {
    uint32_t ah = AH_, dl = vm_rl(pc, R_DX);
    int lw = vm_lw_index((int)dl);
    int status = 0;
    uint16_t b13_ax = (uint16_t)vm_rw(pc, R_AX), b13_cx = (uint16_t)vm_rw(pc, R_CX), b13_dx = (uint16_t)vm_rw(pc, R_DX);
    #define FEHLER(code) do { status = (code); goto ende; } while (0)
    if (ah == 0x00 || ah == 0x0D) { if (lw < 0 || !pc->lw[lw].vorhanden) FEHLER(0x80); goto ende; }
    if (ah == 0x01) { vm_wh(pc, R_AX, BDA8(0x74)); vm_cf(pc, BDA8(0x74) != 0); return; }
    if (lw < 0 || !pc->lw[lw].vorhanden) FEHLER(0x80);
    vm_laufwerk* d = &pc->lw[lw];
    switch (ah) {
    case 0x02: case 0x03: case 0x04: {
        uint32_t n = vm_rl(pc, R_AX), cl = vm_rl(pc, R_CX), ch = vm_rh(pc, R_CX), dh = vm_rh(pc, R_DX);
        uint32_t zyl = ch | ((cl & 0xC0) << 2), sek = cl & 0x3F;
        if (n == 0 || sek == 0 || sek > d->spt || dh >= d->koepfe || zyl >= d->zyl) FEHLER(0x04);
        uint32_t lba = (zyl * d->koepfe + dh) * d->spt + (sek - 1);
        if (lba + n > d->sektoren) FEHLER(0x04);
        if (ah == 0x04) break;
        uint32_t dest = SEG_ES(pc) * 16 + BX_;
        static uint8_t puf[512 * 64];
        uint32_t rest = n;
        while (rest) {
            uint32_t k = rest > 64 ? 64 : rest;
            if (ah == 0x02) {
                if (!vm_lwlesen(pc, lw, lba, k, puf)) FEHLER(0x20);
                for (uint32_t i = 0; i < k * 512; i++) vm_b_w8(pc, dest + i, puf[i]);
            } else {
                if (d->nur_lesen) FEHLER(0x03);
                for (uint32_t i = 0; i < k * 512; i++) puf[i] = vm_b_r8(pc, dest + i);
                if (!pc->disk_schreiben || !pc->disk_schreiben(pc->host, lw, lba, k, puf)) FEHLER(0x20);
            }
            lba += k; dest += k * 512; rest -= k;
        }
        break; }
    case 0x05: break;
    case 0x08: {
        if (d->diskette) {
            vm_ww(pc, R_BX, d->sektoren == 2880 ? 4 : d->sektoren == 2400 ? 2 : d->sektoren == 1440 ? 3 : 1);
            vm_wl(pc, R_DX, 2);
        } else {
            int n = 0; for (int i = 2; i < 5; i++) if (pc->lw[i].vorhanden) n++;
            vm_wl(pc, R_DX, (uint32_t)n);
        }
        uint32_t z = d->zyl - 1;
        vm_wh(pc, R_CX, z & 0xFF); vm_wl(pc, R_CX, ((z >> 2) & 0xC0) | d->spt);
        vm_wh(pc, R_DX, d->koepfe - 1);
        vm_wh(pc, R_AX, 0); vm_wl(pc, R_AX, 0);
        if (d->diskette) {
            pc->cpu.s[VM_ES].sel = BIOS_SEG; pc->cpu.s[VM_ES].base = BIOS_SEG << 4;
            vm_ww(pc, R_DI, BIOS_DPT_DISK);
        }
        BDA8(0x74) = 0; vm_cf(pc, 0); return; }
    case 0x09: case 0x0C: case 0x10: case 0x11: case 0x14: break;
    case 0x15:
        if (d->diskette) { vm_wh(pc, R_AX, 1); }
        else { vm_wh(pc, R_AX, 3); vm_ww(pc, R_CX, d->sektoren >> 16); vm_ww(pc, R_DX, d->sektoren & 0xFFFF); }
        BDA8(0x74) = 0; vm_cf(pc, 0); return;
    case 0x16: vm_wh(pc, R_AX, 0); BDA8(0x74) = 0; vm_cf(pc, 0); return;
    case 0x17: case 0x18: break;
    case 0x41:
        if ((d->diskette && !(lw == 5)) || BX_ != 0xAA55) FEHLER(0x01);
        vm_ww(pc, R_BX, 0x55AA); vm_wh(pc, R_AX, 0x21); vm_ww(pc, R_CX, 1);
        BDA8(0x74) = 0; vm_cf(pc, 0); return;
    case 0x42: case 0x43: case 0x44: {
        if (d->diskette && lw != 5) FEHLER(0x01);
        uint32_t dap = SEG_DS(pc) * 16 + vm_rw(pc, R_SI);
        uint32_t n = vm_b_r16(pc, dap + 2), off = vm_b_r16(pc, dap + 4), seg = vm_b_r16(pc, dap + 6), lba = vm_b_r32(pc, dap + 8);
        if (vm_b_r32(pc, dap + 12) != 0) FEHLER(0x01);
        if (vm_b_r8(pc, dap) >= 0x18) { uint32_t lo = vm_b_r32(pc, dap + 0x10); (void)lo; }
        if (lw == 5) { lba *= 4; n *= 4; }                 /* CD: Adressen in 2048-Byte-Sektoren */
        if ((uint64_t)lba + n > d->sektoren) FEHLER(0x04);
        if (ah == 0x44) break;
        uint32_t dest = seg * 16 + off;
        if (off == 0xFFFF && seg == 0xFFFF && vm_b_r8(pc, dap) >= 0x18) dest = vm_b_r32(pc, dap + 0x10);
        static uint8_t puf2[512 * 64];
        uint32_t rest = n;
        while (rest) {
            uint32_t k = rest > 64 ? 64 : rest;
            if (ah == 0x42) {
                if (!vm_lwlesen(pc, lw, lba, k, puf2)) FEHLER(0x20);
                for (uint32_t i = 0; i < k * 512; i++) vm_b_w8(pc, dest + i, puf2[i]);
            } else {
                if (d->nur_lesen) FEHLER(0x03);
                for (uint32_t i = 0; i < k * 512; i++) puf2[i] = vm_b_r8(pc, dest + i);
                if (!pc->disk_schreiben || !pc->disk_schreiben(pc->host, lw, lba, k, puf2)) FEHLER(0x20);
            }
            lba += k; dest += k * 512; rest -= k;
        }
        break; }
    case 0x48: {
        if (d->diskette) FEHLER(0x01);
        uint32_t a = SEG_DS(pc) * 16 + vm_rw(pc, R_SI);
        for (int i = 0; i < 0x1E; i++) vm_b_w8(pc, a + (uint32_t)i, 0);
        vm_b_w16(pc, a, 0x1E); vm_b_w16(pc, a + 2, 2);
        vm_b_w32(pc, a + 4, d->zyl); vm_b_w32(pc, a + 8, d->koepfe); vm_b_w32(pc, a + 12, d->spt);
        vm_b_w32(pc, a + 16, lw == 5 ? d->sektoren / 4 : d->sektoren); vm_b_w32(pc, a + 20, 0); vm_b_w16(pc, a + 24, lw == 5 ? 2048 : 512);
        break; }
    case 0x4B: {                                           /* El-Torito: Status der Startemulation */
        if (AL_ == 1) {
            uint32_t a = SEG_DS(pc) * 16 + vm_rw(pc, R_SI);
            for (int i = 0; i < 0x13; i++) vm_b_w8(pc, a + (uint32_t)i, 0);
            vm_b_w8(pc, a, 0x13); vm_b_w8(pc, a + 1, (uint8_t)(pc->emu_aktiv ? (pc->emu_lw == 0 ? (pc->lw[0].sektoren == 2400 ? 1 : pc->lw[0].sektoren == 5760 ? 3 : 2) : 4) : 0));
            vm_b_w8(pc, a + 2, (uint8_t)(pc->emu_aktiv ? (pc->emu_lw == 0 ? 0 : 0x80) : 0xE0));
        }
        break; }
    case 0x45: case 0x46: case 0x47: case 0x49: break;
    default: FEHLER(0x01);
    }
ende:
    #undef FEHLER
    pc->b13_zahl[ah & 0xFF]++;
    if (status != 0 && pc->b13_n < 64) {
        uint16_t* l = pc->b13_log[pc->b13_n++];
        l[0] = b13_ax; l[1] = b13_cx; l[2] = b13_dx; l[3] = (uint16_t)status; l[4] = (uint16_t)(lw & 0xFFFF); l[5] = (uint16_t)(pc->emu_aktiv ? 1 : 0);
    }
    BDA8(0x74) = (uint8_t)status;
    vm_wh(pc, R_AX, (uint32_t)status);
    vm_cf(pc, status != 0);
}

/* ---------------------------------------------------------------- INT 15h */
static void vm_int15(vm_pc* pc) {
    uint32_t ah = AH_, al = AL_;
    uint32_t ext_kb = pc->ram_groesse > 0x100000 ? (pc->ram_groesse - 0x100000) / 1024 : 0;
    switch (ah) {
    case 0x24:
        if (al == 0) { vm_a20_setzen(pc, 0); vm_wh(pc, R_AX, 0); vm_cf(pc, 0); }
        else if (al == 1) { vm_a20_setzen(pc, 1); vm_wh(pc, R_AX, 0); vm_cf(pc, 0); }
        else if (al == 2) { vm_wh(pc, R_AX, 0); vm_wl(pc, R_AX, (uint32_t)pc->a20); vm_cf(pc, 0); }
        else if (al == 3) { vm_wh(pc, R_AX, 0); vm_ww(pc, R_BX, 3); vm_cf(pc, 0); }
        else { vm_wh(pc, R_AX, 0x86); vm_cf(pc, 1); }
        return;
    case 0xC2: {                                           /* PS/2-Zeigegeraet (BIOS-Schnittstelle) */
        uint32_t bh = (vm_rw(pc, R_BX) >> 8) & 0xFF;
        vm_wh(pc, R_AX, 0); vm_cf(pc, 0);
        switch (al) {
        case 0: pc->aux_modus_strom = (int)(bh == 1);
                if (bh == 1) { pc->kbc_config |= 2; pc->kbc_config &= (uint8_t)~0x20; } pc->m_n = 0; break;
        case 1: pc->aux_id = 0; pc->aux_modus_strom = 0; pc->aux_abtastrate = 100; pc->m_n = 0;
                vm_ww(pc, R_BX, 0x00AA); break;
        case 2: case 3: break;
        case 4: vm_ww(pc, R_BX, (uint32_t)((pc->aux_id & 0xFF) << 8) | (vm_rw(pc, R_BX) & 0xFF)); break;
        case 5: if (bh < 1 || bh > 8) { vm_wh(pc, R_AX, 1); vm_cf(pc, 1); } else { pc->m_groesse = (int)bh; pc->m_n = 0; } break;
        case 6: if (bh == 0) { vm_ww(pc, R_BX, (uint32_t)((pc->aux_modus_strom ? 0x20 : 0) | (pc->maus_tasten & 7)));
                               vm_ww(pc, R_CX, 2); vm_ww(pc, R_DX, (uint32_t)pc->aux_abtastrate); }
                else if (bh > 2) { vm_wh(pc, R_AX, 1); vm_cf(pc, 1); } break;
        case 7: pc->m_seg = (uint16_t)pc->cpu.s[VM_ES].sel; pc->m_off = (uint16_t)vm_rw(pc, R_BX); pc->m_n = 0; break;
        default: vm_wh(pc, R_AX, 1); vm_cf(pc, 1); break;
        }
        return; }
    case 0x4F: vm_cf(pc, 1); return;                       /* Tastatur-Abfang: Taste unveraendert verwenden */
    case 0x86: {                                           /* Warten CX:DX Mikrosekunden */
        if (!pc->warte) {
            uint64_t us = ((uint64_t)CX_ << 16) | DX_;
            pc->angehalten_dauer = 0;
            vm_bda16w(pc, 0xA8, 0);
            uint64_t ziel = pc->pit_takt + us * PIT_HZ / 1000000u;
            vm_b_w32(pc, 0x4A0, (uint32_t)ziel); vm_b_w32(pc, 0x4A4, (uint32_t)(ziel >> 32));
        }
        (void)0;
        vm_wh(pc, R_AX, 0); vm_cf(pc, 0); return; }
    case 0x87: {                                           /* Block verschieben (HIMEM) */
        uint32_t gdt = SEG_ES(pc) * 16 + vm_rw(pc, R_SI), n = CX_ * 2;
        uint32_t qb = vm_b_r16(pc, gdt + 0x12) | ((uint32_t)vm_b_r8(pc, gdt + 0x14) << 16) | ((uint32_t)vm_b_r8(pc, gdt + 0x17) << 24);
        uint32_t zb = vm_b_r16(pc, gdt + 0x1A) | ((uint32_t)vm_b_r8(pc, gdt + 0x1C) << 16) | ((uint32_t)vm_b_r8(pc, gdt + 0x1F) << 24);
        for (uint32_t i = 0; i < n; i++) vm_b_w8(pc, zb + i, vm_b_r8(pc, qb + i));
        vm_wh(pc, R_AX, 0); vm_cf(pc, 0); vm_zf(pc, 1); return; }
    case 0x88: vm_ww(pc, R_AX, ext_kb > 0x3C00 ? 0x3C00 : ext_kb); vm_cf(pc, 0); return;
    case 0x90: case 0x91: vm_wh(pc, R_AX, 0); vm_cf(pc, 0); return;
    case 0xC0: {
        pc->cpu.s[VM_ES].sel = BIOS_SEG; pc->cpu.s[VM_ES].base = BIOS_SEG << 4;
        vm_ww(pc, R_BX, BIOS_CONFIG); vm_wh(pc, R_AX, 0); vm_cf(pc, 0); return; }
    case 0xE8:
        if (al == 0x01) {
            uint32_t b16 = ext_kb > 0x3C00 ? 0x3C00 : ext_kb;
            uint32_t ueber = pc->ram_groesse > 0x1000000 ? (pc->ram_groesse - 0x1000000) / 65536 : 0;
            vm_ww(pc, R_AX, b16); vm_ww(pc, R_CX, b16); vm_ww(pc, R_BX, ueber); vm_ww(pc, R_DX, ueber); vm_cf(pc, 0); return;
        }
        if (al == 0x20 && pc->cpu.r[VM_EDX] == 0x534D4150u) {
            uint32_t idx = pc->cpu.r[VM_EBX], a = SEG_ES(pc) * 16 + vm_rw(pc, R_DI);
            uint64_t basis[4], laenge[4]; uint32_t typ[4]; int n = 0;
            basis[n] = 0; laenge[n] = 0x9F000; typ[n++] = 1;
            basis[n] = 0x9F000; laenge[n] = 0x61000; typ[n++] = 2;
            if (pc->ram_groesse > 0x100000) { basis[n] = 0x100000; laenge[n] = pc->ram_groesse - 0x100000; typ[n++] = 1; }
            if (idx >= (uint32_t)n) { vm_cf(pc, 1); return; }
            vm_b_w32(pc, a, (uint32_t)basis[idx]); vm_b_w32(pc, a + 4, (uint32_t)(basis[idx] >> 32));
            vm_b_w32(pc, a + 8, (uint32_t)laenge[idx]); vm_b_w32(pc, a + 12, (uint32_t)(laenge[idx] >> 32)); vm_b_w32(pc, a + 16, typ[idx]);
            pc->cpu.r[VM_EAX] = 0x534D4150u; pc->cpu.r[VM_ECX] = 20; pc->cpu.r[VM_EBX] = idx + 1 >= (uint32_t)n ? 0 : idx + 1;
            vm_cf(pc, 0); return;
        }
        break;
    default: break;
    }
    vm_wh(pc, R_AX, 0x86); vm_cf(pc, 1);
}

/* ---------------------------------------------------------------- INT 16h / 1Ah / sonstige */
static int vm_int16(vm_pc* pc) {                           /* 1 = wartet (Stub nicht verlassen) */
    uint32_t ah = AH_;
    uint16_t head = vm_bda16(pc, 0x1A), tail = vm_bda16(pc, 0x1C);
    switch (ah) {
    case 0x00: case 0x10:
        if (head == tail) { pc->cpu.eflags |= VMF_IF; pc->warte = 1; return 1; }
        { uint16_t w = vm_b_r16(pc, 0x400 + head); head = (uint16_t)(head + 2); if (head >= vm_bda16(pc, 0x82)) head = vm_bda16(pc, 0x80); vm_bda16w(pc, 0x1A, head);
          if (ah == 0x00 && (w & 0xFF) == 0xE0) w &= 0xFF00;
          vm_ww(pc, R_AX, w); }
        return 0;
    case 0x01: case 0x11:
        if (head == tail) vm_zf(pc, 1);
        else { uint16_t w = vm_b_r16(pc, 0x400 + head); if (ah == 0x01 && (w & 0xFF) == 0xE0) w &= 0xFF00; vm_ww(pc, R_AX, w); vm_zf(pc, 0); }
        return 0;
    case 0x02: vm_wl(pc, R_AX, BDA8(0x17)); return 0;
    case 0x12: vm_wl(pc, R_AX, BDA8(0x17)); vm_wh(pc, R_AX, (uint32_t)(BDA8(0x18) & 0x73) | (BDA8(0x17) & 0x80 ? 0x80 : 0) | 0); return 0;
    case 0x03: return 0;
    case 0x05: { uint16_t w = (uint16_t)CX_; vm_kbd_puffer_ein(pc, (uint8_t)w, (uint8_t)(w >> 8)); vm_wl(pc, R_AX, 0); return 0; }
    case 0x09: vm_wl(pc, R_AX, 0x20); return 0;
    case 0x0A: vm_ww(pc, R_BX, 0x41AB); return 0;
    default: return 0;
    }
}

static void vm_int1a(vm_pc* pc) {
    uint32_t ah = AH_;
    int J = 2026, Mo = 1, T = 1, h = 0, mi = 0, s = 0;
    if (pc->uhrzeit) pc->uhrzeit(pc->host, &J, &Mo, &T, &h, &mi, &s);
    switch (ah) {
    case 0x00: {
        uint32_t t = vm_b_r32(pc, 0x46C);
        vm_ww(pc, R_CX, t >> 16); vm_ww(pc, R_DX, t & 0xFFFF); vm_wl(pc, R_AX, BDA8(0x70)); BDA8(0x70) = 0; vm_cf(pc, 0); return; }
    case 0x01: vm_b_w32(pc, 0x46C, (CX_ << 16) | DX_); BDA8(0x70) = 0; vm_wh(pc, R_AX, 0); vm_cf(pc, 0); return;
    case 0x02: vm_wh(pc, R_CX, vm_bcd(h)); vm_wl(pc, R_CX, vm_bcd(mi)); vm_wh(pc, R_DX, vm_bcd(s)); vm_wl(pc, R_DX, 0); vm_cf(pc, 0); return;
    case 0x04: vm_wh(pc, R_CX, vm_bcd(J / 100)); vm_wl(pc, R_CX, vm_bcd(J % 100)); vm_wh(pc, R_DX, vm_bcd(Mo)); vm_wl(pc, R_DX, vm_bcd(T)); vm_cf(pc, 0); return;
    case 0x03: case 0x05: vm_cf(pc, 0); return;
    default: break;
    }
    if (ah == 0xB1) { vm_wh(pc, R_AX, 0x81); vm_cf(pc, 1); return; }
    vm_cf(pc, 1);
}

/* Mausdienst INT 33h (eingebauter Treiber, Microsoft-kompatibel). Programme pruefen zuerst, ob der Vektor 33h auf etwas anderes als
 * ein IRET zeigt (vm_bios_einrichten legt dort deshalb ein NOP davor), dann rufen sie 00h auf. Der Zeiger selbst wird beim Wirt
 * gezeichnet (zeiger_ueberlagern in vm.c), solange der Zaehler aus 01h/02h positiv ist. */
static int vm_maus_hoehe(vm_pc* pc) {                  /* Standardbereich senkrecht je Bildschirmmodus */
    int m = BDA8(0x49) & 0x7F;
    return (m == 0x0F || m == 0x10) ? 350 : (m == 0x11 || m == 0x12) ? 480 : 200;
}
static void vm_maus_bereich_setzen(vm_pc* pc, int x0, int x1, int y0, int y1) {
    pc->maus_min_x = x0; pc->maus_max_x = x1; pc->maus_min_y = y0; pc->maus_max_y = y1;
    int hw = pc->maus_host_w > 1 ? pc->maus_host_w : 640, hh = pc->maus_host_h > 1 ? pc->maus_host_h : 200;
    int nx = x0 + (int)((int64_t)pc->maus_gx * (x1 - x0) / (hw - 1)), ny = y0 + (int)((int64_t)pc->maus_gy * (y1 - y0) / (hh - 1));
    pc->maus_x = nx < x0 ? x0 : nx > x1 ? x1 : nx; pc->maus_y = ny < y0 ? y0 : ny > y1 ? y1 : ny;
}
static void vm_maus_zuruecksetzen(vm_pc* pc) {
    pc->maus_sichtbar = 0;
    vm_maus_bereich_setzen(pc, 0, 639, 0, vm_maus_hoehe(pc) - 1);
    pc->m33_mask = 0; pc->m33_seg = pc->m33_off = 0; pc->m33_ev = 0; pc->m33_aus = 0;
    pc->m33_ratio_x = 8; pc->m33_ratio_y = 16; pc->m33_dbl = 64; pc->m33_sens_x = pc->m33_sens_y = 50; pc->m33_sens_dbl = 50;
    pc->maus_presse[0] = pc->maus_presse[1] = pc->maus_presse[2] = 0; pc->maus_loslass[0] = pc->maus_loslass[1] = pc->maus_loslass[2] = 0;
    pc->mick_x = pc->mick_y = pc->m33_mx = pc->m33_my = 0;
}
static void vm_int33(vm_pc* pc) {
    uint16_t* lg = pc->m33_log[pc->m33_log_n % 48]; lg[0] = (uint16_t)AX_; lg[1] = (uint16_t)BX_; lg[2] = (uint16_t)CX_; lg[3] = (uint16_t)DX_;
    switch (AX_) {
    case 0x00: vm_ww(pc, R_AX, pc->maus_ein ? 0xFFFF : 0); vm_ww(pc, R_BX, 3); vm_maus_zuruecksetzen(pc); break;   /* 3 Tasten */
    case 0x21: vm_ww(pc, R_AX, pc->maus_ein ? 0xFFFF : 0); vm_ww(pc, R_BX, 3); vm_maus_zuruecksetzen(pc); break;   /* Software-Reset */
    case 0x01: if (pc->maus_sichtbar < 1) pc->maus_sichtbar++; break;
    case 0x02: pc->maus_sichtbar--; break;
    case 0x03: vm_ww(pc, R_BX, (uint32_t)pc->maus_tasten); vm_ww(pc, R_CX, (uint32_t)pc->maus_x); vm_ww(pc, R_DX, (uint32_t)pc->maus_y); break;
    case 0x04: { int x = (int)CX_, y = (int)DX_;
        if (x < pc->maus_min_x) x = pc->maus_min_x; if (x > pc->maus_max_x) x = pc->maus_max_x;
        if (y < pc->maus_min_y) y = pc->maus_min_y; if (y > pc->maus_max_y) y = pc->maus_max_y;
        pc->maus_x = x; pc->maus_y = y;
        int hw = pc->maus_host_w > 1 ? pc->maus_host_w : 640, hh = pc->maus_host_h > 1 ? pc->maus_host_h : 200;
        pc->maus_gx = pc->maus_max_x > pc->maus_min_x ? (int)((int64_t)(x - pc->maus_min_x) * (hw - 1) / (pc->maus_max_x - pc->maus_min_x)) : 0;
        pc->maus_gy = pc->maus_max_y > pc->maus_min_y ? (int)((int64_t)(y - pc->maus_min_y) * (hh - 1) / (pc->maus_max_y - pc->maus_min_y)) : 0;
        break; }
    case 0x05: { int k = (int)BX_; if (k < 3) { vm_ww(pc, R_AX, (uint32_t)pc->maus_tasten); vm_ww(pc, R_BX, (uint32_t)pc->maus_presse[k]); vm_ww(pc, R_CX, (uint32_t)pc->maus_x); vm_ww(pc, R_DX, (uint32_t)pc->maus_y); pc->maus_presse[k] = 0; } break; }
    case 0x06: { int k = (int)BX_; if (k < 3) { vm_ww(pc, R_AX, (uint32_t)pc->maus_tasten); vm_ww(pc, R_BX, (uint32_t)pc->maus_loslass[k]); vm_ww(pc, R_CX, (uint32_t)pc->maus_x); vm_ww(pc, R_DX, (uint32_t)pc->maus_y); pc->maus_loslass[k] = 0; } break; }
    case 0x07: { int a = (int)CX_, b = (int)DX_; if (a > b) { int t = a; a = b; b = t; } vm_maus_bereich_setzen(pc, a, b, pc->maus_min_y, pc->maus_max_y); break; }
    case 0x08: { int a = (int)CX_, b = (int)DX_; if (a > b) { int t = a; a = b; b = t; } vm_maus_bereich_setzen(pc, pc->maus_min_x, pc->maus_max_x, a, b); break; }
    case 0x09: case 0x0A: case 0x10: case 0x1C: case 0x1D: case 0x1E: break;   /* Zeigerform, Textzeiger, Sperrbereich, Rate, Seite: der Wirt zeichnet einen festen Pfeil */
    case 0x0B: vm_ww(pc, R_CX, (uint32_t)(pc->mick_x & 0xFFFF)); vm_ww(pc, R_DX, (uint32_t)(pc->mick_y & 0xFFFF)); pc->mick_x = pc->mick_y = 0; break;
    case 0x0C: pc->m33_mask = (uint16_t)(CX_ & 0x7F); pc->m33_seg = (uint16_t)SEG_ES(pc); pc->m33_off = (uint16_t)DX_;
        if (!pc->m33_mask) { pc->m33_seg = pc->m33_off = 0; pc->m33_ev = 0; } break;
    case 0x0D: case 0x0E: break;                                                  /* Lichtgriffel */
    case 0x0F: pc->m33_ratio_x = (int)CX_; pc->m33_ratio_y = (int)DX_; break;
    case 0x13: pc->m33_dbl = (int)DX_; break;
    case 0x14: { uint16_t m = pc->m33_mask, sg = pc->m33_seg, o = pc->m33_off;          /* Handler tauschen */
        pc->m33_mask = (uint16_t)(CX_ & 0x7F); pc->m33_seg = (uint16_t)SEG_ES(pc); pc->m33_off = (uint16_t)DX_;
        if (!pc->m33_mask) { pc->m33_seg = pc->m33_off = 0; }
        vm_ww(pc, R_CX, m); vm_ww(pc, R_DX, o); pc->cpu.s[VM_ES].sel = sg; pc->cpu.s[VM_ES].base = (uint64_t)sg << 4; break; }
    case 0x15: vm_ww(pc, R_BX, 0); break;                                          /* Zustand sichern: nichts zu sichern */
    case 0x16: case 0x17: break;
    case 0x18: case 0x19: vm_ww(pc, R_CX, 0); vm_ww(pc, R_DX, 0); break;           /* Handler mit Umschalttasten-Maske: nicht unterstuetzt */
    case 0x1A: pc->m33_sens_x = (int)BX_; pc->m33_sens_y = (int)CX_; pc->m33_sens_dbl = (int)DX_; break;
    case 0x1B: vm_ww(pc, R_BX, (uint32_t)pc->m33_sens_x); vm_ww(pc, R_CX, (uint32_t)pc->m33_sens_y); vm_ww(pc, R_DX, (uint32_t)pc->m33_sens_dbl); break;
    case 0x1F: pc->m33_aus = 1; pc->m33_ev = 0; vm_ww(pc, R_AX, 0x001F); break;     /* Treiber ausschalten */
    case 0x20: pc->m33_aus = 0; vm_ww(pc, R_AX, 0x0020); break;
    case 0x22: case 0x23: vm_ww(pc, R_BX, 0); break;
    case 0x24: vm_ww(pc, R_BX, 0x0805); vm_wh(pc, R_CX, 0x04); vm_wl(pc, R_CX, 0x0C); break;   /* Version 8.05, PS/2, IRQ 12 */
    case 0x26: vm_ww(pc, R_BX, 0); vm_ww(pc, R_CX, (uint32_t)pc->maus_max_x); vm_ww(pc, R_DX, (uint32_t)pc->maus_max_y);
        vm_ww(pc, R_AX, 0); break;
    default: break;
    }
    lg[4] = (uint16_t)AX_; lg[5] = (uint16_t)BX_; pc->m33_log_n++;
}

/* Handler des Gastes (INT 33h/0Ch) im Rahmen von IRQ 12: Register des unterbrochenen Programms merken, Handler wie ein Treiber mit
 * AX = Ereignisse, BX = Tasten, CX/DX = Lage, SI/DI = Bewegung aufrufen; der Ruecksprung (RETF) landet wieder auf dem Stub, dort
 * werden die Register zurueckgegeben. */
static int vm_m33_aufrufen(vm_pc* pc, vm_cpu* c) {
    for (int k = 0; k < 8; k++) pc->m33_r[k] = c->r[k];
    pc->m33_s[0] = c->s[VM_ES]; pc->m33_s[1] = c->s[VM_DS]; pc->m33_s[2] = c->s[VM_FS]; pc->m33_s[3] = c->s[VM_GS];
    pc->m33_irq_n++;
    int ev = pc->m33_ev; pc->m33_ev = 0;
    int mx = pc->m33_mx, my = pc->m33_my; pc->m33_mx = pc->m33_my = 0;
    c->r[VM_EAX] = (uint64_t)ev; c->r[VM_EBX] = (uint64_t)pc->maus_tasten; c->r[VM_ECX] = (uint64_t)(pc->maus_x & 0xFFFF); c->r[VM_EDX] = (uint64_t)(pc->maus_y & 0xFFFF);
    c->r[VM_ESI] = (uint64_t)(mx & 0xFFFF); c->r[VM_EDI] = (uint64_t)(my & 0xFFFF);
    vm_cpu_seg_real(c, VM_DS, BIOS_SEG);
    vm_push(c, BIOS_SEG, 2); vm_push(c, BIOS_STUB + 0x74 * 4, 2);                   /* Ruecksprungadresse fuer RETF */
    vm_cpu_seg_real(c, VM_CS, pc->m33_seg); c->eip = pc->m33_off;
    pc->m33_in = 1;
    return 1;
}
static void vm_m33_zurueck(vm_pc* pc, vm_cpu* c) {
    for (int k = 0; k < 8; k++) if (k != VM_ESP) c->r[k] = pc->m33_r[k];
    c->s[VM_ES] = pc->m33_s[0]; c->s[VM_DS] = pc->m33_s[1]; c->s[VM_FS] = pc->m33_s[2]; c->s[VM_GS] = pc->m33_s[3];
    pc->m33_in = 0;
}

/* ---------------------------------------------------------------- Start (INT 19h) */
static int vm_boot_von(vm_pc* pc, int lw);
/* Start von CD nach El Torito (BIOS-Eintrag): ohne Emulation, als Diskette (1,2M/1,44M/2,88M) oder als Platte. */
static int vm_boot_cd(vm_pc* pc) {
    if (!pc->lw[5].vorhanden) return 0;
    static uint8_t s[2048];
    if (!vm_lwlesen(pc, 5, 17 * 4, 4, s)) return 0;
    static const char sig[] = "EL TORITO SPECIFICATION";
    if (s[0] != 0 || s[1] != 'C' || s[2] != 'D' || s[3] != '0' || s[4] != '0' || s[5] != '1') return 0;
    for (int i = 0; i < 23; i++) if (s[7 + i] != (uint8_t)sig[i]) return 0;
    uint32_t kat = s[0x47] | ((uint32_t)s[0x48] << 8) | ((uint32_t)s[0x49] << 16) | ((uint32_t)s[0x4A] << 24);
    if (!vm_lwlesen(pc, 5, kat * 4, 4, s)) return 0;
    if (s[0] != 1 || s[30] != 0x55 || s[31] != 0xAA) return 0;
    int platte = s[1];                                     /* Plattform des ersten Eintrags (0 = x86) */
    int o = 32, gefunden = -1;
    if (platte == 0 && s[o] == 0x88) gefunden = o;
    o = 64;
    while (gefunden < 0 && o + 32 <= 2048) {
        if (s[o] == 0x90 || s[o] == 0x91) {
            int pl = s[o + 1], n = s[o + 2] | (s[o + 3] << 8);
            for (int k = 1; k <= n && o + 32 * (k + 1) <= 2048; k++) if (pl == 0 && s[o + 32 * k] == 0x88) { gefunden = o + 32 * k; break; }
            o += 32 * (n + 1);
        } else break;
    }
    if (gefunden < 0) return 0;
    uint8_t* e = s + gefunden;
    int medium = e[1] & 0x0F;
    uint32_t seg = e[2] | ((uint32_t)e[3] << 8); if (!seg) seg = 0x7C0;
    uint32_t anz = e[6] | ((uint32_t)e[7] << 8); if (!anz) anz = 1;
    uint32_t lba = e[8] | ((uint32_t)e[9] << 8) | ((uint32_t)e[10] << 16) | ((uint32_t)e[11] << 24);
    if (medium == 0) {                                     /* keine Emulation: Sektoren laden und anspringen */
        static uint8_t puf[2048 * 4];
        uint32_t rest = anz * 512, dest = seg * 16, pos = lba * 4;
        while (rest) {
            uint32_t k = rest > sizeof puf ? (uint32_t)sizeof puf : rest;
            uint32_t n512 = (k + 511) / 512;
            if (!vm_lwlesen(pc, 5, pos, n512, puf)) return 0;
            for (uint32_t i = 0; i < k; i++) vm_b_w8(pc, dest + i, puf[i]);
            dest += k; pos += n512; rest -= k;
        }
        for (int i = 0; i < 8; i++) pc->cpu.r[i] = 0;
        pc->cpu.r[VM_EDX] = 0xE0;
        vm_cpu_seg_real(&pc->cpu, VM_DS, 0); vm_cpu_seg_real(&pc->cpu, VM_ES, 0);
        vm_cpu_seg_real(&pc->cpu, VM_SS, 0); vm_cpu_seg_real(&pc->cpu, VM_FS, 0); vm_cpu_seg_real(&pc->cpu, VM_GS, 0);
        if (seg == 0x7C0) { vm_cpu_seg_real(&pc->cpu, VM_CS, 0); pc->cpu.eip = 0x7C00; }
        else { vm_cpu_seg_real(&pc->cpu, VM_CS, (uint16_t)seg); pc->cpu.eip = 0; }
        pc->cpu.r[VM_ESP] = 0x7C00; pc->cpu.eflags = 0x202;
        return 1;
    }
    int lwe = medium == 4 ? 2 : 0;
    uint32_t sek = medium == 1 ? 2400 : medium == 3 ? 5760 : 2880;
    if (medium == 4) {                                     /* Platte: Groesse aus der ersten Partition des MBR */
        static uint8_t mbr[512];
        if (!vm_lwlesen(pc, 5, lba * 4, 1, mbr)) return 0;
        sek = (uint32_t)(mbr[0x1C6] | (mbr[0x1C7] << 8) | (mbr[0x1C8] << 16) | ((uint32_t)mbr[0x1C9] << 24))
            + (uint32_t)(mbr[0x1CA] | (mbr[0x1CB] << 8) | (mbr[0x1CC] << 16) | ((uint32_t)mbr[0x1CD] << 24));
        if (sek < 64) return 0;
    }
    if (!pc->emu_aktiv) pc->emu_alt = pc->lw[lwe];
    pc->emu_aktiv = 1; pc->emu_lw = lwe; pc->emu_versatz = lba * 4;
    vm_laufwerk* d = &pc->lw[lwe];
    d->vorhanden = 1; d->diskette = (medium != 4); d->sektoren = sek; d->nur_lesen = 1;
    vm_laufwerk_geometrie(pc, lwe);
    return vm_boot_von(pc, lwe);
}

static int vm_boot_von(vm_pc* pc, int lw) {
    if (lw < 0 || lw >= 6 || !pc->lw[lw].vorhanden) return 0;
    if (lw == 5) return vm_boot_cd(pc);
    uint8_t sek[512];
    if (!vm_lwlesen(pc, lw, 0, 1, sek)) return 0;
    if (sek[510] != 0x55 || sek[511] != 0xAA) return 0;
    for (int i = 0; i < 512; i++) pc->ram[0x7C00 + i] = sek[i];
    for (int i = 0; i < 8; i++) pc->cpu.r[i] = 0;
    pc->cpu.r[VM_EDX] = (uint32_t)(lw < 2 ? lw : 0x80 + (lw - 2));
    vm_cpu_seg_real(&pc->cpu, VM_CS, 0); vm_cpu_seg_real(&pc->cpu, VM_DS, 0); vm_cpu_seg_real(&pc->cpu, VM_ES, 0);
    vm_cpu_seg_real(&pc->cpu, VM_SS, 0); vm_cpu_seg_real(&pc->cpu, VM_FS, 0); vm_cpu_seg_real(&pc->cpu, VM_GS, 0);
    pc->cpu.r[VM_ESP] = 0x7C00; pc->cpu.eip = 0x7C00; pc->cpu.eflags = 0x202;
    return 1;
}

static void vm_int19(vm_pc* pc) {
    for (int i = 0; i < 3; i++) {
        int lw = pc->boot_reihenfolge[i];
        if (lw < 0) continue;
        if (vm_boot_von(pc, lw)) return;
    }
    vm_v_text_ausgabe(pc, "\r\nKein startfaehiger Datentraeger gefunden.\r\nBitte ein Abbild einlegen und die virtuelle Maschine neu starten.\r\n");
    pc->cpu.eflags &= ~(uint32_t)VMF_IF; pc->cpu.halted = 1;
}

/* ---------------------------------------------------------------- Einsprung der CPU */
static int vm_bios_hle(void* ctx, vm_cpu* c, uint32_t cs, uint32_t eip) {
    vm_pc* pc = (vm_pc*)ctx;
    if (cs != BIOS_SEG || eip < BIOS_STUB || eip >= BIOS_STUB + 1024) { return 0; }
    int vec = (int)((eip - BIOS_STUB) / 4);
    if (((eip - BIOS_STUB) & 3) != 0) return 0;
    pc->warte = 0;
    switch (vec) {
    case 0x08:
        if (pc->in_int8) { pc->in_int8 = 0; return 0; }
        { uint32_t t = vm_b_r32(pc, 0x46C) + 1;
          if (t >= 0x1800B0u) { t = 0; BDA8(0x70) = 1; }
          vm_b_w32(pc, 0x46C, t);
          uint32_t f = BDA8(0x40); if (f) { f--; BDA8(0x40) = (uint8_t)f; }   /* Diskettenmotor */
          vm_pic_schreiben(pc, 0, 0, 0x20);
          {   /* Vektor-Waechter: biegt der Gast INT 33h auf etwas anderes um (der eingebaute Maustreiber wuerde sonst nie erreicht), wird der Stub wiederhergestellt */
              const uint32_t soll = (uint32_t)(BIOS_STUB + 0x33 * 4) | (BIOS_SEG << 16);
              uint32_t ist = (uint32_t)pc->ram[0xCC] | ((uint32_t)pc->ram[0xCD] << 8) | ((uint32_t)pc->ram[0xCE] << 16) | ((uint32_t)pc->ram[0xCF] << 24);
              if (ist != soll) {
                  pc->m33_ivt_n++; pc->m33_ivt_alt = ist;
                  pc->ram[0xCC] = (uint8_t)soll; pc->ram[0xCD] = (uint8_t)(soll >> 8); pc->ram[0xCE] = (uint8_t)(soll >> 16); pc->ram[0xCF] = (uint8_t)(soll >> 24);
              }
          }
          pc->in_int8 = 1; vm_cpu_int_real(c, 0x1C); return 1; }
    case 0x09: vm_int9(pc); vm_pic_schreiben(pc, 0, 0, 0x20); return 0;
    case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x0E: case 0x0F: vm_pic_schreiben(pc, 0, 0, 0x20); return 0;
    case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
        if (vec == 0x74 && pc->m33_in) {                   /* Maus-Handler des Gastes ist zurueck */
            vm_m33_zurueck(pc, c);
            vm_pic_schreiben(pc, 1, 0, 0x20); vm_pic_schreiben(pc, 0, 0, 0x20);
            if (pc->m33_ev) vm_irq_heben(pc, 12);
            return 0;
        }
        if (vec == 0x74 && pc->m33_ev && pc->m33_mask && !pc->aux_modus_strom) return vm_m33_aufrufen(pc, c);
        if (vec == 0x74) {
            if (pc->m_in_handler) {                        /* Handler des Gastes ist zurueck: Parameter entfernen */
                pc->m_in_handler = 0; c->r[VM_ESP] += 8;
            } else {
                uint8_t b = vm_kbc_pop(pc);
                if (pc->m_seg | pc->m_off) {
                    pc->m_paket[pc->m_n++] = b;
                    if (pc->m_n >= pc->m_groesse) {
                        int st = pc->m_paket[0], x = pc->m_paket[1], y = pc->m_paket[2];
                        pc->m_n = 0;
                        if (st & 0x10) x -= 256; if (st & 0x20) y -= 256;
                        vm_push(c, (uint16_t)st, 2); vm_push(c, (uint16_t)x, 2); vm_push(c, (uint16_t)y, 2); vm_push(c, 0, 2);
                        vm_push(c, BIOS_SEG, 2); vm_push(c, BIOS_STUB + 0x74 * 4, 2);   /* Ruecksprung in den Stub */
                        vm_cpu_seg_real(c, VM_CS, pc->m_seg); c->eip = pc->m_off;
                        pc->m_in_handler = 1; return 1;
                    }
                }
            }
        }
        vm_pic_schreiben(pc, 1, 0, 0x20); vm_pic_schreiben(pc, 0, 0, 0x20); return 0;
    case 0x10: vm_int10(pc); return 0;
    case 0x11: vm_ww(pc, R_AX, vm_bda16(pc, 0x10)); return 0;
    case 0x12: vm_ww(pc, R_AX, vm_bda16(pc, 0x13)); return 0;
    case 0x13: vm_int13(pc); return 0;
    case 0x14: vm_wh(pc, R_AX, 0x80); return 0;
    case 0x15:
        if (AH_ == 0x86) {                                 /* wartet bis die Zeit um ist */
            static uint64_t ziel_merk; (void)ziel_merk;
            uint64_t ziel = vm_b_r32(pc, 0x4A0) | ((uint64_t)vm_b_r32(pc, 0x4A4) << 32);
            if (!vm_bda16(pc, 0xA8)) { vm_int15(pc); ziel = vm_b_r32(pc, 0x4A0) | ((uint64_t)vm_b_r32(pc, 0x4A4) << 32); vm_bda16w(pc, 0xA8, 1); }
            if (pc->pit_takt < ziel) { c->eflags |= VMF_IF; pc->warte = 1; return 1; }
            vm_bda16w(pc, 0xA8, 0); vm_wh(pc, R_AX, 0); vm_cf(pc, 0); return 0;
        }
        vm_int15(pc); return 0;
    case 0x16: return vm_int16(pc);
    case 0x17: vm_wh(pc, R_AX, 0x30); return 0;
    case 0x18: case 0x19: if (vec == 0x19) { vm_int19(pc); return 1; } vm_v_text_ausgabe(pc, "\r\nKein startfaehiger Datentraeger.\r\n"); c->eflags &= ~(uint32_t)VMF_IF; c->halted = 1; return 1;
    case 0x1A: vm_int1a(pc); return 0;
    case 0x33: vm_int33(pc); return 0;
    default: return 0;
    }
}

/* ---------------------------------------------------------------- Einrichten (ROM, Vektoren, BDA) */
static int vm_cmos_disktyp(vm_pc* pc, int lw) {        /* CMOS-Disketten-Typ: 1 360K, 2 1,2M, 3 720K, 4 1,44M, 5 2,88M */
    if (!pc->lw[lw].vorhanden) return 0;
    uint32_t s = pc->lw[lw].sektoren;
    return s >= 5760 ? 5 : s >= 2880 ? 4 : s >= 2400 ? 2 : s >= 1440 ? 3 : 1;
}
static void vm_bios_einrichten(vm_pc* pc) {
    uint8_t* rom = pc->ram + 0xF0000;
    for (int i = 0; i < 0x10000; i++) rom[i] = 0xFF;
    for (int i = 0; i < 256; i++) { rom[BIOS_STUB + i * 4] = 0xCF; rom[BIOS_STUB + i * 4 + 1] = 0x90; rom[BIOS_STUB + i * 4 + 2] = 0x90; rom[BIOS_STUB + i * 4 + 3] = 0x90; }
    rom[BIOS_STUB + 0x33 * 4] = 0x90; rom[BIOS_STUB + 0x33 * 4 + 1] = 0xCF;   /* Maustreiber: Programme erkennen "kein Treiber" am IRET (CFh) unter dem Vektor 33h */
    /* Schrift 8x16 und abgeleitete 8x8 */
    for (int ch = 0; ch < 256; ch++) {
        const uint8_t* g = pc->schrift ? pc->schrift(pc->host, ch) : 0;
        for (int l = 0; l < 16; l++) rom[BIOS_FONT16 + ch * 16 + l] = g ? g[l] : 0;
        for (int l = 0; l < 8; l++) rom[BIOS_FONT8 + ch * 8 + l] = g ? g[l * 2] : 0;
    }
    /* Parametertabellen */
    static const uint8_t dpt[11] = { 0xAF, 0x02, 0x25, 0x02, 18, 0x1B, 0xFF, 0x54, 0xF6, 0x0F, 0x08 };
    for (int i = 0; i < 11; i++) rom[BIOS_DPT_DISK + i] = dpt[i];
    static const uint8_t cfg[8] = { 8, 0, 0xFC, 0x01, 0x00, 0x74, 0, 0 };
    for (int i = 0; i < 8; i++) rom[BIOS_CONFIG + i] = cfg[i];
    static const char dat[] = "10/24/26"; for (int i = 0; i < 8; i++) rom[0xFFF5 + i] = (uint8_t)dat[i];
    rom[0xFFFE] = 0xFC;
    static const char kenn[] = "Win95OS VM BIOS 1.0"; for (unsigned i = 0; i < sizeof kenn; i++) rom[0xE000 + i] = (uint8_t)kenn[i];
    rom[0xFFF0] = 0xEA; rom[0xFFF1] = 0x64; rom[0xFFF2] = 0xE2; rom[0xFFF3] = 0x00; rom[0xFFF4] = 0xF0;   /* Reset-Vektor (springt auf den INT-19h-Stub) */
    /* Vektoren */
    for (int i = 0; i < 256; i++) { vm_b_w16(pc, (uint32_t)i * 4, (uint16_t)(BIOS_STUB + i * 4)); vm_b_w16(pc, (uint32_t)i * 4 + 2, BIOS_SEG); }
    vm_b_w16(pc, 0x1E * 4, BIOS_DPT_DISK); vm_b_w16(pc, 0x1E * 4 + 2, BIOS_SEG);
    vm_b_w16(pc, 0x43 * 4, BIOS_FONT8); vm_b_w16(pc, 0x43 * 4 + 2, BIOS_SEG);
    vm_b_w16(pc, 0x1F * 4, BIOS_EKT); vm_b_w16(pc, 0x1F * 4 + 2, BIOS_SEG);
    /* BDA */
    for (int i = 0; i < 0x100; i++) pc->ram[0x400 + i] = 0;
    uint16_t equip = 0x0020 | 0x0004;                       /* Farbe 80x25, PS/2-Zeigegeraet */
    int nflp = 0; for (int i = 0; i < 2; i++) if (pc->lw[i].vorhanden) nflp++;
    if (nflp) equip |= (uint16_t)(1 | ((nflp - 1) << 6));
    vm_bda16w(pc, 0x10, equip); vm_bda16w(pc, 0x13, 640);
    int nhd = 0; for (int i = 2; i < 5; i++) if (pc->lw[i].vorhanden) nhd++;
    BDA8(0x75) = (uint8_t)nhd;
    vm_bda16w(pc, 0x1A, 0x1E); vm_bda16w(pc, 0x1C, 0x1E); vm_bda16w(pc, 0x80, 0x1E); vm_bda16w(pc, 0x82, 0x3E);
    BDA8(0x17) = 0x20;                                       /* NumLock an */
    BDA8(0x96) = 0x10;
    vm_bda16w(pc, 0x72, 0);
    int J = 2026, Mo = 1, T = 1, h = 0, mi = 0, s = 0;
    if (pc->uhrzeit) pc->uhrzeit(pc->host, &J, &Mo, &T, &h, &mi, &s);
    uint32_t sek = (uint32_t)(h * 3600 + mi * 60 + s);
    vm_b_w32(pc, 0x46C, (uint32_t)((uint64_t)sek * 1193182u / 65536u));
    /* CMOS */
    for (int i = 0; i < 128; i++) pc->cmos[i] = 0;
    { int ta = vm_cmos_disktyp(pc, 0);
      int tb = vm_cmos_disktyp(pc, 1);
      pc->cmos[0x10] = (uint8_t)((ta << 4) | tb); }
    pc->cmos[0x14] = (uint8_t)equip; pc->cmos[0x15] = 0x80; pc->cmos[0x16] = 0x02;
    uint32_t ext = pc->ram_groesse > 0x100000 ? (pc->ram_groesse - 0x100000) / 1024 : 0; if (ext > 0xFFFF) ext = 0xFFFF;
    pc->cmos[0x17] = (uint8_t)ext; pc->cmos[0x18] = (uint8_t)(ext >> 8); pc->cmos[0x30] = (uint8_t)ext; pc->cmos[0x31] = (uint8_t)(ext >> 8);
    uint32_t ueber = pc->ram_groesse > 0x1000000 ? (pc->ram_groesse - 0x1000000) / 65536 : 0;
    pc->cmos[0x34] = (uint8_t)ueber; pc->cmos[0x35] = (uint8_t)(ueber >> 8);
    pc->cmos[0x0B] = 0x02; pc->cmos[0x2D] = 0x20;
}
