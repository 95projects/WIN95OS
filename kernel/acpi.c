/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "acpi.h"
#include "power.h"
#include "pci.h"

/*
 * ACPI-Tabellen lesen, um die Shutdown-Ports zu finden.
 *
 * Alle Adressen sind physisch. Der Bootloader hat die ersten 4 GB
 * identisch gemappt (Identity Map), deshalb koennen wir physische
 * Adressen hier direkt als Zeiger verwenden.
 */

/* ── Tabellen-Strukturen (gepackt, wie in der Spezifikation) ── */

struct rsdp_v1 {
    char     signature[8];      /* "RSD PTR " */
    uint8_t  checksum;
    char     oem_id[6];
    uint8_t  revision;          /* 0 = ACPI 1.0, 2 = ACPI 2.0+ */
    uint32_t rsdt_address;
} __attribute__((packed));

struct rsdp_v2 {
    struct rsdp_v1 v1;
    uint32_t length;
    uint64_t xsdt_address;
    uint8_t  extended_checksum;
    uint8_t  reserved[3];
} __attribute__((packed));

struct sdt_header {
    char     signature[4];
    uint32_t length;
    uint8_t  revision;
    uint8_t  checksum;
    char     oem_id[6];
    char     oem_table_id[8];
    uint32_t oem_revision;
    uint32_t creator_id;
    uint32_t creator_revision;
} __attribute__((packed));

/* Generic Address Structure — ACPI 2.0 Adressbeschreibung */
struct acpi_gas {
    uint8_t  address_space;
    uint8_t  bit_width;
    uint8_t  bit_offset;
    uint8_t  access_size;
    uint64_t address;
} __attribute__((packed));

struct fadt {
    struct sdt_header header;
    uint32_t firmware_ctrl;
    uint32_t dsdt;                  /* 32-Bit DSDT-Adresse */
    uint8_t  reserved;
    uint8_t  preferred_pm_profile;
    uint16_t sci_interrupt;
    uint32_t smi_command_port;
    uint8_t  acpi_enable;
    uint8_t  acpi_disable;
    uint8_t  s4bios_req;
    uint8_t  pstate_control;
    uint32_t pm1a_event_block;
    uint32_t pm1b_event_block;
    uint32_t pm1a_control_block;    /* ← das brauchen wir */
    uint32_t pm1b_control_block;    /* ← und das */
    uint32_t pm2_control_block;
    uint32_t pm_timer_block;
    uint32_t gpe0_block;
    uint32_t gpe1_block;
    uint8_t  pm1_event_length;
    uint8_t  pm1_control_length;
    uint8_t  pm2_control_length;
    uint8_t  pm_timer_length;
    uint8_t  gpe0_length;
    uint8_t  gpe1_length;
    uint8_t  gpe1_base;
    uint8_t  cstate_control;
    uint16_t worst_c2_latency;
    uint16_t worst_c3_latency;
    uint16_t flush_size;
    uint16_t flush_stride;
    uint8_t  duty_offset;
    uint8_t  duty_width;
    uint8_t  day_alarm;
    uint8_t  month_alarm;
    uint8_t  century;
    uint16_t boot_arch_flags;
    uint8_t  reserved2;
    uint32_t flags;
    struct acpi_gas reset_reg;
    uint8_t  reset_value;
    uint8_t  reserved3[3];
    uint64_t x_firmware_control;
    uint64_t x_dsdt;                /* 64-Bit DSDT (ACPI 2.0+) */
    struct acpi_gas x_pm1a_event_block;
    struct acpi_gas x_pm1b_event_block;
    struct acpi_gas x_pm1a_control_block;
    struct acpi_gas x_pm1b_control_block;
} __attribute__((packed));

/* ── Ergebnisse ── */

static uint32_t pm1a_ctrl = 0;
static uint32_t pm1b_ctrl = 0;
static uint16_t slp_typa  = 0;
static uint16_t slp_typb  = 0;
static uint32_t g_pm1a_evt = 0, g_fadt_flags = 0, g_smi_cmd = 0;
static uint8_t  g_pm1_evt_len = 0, g_acpi_enable = 0;
/* Ruhezustand (S3): SLP_TYP aus \_S3_, FACS-Adresse, PM1b-Ereignisblock (s3.c) */
static uint16_t g_s3_typa = 0, g_s3_typb = 0;
static int      g_s3_da = 0;
static uint64_t g_facs = 0;
static uint32_t g_pm1b_evt = 0;
static const char* status = "nicht initialisiert";
static char oem_id[8] = "";        /* Herstellerkennung aus der RSDP */

