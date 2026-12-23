/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "iwlwifi.h"
#include "pci.h"
#include "vmm.h"
#include "timer.h"
#include "serial.h"
#include "string.h"
#include "treiber.h"
#include "dma.h"

/* Quellen: Linux drivers/net/wireless/intel/iwlwifi (iwl-csr.h, pcie/gen1_2/trans.c,
 * iwl-drv.c: iwl_drv_get_fwname_pre). */
#define CSR_HW_IF_CONFIG_REG 0x000
#define CSR_GP_CNTRL         0x024
#define CSR_HW_REV           0x028
#define CSR_HW_RF_ID         0x09C

#define HW_IF_PCI_OWN_SET    0x00400000u
#define HW_IF_WAKE_ME        0x08000000u

#define GP_MAC_CLOCK_READY   0x00000001u
#define GP_INIT_DONE         0x00000004u
#define GP_MAC_INIT          (1u << 6)
#define GP_MAC_STATUS        (1u << 20)
#define GP_BZ_MAC_ACCESS_REQ (1u << 21)

/* MAC-Typen (Bits 15..4 von CSR_HW_REV) */
#define MAC_PU   0x31
#define MAC_TH   0x32
#define MAC_QU   0x33
#define MAC_CC   0x34
#define MAC_QUZ  0x35
#define MAC_SO   0x37
#define MAC_TY   0x42
#define MAC_SOF  0x43
#define MAC_MA   0x44
#define MAC_BZ   0x46
#define MAC_GL   0x47
#define MAC_SC   0x48
#define MAC_SC2  0x49
#define MAC_SC2F 0x4A
#define MAC_BZ_W 0x4B
#define MAC_BR   0x4C
#define MAC_DR   0x4D

/* RF-Typen (Bits 27..12 von CSR_HW_RF_ID) */
#define RF_JF2 0x105
#define RF_JF1 0x108
#define RF_HR2 0x10A
#define RF_HR1 0x10C
#define RF_GF  0x10D
#define RF_FM  0x112
#define RF_WH  0x113
#define RF_PE  0x114

#define MAX_KARTEN 2

/* ---- Stufe 1: Firmware laden (Quellen: pcie/gen1_2/trans-gen2.c, ctxt-info.c, ctxt-info-v2.c, rx.c) ---- */
#define CSR_INT_COALESCING   0x004
#define CSR_INT              0x008
#define CSR_INT_MASK         0x00C
#define CSR_FH_INT_STATUS    0x010
#define CSR_RESET            0x020
#define CSR_GIO_REG          0x03C
#define CSR_CTXT_INFO_BA     0x040
#define CSR_UCODE_DRV_GP1_CLR 0x05C
#define CSR_MBOX_SET_REG     0x088
#define CSR_MAC_SHADOW_REG_CTRL 0x0A8
#define CSR_LTR_LONG_VAL_AD  0x0D4
#define CSR_LTR_LAST_MSG     0x0DC
#define CSR_GIO_CHICKEN_BITS 0x100
#define CSR_CTXT_INFO_ADDR   0x118
#define CSR_IML_DATA_ADDR    0x120
#define CSR_IML_SIZE_ADDR    0x128
#define CSR_FUNC_SCRATCH     0x02C
#define CSR_DBG_HPET_MEM_REG 0x240
#define CSR_DBG_LINK_PWR_MGMT_REG 0x250
#define CSR_MSIX_HW_INT_CAUSES_AD 0x2808
#define HBUS_TARG_PRPH_WADDR 0x444
#define HBUS_TARG_PRPH_RADDR 0x448
#define HBUS_TARG_PRPH_WDAT  0x44C
#define HBUS_TARG_PRPH_RDAT  0x450
#define HBUS_TARG_WRPTR      0x460
#define RFH_Q_FRBDCB_WIDX_TRG0 0x1C80

#define HW_IF_HAP_WAKE       0x00080000u
#define HW_IF_MSK_MAC_STEP_DASH 0x0000000Fu
#define HW_IF_MSK_PHY_TYPE   0x00000C00u
#define HW_IF_MSK_PHY_STEP   0x0000C000u
#define HW_IF_MSK_PHY_DASH   0x00003000u
#define HW_IF_BIT_RADIO_SI   0x00000200u
#define HW_IF_BIT_MAC_SI     0x00000100u
#define HW_IF_D3_DEBUG       0x00000200u
#define GP_MAC_ACCESS_REQ    0x00000008u
#define GP_GOING_TO_SLEEP    0x00000010u
#define GP_ROM_START         (1u << 7)
#define RESET_SW_RESET       0x00000080u
#define RESET_LINK_PWR_MGMT_DISABLED 0x80000000u
#define GIO_L0S_DISABLED     0x00000002u
#define GIO_CHICKEN_L1A_NO_L0S_RX 0x00800000u
#define DBG_HPET_MEM_VAL     0xFFFF0000u
#define MBOX_OS_ALIVE        (1u << 5)
#define UCODE_SW_BIT_RFKILL  0x00000002u
#define UCODE_GP1_CMD_BLOCKED 0x00000004u
#define INT_BIT_ALIVE        (1u << 0)
#define INT_BIT_FH_RX        (1u << 31)
#define INT_BIT_HW_ERR       (1u << 29)
#define INT_BIT_SW_ERR       (1u << 25)
#define MSIX_CAUSE_IML       (1u << 1)

#define UREG_CHICK           0xA05C00u
#define UREG_CHICK_MSI_ENABLE (1u << 24)
#define UREG_CPU_INIT_RUN    0xA05C44u
#define HPM_DEBUG            0xA03440u
#define PERSISTENCE_BIT      (1u << 12)
#define PREG_PRPH_WPROT_22000 0xA04D00u
#define PREG_WFPM_ACCESS     (1u << 12)
#define HPM_HIPM_GEN_CFG     0xA03458u
#define HPM_HIPM_PG_EN       (1u << 0)
#define HPM_HIPM_SLP_EN      (1u << 1)
#define HPM_HIPM_FORCE_ACTIVE (1u << 10)
#define HPM_MAC_LTR_CSR      0xA0348Cu
#define HPM_UMAC_LTR         0xA03480u
#define UMAG_SB_CPU_1_STATUS 0xA038C0u
#define UMAG_SB_CPU_2_STATUS 0xA038C4u

#define IWL_NUM_RBD          512
#define IWL_RB_SIZE          4096
#define IWL_MAX_SEC          192
#define IWL_CMD_SLOT_SIZE    2048    /* Platz fuer Kopf + Nutzdaten eines Befehls */
#define IWL_RESP_MAX         640     /* groesste erwartete Antwort (NVM_GET_INFO ~490 B) */
#define TLV_CAPABILITIES     30
#define TLV_HW_TYPE          58
#define TLV_PNVM_VERSION     62
#define TLV_PNVM_SKU         64
#define UREG_DOORBELL_TO_ISR6 0xA05C04u
#define DOORBELL_PNVM        (1u << 20)
#define IWL_FIRST_TB_SIZE    20
#define IWL_FIRST_TB_ALIGN   64
#define IWL_TFD_SIZE         256     /* sizeof(struct iwl_tfh_tfd): 2 + 25*10 + 4 */
#define IWL_UCODE_MAGIC      0x0a4c5749u
#define SEC_SEP_CPU          0xFFFFCCCCu
#define SEC_SEP_PAGING       0xAAAABBBBu
#define TLV_FLAGS_UNUSED     0
#define TLV_SEC_RT           19
#define TLV_PHY_SKU          23
#define TLV_SECURE_SEC_RT    24
#define TLV_IML              52

struct fw_eintrag {
    const char* pre;
    const uint8_t* fw_start; const uint8_t* fw_end;
    const uint8_t* pnvm_start; const uint8_t* pnvm_end;
};
extern const uint8_t iwl_fw_cc_a0_start[], iwl_fw_cc_a0_end[];
extern const uint8_t iwl_fw_qu_b0_hr_start[], iwl_fw_qu_b0_hr_end[];
extern const uint8_t iwl_fw_qu_c0_hr_start[], iwl_fw_qu_c0_hr_end[];
extern const uint8_t iwl_fw_quz_a0_hr_start[], iwl_fw_quz_a0_hr_end[];
extern const uint8_t iwl_fw_ty_a0_gf_start[], iwl_fw_ty_a0_gf_end[];
extern const uint8_t iwl_pnvm_ty_a0_gf_start[], iwl_pnvm_ty_a0_gf_end[];
extern const uint8_t iwl_fw_so_a0_gf_start[], iwl_fw_so_a0_gf_end[];
extern const uint8_t iwl_pnvm_so_a0_gf_start[], iwl_pnvm_so_a0_gf_end[];
extern const uint8_t iwl_fw_so_a0_hr_start[], iwl_fw_so_a0_hr_end[];
extern const uint8_t iwl_fw_ma_b0_gf_start[], iwl_fw_ma_b0_gf_end[];
extern const uint8_t iwl_pnvm_ma_b0_gf_start[], iwl_pnvm_ma_b0_gf_end[];
extern const uint8_t iwl_fw_ma_b0_hr_start[], iwl_fw_ma_b0_hr_end[];
static const struct fw_eintrag g_fw_tab[] = {
    { "iwlwifi-cc-a0", iwl_fw_cc_a0_start, iwl_fw_cc_a0_end, 0, 0 },
    { "iwlwifi-Qu-b0-hr-b0", iwl_fw_qu_b0_hr_start, iwl_fw_qu_b0_hr_end, 0, 0 },
    { "iwlwifi-Qu-c0-hr-b0", iwl_fw_qu_c0_hr_start, iwl_fw_qu_c0_hr_end, 0, 0 },
    { "iwlwifi-QuZ-a0-hr-b0", iwl_fw_quz_a0_hr_start, iwl_fw_quz_a0_hr_end, 0, 0 },
    { "iwlwifi-ty-a0-gf-a0", iwl_fw_ty_a0_gf_start, iwl_fw_ty_a0_gf_end, iwl_pnvm_ty_a0_gf_start, iwl_pnvm_ty_a0_gf_end },
    { "iwlwifi-so-a0-gf-a0", iwl_fw_so_a0_gf_start, iwl_fw_so_a0_gf_end, iwl_pnvm_so_a0_gf_start, iwl_pnvm_so_a0_gf_end },
    { "iwlwifi-so-a0-hr-b0", iwl_fw_so_a0_hr_start, iwl_fw_so_a0_hr_end, 0, 0 },
    { "iwlwifi-ma-b0-gf-a0", iwl_fw_ma_b0_gf_start, iwl_fw_ma_b0_gf_end, iwl_pnvm_ma_b0_gf_start, iwl_pnvm_ma_b0_gf_end },
    { "iwlwifi-ma-b0-hr-b0", iwl_fw_ma_b0_hr_start, iwl_fw_ma_b0_hr_end, 0, 0 },
};

