/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VMPC_UEFI_TYP_H
#define VMPC_UEFI_TYP_H
/* Zustand der UEFI-Firmware (siehe vmpc_uefi.h) */
typedef struct { uint32_t typ; uint64_t start, pages, attr; } vm_mm;
typedef struct { uint32_t h; uint8_t guid[16]; uint64_t iface; } vm_prot;
typedef struct { int used; uint32_t typ, tpl; uint64_t notify, ctx, ziel; int signaled; int timer_art; uint64_t t_aus, t_periode; uint64_t addr; } vm_ev;
typedef struct { int lw; uint32_t bs; uint64_t start, n; int art; int teil; uint32_t handle_i; uint64_t bio, dio, media, dp; int vol; int el_torito; } vm_dev;
typedef struct {
    int      art;                /* 1 = FAT, 2 = ISO 9660 */
    int      dev;
    uint32_t handle_i;
    uint64_t sfs;                /* Gastadresse des Dateisystem-Protokolls */
    uint64_t fs[20];             /* vm_fat oder vm_iso (160 Bytes, ausgerichtet) */
} vm_vol_fw;
typedef struct { int used; int vol, dir; uint32_t clus, size; uint64_t pos; uint32_t dpos; uint64_t addr; uint16_t name[130]; } vm_file_fw;
typedef struct { uint64_t base, size, entry; uint32_t handle_i; uint64_t li; int gestartet; uint64_t stack; } vm_img_fw;
typedef struct { uint64_t r[16]; uint64_t rip; uint32_t fl; uint32_t img; int art; } vm_ctx_fw;
typedef struct {
    int      an, bs_aus, dbg;
    uint32_t mapkey;
    vm_mm    mm[300]; int mm_n;
    uint64_t bump, bump_end;
    uint64_t handle_addr[400]; int handle_n;
    vm_prot  prot[1500]; int prot_n;
    vm_ev    ev[128];
    /* Pools */
    uint64_t pool_cur[8], pool_end[8]; uint64_t pool_frei[8][12];
    /* Bildschirm */
    uint64_t fb_base, fb_size; uint32_t gop_w, gop_h, gop_modus, gop_n; int gop_aktiv;
    uint64_t gop, gop_mode, gop_info, conout, conout_mode, conin, conin_ev, rng;
    uint32_t cols, rows, cx, cy, attr; int cursor_an;
    uint8_t  key_sc[32]; uint16_t key_uni[32]; int key_n, key_k; int m_shift, m_ctrl, m_alt, m_caps, e0;
    /* Variablen */
    uint8_t  vars[65536]; uint32_t vars_len; int sb_an;
    /* Laufwerke, Volumes, Dateien */
    vm_dev   dev[16]; int dev_n;
    vm_vol_fw vol[16]; int vol_n;
    vm_file_fw file[48];
    /* Programme */
    vm_img_fw img[24]; int img_n;
    vm_ctx_fw ctx[8]; int ctx_n;
    uint64_t systab, bootsvc, rtsvc, fw_handle;
    uint64_t vmap_phys[96], vmap_virt[96], vmap_pages[96]; int vmap_n; int virt_gesetzt;
    int      cand_dev[24]; int cand_pfad[24]; int cand_n, cand_i;
    uint64_t rng_zustand;
    uint8_t  nv_dirty;
    int      tpl, yield, umgel, idle, cfg_n, notif_n, bds_n;
    uint64_t monoton, cfg_tab, acpi_rsdp;
    uint64_t notif_ev[16];
    uint16_t load_opts[256]; int load_opts_n;
} vm_uefi;
#endif