/* Gemerkter XSDT/RSDT-Stand aus acpi_init() — fuer acpi_find_table(),
 * damit ein zweiter Aufrufer (apic.c) nicht selbst nochmal RSDP lesen
 * und die Pruefsummen nachrechnen muss. 0 = acpi_init() ist nie so
 * weit gekommen. */
static uint64_t gemerkter_sdt_addr = 0;
static int gemerkter_use_xsdt = 0;

/* Gemerkte DSDT-Adresse — fuer akku.c (sucht selbst nach der
 * Batterie-OperationRegion im AML, siehe dort). Anders als bei
 * acpi_find_table() gibt es hier keinen XSDT/RSDT-Eintrag zu finden
 * (das DSDT wird ausschliesslich ueber die FADT referenziert), daher
 * ein eigener gemerkter Wert statt find_table()-Wiederverwendung. */
static uint64_t gemerkte_dsdt_addr = 0;

uint64_t acpi_get_dsdt(void) { return gemerkte_dsdt_addr; }

const char* acpi_oem_id(void) { return oem_id; }

uint32_t acpi_get_pm1a_ctrl(void) { return pm1a_ctrl; }
void acpi_get_pm1_ereignis(uint32_t* evt_port, int* evt_len, uint32_t* fadt_flags, uint32_t* smi_port, uint8_t* acpi_enable_wert) {
    *evt_port = g_pm1a_evt; *evt_len = g_pm1_evt_len; *fadt_flags = g_fadt_flags;
    *smi_port = g_smi_cmd; *acpi_enable_wert = g_acpi_enable;
}
uint32_t acpi_get_pm1b_ctrl(void) { return pm1b_ctrl; }
uint16_t acpi_get_slp_typa(void)  { return slp_typa; }
uint16_t acpi_get_slp_typb(void)  { return slp_typb; }
const char* acpi_status_text(void) { return status; }

/* ── Hilfsfunktionen ── */

static int sig_equals(const char* a, const char* b, int len) {
    for (int i = 0; i < len; i++) {
        if (a[i] != b[i]) return 0;
    }
    return 1;
}

/* Pruefsumme: Summe aller Bytes muss 0 ergeben */
static int checksum_ok(const void* table, uint32_t length) {
    const uint8_t* p = (const uint8_t*)table;
    uint8_t sum = 0;
    for (uint32_t i = 0; i < length; i++) sum += p[i];
    return sum == 0;
}

/*
 * Das \_S5_-Paket im DSDT suchen.
 *
 * Im AML-Bytecode steht der Soft-Off-Zustand als benanntes Paket.
 * Wir suchen die Signatur "_S5_" und lesen danach die ersten beiden
 * Werte aus dem Paket — das sind SLP_TYPa und SLP_TYPb.
 *
 * Das ist die pragmatische Variante ohne vollstaendigen AML-Interpreter.
 * Sie funktioniert auf der grossen Mehrheit realer Systeme.
 */