struct fw_sec { const uint8_t* d; uint32_t len; uint32_t off; };

struct __attribute__((packed)) ctxt_dram {
    uint64_t umac_img[64];
    uint64_t lmac_img[64];
    uint64_t virtual_img[64];
};

/* BOOT_LOADER_CONTEXT_INFO_S (Familie 22000) */
struct __attribute__((packed)) ctxt_info_v1 {
    uint16_t mac_id, version, size, reserved;
    uint32_t control_flags, control_res;
    uint64_t reserved0;
    uint64_t free_rbd_addr, used_rbd_addr, status_wr_ptr;
    uint64_t cmd_queue_addr; uint8_t cmd_queue_size; uint8_t hcmd_res[7];
    uint32_t reserved1[4];
    uint64_t core_dump_addr; uint32_t core_dump_size, dump_res;
    uint64_t early_debug_addr; uint32_t early_debug_size, edbg_res;
    uint64_t pnvm_addr; uint32_t pnvm_size, pnvm_res;
    uint32_t reserved2[16];
    struct ctxt_dram dram;
    uint32_t reserved3[16];
};

/* PERIPH_SCRATCH_S (ab AX210) */
struct __attribute__((packed)) prph_scratch {
    uint16_t mac_id, version, size, reserved;           /* version */
    uint32_t control_flags, control_flags_ext;          /* control */
    uint64_t pnvm_base_addr; uint32_t pnvm_size, pnvm_res;
    uint64_t hwm_base_addr; uint32_t hwm_size, debug_token_config;
    uint64_t free_rbd_addr; uint32_t rbd_res;
    uint64_t reduce_base_addr; uint32_t reduce_size, reduce_res;
    uint32_t mbx_addr_0, mbx_addr_1;
    uint32_t fseq_override, step_analog_params;
    uint32_t reserved2[8];
    struct ctxt_dram dram;
    uint64_t fseq_img[8];
};

/* IPC_CONTEXT_INFO_S (ab AX210) */
struct __attribute__((packed)) ctxt_info_v2 {
    uint16_t version, size;
    uint32_t config;
    uint64_t prph_info_base_addr;
    uint64_t cr_head_idx_arr_base_addr;
    uint64_t tr_tail_idx_arr_base_addr;
    uint64_t cr_tail_idx_arr_base_addr;
    uint64_t tr_head_idx_arr_base_addr;
    uint16_t cr_idx_arr_size, tr_idx_arr_size;
    uint64_t mtr_base_addr;
    uint64_t mcr_base_addr;
    uint16_t mtr_size, mcr_size;
    uint16_t mtr_doorbell_vec, mcr_doorbell_vec;
    uint16_t mtr_msi_vec, mcr_msi_vec;
    uint8_t  mtr_opt_header_size, mtr_opt_footer_size, mcr_opt_header_size, mcr_opt_footer_size;
    uint16_t msg_rings_ctrl_flags, prph_info_msi_vec;
    uint64_t prph_scratch_base_addr;
    uint32_t prph_scratch_size;
    uint32_t reserved;
};

_Static_assert(sizeof(struct ctxt_dram) == 1536, "ctxt_dram");
_Static_assert(sizeof(struct ctxt_info_v1) == 1792, "ctxt_info_v1");
_Static_assert(sizeof(struct prph_scratch) == 1724, "prph_scratch");
_Static_assert(sizeof(struct ctxt_info_v2) == 104, "ctxt_info_v2");

struct iwl_karte {
    uint16_t dev_id, subsys_vendor, subsys_dev;
    uint8_t  revision;
    uint32_t hw_rev, hw_rf_id;
    int      mac_typ;           /* (hw_rev >> 4) & 0xFFF */
    int      hw_rev_step;
    int      bereit;            /* "Karte bereit" erreicht */
    int      aktiviert;         /* Taktgeber lief an (Registerzugriff auf RF-Kennung sinnvoll) */
    int      antwortet;         /* 0 = CSR liest 0xFFFFFFFF */
    const char* familie;
    char     fw_pre[40];        /* z.B. "iwlwifi-so-a0-gf-a0" */

    /* Stufe 1 */
    uint8_t* m;                 /* MMIO */
    int      unterstuetzt;      /* Familie, fuer die Stufe 1 gebaut ist */
    int      v2;                /* 1 = AX210-Familie (Context-Info v2), 0 = 22000-Familie */
    int      integriert;
    uint32_t umac_off, prph_mask;
    const uint8_t* fw; uint32_t fw_len;
    const uint8_t* pnvm; uint32_t pnvm_len;
    struct fw_sec sec[IWL_MAX_SEC]; int nsec;
    const uint8_t* iml; uint32_t iml_len;
    uint32_t phy_config, ucode_ver;
    int      frag_pnvm;          /* Faehigkeit 32: zerstueckeltes PNVM */
    /* RX */
    uint8_t* rx_bd; uint8_t* rx_used; volatile uint8_t* rx_stts;
    uint8_t* rb[IWL_NUM_RBD]; uint64_t rb_phys[IWL_NUM_RBD];
    uint32_t rx_read, rx_write, rx_write_actual;
    /* Befehls-Queue */
    uint8_t* tfds; uint8_t* first_tb; uint8_t* cmdbuf;
    uint32_t q_slots, tx_write, tx_read;
    /* Context-Info */
    struct ctxt_info_v1* ci1; struct ctxt_info_v2* ci2; struct prph_scratch* scratch;
    uint8_t* prph_info; uint8_t* iml_dma;
    /* Ergebnis */
    int      fw_stufe;          /* 0 nichts, 1 Datei geparst, 2 gestartet, 3 ALIVE, 4 Init-Ablauf fertig */
    /* Stufe 2a: Befehle, Antworten, NVM */
    uint32_t sku_id[3];
    int      w_aktiv, w_fertig, w_notif; uint8_t w_cmd, w_grp; uint16_t w_idx;
    uint32_t resp_len; uint8_t resp[IWL_RESP_MAX];
    int      gesehen_init, gesehen_pnvm;   /* Meldungen, die auch vor dem Warten eintreffen duerfen */
    int      pnvm_status;                   /* 0 nicht noetig, 1 geladen, 2 keine Daten/ungueltig */
    uint32_t pnvm_version;
    uint8_t  mac[6]; int mac_gueltig;
    int      nvm_da; uint32_t nvm_flags, nvm_sku, nvm_tx, nvm_rx; uint16_t nvm_ver; uint8_t nvm_board, nvm_nmac;
    uint32_t cmd_fehler;
    uint32_t alive_status;
    uint32_t pkt_n; uint8_t pkt_cmd[8], pkt_grp[8];
    char     fw_text[96];
    char     fw_diag[96];
};

static struct iwl_karte g_k[MAX_KARTEN];
static int g_anzahl = 0;

static uint32_t r32(uint8_t* m, uint32_t o) { return *(volatile uint32_t*)(m + o); }
static void w32(uint8_t* m, uint32_t o, uint32_t v) { *(volatile uint32_t*)(m + o) = v; }
static void set_bit(uint8_t* m, uint32_t o, uint32_t b) { w32(m, o, r32(m, o) | b); }
static void clr_bit(uint8_t* m, uint32_t o, uint32_t b) { w32(m, o, r32(m, o) & ~b); }

static int poll_bits(uint8_t* m, uint32_t o, uint32_t b, int ms) {
    for (int t = 0; t <= ms; t++) {
        if ((r32(m, o) & b) == b) return 0;
        timer_busy_delay_ms(1);
    }
    return -1;
}

/* iwl_pcie_set_hw_ready / iwl_pcie_prepare_card_hw */
static int karte_vorbereiten(uint8_t* m) {
    set_bit(m, CSR_HW_IF_CONFIG_REG, HW_IF_PCI_OWN_SET);
    if (poll_bits(m, CSR_HW_IF_CONFIG_REG, HW_IF_PCI_OWN_SET, 1) == 0) return 0;
    for (int iter = 0; iter < 10; iter++) {
        set_bit(m, CSR_HW_IF_CONFIG_REG, HW_IF_WAKE_ME);
        for (int t = 0; t < 150; t++) {
            set_bit(m, CSR_HW_IF_CONFIG_REG, HW_IF_PCI_OWN_SET);
            if (poll_bits(m, CSR_HW_IF_CONFIG_REG, HW_IF_PCI_OWN_SET, 0) == 0) return 0;
            timer_busy_delay_ms(1);
        }
        timer_busy_delay_ms(25);
    }
    return -1;
}

static char schritt(int step) {
    if (step == 0xF) return 'z';
    if (step == 0xE) return 'a';
    return (char)('a' + step);
}

static void text_an(char* b, int* p, int max, const char* s) {
    while (*s && *p < max - 1) b[(*p)++] = *s++;
    b[*p] = 0;
}