static int parse_dsdt_s5(uint64_t dsdt_addr) {
    if (!dsdt_addr) return 0;

    struct sdt_header* dsdt = (struct sdt_header*)dsdt_addr;
    if (!sig_equals(dsdt->signature, "DSDT", 4)) return 0;

    uint8_t* aml = (uint8_t*)(dsdt_addr + sizeof(struct sdt_header));
    uint32_t aml_len = dsdt->length - sizeof(struct sdt_header);

    for (uint32_t i = 0; i + 8 < aml_len; i++) {
        if (!(aml[i] == '_' && aml[i+1] == 'S' &&
              aml[i+2] == '5' && aml[i+3] == '_')) {
            continue;
        }
        /* Nov 2026: nur eine echte Definition "Name (_S5, ...)" zaehlt: davor steht NameOp (0x08), ggf. mit
         * Wurzelzeichen ("\_S5_"). Eine blosse Erwaehnung (z. B. in einer Methode) wird uebersprungen. */
        if (!(i >= 1 && aml[i-1] == 0x08) && !(i >= 2 && aml[i-1] == '\\' && aml[i-2] == 0x08)) continue;

        /* Nach dem Namen folgt: PackageOp (0x12), PkgLength,
         * NumElements, dann die Elemente. Wir ueberspringen bis
         * zum ersten Datenbyte. */
        uint32_t p = i + 4;

        if (p < aml_len && aml[p] == 0x12) {
            p++;                       /* PackageOp */

            /* PkgLength: die oberen 2 Bits des ersten Bytes geben an,
             * wie viele Folgebytes dazugehoeren. */
            if (p >= aml_len) return 0;
            uint8_t lead = aml[p];
            p += 1 + ((lead >> 6) & 0x03);

            if (p >= aml_len) return 0;
            p++;                       /* NumElements */

            /* Element 1: SLP_TYPa */
            if (p >= aml_len) return 0;
            if (aml[p] == 0x0A) p++;   /* BytePrefix */
            else if (aml[p] == 0x0B) { if (p + 2 >= aml_len) return 0; slp_typa = (uint16_t)(aml[p+1] | (aml[p+2] << 8)); p += 3; goto second; }   /* WordPrefix */
            else if (aml[p] == 0x00) { slp_typa = 0; p++; goto second; }
            else if (aml[p] == 0x01) { slp_typa = 1; p++; goto second; }
            else if (aml[p] != 0x0A) continue;   /* unbekannte Kodierung: naechste Fundstelle */
            if (p >= aml_len) return 0;
            slp_typa = aml[p++];

        second:
            /* Element 2: SLP_TYPb */
            if (p >= aml_len) return 0;
            if (aml[p] == 0x0A) p++;
            else if (aml[p] == 0x0B) { if (p + 2 >= aml_len) return 0; slp_typb = (uint16_t)(aml[p+1] | (aml[p+2] << 8)); return 1; }
            else if (aml[p] == 0x00) { slp_typb = 0; return 1; }
            else if (aml[p] == 0x01) { slp_typb = 1; return 1; }
            if (p >= aml_len) return 0;
            slp_typb = aml[p];

            return 1;
        }
    }

    return 0;
}

/*
 * Wie parse_dsdt_s5(), aber fuer einen beliebigen Schlafzustand (\_S3_).
 * Liest die ersten beiden Paketelemente (SLP_TYPa/b). Gibt 1 zurueck,
 * wenn das Paket gefunden und lesbar war.
 */
static int parse_dsdt_sx(uint64_t dsdt_addr, const char* name, uint16_t* typa, uint16_t* typb) {
    if (!dsdt_addr) return 0;
    struct sdt_header* dsdt = (struct sdt_header*)dsdt_addr;
    if (!sig_equals(dsdt->signature, "DSDT", 4)) return 0;
    uint8_t* aml = (uint8_t*)(dsdt_addr + sizeof(struct sdt_header));
    uint32_t aml_len = dsdt->length - sizeof(struct sdt_header);

    for (uint32_t i = 0; i + 12 < aml_len; i++) {
        if (!(aml[i] == (uint8_t)name[0] && aml[i+1] == (uint8_t)name[1] &&
              aml[i+2] == (uint8_t)name[2] && aml[i+3] == (uint8_t)name[3])) continue;
        uint32_t p = i + 4;
        if (aml[p] != 0x12) continue;          /* kein Package direkt dahinter (z.B. nur eine Erwaehnung) */
        p++;
        p += 1 + ((aml[p] >> 6) & 0x03);       /* PkgLength */
        p++;                                   /* NumElements */
        uint16_t w[2];
        for (int k = 0; k < 2; k++) {
            if (p >= aml_len) return 0;
            if (aml[p] == 0x0A)      { if (p + 1 >= aml_len) return 0; w[k] = aml[p+1]; p += 2; }
            else if (aml[p] == 0x00) { w[k] = 0; p++; }
            else if (aml[p] == 0x01) { w[k] = 1; p++; }
            else return 0;
        }
        *typa = w[0]; *typb = w[1];
        return 1;
    }
    return 0;
}

int acpi_s3_info(uint16_t* typa, uint16_t* typb, uint64_t* facs, uint32_t* pm1a_evt, uint32_t* pm1b_evt) {
    if (!g_s3_da || !g_facs) return 0;
    *typa = g_s3_typa; *typb = g_s3_typb; *facs = g_facs;
    *pm1a_evt = g_pm1a_evt; *pm1b_evt = g_pm1b_evt;
    return 1;
}

/* Eine Tabelle anhand ihrer Signatur in XSDT/RSDT finden */
static struct sdt_header* find_table(uint64_t sdt_addr, int use_xsdt,
                                     const char* signature) {
    struct sdt_header* sdt = (struct sdt_header*)sdt_addr;

    uint32_t entry_size = use_xsdt ? 8 : 4;
    uint32_t count = (sdt->length - sizeof(struct sdt_header)) / entry_size;
    uint8_t* entries = (uint8_t*)(sdt_addr + sizeof(struct sdt_header));

    for (uint32_t i = 0; i < count; i++) {
        uint64_t addr;
        if (use_xsdt) {
            /* 64-Bit-Eintraege koennen unaligned liegen — byteweise lesen */
            addr = 0;
            for (int b = 0; b < 8; b++) {
                addr |= ((uint64_t)entries[i * 8 + b]) << (b * 8);
            }
        } else {
            addr = 0;
            for (int b = 0; b < 4; b++) {
                addr |= ((uint32_t)entries[i * 4 + b]) << (b * 8);
            }
        }

        if (!addr) continue;

        struct sdt_header* h = (struct sdt_header*)addr;
        if (sig_equals(h->signature, signature, 4)) return h;
    }

    return 0;
}

uint64_t acpi_find_table(const char* signature) {
    if (!gemerkter_sdt_addr) return 0;
    struct sdt_header* h = find_table(gemerkter_sdt_addr, gemerkter_use_xsdt, signature);
    return h ? (uint64_t)(uintptr_t)h : 0;
}

/* Anders als find_table() (erster Treffer) — ALLE Tabellen mit dieser
 * Signatur sammeln. Gebraucht fuer SSDT: ein System kann mehrere
 * SSDTs haben (typischerweise eine pro Plattform-Subsystem), das
 * I2C-HID-Geraet kann in JEDER davon stehen (siehe i2c_hid_touchpad.c).
 * Fuellt ergebnisse[] (Kapazitaet max), gibt die tatsaechliche Anzahl
 * zurueck. 0, wenn acpi_init() nie erfolgreich lief. */
int acpi_alle_tabellen_sammeln(const char* signature, uint64_t* ergebnisse, int max) {
    if (!gemerkter_sdt_addr || max <= 0) return 0;

    struct sdt_header* sdt = (struct sdt_header*)gemerkter_sdt_addr;
    uint32_t entry_size = gemerkter_use_xsdt ? 8 : 4;
    uint32_t count = (sdt->length - sizeof(struct sdt_header)) / entry_size;
    uint8_t* entries = (uint8_t*)(gemerkter_sdt_addr + sizeof(struct sdt_header));

    int gefunden = 0;
    for (uint32_t i = 0; i < count && gefunden < max; i++) {
        uint64_t addr;
        if (gemerkter_use_xsdt) {
            addr = 0;
            for (int b = 0; b < 8; b++) addr |= ((uint64_t)entries[i * 8 + b]) << (b * 8);
        } else {
            addr = 0;
            for (int b = 0; b < 4; b++) addr |= ((uint32_t)entries[i * 4 + b]) << (b * 8);
        }
        if (!addr) continue;

        struct sdt_header* h = (struct sdt_header*)addr;
        if (sig_equals(h->signature, signature, 4)) {
            ergebnisse[gefunden++] = addr;
        }
    }

    return gefunden;
}