/* Namensbildung wie iwl_drv_get_fwname_pre() */
static void firmware_namen_bilden(struct iwl_karte* k) {
    k->fw_pre[0] = 0;
    int p = 0;
    const char* mac = 0;
    char mstep = schritt(k->hw_rev_step);
    switch (k->mac_typ) {
    case MAC_PU: mac = "9000-pu"; mstep = 'b'; break;
    case MAC_TH: mac = "9260-th"; mstep = 'b'; break;
    case MAC_QU: mac = "Qu"; break;
    case MAC_CC: text_an(k->fw_pre, &p, sizeof(k->fw_pre), "iwlwifi-cc-a0"); return;
    case MAC_QUZ: mac = "QuZ"; mstep = 'a'; break;
    case MAC_SO: case MAC_SOF: mac = "so"; mstep = 'a'; break;
    case MAC_TY: mac = "ty"; mstep = 'a'; break;
    case MAC_MA: mac = "ma"; break;
    case MAC_BZ: case MAC_BZ_W: mac = "bz"; break;
    case MAC_GL: mac = "gl"; break;
    case MAC_SC: mac = "sc"; break;
    case MAC_SC2: case MAC_SC2F: mac = "sc2"; break;
    case MAC_BR: mac = "br"; break;
    case MAC_DR: mac = "dr"; break;
    default: return;
    }

    uint32_t rf_typ = (k->hw_rf_id >> 12) & 0xFFF;
    char rstep = schritt((int)((k->hw_rf_id >> 8) & 0xF));
    const char* rf = 0;
    switch (rf_typ) {
    case RF_JF1: case RF_JF2: rf = "jf"; rstep = 'b'; break;
    case RF_HR1: case RF_HR2: rf = "hr"; rstep = 'b'; break;
    case RF_GF: rf = "gf"; rstep = 'a'; break;
    case RF_FM: rf = "fm"; break;
    case RF_WH: rf = "wh"; break;
    case RF_PE: rf = "pe"; break;
    default: return;
    }
    int cdb = (int)((k->hw_rf_id >> 28) & 1);

    text_an(k->fw_pre, &p, sizeof(k->fw_pre), "iwlwifi-");
    text_an(k->fw_pre, &p, sizeof(k->fw_pre), mac);
    char t[4]; t[0] = '-'; t[1] = mstep; t[2] = '0'; t[3] = 0;
    text_an(k->fw_pre, &p, sizeof(k->fw_pre), t);
    text_an(k->fw_pre, &p, sizeof(k->fw_pre), "-");
    text_an(k->fw_pre, &p, sizeof(k->fw_pre), rf);
    if (cdb) text_an(k->fw_pre, &p, sizeof(k->fw_pre), "4");
    t[0] = '-'; t[1] = rstep; t[2] = '0'; t[3] = 0;
    text_an(k->fw_pre, &p, sizeof(k->fw_pre), t);
}

static const char* familie_text(int mac) {
    switch (mac) {
    case MAC_PU: case MAC_TH: return "Wireless-AC 9000 (9260/9560/9462)";
    case MAC_QU: return "22000-Serie (AX201, Qu)";
    case MAC_CC: return "22000-Serie (AX200)";
    case MAC_QUZ: return "22000-Serie (AX201, QuZ)";
    case MAC_SO: case MAC_SOF: return "AX201/AX211 (So)";
    case MAC_TY: return "AX210 (Ty)";
    case MAC_MA: return "AX211/AX411 (Ma)";
    case MAC_BZ: case MAC_BZ_W: return "Wi-Fi 7 BE200/BE201 (Bz)";
    case MAC_GL: return "Wi-Fi 7 (Gl)";
    case MAC_SC: case MAC_SC2: case MAC_SC2F: return "Wi-Fi 7 BE211/BE213 (Sc)";
    case MAC_BR: case MAC_DR: return "Wi-Fi 7/8 (Br/Dr)";
    default: return "unbekannte Generation";
    }
}

static void mmio_mappen(uint64_t phys, uint64_t groesse) {
    uint64_t start = phys & ~0xFFFULL, ende = (phys + groesse + 0xFFF) & ~0xFFFULL;
    for (uint64_t a = start; a < ende; a += 0x1000ULL)
        vmm_map_page(a, a, PTE_PRESENT | PTE_WRITABLE | PTE_NOCACHE | PTE_WRITETHROUGH);
}


/* ======================================================================
 * STUFE 1: Firmware laden bis zur ALIVE-Meldung
 *
 * Ablauf wie im Linux-Treiber (iwl_trans_pcie_start_hw + iwl_trans_pcie_gen2_start_fw):
 *   Karte uebernehmen, zuruecksetzen, Takt starten, Empfangs- und Befehls-Queue anlegen,
 *   Firmware-Abschnitte in DMA-Speicher kopieren, ueber die Context-Info bekanntmachen,
 *   CPU starten, auf ALIVE warten. Ohne Interrupts (die Karte wird abgefragt).
 * Ehrlich: ungetestet auf echter Hardware, nur nach den Linux-Quellen geschrieben.
 * ====================================================================== */

#define BAR()  __sync_synchronize()

static void text_an(char* b, int* p, int max, const char* s);
static void hex_an(char* b, int* p, int max, uint32_t v, int stellen);

static uint8_t* dma_null(size_t n, size_t al) {
    uint8_t* p = (uint8_t*)dma_alloc(n, al);
    if (p) memset(p, 0, n);
    return p;
}