int acpi_init(uint64_t rsdp_addr) {
    pm1a_ctrl = pm1b_ctrl = 0;
    slp_typa = slp_typb = 0;

    if (!rsdp_addr) {
        status = "keine RSDP vom Bootloader";
        return 0;
    }

    struct rsdp_v1* rsdp = (struct rsdp_v1*)rsdp_addr;

    if (!sig_equals(rsdp->signature, "RSD PTR ", 8)) {
        status = "RSDP-Signatur falsch";
        return 0;
    }
    if (!checksum_ok(rsdp, sizeof(struct rsdp_v1))) {
        status = "RSDP-Pruefsumme falsch";
        return 0;
    }

    /* Herstellerkennung merken — sie verraet die Umgebung.
     * VirtualBox schreibt hier "VBOX", QEMU "BOCHS", echte
     * Boards den Namen ihres Herstellers. Nuetzlich, weil
     * VirtualBox das Hypervisor-Bit in CPUID standardmaessig
     * nicht setzt. */
    for (int i = 0; i < 6; i++) oem_id[i] = rsdp->oem_id[i];
    oem_id[6] = 0;

    /* Nachlaufende Leerzeichen entfernen */
    for (int i = 5; i >= 0; i--) {
        if (oem_id[i] == ' ') oem_id[i] = 0;
        else break;
    }

    /* XSDT bevorzugen (ACPI 2.0+), sonst RSDT */
    uint64_t sdt_addr = 0;
    int use_xsdt = 0;

    if (rsdp->revision >= 2) {
        struct rsdp_v2* rsdp2 = (struct rsdp_v2*)rsdp_addr;
        if (rsdp2->xsdt_address) {
            sdt_addr = rsdp2->xsdt_address;
            use_xsdt = 1;
        }
    }
    if (!sdt_addr) {
        sdt_addr = rsdp->rsdt_address;
        use_xsdt = 0;
    }
    if (!sdt_addr) {
        status = "weder XSDT noch RSDT";
        return 0;
    }

    gemerkter_sdt_addr = sdt_addr;
    gemerkter_use_xsdt = use_xsdt;

    /* FADT suchen — Signatur ist "FACP" (historisch bedingt) */
    struct fadt* fadt = (struct fadt*)find_table(sdt_addr, use_xsdt, "FACP");
    if (!fadt) {
        status = "FADT nicht gefunden";
        return 0;
    }

    /* Fuer energie.c: PM1-Ereignisblock (Netzschalter-Statusbit), FADT-Flags, ACPI-Aktivierung */
    g_pm1a_evt = fadt->pm1a_event_block;
    if (!g_pm1a_evt && fadt->header.length >= sizeof(struct fadt)) g_pm1a_evt = (uint32_t)fadt->x_pm1a_event_block.address;
    g_pm1_evt_len = fadt->pm1_event_length;
    g_fadt_flags = fadt->flags;
    g_smi_cmd = fadt->smi_command_port;
    g_acpi_enable = fadt->acpi_enable;
    g_pm1b_evt = fadt->pm1b_event_block;
    g_facs = fadt->firmware_ctrl;
    if (!g_facs && fadt->header.length >= sizeof(struct fadt)) g_facs = fadt->x_firmware_control;

    /* PM1-Control-Ports: 64-Bit-Variante bevorzugen */
    if (fadt->header.length >= sizeof(struct fadt) &&
        fadt->x_pm1a_control_block.address) {
        pm1a_ctrl = (uint32_t)fadt->x_pm1a_control_block.address;
        pm1b_ctrl = (uint32_t)fadt->x_pm1b_control_block.address;
    } else {
        pm1a_ctrl = fadt->pm1a_control_block;
        pm1b_ctrl = fadt->pm1b_control_block;
    }

    if (!pm1a_ctrl) {
        status = "kein PM1a-Control-Port";
        return 0;
    }

    /* DSDT: 64-Bit-Adresse bevorzugen */
    uint64_t dsdt_addr = 0;
    if (fadt->header.length >= sizeof(struct fadt) && fadt->x_dsdt) {
        dsdt_addr = fadt->x_dsdt;
    } else {
        dsdt_addr = fadt->dsdt;
    }
    gemerkte_dsdt_addr = dsdt_addr;
    g_s3_da = parse_dsdt_sx(dsdt_addr, "_S3_", &g_s3_typa, &g_s3_typb);

    {
        int reset_ok = fadt->header.length >= 129 && (fadt->flags & (1u << 10));
        power_set_acpi_zusatz(g_pm1a_evt, g_pm1b_evt, g_pm1_evt_len, fadt->gpe0_block, fadt->gpe0_length,
                              reset_ok, fadt->reset_reg.address_space, fadt->reset_reg.address, fadt->reset_value);
    }

    if (!parse_dsdt_s5(dsdt_addr)) {
        /* Ohne \_S5_ kein sauberer Shutdown. Die Ports geben wir
         * trotzdem weiter — mit SLP_TYP 5, dem ueblichen Wert.
         * Das klappt auf vielen Systemen, ist aber geraten. */
        /* Nov 2026: Intel-Chipsaetze nehmen fuer S5 den Wert 7 (5 waere dort S3 = Bereitschaft!), AMD 5. */
        uint16_t hersteller = pci_read16(0, 0, 0, 0);
        slp_typa = hersteller == 0x8086 ? 7 : 5;
        slp_typb = slp_typa;
        power_set_acpi(pm1a_ctrl, pm1b_ctrl, slp_typa, slp_typb);
        status = "FADT ok, _S5_ nicht lesbar (SLP_TYP geraten)";
        return 0;
    }

    power_set_acpi(pm1a_ctrl, pm1b_ctrl, slp_typa, slp_typb);
    status = "vollstaendig (FADT + _S5_)";
    return 1;
}