static uint32_t le32p(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t le16p(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static void w64(uint8_t* m, uint32_t o, uint64_t v) { w32(m, o, (uint32_t)v); w32(m, o + 4, (uint32_t)(v >> 32)); }

static void status(struct iwl_karte* k, const char* s) {
    int p = 0; k->fw_text[0] = 0;
    text_an(k->fw_text, &p, sizeof(k->fw_text), s);
}

/* iwl_trans_grab_nic_access / iwl_trans_release_nic_access (Familien vor Bz) */
static int nic_zugriff(struct iwl_karte* k) {
    set_bit(k->m, CSR_GP_CNTRL, GP_MAC_ACCESS_REQ);
    for (int t = 0; t < 15; t++) {
        if ((r32(k->m, CSR_GP_CNTRL) & (GP_MAC_CLOCK_READY | GP_GOING_TO_SLEEP)) == GP_MAC_CLOCK_READY) return 1;
        timer_busy_delay_ms(1);
    }
    return 0;
}
static void nic_frei(struct iwl_karte* k) { clr_bit(k->m, CSR_GP_CNTRL, GP_MAC_ACCESS_REQ); }

static uint32_t prph_lesen(struct iwl_karte* k, uint32_t ofs) {
    uint32_t v = 0x5a5a5a5a;
    if (!nic_zugriff(k)) return v;
    w32(k->m, HBUS_TARG_PRPH_RADDR, (ofs & k->prph_mask) | (3u << 24));
    v = r32(k->m, HBUS_TARG_PRPH_RDAT);
    nic_frei(k);
    return v;
}
static void prph_schreiben(struct iwl_karte* k, uint32_t ofs, uint32_t v) {
    if (!nic_zugriff(k)) return;
    w32(k->m, HBUS_TARG_PRPH_WADDR, (ofs & k->prph_mask) | (3u << 24));
    w32(k->m, HBUS_TARG_PRPH_WDAT, v);
    nic_frei(k);
}
/* Zugriff ohne Wachhalten (Linux: *_no_grab), nur wo die Karte ohnehin wach ist */
static uint32_t prph_lesen_ng(struct iwl_karte* k, uint32_t ofs) {
    w32(k->m, HBUS_TARG_PRPH_RADDR, (ofs & k->prph_mask) | (3u << 24));
    return r32(k->m, HBUS_TARG_PRPH_RDAT);
}
static void prph_schreiben_ng(struct iwl_karte* k, uint32_t ofs, uint32_t v) {
    w32(k->m, HBUS_TARG_PRPH_WADDR, (ofs & k->prph_mask) | (3u << 24));
    w32(k->m, HBUS_TARG_PRPH_WDAT, v);
}
static uint32_t umac_lesen(struct iwl_karte* k, uint32_t o) { return prph_lesen(k, o + k->umac_off); }
static void umac_schreiben(struct iwl_karte* k, uint32_t o, uint32_t v) { prph_schreiben(k, o + k->umac_off, v); }

/* iwl_pcie_set_hw_ready / iwl_pcie_prepare_card_hw (diesmal mit OS_ALIVE) */
static int hw_bereit(struct iwl_karte* k) {
    set_bit(k->m, CSR_HW_IF_CONFIG_REG, HW_IF_PCI_OWN_SET);
    if (poll_bits(k->m, CSR_HW_IF_CONFIG_REG, HW_IF_PCI_OWN_SET, 2) != 0) return -1;
    set_bit(k->m, CSR_MBOX_SET_REG, MBOX_OS_ALIVE);
    return 0;
}
static int karte_uebernehmen(struct iwl_karte* k) {
    if (hw_bereit(k) == 0) return 0;
    set_bit(k->m, CSR_DBG_LINK_PWR_MGMT_REG, RESET_LINK_PWR_MGMT_DISABLED);
    timer_busy_delay_ms(2);
    for (int iter = 0; iter < 10; iter++) {
        set_bit(k->m, CSR_HW_IF_CONFIG_REG, HW_IF_WAKE_ME);
        for (int t = 0; t < 150; t++) {
            if (hw_bereit(k) == 0) return 0;
            timer_busy_delay_ms(1);
        }
        timer_busy_delay_ms(25);
    }
    return -1;
}
static int sw_reset(struct iwl_karte* k, int uebernehmen) {
    set_bit(k->m, CSR_RESET, RESET_SW_RESET);
    timer_busy_delay_ms(6);
    return uebernehmen ? karte_uebernehmen(k) : 0;
}
/* iwl_pcie_gen1_2_activate_nic */
static int takt_starten(struct iwl_karte* k) {
    if (k->mac_typ == MAC_CC) timer_busy_delay_ms(2);        /* bisr_workaround (AX200) */
    set_bit(k->m, CSR_GP_CNTRL, GP_INIT_DONE);
    int r = poll_bits(k->m, CSR_GP_CNTRL, GP_MAC_CLOCK_READY, 25);
    if (k->mac_typ == MAC_CC) timer_busy_delay_ms(1);
    return r;
}

/* ---------- Firmware-Datei zerlegen (iwl_parse_tlv_firmware, nur das Noetige) ---------- */
static int fw_parsen(struct iwl_karte* k) {
    const uint8_t* d = k->fw; uint32_t len = k->fw_len;
    k->nsec = 0; k->iml = 0; k->iml_len = 0; k->phy_config = 0; k->frag_pnvm = 0;
    if (len < 88 || le32p(d) != 0 || le32p(d + 4) != IWL_UCODE_MAGIC) return -1;
    k->ucode_ver = le32p(d + 72);
    d += 88; len -= 88;
    while (len >= 8) {
        uint32_t typ = le32p(d), tl = le32p(d + 4);
        const uint8_t* pl = d + 8;
        len -= 8;
        if (tl > len) return -2;
        if (typ == TLV_SEC_RT || typ == TLV_SECURE_SEC_RT) {
            if (tl < 4 || k->nsec >= IWL_MAX_SEC) return -3;
            k->sec[k->nsec].off = le32p(pl);
            k->sec[k->nsec].d = pl + 4;
            k->sec[k->nsec].len = tl - 4;
            k->nsec++;
        } else if (typ == TLV_IML) {
            k->iml = pl; k->iml_len = tl;
        } else if (typ == TLV_PHY_SKU && tl == 4) {
            k->phy_config = le32p(pl);
        } else if (typ == TLV_CAPABILITIES && tl == 8) {
            /* iwl_ucode_capa: api_index, api_capa; Faehigkeit 32 = Index 1, Bit 0 */
            if (le32p(pl) == 1 && (le32p(pl + 4) & 1u)) k->frag_pnvm = 1;
        }
        uint32_t al = (tl + 3) & ~3u;
        if (al > len) al = len;
        d = pl + al; len -= al;
    }
    return k->nsec > 0 ? 0 : -4;
}
static int sec_zaehlen(const struct iwl_karte* k, int start) {
    int n = 0;
    for (int i = start; i < k->nsec; i++) {
        if (!k->sec[i].d || k->sec[i].off == SEC_SEP_CPU || k->sec[i].off == SEC_SEP_PAGING) break;
        n++;
    }
    return n;
}
/* iwl_pcie_init_fw_sec: jeden Abschnitt in DMA-Speicher kopieren, Adressen eintragen */
static int fw_abschnitte_dma(struct iwl_karte* k, struct ctxt_dram* dr) {
    int lm = sec_zaehlen(k, 0);
    int um = sec_zaehlen(k, lm + 1);
    int pg = sec_zaehlen(k, lm + um + 2);
    if (lm > 64 || um > 64 || pg > 64 || lm == 0) return -1;
    for (int i = 0; i < lm + um + pg; i++) {
        int idx = i < lm ? i : (i < lm + um ? i + 1 : i + 2);
        uint8_t* blk = dma_null(k->sec[idx].len ? k->sec[idx].len : 4, 4096);
        if (!blk) return -2;
        memcpy(blk, k->sec[idx].d, k->sec[idx].len);
        uint64_t ph = dma_phys(blk);
        if (i < lm) dr->lmac_img[i] = ph;
        else if (i < lm + um) dr->umac_img[i - lm] = ph;
        else dr->virtual_img[i - lm - um] = ph;
    }
    return 0;
}

/* ---------- Empfangs-Queue (RX) ---------- */
static void rx_buchen(struct iwl_karte* k, int idx) {
    /* Freien Eintrag fuer Puffer idx in den Ring schreiben */
    uint32_t w = k->rx_write;
    if (k->v2) {
        uint8_t* bd = k->rx_bd + (size_t)w * 16;
        bd[0] = (uint8_t)((idx + 1) & 0xFF); bd[1] = (uint8_t)((idx + 1) >> 8);
        memset(bd + 2, 0, 6);
        uint64_t a = k->rb_phys[idx];
        for (int i = 0; i < 8; i++) bd[8 + i] = (uint8_t)(a >> (8 * i));
    } else {
        uint64_t v = k->rb_phys[idx] | (uint64_t)(idx + 1);
        uint8_t* bd = k->rx_bd + (size_t)w * 8;
        for (int i = 0; i < 8; i++) bd[i] = (uint8_t)(v >> (8 * i));
    }
    k->rx_write = (w + 1) & (IWL_NUM_RBD - 1);
}
static void rx_klingel(struct iwl_karte* k) {
    uint32_t aktuell = k->rx_write & ~7u;
    if (aktuell == k->rx_write_actual) return;
    k->rx_write_actual = aktuell;
    BAR();
    w32(k->m, RFH_Q_FRBDCB_WIDX_TRG0, aktuell);
}
static int rx_anlegen(struct iwl_karte* k) {
    size_t bd_gr = k->v2 ? 16 : 8;
    size_t used_gr = k->v2 ? 32 : 4;
    k->rx_bd = dma_null(bd_gr * IWL_NUM_RBD, 256);
    k->rx_used = dma_null(used_gr * IWL_NUM_RBD, 256);
    k->rx_stts = dma_null(64, 64);
    if (!k->rx_bd || !k->rx_used || !k->rx_stts) return -1;
    for (int i = 0; i < IWL_NUM_RBD - 1; i++) {
        k->rb[i] = dma_null(IWL_RB_SIZE, 4096);
        if (!k->rb[i]) return -2;
        k->rb_phys[i] = dma_phys(k->rb[i]);
    }
    k->rx_read = 0; k->rx_write = 0; k->rx_write_actual = 0;
    return 0;
}
/* Alle (511) Puffer dem Chip geben -- erst nach ALIVE-Interrupt (Linux: iwl_pcie_rxmq_restock) */
static void rx_fuellen(struct iwl_karte* k) {
    for (int i = 0; i < IWL_NUM_RBD - 1; i++) rx_buchen(k, i);
    rx_klingel(k);
}
static uint32_t rx_geschlossen(struct iwl_karte* k) {
    uint16_t v = *(volatile uint16_t*)k->rx_stts;
    return k->v2 ? v : (uint32_t)(v & 0xFFF);
}
static int rx_vid(struct iwl_karte* k, uint32_t i) {
    uint32_t v;
    if (!k->v2) v = le32p(k->rx_used + (size_t)i * 4) & 0xFFF;
    else if (k->mac_typ >= MAC_BZ) v = le16p(k->rx_used + (size_t)i * 4);
    else v = le16p(k->rx_used + (size_t)i * 32 + 4);
    return (int)v;
}
/* Ein Paket aus der Empfangs-Queue entgegennehmen */
static void paket_behandeln(struct iwl_karte* k, uint8_t cmd, uint8_t grp, uint16_t seq, const uint8_t* nutz, uint32_t nlen) {
    k->pkt_cmd[k->pkt_n & 7] = cmd; k->pkt_grp[k->pkt_n & 7] = grp; k->pkt_n++;
    if (grp == 0 && cmd == 0x01 && nlen >= 2) {              /* UCODE_ALIVE_NTFY */
        k->alive_status = le16p(nutz);
        if (nlen >= 128) for (int i = 0; i < 3; i++) k->sku_id[i] = le32p(nutz + 116 + 4 * i);
    }
    if (grp == 0 && cmd == 0x04) k->gesehen_init = 1;        /* INIT_COMPLETE_NOTIF */
    if (grp == 0x0C && cmd == 0xFE) k->gesehen_pnvm = 1;     /* PNVM_INIT_COMPLETE_NTFY */
    if (k->w_aktiv && !k->w_fertig && cmd == k->w_cmd && grp == k->w_grp &&
        (k->w_notif || (seq & 0xFF) == k->w_idx) && !(seq & 0x8000 && !k->w_notif)) {
        k->resp_len = nlen > IWL_RESP_MAX ? IWL_RESP_MAX : nlen;
        memcpy(k->resp, nutz, k->resp_len);
        k->w_fertig = 1;
    }
}
/* Alle fertigen Puffer abholen. Rueckgabe: Anzahl abgeholter Puffer. */
static int rx_abholen(struct iwl_karte* k) {
    int n = 0;
    uint32_t r = rx_geschlossen(k) & (IWL_NUM_RBD - 1);
    while (k->rx_read != r && n < IWL_NUM_RBD) {
        int vid = rx_vid(k, k->rx_read);
        k->rx_read = (k->rx_read + 1) & (IWL_NUM_RBD - 1);
        n++;
        if (vid < 1 || vid > IWL_NUM_RBD - 1) continue;
        int idx = vid - 1;
        uint8_t* b = k->rb[idx];
        uint32_t off = 0;
        while (off + 8 <= IWL_RB_SIZE) {
            uint32_t lnf = le32p(b + off);
            if (lnf == 0x55550000u) break;
            uint32_t len = lnf & 0x3FFF;
            len += 4;
            if (len < 8 || off + len > IWL_RB_SIZE) break;
            const uint8_t* h = b + off + 4;
            paket_behandeln(k, h[0], h[1], le16p(h + 2), b + off + 8, len - 8);
            off += (len + 0x3F) & ~0x3Fu;
            if (k->v2) break;           /* AX210: ein Paket je Puffer */
        }
        memset(b, 0, IWL_RB_SIZE);
        rx_buchen(k, idx);
    }
    if (n) rx_klingel(k);
    return n;
}

/* ---------- Befehls-Queue (nur anlegen; Senden folgt in Stufe 2) ---------- */
static int cmdq_anlegen(struct iwl_karte* k) {
    k->q_slots = k->v2 ? 128 : 32;
    k->tfds = dma_null((size_t)IWL_TFD_SIZE * k->q_slots, 256);
    k->first_tb = dma_null((size_t)IWL_FIRST_TB_ALIGN * k->q_slots, 64);
    k->cmdbuf = dma_null((size_t)IWL_CMD_SLOT_SIZE * k->q_slots, 64);
    k->tx_write = k->tx_read = 0;
    return (k->tfds && k->first_tb && k->cmdbuf) ? 0 : -1;
}
static uint32_t ilog2u(uint32_t v) { uint32_t n = 0; while (v > 1) { v >>= 1; n++; } return n; }

/* ---------- Stufe 2a: Befehle an die Firmware ---------- */
/* Auf eine Antwort/Meldung warten; Rueckgabe 0 = da, -1 = Zeit um, -2 = Firmwarefehler */
static int warte_fertig(struct iwl_karte* k, int ms) {
    for (int t = 0; t < ms; t++) {
        rx_abholen(k);
        if (k->w_fertig) return 0;
        uint32_t i = r32(k->m, CSR_INT);
        if (i == 0xFFFFFFFFu || (i & (INT_BIT_SW_ERR | INT_BIT_HW_ERR))) return -2;
        timer_busy_delay_ms(1);
    }
    rx_abholen(k);
    return k->w_fertig ? 0 : -1;
}
/* Einen Befehl in die Befehls-Queue stellen (iwl_pcie_gen2_enqueue_hcmd) */
static int hcmd_stellen(struct iwl_karte* k, uint8_t grp, uint8_t cmd, const void* daten, uint32_t len, uint16_t* idx_aus) {
    if (len > IWL_CMD_SLOT_SIZE - 16) return -1;
    uint32_t idx = k->tx_write;
    uint8_t* sl = k->cmdbuf + (size_t)idx * IWL_CMD_SLOT_SIZE;
    uint32_t hl;
    memset(sl, 0, 16);
    sl[0] = cmd; sl[1] = grp; sl[2] = (uint8_t)idx; sl[3] = 0;         /* Sequenz = Slot (Queue 0) */
    if (grp != 0) { sl[4] = (uint8_t)len; sl[5] = (uint8_t)(len >> 8); sl[6] = 0; sl[7] = 0; hl = 8; }
    else hl = 4;
    if (len) memcpy(sl + hl, daten, len);
    uint32_t gesamt = hl + len;
    uint32_t t0 = gesamt < IWL_FIRST_TB_SIZE ? gesamt : IWL_FIRST_TB_SIZE;
    uint8_t* ft = k->first_tb + (size_t)idx * IWL_FIRST_TB_ALIGN;
    memset(ft, 0, IWL_FIRST_TB_ALIGN);
    memcpy(ft, sl, t0);
    uint8_t* tfd = k->tfds + (size_t)idx * IWL_TFD_SIZE;
    memset(tfd, 0, IWL_TFD_SIZE);
    int ntb = 1;
    uint64_t a0 = dma_phys(ft);
    tfd[2] = (uint8_t)t0; tfd[3] = (uint8_t)(t0 >> 8);
    for (int i = 0; i < 8; i++) tfd[4 + i] = (uint8_t)(a0 >> (8 * i));
    if (gesamt > IWL_FIRST_TB_SIZE) {
        uint32_t l1 = gesamt - IWL_FIRST_TB_SIZE;
        uint64_t a1 = dma_phys(sl) + IWL_FIRST_TB_SIZE;
        tfd[12] = (uint8_t)l1; tfd[13] = (uint8_t)(l1 >> 8);
        for (int i = 0; i < 8; i++) tfd[14 + i] = (uint8_t)(a1 >> (8 * i));
        ntb = 2;
    }
    tfd[0] = (uint8_t)ntb; tfd[1] = 0;
    __asm__ volatile("mfence" ::: "memory");
    k->tx_write = (idx + 1) % k->q_slots;
    w32(k->m, HBUS_TARG_WRPTR, k->tx_write);                          /* Queue 0 */
    *idx_aus = (uint16_t)idx;
    return 0;
}
/* Befehl senden und auf seine Antwort warten (Antwort landet in k->resp) */
static int hcmd(struct iwl_karte* k, uint8_t grp, uint8_t cmd, const void* daten, uint32_t len, int ms) {
    uint16_t idx;
    k->w_aktiv = 0; k->w_fertig = 0; k->resp_len = 0;
    k->w_cmd = cmd; k->w_grp = grp; k->w_notif = 0;
    k->w_idx = (uint16_t)k->tx_write;
    k->w_aktiv = 1;
    if (hcmd_stellen(k, grp, cmd, daten, len, &idx) != 0) { k->w_aktiv = 0; return -3; }
    int r = warte_fertig(k, ms);
    k->w_aktiv = 0;
    if (r != 0) k->cmd_fehler = ((uint32_t)grp << 8) | cmd;
    return r;
}
/* Auf eine Meldung ohne eigenen Befehl warten (Flag-gesteuert) */
static int warte_flag(struct iwl_karte* k, volatile int* flag, int ms) {
    for (int t = 0; t < ms; t++) {
        rx_abholen(k);
        if (*flag) return 0;
        uint32_t i = r32(k->m, CSR_INT);
        if (i == 0xFFFFFFFFu || (i & (INT_BIT_SW_ERR | INT_BIT_HW_ERR))) return -2;
        timer_busy_delay_ms(1);
    }
    rx_abholen(k);
    return *flag ? 0 : -1;
}

/* ---------- PNVM (nur Familie AX210 und neuer; iwl_pnvm_load) ---------- */
struct pn_stueck { const uint8_t* d; uint32_t len; };
/* Rueckgabe: Anzahl Stuecke, 0 = nichts Passendes */
static int pnvm_stuecke(const struct iwl_karte* k, struct pn_stueck* st, int max) {
    const uint8_t* d = k->pnvm; uint32_t len = k->pnvm_len;
    while (len >= 8) {
        uint32_t typ = le32p(d), tl = le32p(d + 4);
        len -= 8;
        if (tl > len) return 0;
        const uint8_t* pl = d + 8;
        uint32_t al = (tl + 3) & ~3u; if (al > len) al = len;
        d = pl + al; len -= al;
        if (typ != TLV_PNVM_SKU) continue;
        if (tl < 12) return 0;
        if (le32p(pl) != k->sku_id[0] || le32p(pl + 4) != k->sku_id[1] || le32p(pl + 8) != k->sku_id[2]) continue;
        /* passender SKU-Abschnitt: bis zum naechsten SKU-TLV lesen */
        int n = 0, hw = 0;
        const uint8_t* e = d; uint32_t el = len;
        while (el >= 8) {
            uint32_t t2 = le32p(e), l2 = le32p(e + 4);
            el -= 8;
            if (l2 > el) return 0;
            const uint8_t* p2 = e + 8;
            if (t2 == TLV_PNVM_SKU) break;
            if (t2 == TLV_HW_TYPE && l2 >= 4 && !hw) {
                uint32_t mt = le16p(p2), rf = le16p(p2 + 2);
                if (mt == (uint32_t)k->mac_typ && (rf == ((k->hw_rf_id >> 12) & 0xFFF) || k->hw_rf_id == 0)) hw = 1;
            } else if (t2 == TLV_SEC_RT && l2 >= 4) {
                if (le32p(p2) != 0xddddeeeeu && n < max) { st[n].d = p2 + 4; st[n].len = l2 - 4; n++; }
            }
            uint32_t a2 = (l2 + 3) & ~3u; if (a2 > el) a2 = el;
            e = p2 + a2; el -= a2;
        }
        if (hw && n) return n;
    }
    return 0;
}
/* Daten ins DRAM legen und der Karte ueber prph_scratch bekanntmachen */
static int pnvm_laden(struct iwl_karte* k) {
    struct pn_stueck st[64];
    if (!k->pnvm || k->pnvm_len == 0) return -1;
    int n = pnvm_stuecke(k, st, 64);
    if (n <= 0) return -2;
    if (k->frag_pnvm) {
        uint64_t* desc = (uint64_t*)dma_null(512, 64);
        if (!desc) return -3;
        uint32_t summe = 0;
        for (int i = 0; i < n; i++) {
            uint8_t* b = dma_null(st[i].len ? st[i].len : 4, 64);
            if (!b) return -3;
            memcpy(b, st[i].d, st[i].len);
            desc[i] = dma_phys(b);
            summe += st[i].len;
        }
        k->scratch->pnvm_base_addr = dma_phys(desc);
        k->scratch->pnvm_size = summe;
    } else {
        if (n != 2) return -2;
        uint32_t l = st[0].len + st[1].len;
        uint8_t* b = dma_null(l, 64);
        if (!b) return -3;
        memcpy(b, st[0].d, st[0].len);
        memcpy(b + st[0].len, st[1].d, st[1].len);
        k->scratch->pnvm_base_addr = dma_phys(b);
        k->scratch->pnvm_size = l;
    }
    __asm__ volatile("mfence" ::: "memory");
    return 0;
}

/* ---------- MAC-Adresse aus den CSR (iwl_set_hw_address_from_csr) ---------- */
static void mac_aus_csr(struct iwl_karte* k) {
    static const uint32_t basen[2] = { 0x388, 0x380 };     /* erst STRAP (OEM), dann OTP */
    for (int q = 0; q < 2; q++) {
        uint32_t a0 = r32(k->m, basen[q]), a1 = r32(k->m, basen[q] + 4);
        uint8_t m[6] = { (uint8_t)(a0 >> 24), (uint8_t)(a0 >> 16), (uint8_t)(a0 >> 8), (uint8_t)a0, (uint8_t)(a1 >> 8), (uint8_t)a1 };
        int null = 1, bc = 1;
        for (int i = 0; i < 6; i++) { if (m[i]) null = 0; if (m[i] != 0xFF) bc = 0; }
        memcpy(k->mac, m, 6);
        if (!null && !bc && !(m[0] & 1)) { k->mac_gueltig = 1; return; }
    }
    k->mac_gueltig = 0;
}

/* ---------- Context-Info ---------- */
static int ctxt_v1(struct iwl_karte* k) {
    struct ctxt_info_v1* ci = (struct ctxt_info_v1*)dma_null(sizeof(*ci), 256);
    if (!ci) return -1;
    ci->version = 0;
    ci->mac_id = (uint16_t)k->hw_rev;
    ci->size = (uint16_t)(sizeof(*ci) / 4);
    /* TFD_FORMAT_LONG | RB_CB_SIZE | RB_SIZE (4K) */
    ci->control_flags = 0x0100u | (ilog2u(IWL_NUM_RBD) << 4) | (4u << 9);
    ci->free_rbd_addr = dma_phys(k->rx_bd);
    ci->used_rbd_addr = dma_phys(k->rx_used);
    ci->status_wr_ptr = dma_phys((const void*)(uintptr_t)k->rx_stts);
    ci->cmd_queue_addr = dma_phys(k->tfds);
    ci->cmd_queue_size = (uint8_t)(ilog2u(k->q_slots) - 3);
    if (fw_abschnitte_dma(k, &ci->dram) != 0) return -2;
    k->ci1 = ci;
    return 0;
}
static int ctxt_v2(struct iwl_karte* k) {
    struct prph_scratch* ps = (struct prph_scratch*)dma_null(sizeof(*ps), 256);
    uint8_t* pi = dma_null(4096, 4096);
    struct ctxt_info_v2* ci = (struct ctxt_info_v2*)dma_null(sizeof(*ci), 256);
    if (!ps || !pi || !ci) return -1;
    ps->version = 0;
    ps->mac_id = (uint16_t)k->hw_rev;
    ps->size = (uint16_t)(sizeof(*ps) / 4);
    /* RB_SIZE_4K | MTR_MODE | MTR_FORMAT_256B */
    ps->control_flags = (1u << 16) | (1u << 17) | 0xC0000u;
    ps->free_rbd_addr = dma_phys(k->rx_bd);
    if (fw_abschnitte_dma(k, &ps->dram) != 0) return -2;
    ci->prph_info_base_addr = dma_phys(pi);
    ci->prph_scratch_base_addr = dma_phys(ps);
    /* ohne EXT_FSEQ: bis einschliesslich dram.common */
    ci->prph_scratch_size = (uint32_t)__builtin_offsetof(struct prph_scratch, fseq_img);
    ci->cr_head_idx_arr_base_addr = dma_phys((const void*)(uintptr_t)k->rx_stts);
    ci->tr_tail_idx_arr_base_addr = dma_phys(pi) + 2048;
    ci->cr_tail_idx_arr_base_addr = dma_phys(pi) + 3072;
    ci->mtr_base_addr = dma_phys(k->tfds);
    ci->mcr_base_addr = dma_phys(k->rx_used);
    ci->mtr_size = (uint16_t)(ilog2u(k->q_slots) - 3);
    ci->mcr_size = (uint16_t)ilog2u(IWL_NUM_RBD);
    k->ci2 = ci; k->scratch = ps; k->prph_info = pi;
    if (k->iml_len == 0) return -3;
    k->iml_dma = dma_null(k->iml_len, 4096);
    if (!k->iml_dma) return -4;
    memcpy(k->iml_dma, k->iml, k->iml_len);
    return 0;
}

/* ---------- Gesamtablauf ---------- */
static void diag_register(struct iwl_karte* k) {
    int p = 0; k->fw_diag[0] = 0;
    text_an(k->fw_diag, &p, sizeof(k->fw_diag), "INT "); hex_an(k->fw_diag, &p, sizeof(k->fw_diag), r32(k->m, CSR_INT), 8);
    text_an(k->fw_diag, &p, sizeof(k->fw_diag), " FH "); hex_an(k->fw_diag, &p, sizeof(k->fw_diag), r32(k->m, CSR_FH_INT_STATUS), 8);
    text_an(k->fw_diag, &p, sizeof(k->fw_diag), " GP "); hex_an(k->fw_diag, &p, sizeof(k->fw_diag), r32(k->m, CSR_GP_CNTRL), 8);
    text_an(k->fw_diag, &p, sizeof(k->fw_diag), " CPU1 "); hex_an(k->fw_diag, &p, sizeof(k->fw_diag), umac_lesen(k, UMAG_SB_CPU_1_STATUS), 8);
    text_an(k->fw_diag, &p, sizeof(k->fw_diag), " CPU2 "); hex_an(k->fw_diag, &p, sizeof(k->fw_diag), umac_lesen(k, UMAG_SB_CPU_2_STATUS), 8);
}

static int fw_starten(struct iwl_karte* k) {
    uint8_t* m = k->m;

    /* --- iwl_trans_pcie_start_hw --- */
    if (karte_uebernehmen(k) != 0) { status(k, "Karte laesst sich nicht uebernehmen."); return -1; }
    if (!k->v2) {                              /* clear_persistence_bit (Familie 22000) */
        uint32_t hpm = prph_lesen_ng(k, HPM_DEBUG);
        if (hpm != 0xFFFFFFFFu && (hpm & PERSISTENCE_BIT)) {
            if (prph_lesen_ng(k, PREG_PRPH_WPROT_22000) & PREG_WFPM_ACCESS) { status(k, "Persistence-Bit nicht loeschbar."); return -1; }
            prph_schreiben_ng(k, HPM_DEBUG, hpm & ~PERSISTENCE_BIT);
        }
    }
    if (sw_reset(k, 1) != 0) { status(k, "Zuruecksetzen der Karte fehlgeschlagen."); return -1; }
    if (!k->v2 && k->integriert) {             /* iwl_pcie_gen2_force_power_gating */
        if (takt_starten(k) != 0) { status(k, "Takt startet nicht (Power-Gating)."); return -1; }
        prph_schreiben(k, HPM_HIPM_GEN_CFG, prph_lesen(k, HPM_HIPM_GEN_CFG) | HPM_HIPM_FORCE_ACTIVE);
        timer_busy_delay_ms(1);
        prph_schreiben(k, HPM_HIPM_GEN_CFG, prph_lesen(k, HPM_HIPM_GEN_CFG) | HPM_HIPM_PG_EN | HPM_HIPM_SLP_EN);
        timer_busy_delay_ms(1);
        prph_schreiben(k, HPM_HIPM_GEN_CFG, prph_lesen(k, HPM_HIPM_GEN_CFG) & ~HPM_HIPM_FORCE_ACTIVE);
        if (sw_reset(k, 1) != 0) { status(k, "Zuruecksetzen nach Power-Gating fehlgeschlagen."); return -1; }
    }
    /* iwl_pcie_apm_init */
    set_bit(m, CSR_GIO_CHICKEN_BITS, GIO_CHICKEN_L1A_NO_L0S_RX);
    set_bit(m, CSR_DBG_HPET_MEM_REG, DBG_HPET_MEM_VAL);
    set_bit(m, CSR_HW_IF_CONFIG_REG, HW_IF_HAP_WAKE);
    set_bit(m, CSR_GIO_REG, GIO_L0S_DISABLED);
    if (takt_starten(k) != 0) { status(k, "Takt der Karte startet nicht."); return -1; }
    /* iwl_pcie_conf_msix_hw (ohne MSI-X: MSI-Modus einschalten) */
    umac_schreiben(k, UREG_CHICK, UREG_CHICK_MSI_ENABLE);

    /* --- iwl_trans_pcie_gen2_start_fw --- */
    if (karte_uebernehmen(k) != 0) { status(k, "Karte nicht mehr bereit."); return -1; }
    w32(m, CSR_INT, 0xFFFFFFFFu);
    w32(m, CSR_INT_MASK, 0);
    w32(m, CSR_UCODE_DRV_GP1_CLR, UCODE_SW_BIT_RFKILL);
    w32(m, CSR_UCODE_DRV_GP1_CLR, UCODE_GP1_CMD_BLOCKED);
    w32(m, CSR_INT, 0xFFFFFFFFu);

    /* iwl_pcie_gen2_nic_init */
    set_bit(m, CSR_GIO_CHICKEN_BITS, GIO_CHICKEN_L1A_NO_L0S_RX);
    set_bit(m, CSR_DBG_HPET_MEM_REG, DBG_HPET_MEM_VAL);
    set_bit(m, CSR_HW_IF_CONFIG_REG, HW_IF_HAP_WAKE);
    set_bit(m, CSR_GIO_REG, GIO_L0S_DISABLED);
    if (takt_starten(k) != 0) { status(k, "Takt startet nicht (nic_init)."); return -1; }
    if (!k->v2) {                              /* iwl_mvm_nic_config (nur Familie 22000) */
        uint32_t rt = (k->phy_config >> 0) & 3, rs = (k->phy_config >> 2) & 3, rd = (k->phy_config >> 4) & 3;
        uint32_t val = (k->hw_rev & HW_IF_MSK_MAC_STEP_DASH) | (rt << 10) | (rs << 14) | (rd << 12);
        uint32_t mask = HW_IF_MSK_MAC_STEP_DASH | HW_IF_MSK_PHY_TYPE | HW_IF_MSK_PHY_STEP | HW_IF_MSK_PHY_DASH |
                        HW_IF_BIT_RADIO_SI | HW_IF_BIT_MAC_SI | HW_IF_D3_DEBUG;
        w32(m, CSR_HW_IF_CONFIG_REG, (r32(m, CSR_HW_IF_CONFIG_REG) & ~mask) | (val & mask));
    }
    *(volatile uint8_t*)(m + CSR_INT_COALESCING) = 0x40;
    if (rx_anlegen(k) != 0) { status(k, "Kein DMA-Speicher fuer die Empfangs-Queue."); return -2; }
    if (cmdq_anlegen(k) != 0) { status(k, "Kein DMA-Speicher fuer die Befehls-Queue."); return -2; }
    set_bit(m, CSR_MAC_SHADOW_REG_CTRL, 0x800FFFFFu);

    /* Context-Info aufbauen und der Karte bekanntmachen */
    if (!k->v2) {
        int r = ctxt_v1(k);
        if (r) { status(k, r == -2 ? "Firmware-Abschnitte passen nicht." : "Kein DMA-Speicher fuer Context-Info."); return -2; }
        w32(m, CSR_INT_MASK, INT_BIT_ALIVE | INT_BIT_FH_RX);
        BAR();
        w64(m, CSR_CTXT_INFO_BA, dma_phys(k->ci1));
    } else {
        int r = ctxt_v2(k);
        if (r) { status(k, r == -3 ? "Firmware enthaelt kein IML." : r == -2 ? "Firmware-Abschnitte passen nicht." : "Kein DMA-Speicher fuer Context-Info."); return -2; }
        w32(m, CSR_INT_MASK, INT_BIT_ALIVE | INT_BIT_FH_RX);
        BAR();
        w64(m, CSR_CTXT_INFO_ADDR, dma_phys(k->ci2));
        w64(m, CSR_IML_DATA_ADDR, dma_phys(k->iml_dma));
        w32(m, CSR_IML_SIZE_ADDR, k->iml_len);
        set_bit(m, CSR_HW_IF_CONFIG_REG, 1u << 1);    /* CSR_CTXT_INFO_BOOT_CTRL: AUTO_FUNC_BOOT_ENA */
    }

    /* iwl_pcie_set_ltr */
    int keep_ram_busy = 0;
    {
        uint32_t ltr = 0x80000000u | (2u << 26) | (250u << 16) | 0x8000u | (2u << 10) | 250u;
        if (!k->integriert) {                  /* AX200, AX210: Wert ins CSR */
            w32(m, CSR_LTR_LONG_VAL_AD, ltr);
        } else if (!k->v2) {                   /* AX201 (Qu/QuZ): ueber die Peripherie */
            prph_schreiben(k, HPM_MAC_LTR_CSR, 0xF);
            prph_schreiben(k, HPM_UMAC_LTR, ltr);
        } else {                               /* AX211 (So/Ma): IML-Ursache loeschen, auf IML warten */
            w32(m, CSR_MSIX_HW_INT_CAUSES_AD, MSIX_CAUSE_IML);
            keep_ram_busy = 1;
        }
    }

    /* CPU starten */
    if (k->v2) umac_schreiben(k, UREG_CPU_INIT_RUN, 1);
    else prph_schreiben(k, UREG_CPU_INIT_RUN, 1);
    k->fw_stufe = 2;
    status(k, "Firmware wurde gestartet, warte auf ALIVE.");

    if (keep_ram_busy) {                       /* iwl_pcie_spin_for_iml */
        for (int t = 0; t < 100; t++) {
            if (r32(m, CSR_MSIX_HW_INT_CAUSES_AD) & MSIX_CAUSE_IML) break;
            (void)r32(m, CSR_LTR_LAST_MSG);
            timer_busy_delay_ms(1);
        }
    }

    /* Auf ALIVE warten (Interrupt-Bit, abgefragt) */
    int alive = 0;
    uint32_t inta = 0;
    for (int t = 0; t < 3000; t++) {
        inta = r32(m, CSR_INT);
        if (inta == 0xFFFFFFFFu) break;
        if (inta & (INT_BIT_SW_ERR | INT_BIT_HW_ERR)) break;
        if (inta & INT_BIT_ALIVE) { alive = 1; break; }
        timer_busy_delay_ms(1);
    }
    if (!alive) {
        diag_register(k);
        if (inta & INT_BIT_SW_ERR) status(k, "Firmware meldet einen Fehler (SW_ERR) vor ALIVE.");
        else if (inta & INT_BIT_HW_ERR) status(k, "Karte meldet einen Hardware-Fehler (HW_ERR).");
        else status(k, "Kein ALIVE innerhalb von 3 s.");
        return -3;
    }
    w32(m, CSR_INT, INT_BIT_ALIVE | INT_BIT_FH_RX);
    rx_fuellen(k);                             /* ab jetzt darf die Karte Pakete liefern */

    for (int t = 0; t < 2000 && k->alive_status == 0; t++) {
        rx_abholen(k);
        if (k->alive_status) break;
        if (r32(m, CSR_INT) & (INT_BIT_SW_ERR | INT_BIT_HW_ERR)) break;
        timer_busy_delay_ms(1);
    }
    if (k->alive_status != 0xCAFE) {
        diag_register(k);
        status(k, k->alive_status ? "ALIVE-Meldung mit Fehlerstatus." : "ALIVE-Interrupt, aber keine ALIVE-Meldung.");
        return -4;
    }
    k->fw_stufe = 3;
    status(k, "Firmware laeuft (ALIVE empfangen).");
    return 0;
}


/* ---------- Stufe 2a: Init-Ablauf nach ALIVE (iwl_run_unified_mvm_ucode) ---------- */
static int stufe2a(struct iwl_karte* k) {
    /* 1. PNVM (AX210-Familie, wenn die Firmware eine SKU-Kennung meldet) */
    if (k->v2 && (k->sku_id[0] | k->sku_id[1] | k->sku_id[2])) {
        k->gesehen_pnvm = 0;
        int r = pnvm_laden(k);
        k->pnvm_status = r == 0 ? 1 : 2;
        if (r == 0) k->pnvm_version = 0;
        umac_schreiben(k, UREG_DOORBELL_TO_ISR6, DOORBELL_PNVM);
        if (warte_flag(k, &k->gesehen_pnvm, 3000) != 0) {
            diag_register(k);
            status(k, k->pnvm_status == 1 ? "PNVM geladen, aber keine Bestaetigung." : "PNVM-Datei fehlt/passt nicht, keine Bestaetigung.");
            return -5;
        }
    }
    /* 2. INIT_EXTENDED_CFG: wir schicken nur NVM-Befehle */
    k->gesehen_init = 0;
    uint8_t zwei[4] = { 0x02, 0, 0, 0 };
    if (hcmd(k, 0x02, 0x03, zwei, 4, 2000) != 0) { diag_register(k); status(k, "INIT_EXTENDED_CFG ohne Antwort."); return -6; }
    /* 3. NVM_ACCESS_COMPLETE */
    uint8_t null4[4] = { 0, 0, 0, 0 };
    if (hcmd(k, 0x0C, 0x00, null4, 4, 2000) != 0) { diag_register(k); status(k, "NVM_ACCESS_COMPLETE ohne Antwort."); return -7; }
    /* 4. INIT_COMPLETE_NOTIF abwarten */
    if (warte_flag(k, &k->gesehen_init, 3000) != 0) { diag_register(k); status(k, "Kein INIT_COMPLETE von der Firmware."); return -8; }
    /* 5. NVM_GET_INFO */
    if (hcmd(k, 0x0C, 0x02, null4, 4, 2000) != 0) { diag_register(k); status(k, "NVM_GET_INFO ohne Antwort."); return -9; }
    if (k->resp_len >= 20) {
        k->nvm_da = 1;
        k->nvm_flags = le32p(k->resp);
        k->nvm_ver = le16p(k->resp + 4);
        k->nvm_board = k->resp[6]; k->nvm_nmac = k->resp[7];
        k->nvm_sku = le32p(k->resp + 8);
        k->nvm_tx = le32p(k->resp + 12); k->nvm_rx = le32p(k->resp + 16);
    }
    mac_aus_csr(k);
    k->fw_stufe = 4;
    status(k, k->mac_gueltig ? "Firmware initialisiert, NVM gelesen." : "Firmware initialisiert, aber keine gueltige MAC.");
    return 0;
}

/* Karte einordnen, Firmware-Datei suchen, wenn vorhanden starten */
static void stufe1(struct iwl_karte* k) {
    k->fw_stufe = 0; k->fw_text[0] = 0; k->fw_diag[0] = 0;
    if (!k->antwortet || !k->fw_pre[0]) { status(k, "Keine Firmware-Zuordnung moeglich."); return; }
    switch (k->mac_typ) {
    case MAC_QU: case MAC_CC: case MAC_QUZ:
        k->unterstuetzt = 1; k->v2 = 0; k->umac_off = 0; k->prph_mask = 0x000FFFFFu;
        k->integriert = k->mac_typ != MAC_CC;
        break;
    case MAC_SO: case MAC_SOF: case MAC_TY: case MAC_MA:
        k->unterstuetzt = 1; k->v2 = 1; k->umac_off = 0x300000u; k->prph_mask = 0x00FFFFFFu;
        k->integriert = k->mac_typ != MAC_TY;
        break;
    default:
        k->unterstuetzt = 0;
        status(k, "Diese Generation wird noch nicht unterstuetzt.");
        return;
    }
    for (unsigned i = 0; i < sizeof(g_fw_tab) / sizeof(g_fw_tab[0]); i++) {
        const char* a = g_fw_tab[i].pre; const char* b = k->fw_pre;
        while (*a && *a == *b) { a++; b++; }
        if (*a || *b) continue;
        k->fw = g_fw_tab[i].fw_start; k->fw_len = (uint32_t)(g_fw_tab[i].fw_end - g_fw_tab[i].fw_start);
        k->pnvm = g_fw_tab[i].pnvm_start; k->pnvm_len = k->pnvm ? (uint32_t)(g_fw_tab[i].pnvm_end - g_fw_tab[i].pnvm_start) : 0;
        break;
    }
    if (k->fw_len == 0) { status(k, "Firmware-Datei nicht eingebunden."); return; }
    int r = fw_parsen(k);
    if (r != 0) { status(k, "Firmware-Datei hat kein gueltiges Format."); return; }
    k->fw_stufe = 1;
    if (fw_starten(k) == 0) stufe2a(k);
}

int iwlwifi_init(void) {
    g_anzahl = 0;
    int gefunden = 0;
    for (int i = 0; i < pci_geraete_anzahl(); i++) {
        struct pci_device* d = pci_geraet_get(i);
        if (!d || d->vendor_id != 0x8086 || d->class_code != 0x02 || d->subclass != 0x80) continue;
        gefunden++;
        pci_beanspruchen(d);
        if (g_anzahl >= MAX_KARTEN) continue;

        struct iwl_karte* k = &g_k[g_anzahl];
        memset(k, 0, sizeof(*k));
        k->dev_id = d->device_id;
        k->revision = d->revision;
        k->subsys_vendor = pci_read16(d->bus, d->device, d->function, 0x2C);
        k->subsys_dev = pci_read16(d->bus, d->device, d->function, 0x2E);
        k->familie = "unbekannte Generation";

        uint64_t phys = pci_bar_mmio_adresse(d, 0);
        if (phys == 0) { g_anzahl++; continue; }
        {
            uint16_t cmd = pci_read16(d->bus, d->device, d->function, 0x04);
            /* Bus-Master + Speicher an, INTx aus (Abfragebetrieb, kein Interrupt-Handler) */
            pci_write16(d->bus, d->device, d->function, 0x04, (uint16_t)(cmd | 0x0406));
        }
        mmio_mappen(phys, 0x4000);
        uint8_t* m = (uint8_t*)(uintptr_t)phys;
        k->m = m;

        k->hw_rev = r32(m, CSR_HW_REV);
        if (k->hw_rev == 0xFFFFFFFFu) { g_anzahl++; continue; }   /* Karte antwortet nicht */
        k->antwortet = 1;
        k->mac_typ = (int)((k->hw_rev >> 4) & 0xFFF);
        k->hw_rev_step = (int)(k->hw_rev & 0xF);   /* ab Familie 8000: Bits 3..0 */
        k->familie = familie_text(k->mac_typ);

        if (k->mac_typ >= MAC_PU) {
            /* Karte uebernehmen und Takt starten, danach ist die RF-Kennung lesbar
             * (Linux: iwl_pcie_prepare_card_hw + iwl_trans_activate_nic). */
            k->bereit = karte_vorbereiten(m) == 0;
            if (k->bereit) {
                int bz = k->mac_typ >= MAC_BZ;
                if (bz) set_bit(m, CSR_GP_CNTRL, GP_BZ_MAC_ACCESS_REQ | GP_MAC_INIT);
                else set_bit(m, CSR_GP_CNTRL, GP_INIT_DONE);
                k->aktiviert = poll_bits(m, CSR_GP_CNTRL, bz ? GP_MAC_STATUS : GP_MAC_CLOCK_READY, 25) == 0;
                k->hw_rf_id = r32(m, CSR_HW_RF_ID);
                if (bz) clr_bit(m, CSR_GP_CNTRL, GP_MAC_INIT);
                else clr_bit(m, CSR_GP_CNTRL, GP_INIT_DONE);
            } else {
                k->hw_rf_id = r32(m, CSR_HW_RF_ID);
            }
            firmware_namen_bilden(k);
        }
        stufe1(k);

        serial_debug_print("[iwlwifi] Karte 8086:"); serial_debug_put_hex(k->dev_id, 4);
        serial_debug_print(" HW_REV="); serial_debug_put_hex(k->hw_rev, 8);
        serial_debug_print(" RF_ID="); serial_debug_put_hex(k->hw_rf_id, 8);
        serial_debug_print(" bereit="); serial_debug_put_hex((uint32_t)k->bereit, 1);
        serial_debug_print(" Firmware="); serial_debug_print(k->fw_pre[0] ? k->fw_pre : "(unbekannt)");
        serial_debug_print("\n");
        g_anzahl++;
    }

    if (gefunden > 0) {
        char info[48]; int p = 0;
        const struct iwl_karte* k = &g_k[0];
        int st = TR_KEIN_TREIBER;
        if (k->fw_stufe >= 4) { text_an(info, &p, sizeof(info), "Intel-WLAN: Firmware bereit, noch kein WLAN"); st = TR_LAEUFT; }
        else if (k->fw_stufe == 3) { text_an(info, &p, sizeof(info), "Intel-WLAN: Firmware-Init fehlgeschlagen"); st = TR_FEHLER; }
        else if (k->fw_stufe == 2) { text_an(info, &p, sizeof(info), "Intel-WLAN: Firmware-Start fehlgeschlagen"); st = TR_FEHLER; }
        else {
            text_an(info, &p, sizeof(info), "Intel-WLAN: noch ohne Treiber");
            if (k->fw_pre[0]) {
                text_an(info, &p, sizeof(info), " (");
                text_an(info, &p, sizeof(info), k->fw_pre + 8);   /* ohne "iwlwifi-" */
                text_an(info, &p, sizeof(info), ")");
            }
        }
        treiber_eintragen("iwlwifi", "0.3", info, st, TK_NETZWERKADAPTER);
    }
    return gefunden;
}

int iwlwifi_anzahl(void) { return g_anzahl; }

static void hex_an(char* b, int* p, int max, uint32_t v, int stellen) {
    static const char h[] = "0123456789ABCDEF";
    for (int i = stellen - 1; i >= 0 && *p < max - 1; i--) b[(*p)++] = h[(v >> (i * 4)) & 0xF];
    b[*p] = 0;
}

int iwlwifi_zeile(int n, char* buf, int max) {
    if (g_anzahl == 0 || n < 0 || n > 7) return 0;
    const struct iwl_karte* k = &g_k[0];
    int p = 0;
    buf[0] = 0;
    switch (n) {
    case 0:
        text_an(buf, &p, max, "Intel-WLAN 8086:"); hex_an(buf, &p, max, k->dev_id, 4);
        text_an(buf, &p, max, "  Subsystem "); hex_an(buf, &p, max, k->subsys_vendor, 4);
        text_an(buf, &p, max, ":"); hex_an(buf, &p, max, k->subsys_dev, 4);
        break;
    case 1:
        if (!k->antwortet) { text_an(buf, &p, max, "Die Karte antwortet nicht (Register lesen 0xFFFFFFFF)."); break; }
        text_an(buf, &p, max, "Generation: "); text_an(buf, &p, max, k->familie);
        text_an(buf, &p, max, "   HW_REV "); hex_an(buf, &p, max, k->hw_rev, 8);
        text_an(buf, &p, max, "   RF_ID "); hex_an(buf, &p, max, k->hw_rf_id, 8);
        break;
    case 2:
        if (k->fw_pre[0]) {
            text_an(buf, &p, max, "Passende Firmware: ");
            text_an(buf, &p, max, k->fw_pre);
            text_an(buf, &p, max, "-<Version>.ucode");
        } else if (k->antwortet) {
            text_an(buf, &p, max, "Passende Firmware: aus den Kennungen nicht ableitbar.");
        } else return 0;
        break;
    case 3:
        if (!k->unterstuetzt) return 0;
        text_an(buf, &p, max, "Firmware-Datei: ");
        if (k->fw_len == 0) text_an(buf, &p, max, "nicht eingebunden");
        else {
            hex_an(buf, &p, max, k->fw_len, 8); text_an(buf, &p, max, " Bytes, Version ");
            hex_an(buf, &p, max, k->ucode_ver, 8);
        }
        break;
    case 4:
        if (!k->fw_text[0]) return 0;
        text_an(buf, &p, max, "Firmware: "); text_an(buf, &p, max, k->fw_text);
        break;
    case 5:
        if (!k->fw_diag[0]) return 0;
        text_an(buf, &p, max, k->fw_diag);
        break;
    case 6:
        if (k->fw_stufe < 3) return 0;
        if (k->mac_gueltig) {
            text_an(buf, &p, max, "MAC-Adresse: ");
            for (int i = 0; i < 6; i++) { hex_an(buf, &p, max, k->mac[i], 2); if (i < 5) text_an(buf, &p, max, ":"); }
        } else text_an(buf, &p, max, "MAC-Adresse: nicht lesbar");
        if (k->v2 && (k->sku_id[0] | k->sku_id[1] | k->sku_id[2]))
            text_an(buf, &p, max, k->pnvm_status == 1 ? "   PNVM geladen" : k->pnvm_status == 2 ? "   PNVM fehlt" : "");
        break;
    case 7:
        if (!k->nvm_da) {
            if (k->cmd_fehler) { text_an(buf, &p, max, "Letzter Befehl ohne Antwort: "); hex_an(buf, &p, max, k->cmd_fehler, 4); break; }
            return 0;
        }
        text_an(buf, &p, max, "NVM-Version "); hex_an(buf, &p, max, k->nvm_ver, 4);
        text_an(buf, &p, max, "  SKU "); hex_an(buf, &p, max, k->nvm_sku, 4);
        text_an(buf, &p, max, "  TX/RX-Antennen "); hex_an(buf, &p, max, k->nvm_tx, 1);
        text_an(buf, &p, max, "/"); hex_an(buf, &p, max, k->nvm_rx, 1);
        text_an(buf, &p, max, (k->nvm_sku & 1) ? "  2,4G" : ""); text_an(buf, &p, max, (k->nvm_sku & 2) ? "  5G" : "");
        text_an(buf, &p, max, (k->nvm_sku & 0x10) ? "  WiFi6" : "");
        break;
    }
    return 1;
}
