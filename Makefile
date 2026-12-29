# ═══════════════════════════════════════════════════════════════
# Win95OS — Makefile
#
# Baut:
#   1. UEFI-Bootloader (boot/bootx64.c → BOOTX64.EFI)
#   2. Kernel (kernel/*.c + kernel/*.asm → kernel.bin)
#   3. FAT32-Disk-Image mit EFI System Partition
#
# Verwendung:
#   make          — Alles bauen
#   make run      — In QEMU starten
#   make debug    — Mit GDB-Debugging starten
#   make clean    — Aufräumen
# ═══════════════════════════════════════════════════════════════

# ─── Toolchain ───
CC      = gcc -Wno-error=implicit-function-declaration -Wno-error=implicit-int -Wno-error=int-conversion -Wno-error=incompatible-pointer-types
AS      = nasm
LD      = ld

# Debian: sfdisk/mkfs.fat liegen in /usr/sbin, das fehlt im Pfad normaler Benutzer
export PATH := $(PATH):/usr/sbin:/sbin

# GNU-EFI Pfade (anpassen falls nötig)
EFI_INC    = /usr/include/efi
EFI_INC_X86 = /usr/include/efi/x86_64
EFI_LIB    = /usr/lib
EFI_CRT    = /usr/lib/crt0-efi-x86_64.o
EFI_LDS    = /usr/lib/elf_x86_64_efi.lds

# Feste gnu-efi-Kopie im Projekt (tools/gnu-efi, Version 3.0.15) bevorzugen:
# neuere gnu-efi (Debian 13) erzeugten Boot-Programme, die auf echter Hardware
# nur einen schwarzen Bildschirm zeigten. "make EFI_EIGEN=0" nimmt die System-Version.
EFI_EIGEN ?= 1
ifeq ($(EFI_EIGEN),1)
ifneq ($(wildcard tools/gnu-efi/lib/crt0-efi-x86_64.o),)
  EFI_INC     = tools/gnu-efi/include
  EFI_INC_X86 = tools/gnu-efi/include/x86_64
  EFI_LIB     = tools/gnu-efi/lib
  EFI_CRT     = tools/gnu-efi/lib/crt0-efi-x86_64.o
  EFI_LDS     = tools/gnu-efi/lib/elf_x86_64_efi.lds
endif
endif

# OVMF Pfad (UEFI Firmware für QEMU)
OVMF_CODE  = /usr/share/OVMF/OVMF_CODE_4M.fd
OVMF_VARS  = /usr/share/OVMF/OVMF_VARS_4M.fd

# Secure-Boot-Signierung (siehe signing/) — nur aktiv, wenn sbsign
# tatsaechlich installiert ist ("apt install sbsigntool"). Ohne
# sbsign wird BOOTX64.EFI einfach unsigniert gebaut wie bisher --
# der Build bricht fuer niemanden, der das nicht braucht/will.
SBSIGN := $(shell command -v sbsign 2>/dev/null)
# Der private Signierschluessel liegt AUSSERHALB des Quellbaums (Nov 2026), damit er bei einer Weitergabe des Quelltexts oder
# des Images nicht mitgeht: Standard ~/.win95os-signatur/ (anderer Ort: make SIGNIER_ORDNER=/pfad). Fehlt dort der Schluessel,
# wird wie ohne sbsign unsigniert gebaut. Neuen Schluessel erzeugen: signing/schluessel_erzeugen.sh
SIGNIER_ORDNER ?= $(HOME)/.win95os-signatur
SIGNIER_KEY := $(wildcard $(SIGNIER_ORDNER)/win95os_signing.key)
SIGNIER_CRT := $(wildcard $(SIGNIER_ORDNER)/win95os_signing.crt)
ifeq ($(SIGNIER_KEY),)
  SBSIGN :=
endif
ifeq ($(SIGNIER_CRT),)
  SBSIGN :=
endif

# Falls OVMF woanders liegt, hier die Alternativen prüfen:
ifneq ($(wildcard /usr/share/OVMF/OVMF_CODE.fd),)
  OVMF_CODE = /usr/share/OVMF/OVMF_CODE.fd
  OVMF_VARS = /usr/share/OVMF/OVMF_VARS.fd
endif
ifneq ($(wildcard /usr/share/edk2/ovmf/OVMF_CODE.fd),)
  OVMF_CODE = /usr/share/edk2/ovmf/OVMF_CODE.fd
  OVMF_VARS = /usr/share/edk2/ovmf/OVMF_VARS.fd
endif
ifneq ($(wildcard /usr/share/edk2/x64/OVMF_CODE.fd),)
  OVMF_CODE = /usr/share/edk2/x64/OVMF_CODE.fd
  OVMF_VARS = /usr/share/edk2/x64/OVMF_VARS.fd
endif
ifneq ($(wildcard /usr/share/qemu/OVMF_CODE.fd),)
  OVMF_CODE = /usr/share/qemu/OVMF_CODE.fd
  OVMF_VARS = /usr/share/qemu/OVMF_VARS.fd
endif

# Projekteigene OVMF-Firmware hat immer Vorrang, falls vorhanden —
# muss daher als letztes geprueft werden.
#
# Hintergrund: das OVMF-Paket der (zum Entwicklungszeitpunkt sehr
# frischen) Ubuntu-Version "resolute" hat sich als defekt erwiesen —
# selbst die eingebaute "EFI Internal Shell" liess sich damit nicht
# starten. Die deutlich aeltere, breit erprobte Firmware aus Ubuntu
# 24.04 "noble" (Paket edk2 2024.02) funktioniert zuverlaessig. Damit
# das nicht von einem einzelnen manuell heruntergeladenen Ordner
# abhaengt, liegt eine Kopie fest im Projekt unter tools/ovmf/.
ifneq ($(wildcard tools/ovmf/OVMF_CODE_4M.fd),)
  OVMF_CODE = tools/ovmf/OVMF_CODE_4M.fd
  OVMF_VARS = tools/ovmf/OVMF_VARS_4M.fd
endif

# ─── Compiler-Flags ───

# UEFI Bootloader Flags
#
# -maccumulate-outgoing-args ist Pflicht bei -DEFI_FUNCTION_WRAPPER auf
# x86-64: ohne dieses Flag kann GCC bei Stack-Argumenten (ab dem 5.
# Parameter) nur die unteren 32 Bit sauber setzen — der variadic
# uefi_call_wrapper() erwartet aber vollstaendige 64-Bit-Werte. Aeltere
# GCC-Versionen haben das oft "zufaellig" richtig gemacht; mit gcc 15
# hat genau das gefehlt und die Firmware bekam bei jedem groesseren
# UEFI-Aufruf (z. B. InitializeLib/Print) Datenmuell statt echter
# Werte — die Anwendung stuerzte sofort beim Start ab, noch bevor
# eine einzige Zeile eigener Ausgabe erschien. Siehe gnu-efi Patch #3
# ("fix parameter-passing corruption on x86_64 for >= 5 args").
EFI_CFLAGS = -I$(EFI_INC) -I$(EFI_INC_X86) \
             -ffreestanding -fno-stack-protector -fpic -fshort-wchar \
             -mno-red-zone -maccumulate-outgoing-args \
             -DEFI_FUNCTION_WRAPPER -Wall -Wextra

EFI_LDFLAGS = -nostdlib -shared -Bsymbolic \
              -T $(EFI_LDS) \
              -L $(EFI_LIB)

# Kernel Flags
KERN_CFLAGS = -ffreestanding -fno-stack-protector -fno-exceptions \
              -mno-red-zone -nostdlib -g \
              -mcmodel=kernel -fno-pic -fno-pie \
              -Wall -Wextra -Wno-unused-parameter \
              -Ikernel/ -I include/ \
              -Ikernel/thirdparty/mbedtls/include -Ikernel/thirdparty/mbedtls/src \
              -mno-sse -mno-sse2 -mno-avx

# Baupfad (/home/<Name>/...) nicht in die Programme schreiben (Debug-Angaben und __FILE__)
PFADFREI = -ffile-prefix-map=$(CURDIR)=.
KERN_CFLAGS += $(PFADFREI)
EFI_CFLAGS += $(PFADFREI)

KERN_ASFLAGS = -f elf64

KERN_LDFLAGS = -nostdlib -T linker.ld

# ─── Quelldateien ───
# QuickJS (JavaScript): Fremdcode + Anbindung werden mit SSE2 uebersetzt, der uebrige Kernel nicht (siehe kernel/qjs_glue.c, task.c).
QJS_C_SRC = kernel/qjs_glue.c kernel/thirdparty/quickjs/quickjs.c kernel/thirdparty/quickjs/dtoa.c \
            kernel/thirdparty/quickjs/libregexp.c kernel/thirdparty/quickjs/libunicode.c kernel/qjs_test.c kernel/qjs_dom.c \
            kernel/wasm.c kernel/wasm_run.c kernel/qjs_wasm.c kernel/qjs_cache.c kernel/glsl.c kernel/webgl.c kernel/wgsl.c kernel/wgpu.c kernel/mpa.c
QJS_C_OBJ = $(QJS_C_SRC:.c=.o)
QJS_GCC_INC = $(shell $(CC) -print-file-name=include)
QJS_CFLAGS = $(PFADFREI) -ffreestanding -fno-stack-protector -fno-exceptions -mno-red-zone -mcmodel=kernel -fno-pic -fno-pie \
             -msse2 -mstackrealign -fno-math-errno -O2 -w -D__STDC_NO_ATOMICS__=1 -DNDEBUG -DCONFIG_VERSION=\"ng\" \
             -nostdinc -isystem $(QJS_GCC_INC) -Ikernel/qjs_libc -Ikernel/thirdparty/quickjs
QJS_GLUE_CFLAGS = $(PFADFREI) -ffreestanding -fno-stack-protector -fno-exceptions -mno-red-zone -mcmodel=kernel -fno-pic -fno-pie \
             -msse2 -mstackrealign -fno-math-errno -fno-builtin -O2 -Wall -Wno-unused-parameter -Ikernel/ -Iinclude/

KERN_C_SRC   = $(filter-out kernel/qjs_glue.c kernel/qjs_test.c kernel/qjs_dom.c kernel/wasm.c kernel/wasm_run.c kernel/qjs_wasm.c kernel/qjs_cache.c kernel/glsl.c kernel/webgl.c kernel/wgsl.c kernel/wgpu.c kernel/mpa.c,$(wildcard kernel/*.c))
KERN_ASM_SRC = $(filter-out kernel/ap_trampoline.asm,$(wildcard kernel/*.asm))

# Vendorter mbedTLS/TF-PSA-Crypto-Code (Phase 11, siehe
# kernel/thirdparty/mbedtls/VENDOR.md) — eigener Wildcard, weil
# $(wildcard kernel/*.c) nur die oberste Ebene erfasst.
MBEDTLS_C_SRC = $(wildcard kernel/thirdparty/mbedtls/src/*.c)
MBEDTLS_C_OBJ = $(MBEDTLS_C_SRC:.c=.o)

# Vendortes libopus (nur Decoder, Festkomma): Kernel-Objekte (.o) und Userspace-Objekte fuer video.elf (.uo)
OPUS_DIR = kernel/thirdparty/opus
OPUS_C_SRC = $(wildcard $(OPUS_DIR)/celt/*.c $(OPUS_DIR)/silk/*.c $(OPUS_DIR)/src/*.c)
OPUS_C_OBJ = $(OPUS_C_SRC:.c=.o)
OPUS_U_OBJ = $(OPUS_C_SRC:.c=.uo)
OPUS_INC = -DHAVE_CONFIG_H -DW95_KERNEL -include $(OPUS_DIR)/config.h -I$(OPUS_DIR) -I$(OPUS_DIR)/include -I$(OPUS_DIR)/celt -I$(OPUS_DIR)/silk -I$(OPUS_DIR)/src
OPUS_GCC_INC = $(shell $(CC) -print-file-name=include)
OPUS_FLAGS = $(PFADFREI) -ffreestanding -fno-stack-protector -fno-exceptions -mno-red-zone -O2 -w -nostdinc -isystem $(OPUS_GCC_INC) -Ikernel/qjs_libc -Ikernel/ $(OPUS_INC)

KERN_C_OBJ   = $(KERN_C_SRC:.c=.o)
KERN_ASM_OBJ = $(KERN_ASM_SRC:.asm=.o)
KERN_OBJECTS  = $(KERN_ASM_OBJ) $(KERN_C_OBJ) $(MBEDTLS_C_OBJ) $(OPUS_C_OBJ) $(QJS_C_OBJ)

# ─── Build-Verzeichnisse ───
BUILD_DIR = build

# ═══════════════════════════════════════════════════════════════
# Targets
# ═══════════════════════════════════════════════════════════════

.PHONY: all run debug debug-usb clean test test-usb test-ahci test-nvme test-net test-net-e1000 test-net-virtio test-smp vmdk fscheck bootmgr update-zip update-ordner

# Bricht eine Regel ab, wird ihre halbe Zieldatei geloescht (sonst meldet der naechste make "Nothing to be done").
.DELETE_ON_ERROR:

all: $(BUILD_DIR)/win95os.img

# ─── UEFI Bootloader ───

$(BUILD_DIR)/bootx64.so: boot/bootx64.c boot/sicherung_ordner.h boot/sicherung_efi.h boot/pruefsumme.h boot/pruefsumme_efi.h boot/exfat_efi.h kernel/exfat.c kernel/exfat.h | $(BUILD_DIR)
	$(CC) $(EFI_CFLAGS) -c boot/bootx64.c -o $(BUILD_DIR)/bootx64.o
	$(CC) $(EFI_CFLAGS) -Ikernel -DEXFAT_EXTERN -c kernel/exfat.c -o $(BUILD_DIR)/bx_exfat.o
	$(LD) $(EFI_LDFLAGS) $(EFI_CRT) $(BUILD_DIR)/bootx64.o $(BUILD_DIR)/bx_exfat.o \
	    -o $@ -lefi -lgnuefi
	@u=$$(nm -D --undefined-only $@ 2>/dev/null | awk '{print $$2}'); if [ -n "$$u" ]; then \
	    echo "FEHLER: $@ hat offene Bezuege: $$u"; \
	    echo "(UEFI-Programme duerfen keine haben - die Selbst-Relokation ginge ins Leere, Zeigertabellen blieben leer)"; \
	    rm -f $@; exit 1; fi

# .rodata: gnu-efi ab 3.0.18/4.0 (z. B. Debian 13) legt konstante Daten in einen eigenen
# Abschnitt statt in .data. Ohne "-j .rodata" fehlen Texte/Schriften/Tabellen im
# EFI-Programm -> schwarzer Bildschirm beim Start. Bei aelteren gnu-efi gibt es den
# Abschnitt nicht, dann ist die Angabe wirkungslos.
$(BUILD_DIR)/BOOTX64.EFI: $(BUILD_DIR)/bootx64.so
	objcopy -j .text -j .sdata -j .data -j .rodata -j .dynamic \
	        -j .dynsym -j .rel -j .rela -j .rela.plt -j .reloc \
	        --input-target=elf64-x86-64 --output-target=efi-app-x86_64 $< $@
ifdef SBSIGN
	@echo "sbsign gefunden — signiere BOOTX64.EFI fuer Secure Boot..."
	sbsign --key $(SIGNIER_KEY) \
	       --cert $(SIGNIER_CRT) \
	       --output $@ $@
else
	@echo "Hinweis: nicht signiert (sbsign fehlt: apt install sbsigntool, oder kein Schluessel in $(SIGNIER_ORDNER)) --"
	@echo "BOOTX64.EFI wird unsigniert gebaut, Secure Boot muss aus sein."
endif

# ─── Bootmanager (BOOTMGR.EFI) ───
#
# Eigenstaendiges zweites EFI-Programm (boot/bootmgr.c). Seit
# Bootmanager-Schritt 6 Teil von "make all"/win95os.img (siehe
# win95os.img-Regel unten) — landet auf dem Live-Medium unter
# EFI\BOOT\BOOTMGR.EFI, wo installer_boot.c es beim Bootfaehig-Machen
# einer Zielplatte als Quelle findet (siehe kernel/installer_boot.c,
# QUELLE_BOOTMGR). "make bootmgr" bleibt fuer isoliertes Bauen/Testen
# erhalten.

# diskpart im Bootmanager: Kernel-Module (gpt, mkfs, crc32, diskpart-Kern) mit EFI-Flags, Backend boot/diskpart_efi.c
BM_DP_SRC = kernel/gpt.c kernel/mkfs_fat32.c kernel/crc32.c kernel/diskpart.c

# Dateisystem-Pruefung (Reparatur > Dateisystem pruefen): derselbe FAT32-Treiber und ScanDisk wie im Kernel, ohne rohes Port-Schreiben
$(BUILD_DIR)/bootmgr.so: boot/bootmgr.c boot/sicherung_ordner.h boot/sicherung_efi.h boot/bootgui.h boot/pruefsumme.h boot/pruefsumme_efi.h boot/exfat_efi.h kernel/exfat.c kernel/exfat.h kernel/exfat_werkzeuge.inc kernel/font.c boot/diskpart_efi.c $(BM_DP_SRC) kernel/fat32.c kernel/fat32.h kernel/scandisk.c kernel/scandisk.h | $(BUILD_DIR)
	$(CC) $(EFI_CFLAGS) -c boot/bootmgr.c -o $(BUILD_DIR)/bootmgr.o
	$(CC) $(EFI_CFLAGS) -Ikernel -DEXFAT_EXTERN -DEXFAT_MIT_WERKZEUGE -c kernel/exfat.c -o $(BUILD_DIR)/bm_exfat.o
	$(CC) $(EFI_CFLAGS) -c boot/diskpart_efi.c -o $(BUILD_DIR)/bm_diskpart_efi.o
	$(CC) $(EFI_CFLAGS) -Ikernel -c kernel/gpt.c -o $(BUILD_DIR)/bm_gpt.o
	$(CC) $(EFI_CFLAGS) -Ikernel -DMKFS_EXFAT_VERSATZ=1000 -c kernel/mkfs_fat32.c -o $(BUILD_DIR)/bm_mkfs.o
	$(CC) $(EFI_CFLAGS) -Ikernel -c kernel/crc32.c -o $(BUILD_DIR)/bm_crc32.o
	$(CC) $(EFI_CFLAGS) -Ikernel -c kernel/diskpart.c -o $(BUILD_DIR)/bm_diskpart.o
	$(CC) $(EFI_CFLAGS) -Ikernel -DFAT32_OHNE_PORTIO -c kernel/fat32.c -o $(BUILD_DIR)/bm_fat32.o
	$(CC) $(EFI_CFLAGS) -Ikernel -DSCANDISK_OHNE_EXFAT -c kernel/scandisk.c -o $(BUILD_DIR)/bm_scandisk.o
	$(LD) $(EFI_LDFLAGS) $(EFI_CRT) $(BUILD_DIR)/bootmgr.o $(BUILD_DIR)/bm_diskpart_efi.o \
	    $(BUILD_DIR)/bm_gpt.o $(BUILD_DIR)/bm_mkfs.o $(BUILD_DIR)/bm_crc32.o $(BUILD_DIR)/bm_diskpart.o \
	    $(BUILD_DIR)/bm_fat32.o $(BUILD_DIR)/bm_scandisk.o $(BUILD_DIR)/bm_exfat.o \
	    -o $@ -lefi -lgnuefi
	@u=$$(nm -D --undefined-only $@ 2>/dev/null | awk '{print $$2}'); if [ -n "$$u" ]; then \
	    echo "FEHLER: $@ hat offene Bezuege: $$u"; \
	    echo "(UEFI-Programme duerfen keine haben - die Selbst-Relokation ginge ins Leere, Zeigertabellen blieben leer)"; \
	    rm -f $@; exit 1; fi

$(BUILD_DIR)/BOOTMGR.EFI: $(BUILD_DIR)/bootmgr.so
	objcopy -j .text -j .sdata -j .data -j .rodata -j .dynamic \
	        -j .dynsym -j .rel -j .rela -j .rela.plt -j .reloc \
	        --input-target=elf64-x86-64 --output-target=efi-app-x86_64 $< $@
ifdef SBSIGN
	@echo "sbsign gefunden — signiere BOOTMGR.EFI fuer Secure Boot..."
	sbsign --key $(SIGNIER_KEY) \
	       --cert $(SIGNIER_CRT) \
	       --output $@ $@
else
	@echo "Hinweis: nicht signiert (sbsign fehlt: apt install sbsigntool, oder kein Schluessel in $(SIGNIER_ORDNER)) --"
	@echo "BOOTMGR.EFI wird unsigniert gebaut, Secure Boot muss aus sein."
endif

bootmgr: $(BUILD_DIR)/BOOTMGR.EFI

# ─── Kernel ───

# C-Dateien kompilieren
kernel/%.o: kernel/%.c
	$(CC) $(KERN_CFLAGS) -c $< -o $@

# Optimierung (-O2) fuer rechenintensive Dateien ohne Hardwarezugriff: TLS/Kryptografie (mbedTLS), Browser-Engine (HTML, CSS, Layout,
# Zeichnen, Schrift), Bilddekoder, inflate. Vorher wurde der gesamte Kernel ohne Optimierung (-O0) uebersetzt, was Seitenaufbau,
# TLS-Handshakes und Bilddekodierung merklich verlangsamt. Treiber und uebriger Kernel bleiben unveraendert (-O0).
# "make FAST=0" schaltet das ab (Rueckfall, falls auf einem Geraet etwas anders reagiert).
FAST ?= 1
KERN_FAST_SRC = kernel/par.c kernel/inflate.c kernel/html.c kernel/css.c kernel/cssval.c kernel/cssprop.c kernel/css_ua.c kernel/csstf.c \
                kernel/cssanim.c kernel/cssfilter.c kernel/cssclip.c kernel/cssneu.c kernel/cssmehr.c kernel/layout.c kernel/layout_flex.c kernel/layout_grid.c \
                kernel/layout_inline.c kernel/layout_spalten.c kernel/layout_table.c kernel/render.c kernel/render_gfx.c \
                kernel/text.c kernel/wfont.c kernel/woff2.c kernel/brotli.c kernel/brotli_daten.c kernel/font.c kernel/style.c kernel/formular.c kernel/browserbild.c kernel/webp.c kernel/avif.c kernel/svg.c kernel/svgfx.c kernel/vg.c kernel/canvas.c \
                kernel/http.c kernel/h2.c kernel/h3.c kernel/quic.c kernel/quic_tls.c kernel/ip6.c kernel/tls.c kernel/mbedtls_anbindung.c $(MBEDTLS_C_SRC) $(KERN_FAST2_SRC) $(KERN_FAST3_SRC)
# Nov 2026: weiterer reiner Rechen-Code ohne Hardwarezugriff, bisher -O0: Fenster/Zeichnen, DOM, Dateisystem, Netzwerk-Stack
# (TCP/IP, Freigabe), Krypto fuer Anmeldung/WLAN, Videodekoder, Explorer/Paint/Programme. Treiber (MMIO/Ports) bleiben -O0.
# Geprueft: keine Warteschleifen ohne Funktionsaufruf auf nicht-volatile Variablen in diesen Dateien.
# Nov 2026, zweiter Schritt: der restliche Kernel-Code ohne direkten Hardwarezugriff (keine Port-/MMIO-/MSR-Zugriffe, kein
# Assembler in der Datei; Warteschleifen rufen immer eine Funktion auf). Dateien MIT Hardwarezugriff bleiben -O0 (Treiber,
# APIC/IDT/Task, Shell wegen Port-Befehlen, jsnum wegen x87). Neue Dateien sind -O0, bis sie hier eingetragen werden.
KERN_FAST3_SRC = kernel/aac_tab.c kernel/acpi.c kernel/acpi_power.c kernel/aml.c kernel/aml_crs.c kernel/aml_exec.c \
                 kernel/audio.c kernel/audiodec.c kernel/ausfuehren.c kernel/av1.c kernel/batch.c kernel/bildschirmfoto.c \
                 kernel/bildschirmschoner.c kernel/blk_mount.c kernel/blockdev.c kernel/bluetooth_ui.c kernel/bt_a2dp.c \
                 kernel/ec_p256.c kernel/webgeraete.c kernel/webrtc.c kernel/webcodecs.c kernel/webtransport.c kernel/browserdaten.c kernel/browserdaten_seiten.c kernel/bt_core.c kernel/bt_crypto.c kernel/bt_gatt.c kernel/bt_gc.c kernel/uhr.c kernel/bt_hci.c kernel/bt_hid.c kernel/bt_intel.c kernel/bt_hfp.c kernel/bt_rfcomm.c kernel/bt_sco.c kernel/anrufton.c \
                 kernel/bt_l2cap.c kernel/bt_mtk.c kernel/bt_pair.c kernel/bt_realtek.c kernel/bt_sbc.c kernel/bt_sdp.c \
                 kernel/bt_smp.c kernel/bt_store.c kernel/clipboard.c kernel/config.c kernel/cookies.c \
                 kernel/dateifreigabe_ui.c kernel/dateizugriff.c kernel/defrag.c kernel/dialog.c kernel/diskpart.c \
                 kernel/diskpart_kernel.c kernel/display.c kernel/dma.c kernel/drucker_ipp.c kernel/drucker_usb.c \
                 kernel/festplatten.c kernel/freigabe_ui.c kernel/geraete_unbekannt.c kernel/gk_ui.c kernel/gpt.c \
                 kernel/h264_cavlc_tab.c kernel/h264_tab.c kernel/haenger.c kernel/hardwarebericht.c kernel/heap.c \
                 kernel/helligkeit.c kernel/hid_report_parser.c kernel/hoeflich.c kernel/i2c_hid_touchpad.c kernel/installer.c \
                 kernel/installer_boot.c kernel/installer_copy.c kernel/kbd_layouts.c kernel/konten.c kernel/linux_ext.c \
                 kernel/mcdrv.c kernel/medienwiedergabe.c kernel/medienzugriff.c kernel/tonkanal.c kernel/mkfs_fat32.c \
                 kernel/mozilla_root_zertifikate.c kernel/mse.c kernel/netbench.c kernel/netzlw.c kernel/netzlw_ui.c \
                 kernel/oauth_fang.c kernel/oeffnen_mit.c kernel/opusdec.c kernel/paket.c kernel/pdf_schreiben.c \
                 kernel/pe_icon.c kernel/pmm.c kernel/profil.c kernel/ramdisk.c kernel/registry.c kernel/reparatur.c \
                 kernel/richtlinien.c kernel/scandisk.c kernel/schnellstart.c kernel/schutz.c kernel/sermouse.c kernel/setup.c \
                 kernel/sicherung_erw.c kernel/skalierung.c kernel/smb.c kernel/sprache.c kernel/sprache_tab.c kernel/swcache.c \
                 kernel/systemklaenge.c kernel/taskmgr.c kernel/tastcfg.c kernel/tempordner.c kernel/textedit.c \
                 kernel/touchpad.c kernel/treiber.c kernel/tresor.c kernel/update_quelle.c kernel/usb.c kernel/usb_audio.c \
                 kernel/usb_hid.c kernel/usb_hid_touchpad.c kernel/usb_hub.c kernel/usb_mikro.c kernel/usb_msc.c \
                 kernel/usb_mux.c kernel/usb_net.c kernel/usb_rtl8152.c kernel/usbcfg.c kernel/uvc.c kernel/videoquelle.c kernel/virenscan.c \
                 kernel/vncserver.c kernel/webspeicher.c kernel/werbeblocker.c kernel/wiederherstellung.c kernel/windows32.c \
                 kernel/windows32_sd.c kernel/windows_abi.c kernel/windows_api3.c kernel/windows_crt.c kernel/windows_crypt.c kernel/windows_cng.c kernel/windows_geraet.c kernel/windows_ton.c kernel/windows_iocp.c kernel/windows_kuser.c kernel/windows_gdi.c \
                 kernel/windows_gui.c kernel/windows_helfer.c kernel/windows_systools.c kernel/windows_helfer32.c kernel/windows_mod.c \
                 kernel/windows_proc.c kernel/windows_reg.c kernel/windows_seh.c kernel/windows_sock.c kernel/windows_thr.c \
                 kernel/wintasten.c kernel/wlan80211.c kernel/wlan_ui.c kernel/wpa2.c
KERN_FAST2_SRC = kernel/js_dom.c kernel/browser.c kernel/wm.c kernel/widgets.c kernel/framebuffer.c kernel/desktop.c kernel/cursor.c \
                 kernel/console.c kernel/syscall_gui.c kernel/fat32.c kernel/vfs.c kernel/watchdog.c kernel/zusatzgeraete.c kernel/rtsx.c kernel/rofs.c kernel/ext_ro.c kernel/ntfs_ro.c kernel/crc32.c kernel/manifest.c kernel/umzug.c kernel/tcp.c kernel/ip.c \
                 kernel/eth.c kernel/udp.c kernel/dns.c kernel/dhcp.c kernel/icmp.c kernel/netzwerkordner.c kernel/netz_vfs.c kernel/netstrom.c \
                 kernel/ntlm.c kernel/sae.c kernel/h264.c kernel/vp9.c kernel/aac.c kernel/mp4.c kernel/webm.c kernel/videoplayer.c \
                 kernel/explorer.c kernel/paint.c kernel/programme.c kernel/dateisuche.c kernel/update.c kernel/update_signatur.c \
                 kernel/osk.c kernel/font_gross.c kernel/wav.c kernel/audio_mix.c
# Maler mit SSE2 (kernel/pixsimd.h: 4 Pixel je Schritt). Laeuft nur in Task-Kontext (Browser-Zeichnen); der Task-Wechsel sichert XMM.
KERN_SIMD_SRC = kernel/render.c kernel/render_gfx.c
KERN_SIMD_OBJ = $(KERN_SIMD_SRC:.c=.o)
KERN_SIMD_CFLAGS = $(filter-out -mno-sse -mno-sse2 -mno-avx,$(KERN_CFLAGS)) -msse2 -mno-avx -mstackrealign
# AES-NI und PCLMUL fuer TLS (mbedTLS: MBEDTLS_AESNI_C in psa/crypto_config.h). Nur diese drei Dateien, ihr Code laeuft nur in
# Task-Kontext (TLS, Zufall); der Taskwechsel sichert XMM. Die Prozessorunterstuetzung prueft mbedTLS zur Laufzeit (CPUID).
KERN_AESNI_SRC = kernel/thirdparty/mbedtls/src/aes.c kernel/thirdparty/mbedtls/src/gcm.c kernel/thirdparty/mbedtls/src/aesni.c
KERN_AESNI_OBJ = $(KERN_AESNI_SRC:.c=.o)
$(KERN_AESNI_OBJ): %.o: %.c
	$(CC) $(filter-out -Ikernel/,$(KERN_SIMD_CFLAGS)) -idirafter kernel/ -maes -mpclmul -O2 -c $< -o $@   # <cpuid.h> von GCC, nicht kernel/cpuid.h
ifeq ($(FAST),1)
KERN_FAST_OBJ = $(filter-out $(KERN_SIMD_OBJ) $(KERN_AESNI_OBJ),$(KERN_FAST_SRC:.c=.o))
# Wie der Linux-Kernel: Zugriffe ueber fremde Zeigertypen, Null-Pruefungen und Ueberlauf bleiben so, wie sie geschrieben sind
# (alter -O0-Code verlaesst sich darauf; -O2 duerfte sie sonst wegoptimieren).
KERN_O2_SICHER = -fno-strict-aliasing -fno-delete-null-pointer-checks -fno-strict-overflow
$(KERN_FAST_OBJ): kernel/%.o: kernel/%.c
	$(CC) $(KERN_CFLAGS) -O2 $(KERN_O2_SICHER) -c $< -o $@
$(KERN_SIMD_OBJ): kernel/%.o: kernel/%.c kernel/pixsimd.h
	$(CC) $(KERN_SIMD_CFLAGS) -O2 -c $< -o $@
endif

# x87-Rechenwerk fuer JavaScript-Zahlen (jsnum.c rechnet mit long double, ohne SSE)
kernel/jsnum.o: kernel/jsnum.c
	$(CC) $(KERN_CFLAGS) -mfpmath=387 -c $< -o $@

# libopus (Festkomma, ohne SSE): Kernel und Userspace
$(OPUS_DIR)/%.o: $(OPUS_DIR)/%.c
	$(CC) $(OPUS_FLAGS) -mcmodel=kernel -fno-pic -fno-pie -mno-sse -mno-sse2 -mno-avx -c $< -o $@
$(OPUS_DIR)/%.uo: $(OPUS_DIR)/%.c
	$(CC) $(OPUS_FLAGS) -msse2 -mfpmath=sse -c $< -o $@

# QuickJS und Anbindung (mit SSE2)
kernel/qjs_test.o: kernel/qjs_test.c kernel/qjs_dom.c
	$(CC) $(QJS_CFLAGS) -c $< -o $@
kernel/qjs_dom.o: kernel/qjs_dom.c kernel/js_dn.h kernel/qjs_sw.inc
	$(CC) $(QJS_CFLAGS) -c $< -o $@
kernel/glsl.o: kernel/glsl.c kernel/glsl.h
	$(CC) $(QJS_CFLAGS) -c $< -o $@
kernel/webgl.o: kernel/webgl.c kernel/webgl.h kernel/glsl.h
	$(CC) $(QJS_CFLAGS) -c $< -o $@
kernel/wgsl.o: kernel/wgsl.c kernel/wgsl.h kernel/wgpu.h kernel/glsl.h kernel/par.h
	$(CC) $(QJS_CFLAGS) -c $< -o $@
kernel/mpa.o: kernel/mpa.c kernel/mpa.h kernel/mpa_tab.h
	$(CC) $(QJS_CFLAGS) -c $< -o $@
kernel/wgpu.o: kernel/wgpu.c kernel/wgsl.h kernel/wgpu.h kernel/glsl.h kernel/par.h
	$(CC) $(QJS_CFLAGS) -c $< -o $@
kernel/wasm_run.o: kernel/wasm_run.c kernel/wasm_simd.h kernel/wasm.h kernel/wasm_op.h
	$(CC) $(QJS_CFLAGS) -c $< -o $@
kernel/wasm.o: kernel/wasm.c kernel/wasm_simd_tab.h kernel/wasm.h kernel/wasm_op.h
	$(CC) $(QJS_CFLAGS) -c $< -o $@
kernel/qjs_wasm.o: kernel/qjs_wasm.c kernel/wasm.h
	$(CC) $(QJS_CFLAGS) -c $< -o $@
kernel/qjs_cache.o: kernel/qjs_cache.c kernel/swcache.h
	$(CC) $(QJS_CFLAGS) -c $< -o $@
kernel/qjs_prelude.o: kernel/qjs_prelude.js
kernel/qjs_worker_prelude.o: kernel/qjs_worker_prelude.js
kernel/qjs_sw_prelude.o: kernel/qjs_sw_prelude.js
kernel/qjs_glue.o: kernel/qjs_glue.c
	$(CC) $(QJS_GLUE_CFLAGS) -c $< -o $@
kernel/thirdparty/quickjs/%.o: kernel/thirdparty/quickjs/%.c
	$(CC) $(QJS_CFLAGS) -c $< -o $@

# ASM-Dateien assemblieren
kernel/%.o: kernel/%.asm
	$(AS) $(KERN_ASFLAGS) $< -o $@

# ── AP-Trampolin: eigener Mini-Link bei 0x8000 ──
# Siehe ap_trampoline.asm (Kopfkommentar) fuer die volle Begruendung:
# der Hauptkernel linkt bei 0xFFFFFFFF80000000, viel zu hoch fuer die
# 16-/32-Bit-Adressfelder im Realmode-/Uebergangscode dieser Datei.
$(BUILD_DIR)/ap_trampoline_mini.o: kernel/ap_trampoline.asm | $(BUILD_DIR)
	$(AS) -f elf64 $< -o $@

$(BUILD_DIR)/ap_trampoline_mini.elf: $(BUILD_DIR)/ap_trampoline_mini.o kernel/ap_trampoline.ld
	$(LD) -nostdlib -T kernel/ap_trampoline.ld -o $@ $<

$(BUILD_DIR)/ap_trampoline.bin: $(BUILD_DIR)/ap_trampoline_mini.elf
	objcopy -O binary $< $@

# ap_patch_cr3/ap_patch_entry_addr automatisch aus dem Mini-Link
# auslesen (per "nm") statt die Adressoffsets von Hand zu pflegen —
# bei jeder Aenderung an ap_trampoline.asm automatisch aktuell.
kernel/ap_trampoline_offsets.h: $(BUILD_DIR)/ap_trampoline_mini.elf
	@echo "/* AUTOMATISCH ERZEUGT aus ap_trampoline.asm (siehe Makefile) — nicht von Hand bearbeiten. */" > $@
	@addr_cr3=$$(nm $< | awk '/ ap_patch_cr3$$/ {print $$1}'); \
	 addr_entry=$$(nm $< | awk '/ ap_patch_entry_addr$$/ {print $$1}'); \
	 echo "#define AP_PATCH_CR3_OFFSET   (0x$$addr_cr3 - 0x8000)" >> $@; \
	 echo "#define AP_PATCH_ENTRY_OFFSET (0x$$addr_entry - 0x8000)" >> $@

# ap_trampoline_blob.asm (incbin) braucht das fertige .bin VOR dem
# Assemblieren, und smp.c braucht die generierte Offset-Header-Datei
# VOR dem Kompilieren — beides zusaetzliche Abhaengigkeiten neben der
# generischen Regel oben.
kernel/ap_trampoline_blob.o: $(BUILD_DIR)/ap_trampoline.bin

# Telefon: das gebaute Programm wird per incbin in den Kernel gebunden (gleiche Regel $(BUILD_DIR)/%.elf wie alle Benutzerprogramme)
kernel/telefon_blob.o: $(BUILD_DIR)/telefon.elf
# Uhr (Retro Watch): wie Telefon
kernel/uhr_blob.o: $(BUILD_DIR)/uhr.elf
kernel/smp.o: kernel/ap_trampoline_offsets.h

# RTL8822BE-Firmware (siehe firmware/WHENCE.md) — dieselbe incbin-
# Kopplung wie beim AP-Trampolin: neu assemblieren, sobald sich die
# Binaerdatei aendert (z.B. wenn der Platzhalter durch die echte
# Firmware ersetzt wird).
kernel/rtl8822be_firmware_blob.o: firmware/rtw8822b_fw.bin

# MT7922-Firmware (siehe firmware/WHENCE.md) — dieselbe incbin-Kopplung,
# diesmal fuer BEIDE Dateien (ROM-Patch + RAM-Code).
kernel/mt7922_firmware_blob.o: firmware/WIFI_MT7922_patch_mcu_1_1_hdr.bin firmware/WIFI_RAM_CODE_MT7922_1.bin

# MediaTek-Bluetooth-Firmware (MT7922/RZ616, siehe firmware/WHENCE.md)
kernel/bt_mtk_firmware_blob.o: firmware/BT_RAM_CODE_MT7922_1_1_hdr.bin

# Intel-WLAN-Firmware (iwlwifi, siehe firmware/WHENCE.md) -- Platzhalter oder echte Dateien
kernel/iwlwifi_fw_blob.o: $(wildcard firmware/iwlwifi-*)

# Intel-Bluetooth-Firmware (firmware/ibt-*.sfi/.ddc, siehe firmware/WHENCE.md): die Tabelle der
# eingebundenen Dateien wird aus dem Ordnerinhalt erzeugt. Ohne Dateien ist sie leer (der Kernel
# sucht dann auf der Platte, siehe kernel/bt_intel.c).
# Die Tabelle wird bei jedem Aufruf neu erzeugt und nur ersetzt, wenn sich der Inhalt aendert
# (auch wenn Dateien aus firmware/ verschwinden).
$(shell sh tools/gen_ibt_blob.sh > kernel/bt_intel_fw_blob.asm.neu 2>/dev/null; cmp -s kernel/bt_intel_fw_blob.asm.neu kernel/bt_intel_fw_blob.asm && rm -f kernel/bt_intel_fw_blob.asm.neu || mv kernel/bt_intel_fw_blob.asm.neu kernel/bt_intel_fw_blob.asm)
kernel/bt_intel_fw_blob.o: kernel/bt_intel_fw_blob.asm $(wildcard firmware/ibt-*)

# Realtek-Bluetooth-Firmware (firmware/rtl*_fw.bin / rtl*_config.bin, siehe firmware/WHENCE.md und kernel/bt_realtek.c)
$(shell sh tools/gen_rtlbt_blob.sh > kernel/bt_realtek_fw_blob.asm.neu 2>/dev/null; cmp -s kernel/bt_realtek_fw_blob.asm.neu kernel/bt_realtek_fw_blob.asm && rm -f kernel/bt_realtek_fw_blob.asm.neu || mv kernel/bt_realtek_fw_blob.asm.neu kernel/bt_realtek_fw_blob.asm)
kernel/bt_realtek_fw_blob.o: kernel/bt_realtek_fw_blob.asm $(wildcard firmware/rtl*_fw.bin firmware/rtl*_config.bin)

# Pruefzertifikat fuer signierte Updates (kernel/update_signatur.c): oeffentlicher Teil des
# Signierzertifikats aus SIGNIER_ORDNER. Bei jedem make neu erzeugt, Datei nur bei Aenderung ersetzt.
$(shell sh tools/gen_update_schluessel.sh "$(SIGNIER_CRT)" > kernel/update_schluessel.inc.neu 2>/dev/null; cmp -s kernel/update_schluessel.inc.neu kernel/update_schluessel.inc && rm -f kernel/update_schluessel.inc.neu || mv kernel/update_schluessel.inc.neu kernel/update_schluessel.inc)
kernel/update_signatur.o: kernel/update_schluessel.inc kernel/update_signatur.h

# Kernel linken
# Wichtig: entry.o muss ZUERST kommen (enthält _start)
$(BUILD_DIR)/kernel.bin: $(KERN_OBJECTS) linker.ld | $(BUILD_DIR)
	$(LD) $(KERN_LDFLAGS) -o $@ \
	    kernel/entry.o \
	    $(filter-out kernel/entry.o, $(KERN_OBJECTS))

# ─── Pruefsummen (boot/pruefsumme.h): Begleitdateien KERNEL.SUM / BOOTX64.SUM ───
# Host-Werkzeug tools/mksum.c; die Summen kommen aufs Live-Medium und werden vom
# Installer / der Sicherung mitkopiert. Fehlt eine .SUM, startet alles normal.
$(BUILD_DIR)/mksum: tools/mksum.c boot/pruefsumme.h | $(BUILD_DIR)
	gcc -O2 -o $@ tools/mksum.c

$(BUILD_DIR)/kernel.sum: $(BUILD_DIR)/kernel.bin $(BUILD_DIR)/mksum
	$(BUILD_DIR)/mksum $(BUILD_DIR)/kernel.bin $@

$(BUILD_DIR)/BOOTX64.SUM: $(BUILD_DIR)/BOOTX64.EFI $(BUILD_DIR)/mksum
	$(BUILD_DIR)/mksum $(BUILD_DIR)/BOOTX64.EFI $@

# Pruefsumme des Bootmanagers (BOOTMGR.EFI); der Loader (BOOTX64.EFI) prueft sie beim Start.
$(BUILD_DIR)/BOOTMGR.SUM: $(BUILD_DIR)/BOOTMGR.EFI $(BUILD_DIR)/mksum
	$(BUILD_DIR)/mksum $(BUILD_DIR)/BOOTMGR.EFI $@

# ─── User-Programme ───

# Programm + Daten + BSS muessen in das 2-MB-Fenster 0x400000..0x5FFFFF passen (der Lader gibt jedem Programm dort
# eigene Seiten und lehnt alles darueber ab). Gilt fuer ALLE .elf aus userprog/. Zu grosse Dateien werden geloescht,
# sonst haelt der naechste "make" sie fuer fertig.
define PRUEFE_GROESSE
@readelf -lW $@ | awk '/^ *LOAD/ { print $$3, $$6 }' | while read a b; do \
    e=$$(( a + b )); if [ $$e -gt 6291456 ]; then echo "FEHLER: $@ ragt bis $$(printf 0x%X $$e) (Grenze 0x600000) - grosse Felder mit sys_alloc() holen"; rm -f $@; exit 1; fi; done
endef

USER_CFLAGS = $(PFADFREI) -ffreestanding -nostdlib -static -Iuserlib/ -Ikernel/ -mno-red-zone \
              -fno-stack-protector -msse2 -mfpmath=sse -fno-math-errno -Wall
# remote.c ist NUR als Paket (REMOTE.PKG) installierbar, nicht als portable .ELF in \Programme
# wuerfelwerk.c ebenso nur als Paket (WUERFELWERK.PKG), damit es das Programm nicht doppelt auf dem Laufwerk gibt
# telefon.c ist fest in KERNEL.BIN einkompiliert (kernel/telefon_blob.asm), nicht als Datei in \Programme
USER_SRC = $(filter-out userprog/remote.c userprog/vm.c userprog/telefon.c userprog/uhr.c userprog/wuerfelwerk.c userprog/ameisen3d.c userprog/kommandant3d.c userprog/cadwerkstatt.c,$(wildcard userprog/*.c))
USER_ELFS = $(patsubst userprog/%.c,$(BUILD_DIR)/%.elf,$(USER_SRC))

# widgets.c/font.c werden UNVERAENDERT auch fuer Userspace-Programme
# mitkompiliert — userlib/framebuffer.h (VOR kernel/ im Include-Pfad,
# siehe -Iuserlib/ -Ikernel/ oben) ueberdeckt kernel/framebuffer.h mit
# einer schlanken Version, die dieselben sechs Funktionsnamen ueber
# GUI-Syscalls statt direktem Framebuffer-Zugriff bereitstellt (siehe
# userlib/framebuffer_user.c). font.h/widgets.h/string.h brauchen
# keine eigene Version — sie sind bereits vollstaendig portabel.
$(BUILD_DIR)/%.elf: userprog/%.c userlib/w95lib.c userlib/w95lib.h userlib/spiel.h userlib/spielstand.h userlib/w95math.h userlib/cadcsg.h userlib/leiste.h userlib/dateidialog.h userlib/bilddec.h userlib/ebenenkern.h userlib/textkern.h userlib/sudokukern.h userlib/kalenderkern.h userlib/zeitmesser_kern.h userlib/braucht.h userlib/minickern.h userlib/mcpaket.h kernel/paketfmt.h kernel/mcbytecode.h userlib/minicbeispiele.h userlib/mcrt.h userlib/dashkern.h userlib/rtskern.h userlib/ameisenkern.h userlib/karten.h userlib/zipschreib.h userlib/spielton.h userlib/smskern.h kernel/modem_at.h \
                    userlib/framebuffer_user.c userlib/framebuffer.h \
                    kernel/widgets.c kernel/font.c kernel/font_gross.c kernel/textedit.c kernel/textedit.h | $(BUILD_DIR)
	$(CC) $(USER_CFLAGS) -o $@ $< userlib/w95lib.c \
	      userlib/framebuffer_user.c kernel/widgets.c kernel/font.c kernel/font_gross.c kernel/textedit.c
	$(PRUEFE_GROESSE)

# Wuerfelwerk (3D-Bloeckewelt, Software-3D): -O2 wie Fahrzeug
$(BUILD_DIR)/wuerfelwerk.elf: userprog/wuerfelwerk.c userlib/wwkern.h userlib/wwbild.h userlib/wwnetz.h userlib/wwdinge.h userlib/wwspeicher.h kernel/spielnetz.h userlib/spiel.h userlib/spielton.h userlib/braucht.h userlib/w95lib.c userlib/w95lib.h userlib/leiste.h \
                    userlib/framebuffer_user.c userlib/framebuffer.h \
                    kernel/widgets.c kernel/font.c kernel/font_gross.c | $(BUILD_DIR)
	$(CC) $(USER_CFLAGS) -O2 -o $@ $< userlib/w95lib.c \
	      userlib/framebuffer_user.c kernel/widgets.c kernel/font.c kernel/font_gross.c
	$(PRUEFE_GROESSE)

# Ameisen 3D (Software-3D): -O2 wie Fahrzeug
$(BUILD_DIR)/ameisen3d.elf: userprog/ameisen3d.c userlib/spielstand.h userlib/dateidialog.h userlib/a3kern.h userlib/dreid.h userlib/w95lib.c userlib/w95lib.h userlib/leiste.h \
                    userlib/framebuffer_user.c userlib/framebuffer.h \
                    kernel/widgets.c kernel/font.c kernel/font_gross.c | $(BUILD_DIR)
	$(CC) $(USER_CFLAGS) -O2 -o $@ $< userlib/w95lib.c \
	      userlib/framebuffer_user.c kernel/widgets.c kernel/font.c kernel/font_gross.c
	$(PRUEFE_GROESSE)

# Kommandant 3D (Software-3D): -O2 wie Fahrzeug
$(BUILD_DIR)/kommandant3d.elf: userprog/kommandant3d.c userlib/spielstand.h userlib/dateidialog.h userlib/rtskern.h userlib/dreid.h userlib/spiel.h userlib/spielton.h userlib/w95lib.c userlib/w95lib.h userlib/leiste.h \
                    userlib/framebuffer_user.c userlib/framebuffer.h \
                    kernel/widgets.c kernel/font.c kernel/font_gross.c | $(BUILD_DIR)
	$(CC) $(USER_CFLAGS) -O2 -o $@ $< userlib/w95lib.c \
	      userlib/framebuffer_user.c kernel/widgets.c kernel/font.c kernel/font_gross.c
	$(PRUEFE_GROESSE)

# Fahrzeug (3D-Weichkoerperphysik + Software-3D): -O2, eigene Header-Abhaengigkeiten
$(BUILD_DIR)/fahrzeug.elf: userprog/fahrzeug.c userlib/fz3kern.h userlib/fz3bild.h userlib/fz3verkehr.h userlib/fz3mod.h userlib/dreid.h userlib/spiel.h userlib/w95lib.c userlib/w95lib.h userlib/leiste.h \
                    userlib/framebuffer_user.c userlib/framebuffer.h \
                    kernel/widgets.c kernel/font.c kernel/font_gross.c | $(BUILD_DIR)
	$(CC) $(USER_CFLAGS) -O2 -o $@ $< userlib/w95lib.c \
	      userlib/framebuffer_user.c kernel/widgets.c kernel/font.c kernel/font_gross.c
	$(PRUEFE_GROESSE)

# Virtuelle Maschine (x86-Interpreter): -O2, nur als Paket
$(BUILD_DIR)/vm.elf: userprog/vm.c userlib/vmcpu.h userlib/vmcpu_exec.h userlib/vmcpu_pm.h userlib/vmcpu_fpu.h userlib/vmcpu_sse.h userlib/vmcpu_sse4.h userlib/vmpc_plat.h userlib/vmpc_ide.h userlib/vmpc_fdc.h userlib/vmpc_apic.h userlib/vmpc_dsdt.h userlib/vmpc_fs.h userlib/vmpc_uefi.h userlib/vmpc_sb.h userlib/vmpc_snd.h userlib/vmpc_snd_tab.h userlib/vmpc_tpm.h userlib/vmcrypto.h userlib/vmpc_uefi_typ.h userlib/vmpc.h userlib/vmpc_geraete.h userlib/vmpc_vga.h userlib/vmpc_bios.h userlib/vmpc_kern.h userlib/w95lib.c userlib/w95lib.h userlib/leiste.h userlib/dateidialog.h \
                    userlib/framebuffer_user.c userlib/framebuffer.h \
                    kernel/widgets.c kernel/font.c kernel/font_gross.c | $(BUILD_DIR)
	$(CC) $(USER_CFLAGS) -O2 -o $@ $< userlib/w95lib.c \
	      userlib/framebuffer_user.c kernel/widgets.c kernel/font.c kernel/font_gross.c
	$(PRUEFE_GROESSE)

# Remote Desktop (VNC-Client): -O2 (Bildkopieren/Skalieren), nur als Paket
$(BUILD_DIR)/remote.elf: userprog/remote.c userlib/vncdes.h userlib/w95lib.c userlib/w95lib.h userlib/leiste.h userlib/dateidialog.h \
                    userlib/framebuffer_user.c userlib/framebuffer.h \
                    kernel/widgets.c kernel/font.c kernel/font_gross.c | $(BUILD_DIR)
	$(CC) $(USER_CFLAGS) -O2 -o $@ $< userlib/w95lib.c \
	      userlib/framebuffer_user.c kernel/widgets.c kernel/font.c kernel/font_gross.c

# PDF-Betrachter: -O2 (Rasterizer), eigene Header-Abhaengigkeiten
PDF_HDRS = $(wildcard userlib/pdf_*.h)
$(BUILD_DIR)/pdf.elf: userprog/pdf.c $(PDF_HDRS) userlib/w95lib.c userlib/w95lib.h userlib/leiste.h userlib/dateidialog.h \
                    userlib/framebuffer_user.c userlib/framebuffer.h \
                    kernel/widgets.c kernel/font.c kernel/font_gross.c | $(BUILD_DIR)
	$(CC) $(USER_CFLAGS) -O2 -o $@ $< userlib/w95lib.c \
	      userlib/framebuffer_user.c kernel/widgets.c kernel/font.c kernel/font_gross.c
	$(PRUEFE_GROESSE)

# E-Mail-Programm: -O2 (Base64/MIME), eigene Header-Abhaengigkeit (maillib.h), gleiche Speichergrenze wie pdf.elf
$(BUILD_DIR)/email.elf: userprog/email.c userlib/maillib.h userlib/w95lib.c userlib/w95lib.h userlib/leiste.h userlib/dateidialog.h \
                    userlib/framebuffer_user.c userlib/framebuffer.h \
                    kernel/widgets.c kernel/font.c kernel/font_gross.c | $(BUILD_DIR)
	$(CC) $(USER_CFLAGS) -O2 -o $@ $< userlib/w95lib.c \
	      userlib/framebuffer_user.c kernel/widgets.c kernel/font.c kernel/font_gross.c
	$(PRUEFE_GROESSE)

# Video-Programm: Decoder-Quellen des Kernels (h264/aac/mp4) unveraendert mitkompiliert, -O2, gleiche Speichergrenze wie pdf.elf
VIDEO_DEC = kernel/h264.c kernel/h264_tab.c kernel/h264_cavlc_tab.c kernel/aac.c kernel/aac_tab.c kernel/mp4.c kernel/webm.c kernel/vp9.c kernel/av1.c kernel/opusdec.c
$(BUILD_DIR)/video.elf: userprog/video.c $(VIDEO_DEC) $(OPUS_U_OBJ) kernel/opusdec.h kernel/h264.h kernel/aac.h kernel/mp4.h kernel/vp9.h kernel/vp9_tab.inc kernel/vp9_data.inc kernel/vp9_itx.inc kernel/vp9_ipred.inc kernel/vp9_ctx.inc kernel/av1.h kernel/av1yuv.h $(wildcard kernel/av1_*.inc) userlib/w95lib.c userlib/w95lib.h userlib/leiste.h userlib/dateidialog.h \
                    userlib/framebuffer_user.c userlib/framebuffer.h \
                    kernel/widgets.c kernel/font.c kernel/font_gross.c | $(BUILD_DIR)
	$(CC) $(USER_CFLAGS) -DW95_KERNEL -O2 -o $@ $< $(VIDEO_DEC) $(OPUS_U_OBJ) userlib/w95lib.c \
	      userlib/framebuffer_user.c kernel/widgets.c kernel/font.c kernel/font_gross.c
	$(PRUEFE_GROESSE)

# ─── Bootbares Disk-Image (GPT + ESP) ───
#
# ACHTUNG — hier lag ein hartnaeckiger Bootfehler:
#
# Frueher wurde das Dateisystem direkt auf die ganze Platte gelegt,
# ohne Partitionstabelle ("Superfloppy"). Aeltere EDK2-Firmware hat
# das noch als ESP akzeptiert, neuere nicht mehr: `file` sah nur
# einen FAT-Bootsektor, und Werkzeuge lasen den BPB faelschlich als
# MBR — mit einer Partition, die bei Sektor 0 begann und ueber das
# Plattenende hinausragte. OVMF lehnte das Image daraufhin mit
# "failed to start ... Invalid Parameter" ab, obwohl BOOTX64.EFI
# selbst voellig in Ordnung war (PE32+, Subsystem 10, .reloc da).
#
# Jetzt: echte GPT, eine EFI-Systempartition ab Sektor 2048.
# Das ist ausserdem genau das Layout, das Phase 9 (Installer,
# Dual-Boot) ohnehin braucht.
#
# Aufteilung bei 64 MB (131072 Sektoren à 512 Byte), groessere Abbilder ebenso (ohne Linux-Teile 258 MB):
#   Sektor 0          Schutz-MBR
#   Sektor 1–33       primaere GPT
#   Sektor 2048–129023 ESP (126976 Sektoren = 62 MB)
#   letzte 33 Sektoren  Sicherungs-GPT
#
# Das Dateisystem wird mit mtools direkt an der richtigen Stelle im Image
# angelegt (Versatz @@1M) — so braucht der Bau weiterhin kein root
# und keine Loop-Geraete. Mit Linux-Teilen (linux/LINUX.0xx) ist die
# ESP entsprechend groesser, siehe LINUX_TEILE.

# ─── Programmpakete (.PKG) — siehe kernel/paketfmt.h, tools/pkgbau.c ───
PKG_BAU = $(BUILD_DIR)/pkgbau
$(PKG_BAU): tools/pkgbau.c kernel/paketfmt.h | $(BUILD_DIR)
	gcc -O2 -iquote kernel -o $@ $<

$(BUILD_DIR)/FAHRZEUG.PKG: paket/fahrzeug.inf $(BUILD_DIR)/fahrzeug.elf $(wildcard paket/mod/*) $(PKG_BAU)
	$(PKG_BAU) $@ paket/fahrzeug.inf $(BUILD_DIR)/fahrzeug.elf=FAHRZEUG.ELF \
		paket/mod/BEISPIEL.FZG=MOD\\BEISPIEL.FZG paket/mod/VORLAGE.TXT=MOD\\VORLAGE.TXT paket/mod/LIESMICH.TXT=MOD\\LIESMICH.TXT

$(BUILD_DIR)/WUERFELWERK.PKG: paket/wuerfelwerk.inf $(BUILD_DIR)/wuerfelwerk.elf $(PKG_BAU)
	$(PKG_BAU) $@ paket/wuerfelwerk.inf $(BUILD_DIR)/wuerfelwerk.elf=WUERFELWERK.ELF

$(BUILD_DIR)/REMOTE.PKG: paket/remote.inf $(BUILD_DIR)/remote.elf $(PKG_BAU)
	$(PKG_BAU) $@ paket/remote.inf $(BUILD_DIR)/remote.elf=REMOTE.ELF

$(BUILD_DIR)/VM.PKG: paket/vm.inf $(BUILD_DIR)/vm.elf $(PKG_BAU)
	$(PKG_BAU) $@ paket/vm.inf $(BUILD_DIR)/vm.elf=VM.ELF

$(BUILD_DIR)/BEISPIEL.PKG: paket/beispiel.inf $(BUILD_DIR)/hello.elf $(BUILD_DIR)/widgettest.elf $(PKG_BAU)
	$(PKG_BAU) $@ paket/beispiel.inf $(BUILD_DIR)/hello.elf=HELLO.ELF $(BUILD_DIR)/widgettest.elf=WIDGETTEST.ELF

# Linux-Testpaket (Laufzeit=Linux): braucht am Bau-PC ein statisch linkbares gcc (glibc-static); fehlt es, wird es uebersprungen.
LINUX_STATISCH := $(shell echo 'int main(void){return 0;}' | gcc -static -x c - -o /dev/null 2>/dev/null && echo ja)
$(BUILD_DIR)/linuxtest-%.elf: paket/linuxtest/%.c | $(BUILD_DIR)
	gcc -static -O1 -o $@ $< -lm
$(BUILD_DIR)/LINUXTEST.PKG: paket/linuxtest.inf $(BUILD_DIR)/linuxtest-hallo.elf $(BUILD_DIR)/linuxtest-eingabe.elf $(BUILD_DIR)/linuxtest-selbsttest.elf $(PKG_BAU)
	$(PKG_BAU) $@ paket/linuxtest.inf $(BUILD_DIR)/linuxtest-hallo.elf=hallo.elf $(BUILD_DIR)/linuxtest-eingabe.elf=eingabe.elf $(BUILD_DIR)/linuxtest-selbsttest.elf=selbsttest.elf

# Emulator-/Schicht-Pakete: LINUX.PKG (Linux-Terminal, .deb-Installer) und WINDOWS.PKG (Windows-Schicht). Die Programme sind vorgebaut
# (paket/werkzeuge_bauen.sh), damit am Bau-PC weder statisches gcc noch mingw noetig ist.
$(BUILD_DIR)/LINUX.PKG: paket/linux.inf paket/linuxwerk/debinst.elf paket/linuxwerk/lsh.elf $(PKG_BAU)
	$(PKG_BAU) $@ paket/linux.inf paket/linuxwerk/debinst.elf=debinst.elf paket/linuxwerk/lsh.elf=lsh.elf

$(BUILD_DIR)/WINDOWS.PKG: paket/windows.inf paket/windowswerk/winschicht.exe $(PKG_BAU)
	$(PKG_BAU) $@ paket/windows.inf paket/windowswerk/winschicht.exe=winschicht.elf

$(BUILD_DIR)/AMEISEN3D.PKG: paket/ameisen3d.inf $(BUILD_DIR)/ameisen3d.elf $(PKG_BAU)
	$(PKG_BAU) $@ paket/ameisen3d.inf $(BUILD_DIR)/ameisen3d.elf=AMEISEN3D.ELF

$(BUILD_DIR)/cadwerkstatt.elf: userprog/cadwerkstatt.c userlib/werkkern.h userlib/cadcsg.h userlib/w95math.h userlib/spiel.h userlib/w95lib.c userlib/w95lib.h userlib/leiste.h userlib/dateidialog.h \
                    userlib/framebuffer_user.c userlib/framebuffer.h \
                    kernel/widgets.c kernel/font.c kernel/font_gross.c | $(BUILD_DIR)
	$(CC) $(USER_CFLAGS) -O2 -o $@ $< userlib/w95lib.c \
	      userlib/framebuffer_user.c kernel/widgets.c kernel/font.c kernel/font_gross.c
	$(PRUEFE_GROESSE)

$(BUILD_DIR)/CADWERKSTATT.PKG: paket/cadwerkstatt.inf $(BUILD_DIR)/cadwerkstatt.elf $(PKG_BAU)
	$(PKG_BAU) $@ paket/cadwerkstatt.inf $(BUILD_DIR)/cadwerkstatt.elf=CADWERKSTATT.ELF

$(BUILD_DIR)/KOMMANDANT3D.PKG: paket/kommandant3d.inf $(BUILD_DIR)/kommandant3d.elf $(PKG_BAU)
	$(PKG_BAU) $@ paket/kommandant3d.inf $(BUILD_DIR)/kommandant3d.elf=KOMMANDANT3D.ELF

PAKETE = $(BUILD_DIR)/LINUX.PKG $(BUILD_DIR)/WINDOWS.PKG $(BUILD_DIR)/FAHRZEUG.PKG $(BUILD_DIR)/BEISPIEL.PKG $(BUILD_DIR)/REMOTE.PKG $(BUILD_DIR)/VM.PKG $(BUILD_DIR)/WUERFELWERK.PKG $(BUILD_DIR)/AMEISEN3D.PKG $(BUILD_DIR)/KOMMANDANT3D.PKG $(BUILD_DIR)/CADWERKSTATT.PKG
ifeq ($(LINUX_STATISCH),ja)
PAKETE += $(BUILD_DIR)/LINUXTEST.PKG
endif

# Linux-Dateisystem fuer die Linux-Laufzeit (LINUX.000, .001, ... je 256 MB, gebaut mit tools/rootfs/bauen.sh).
# Liegen Teile in linux/, kommen sie auf das Live-Medium nach C:\ (dort sucht sie die Linux-Laufzeit, und der
# Installer kopiert sie mit). Die EFI-Partition waechst dafuer (mindestens Groesse der Teile + 64 MB, siehe ESP_MB:
# insgesamt 2 GB), damit das Abbild auch auf dem Live-Medium wachsen kann (linux_ext.c legt bei Bedarf weitere Teile an).
LINUX_TEILE := $(sort $(wildcard linux/LINUX.[0-9][0-9][0-9]))
LINUX_MB    := $(if $(LINUX_TEILE),$(shell echo $$(( ( $$(du -bc $(LINUX_TEILE) | tail -1 | cut -f1) + 1048575 ) / 1048576 + 64 ))),0)

# Mit Linux-Teilen ist das ganze Abbild 2 GB gross (EFI-Partition 2046 MB): Platz fuer wachsende Linux-Teile, Pakete
# und Programme auf dem Live-Medium. Brauchen die Teile mehr, waechst es mit. Ohne Linux-Teile 256 MB (die 62 MB von frueher reichten nicht mehr).
ESP_MB      = $(shell m=$$(( 256 + $(LINUX_MB) )); if [ $(LINUX_MB) -gt 0 ] && [ $$m -lt 2046 ]; then m=2046; fi; echo $$m)
ESP_SECTORS = $(shell echo $$(( $(ESP_MB) * 2048 )))
ESP_START   = 2048
ESP_OFFSET  = $(shell echo $$(( $(ESP_START) * 512 )))
# Das Dateisystem wird direkt im Image angelegt (mtools mit Versatz): kein zweites, gleich grosses esp.img
ESP_IMG     = $(BUILD_DIR)/win95os.img@@$(ESP_OFFSET)
ESP_GUID    = C12A7328-F81F-11D2-BA4B-00A0C93EC93B

# Bauzeitpunkt der mitgelieferten Programme und Pakete (C:\WIN95OS\STAND.DAT, kernel/get95.c): damit 95get eine aeltere
# Datei aus einer Quelle nicht als neuer anbietet. SOURCE_DATE_EPOCH setzt den Zeitpunkt fest.
STAND_DATEIEN = $(BUILD_DIR)/kernel.bin $(BUILD_DIR)/BOOTX64.EFI $(BUILD_DIR)/BOOTMGR.EFI $(USER_ELFS) $(PAKETE) $(LINUX_TEILE)
$(BUILD_DIR)/STAND.DAT: $(STAND_DATEIEN) $(wildcard klaenge/*.WAV schriften/* lizenzen/*.TXT lizenzen/LINUX/*.TXT opengl/win64/*.dll opengl/win32/*.dll) tools/erstelle_stand.py tools/erstelle_update.py | $(BUILD_DIR)
	python3 tools/erstelle_stand.py $@ $(STAND_DATEIEN)

$(BUILD_DIR)/win95os.img: $(BUILD_DIR)/STAND.DAT $(wildcard klaenge/*.WAV schriften/*) $(BUILD_DIR)/BOOTX64.EFI $(BUILD_DIR)/BOOTMGR.EFI $(BUILD_DIR)/kernel.bin $(BUILD_DIR)/kernel.sum $(BUILD_DIR)/BOOTX64.SUM $(BUILD_DIR)/BOOTMGR.SUM $(USER_ELFS) $(PAKETE) $(LINUX_TEILE) $(wildcard lizenzen/*.TXT lizenzen/LINUX/*.TXT) $(wildcard opengl/win64/*.dll opengl/win32/*.dll)
	@echo "═══ Erstelle bootbares GPT-Image mit ESP ═══"
	# Platte anlegen (256 MB EFI-Partition, mit Linux-Teilen 2 GB Abbild) und mit GPT partitionieren
	rm -f $@ $(BUILD_DIR)/esp.img
	truncate -s $$(( $(ESP_MB) + 2 ))M $@
	@printf 'label: gpt\nstart=$(ESP_START), size=$(ESP_SECTORS), type=$(ESP_GUID), name="EFI System"\n' \
		| sfdisk --quiet $@
	mformat -i $(ESP_IMG) -T $(ESP_SECTORS) -h 64 -s 32 -F -v WIN95OS ::
	# EFI-Verzeichnisstruktur erstellen
	mmd -i $(ESP_IMG) ::/EFI
	mmd -i $(ESP_IMG) ::/EFI/BOOT
	# Bootloader kopieren (Live-Medium bootet weiterhin direkt BOOTX64.EFI,
	# siehe boot/bootmgr.c-Kommentar "Live-Medium bewusst kein Menuepunkt")
	mcopy -i $(ESP_IMG) $(BUILD_DIR)/BOOTX64.EFI ::/EFI/BOOT/BOOTX64.EFI
	mcopy -i $(ESP_IMG) $(BUILD_DIR)/BOOTX64.SUM ::/EFI/BOOT/BOOTX64.SUM
	# Bootmanager zusaetzlich ablegen (Bootmanager-Schritt 6) — auf dem
	# Live-Medium selbst ungenutzt, dient installer_boot.c als Quelle
	# beim Bootfaehig-Machen einer frisch installierten Zielplatte.
	mcopy -i $(ESP_IMG) $(BUILD_DIR)/BOOTMGR.EFI ::/EFI/BOOT/BOOTMGR.EFI
	mcopy -i $(ESP_IMG) $(BUILD_DIR)/BOOTMGR.SUM ::/EFI/BOOT/BOOTMGR.SUM
	# Kernel kopieren
	mcopy -i $(ESP_IMG) $(BUILD_DIR)/kernel.bin ::/kernel.bin
	mcopy -i $(ESP_IMG) $(BUILD_DIR)/kernel.sum ::/KERNEL.SUM
	# Marker-Datei fuer die Startauswahl (Phase 9): kennzeichnet dieses
	# Image als "Live-Medium, wie ausgeliefert" (im Gegensatz zu einer
	# frisch vom Installer bespielten Platte, die beide beim allerersten
	# Boot noch kein SYSTEM.DAT haben — siehe PHASE9_STATUS.md). Wird
	# vom Installer bewusst NICHT mitkopiert (Plan-Abschnitt 8).
	mmd -i $(ESP_IMG) ::/WIN95OS
	mmd -i $(ESP_IMG) ::/WIN95OS/SYSTEM
	touch $(BUILD_DIR)/LIVEMEDIUM.DAT
	mcopy -i $(ESP_IMG) $(BUILD_DIR)/LIVEMEDIUM.DAT ::/WIN95OS/LIVEMEDIUM.DAT
	mcopy -i $(ESP_IMG) $(BUILD_DIR)/STAND.DAT ::/WIN95OS/STAND.DAT
	# Mitgelieferte Systemklaenge (selbst synthetisiert, siehe
	# tools/klaenge_erzeugen.py) — der Installer kopiert C:\WIN95OS komplett mit.
	mmd -i $(ESP_IMG) ::/WIN95OS/KLAENGE
	@for w in klaenge/*.WAV; do \
		mcopy -i $(ESP_IMG) $$w ::/WIN95OS/KLAENGE/$$(basename $$w); \
	done
	# Systemschriften fuer DirectWrite (userlib/windows_helfer/dwrite.c sucht C:\Windows\Fonts, sonst \WIN95OS\SCHRIFTEN);
	# Herkunft und Lizenzen: HERKUNFT.md, Lizenztexte liegen im Ordner mit.
	mmd -i $(ESP_IMG) ::/WIN95OS/SCHRIFTEN
	@for s in schriften/*; do \
		mcopy -i $(ESP_IMG) $$s ::/WIN95OS/SCHRIFTEN/$$(basename $$s); \
	done
	# Lizenztexte der Fremdteile (siehe HERKUNFT.md) nach C:\WIN95OS\Lizenzen, mit Unterordner LINUX
	mmd -i $(ESP_IMG) ::/WIN95OS/Lizenzen ::/WIN95OS/Lizenzen/LINUX
	mcopy -i $(ESP_IMG) lizenzen/*.TXT ::/WIN95OS/Lizenzen/
	mcopy -i $(ESP_IMG) lizenzen/LINUX/*.TXT ::/WIN95OS/Lizenzen/LINUX/
	# OpenGL-Laufzeit fuer Windows-Programme (Mesa, Software-Renderer; siehe OPENGL_STATUS.md): 64 und 32 Bit
	mmd -i $(ESP_IMG) ::/WIN95OS/OPENGL ::/WIN95OS/OPENGL/64 ::/WIN95OS/OPENGL/32
	mcopy -i $(ESP_IMG) opengl/win64/*.dll ::/WIN95OS/OPENGL/64/
	mcopy -i $(ESP_IMG) opengl/win32/*.dll ::/WIN95OS/OPENGL/32/
	# Programme-Verzeichnis erstellen
	# "Programme" hat 9 Zeichen und passt nicht in 8.3 — mtools
	# legt deshalb einen langen Dateinamen an, intern heisst der
	# Ordner PROGRA~1. Das ist in Ordnung: Seit die Auflistung
	# lange Namen liest, erscheint ueberall "Programme".
	mmd -i $(ESP_IMG) ::/Programme
	# User-Programme kopieren
	# Namen in Grossbuchstaben ablegen: FAT32 speichert 8.3-Namen
	# ohnehin gross. Bei kleingeschriebenen Namen legt mtools einen
	# langen Dateinamen an, und der Kurzname kann dann HELLO~1.ELF
	# heissen — dann findet "run HELLO.ELF" die Datei nicht.
	@for elf in $(USER_ELFS); do \
		name=$$(basename $$elf | tr 'a-z' 'A-Z'); \
		echo "  Kopiere $$name"; \
		mcopy -i $(ESP_IMG) $$elf ::/Programme/$$name; \
	done
	# Programmpakete (.PKG): Doppelklick im Explorer installiert nach C:\PROGRAMME(Ix64)
	mmd -i $(ESP_IMG) ::/Pakete
	@for pk in $(PAKETE); do \
		echo "  Paket $$(basename $$pk)"; \
		mcopy -i $(ESP_IMG) $$pk ::/Pakete/$$(basename $$pk); \
	done
	# Linux-Dateisystem (siehe LINUX_TEILE oben)
	@for t in $(LINUX_TEILE); do \
		echo "  Linux-Teil $$(basename $$t)"; \
		mcopy -i $(ESP_IMG) $$t ::/$$(basename $$t); \
	done
	@echo "═══ Image fertig: $@ ═══"
	@sfdisk -l $@ | tail -3

# ─── Manueller Update-Ordner (zum Kopieren auf das Ziellaufwerk) ───
# Anders als "python3 tools/erstelle_update.py" (Online-Update mit UPDATE.DAT/UPDATE.SIG) ist das hier ein Ordner im
# Aufbau des Ziellaufwerks (Wurzel = W:\ bzw. die EFI-Partition) mit ALLEN Dateien, auch den .SUM-Pruefsummen:
#   KERNEL.BIN KERNEL.SUM  EFI\WIN95OS\BOOTX64.EFI/.SUM BOOTMGR.EFI/.SUM  Programme\*.ELF  Pakete\*.PKG  LINUX.0xx
# "make update-ordner" legt build/update/ an, "make update-zip" packt daraus build/win95os-update.zip (Kopieren z. B. mit
# Copy-Item .\* W:\ -Recurse -Force). Linux-Teile (linux/LINUX.0xx) liegen nur bei, wenn sie vorhanden sind (je 256 MB).
UPDATE_ORDNER = $(BUILD_DIR)/update
UPDATE_ZIP    = $(BUILD_DIR)/win95os-update.zip
# Bootdateien: installiertes System = EFI\WIN95OS\ (BOOTX64.EFI/.SUM = Lader, BOOTMGR.EFI/.SUM = Bootmanager).
# EFI\BOOT\ ist dort nur der Rueckfall (Loader BOOTX64.EFI, haelt das Update selbst aktuell) und steht nicht im Paket:
# Windows legt dort bei seiner Installation seinen eigenen Rueckfall ab. Live-Medium (Stick/Release-Abbild): "make update-zip UPDATE_LIVE=1"
# legt die Bootdateien nach EFI\BOOT\ (dort liegen Lader und Bootmanager nebeneinander).
UPDATE_BOOTDIR = $(if $(UPDATE_LIVE),EFI/BOOT,EFI/WIN95OS)
update-ordner: $(BUILD_DIR)/BOOTX64.EFI $(BUILD_DIR)/BOOTMGR.EFI $(BUILD_DIR)/kernel.bin $(BUILD_DIR)/kernel.sum $(BUILD_DIR)/BOOTX64.SUM $(BUILD_DIR)/BOOTMGR.SUM $(USER_ELFS) $(PAKETE) $(LINUX_TEILE) $(BUILD_DIR)/STAND.DAT
	rm -rf $(UPDATE_ORDNER)
	mkdir -p $(UPDATE_ORDNER)/$(UPDATE_BOOTDIR) $(UPDATE_ORDNER)/Programme $(UPDATE_ORDNER)/Pakete
	cp $(BUILD_DIR)/kernel.bin $(UPDATE_ORDNER)/KERNEL.BIN
	cp $(BUILD_DIR)/kernel.sum $(UPDATE_ORDNER)/KERNEL.SUM
	# Lizenztexte mitgeben: bestehende Installationen bekommen sonst neue Hinweise nie (C:\WIN95OS\Lizenzen)
	mkdir -p $(UPDATE_ORDNER)/WIN95OS/Lizenzen/LINUX
	cp lizenzen/*.TXT $(UPDATE_ORDNER)/WIN95OS/Lizenzen/
	cp lizenzen/LINUX/*.TXT $(UPDATE_ORDNER)/WIN95OS/Lizenzen/LINUX/
	# OpenGL-Laufzeit fuer Windows-Programme mitgeben (C:\WIN95OS\OPENGL), wie im Image
	mkdir -p $(UPDATE_ORDNER)/WIN95OS/OPENGL/64 $(UPDATE_ORDNER)/WIN95OS/OPENGL/32
	cp opengl/win64/*.dll $(UPDATE_ORDNER)/WIN95OS/OPENGL/64/
	cp opengl/win32/*.dll $(UPDATE_ORDNER)/WIN95OS/OPENGL/32/
	# Klaenge, Schriften (samt Lizenztexten) und STAND.DAT, wie im Image
	mkdir -p $(UPDATE_ORDNER)/WIN95OS/KLAENGE $(UPDATE_ORDNER)/WIN95OS/SCHRIFTEN
	cp klaenge/*.WAV $(UPDATE_ORDNER)/WIN95OS/KLAENGE/
	cp schriften/* $(UPDATE_ORDNER)/WIN95OS/SCHRIFTEN/
	cp $(BUILD_DIR)/STAND.DAT $(UPDATE_ORDNER)/WIN95OS/
	cp $(BUILD_DIR)/BOOTX64.EFI $(BUILD_DIR)/BOOTX64.SUM $(BUILD_DIR)/BOOTMGR.EFI $(BUILD_DIR)/BOOTMGR.SUM $(UPDATE_ORDNER)/$(UPDATE_BOOTDIR)/
	@for elf in $(USER_ELFS); do cp $$elf $(UPDATE_ORDNER)/Programme/$$(basename $$elf | tr 'a-z' 'A-Z'); done
	@for pk in $(PAKETE); do cp $$pk $(UPDATE_ORDNER)/Pakete/$$(basename $$pk); done
	@for t in $(LINUX_TEILE); do cp $$t $(UPDATE_ORDNER)/$$(basename $$t); done
	@echo "═══ Update-Ordner fertig: $(UPDATE_ORDNER) (Bootdateien nach $(UPDATE_BOOTDIR)) ═══"

update-zip: update-ordner
	@command -v zip >/dev/null 2>&1 || { echo "zip fehlt (apt install zip)"; exit 1; }
	rm -f $(UPDATE_ZIP)
	cd $(UPDATE_ORDNER) && zip -qr ../win95os-update.zip .
	@echo "═══ Update-Archiv fertig: $(UPDATE_ZIP) ═══"

# ─── Image fuer die QEMU-USB-Tests (test-usb / debug-usb) ───
# QEMU hat IMMER eine PS/2-Maus. Win95OS ueberspringt USB aber absichtlich,
# solange eine PS/2-Maus bestaetigt ist (siehe usbcfg.h -- Schutz fuer
# Boards mit BIOS-PS/2-Emulation), es sei denn, C:\SYSTEM\USBCFG.DAT
# schaltet "USB trotzdem verwenden" ein. Nach jedem "make clean" ist diese
# Datei weg -- dann laeuft in QEMU KEIN USB, und weil QEMU Tastatur-
# eingaben an das zuletzt angelegte Geraet (die usb-kbd) schickt, geht
# die Tastatur gar nicht mehr. Deshalb: eine Kopie des Images mit
# vorbelegter Einstellung (4 Byte: int 1). Das normale Image (Hardware)
# bleibt unveraendert -- dort gilt weiter die sichere Vorgabe.
USBTEST_IMG = $(BUILD_DIR)/win95os-usbtest.img

$(USBTEST_IMG): $(BUILD_DIR)/win95os.img
	cp $(BUILD_DIR)/win95os.img $(USBTEST_IMG)
	printf '\001\000\000\000' > $(BUILD_DIR)/USBCFG.DAT
	mmd -i $(USBTEST_IMG)@@$(ESP_OFFSET) ::/SYSTEM
	mcopy -i $(USBTEST_IMG)@@$(ESP_OFFSET) $(BUILD_DIR)/USBCFG.DAT ::/SYSTEM/USBCFG.DAT
	@echo "  USB-Test-Image mit vorbelegtem 'USB trotz PS/2 erzwingen': $(USBTEST_IMG)"

# ─── Build-Verzeichnis ───
$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

# ─── Beschreibbare VARS-Kopie ───
# OVMF braucht zwingend eine beschreibbare zweite Pflash fuer sein
# NVRAM (Boot-Variablen etc.). Ohne sie verhaelt sich der Boot
# Manager unzuverlaessig — Optionen lassen sich zwar anwaehlen,
# starten aber nicht wirklich. Wird bei jedem Lauf aus der
# System-VARS-Datei frisch kopiert (readonly=on wuerde reichen,
# aber QEMU verlangt fuer die zweite Pflash eine eigene Datei).
$(BUILD_DIR)/OVMF_VARS.fd: | $(BUILD_DIR)
	cp $(OVMF_VARS) $@

# ═══════════════════════════════════════════════════════════════
# QEMU
# ═══════════════════════════════════════════════════════════════

# RAM: 2048M statt vorher 512M (siehe pmm.c/RAM_ERKENNUNG.md) — die
# feste 512-MB-Obergrenze im PMM ist gefallen, echte autonome
# RAM-Erkennung bis 3,5 GB moeglich. 2048M testet das mit gutem
# Abstand ueber die alte Grenze, ohne die neue (3584 MB) auszureizen.
run: $(BUILD_DIR)/win95os.img $(BUILD_DIR)/OVMF_VARS.fd
	@echo "═══ Starte Win95OS in QEMU ═══"
	@echo "Maus: Klicke ins Fenster, Ctrl+Alt+G zum Loslassen"
	@echo "Netzwerk (RTL8139): ipconfig 10.0.2.15 255.255.255.0 10.0.2.2"
	qemu-system-x86_64 \
	    -drive if=pflash,format=raw,readonly=on,file=$(OVMF_CODE) \
	    -drive if=pflash,format=raw,file=$(BUILD_DIR)/OVMF_VARS.fd \
	    -drive format=raw,file=$(BUILD_DIR)/win95os.img \
	    -m 2048M \
	    -serial stdio \
	    -vga std \
	    -netdev user,id=net0 \
	    -device rtl8139,netdev=net0,id=nic0 \
	    -machine q35,i8042=on

# ── Testlauf auf der Standardmaschine (i440fx) ──
# Auf q35 haengen Platten am AHCI-Controller, den ata.c noch nicht
# kennt — dort erscheint "Kein Laufwerk erkannt" und FAT32 bleibt
# ungetestet. i440fx nutzt den klassischen ATA-Port.
#
# Ausgangspunkt — kein USB-Geraet angehaengt. Fuer USB-Tests siehe
# test-usb weiter unten.
test: $(BUILD_DIR)/win95os.img $(BUILD_DIR)/OVMF_VARS.fd
	@echo "═══ Win95OS auf i440fx (mit Festplatte) ═══"
	qemu-system-x86_64 \
	    -drive if=pflash,format=raw,readonly=on,file=$(OVMF_CODE) \
	    -drive if=pflash,format=raw,file=$(BUILD_DIR)/OVMF_VARS.fd \
	    -drive format=raw,file=$(BUILD_DIR)/win95os.img \
	    -m 2048M \
	    -serial stdio \
	    -vga std \
	    -net none

# ── Testlauf mit USB (xHCI, Maus + Tastatur hinter einem Hub, USB-Stick) ──
# Phase 8a: xHCI ist die Zielarchitektur fuer echte Hardware (B850
# Pro-A hat nur xHCI, kein UHCI) — QEMUs xHCI-Emulation gilt zudem als
# deutlich aktiver gepflegt als die aeltere UHCI-Emulation.
#
# Maus/Tastatur haengen absichtlich HINTER einem emulierten Hub
# (usb-hub), nicht direkt am Root-Port — genau das reale Bild vom
# B850 Pro-A (interner Genesys-Logic-Hub am Rear-I/O, siehe
# XHCI_REAL_HARDWARE_BUG.md), damit usb_hub.c auch in QEMU getestet
# wird, nicht nur auf echter Hardware. Der USB-Stick haengt direkt am
# Root-Port (usb_msc.c braucht dafuer keinen Hub).
test-usb: $(USBTEST_IMG) $(BUILD_DIR)/OVMF_VARS.fd $(BUILD_DIR)/usbstick.img
	@echo "═══ Win95OS auf i440fx (mit Festplatte, xHCI: Hub+Maus+Tastatur, USB-Stick) ═══"
	qemu-system-x86_64 \
	    -drive if=pflash,format=raw,readonly=on,file=$(OVMF_CODE) \
	    -drive if=pflash,format=raw,file=$(BUILD_DIR)/OVMF_VARS.fd \
	    -drive format=raw,file=$(USBTEST_IMG) \
	    -m 2048M \
	    -serial stdio \
	    -vga std \
	    -device qemu-xhci,id=xhci \
	    -device usb-hub,bus=xhci.0,port=1 \
	    -device usb-mouse,bus=xhci.0,port=1.1 \
	    -device usb-kbd,bus=xhci.0,port=1.2 \
	    -drive if=none,id=usbstick,format=raw,file=$(BUILD_DIR)/usbstick.img \
	    -device usb-storage,drive=usbstick,bus=xhci.0 \
	    -net none

# ── Wie test-usb, aber mit angehaltener CPU + GDB-Server ──
# Fuer das gezielte Aufspueren des USB-Massenspeicher-Einfrierens:
# QEMU startet angehalten (-S), wartet auf GDB (-s = Port 1234), damit
# man den exakten Stillstandspunkt live inspizieren kann statt nur aus
# Log-Zeilen zu erraten.
debug-usb: $(USBTEST_IMG) $(BUILD_DIR)/OVMF_VARS.fd $(BUILD_DIR)/usbstick.img
	@echo "═══ Debug-Modus mit USB (Hub+Maus+Tastatur+Stick): GDB auf localhost:1234 ═══"
	qemu-system-x86_64 \
	    -drive if=pflash,format=raw,readonly=on,file=$(OVMF_CODE) \
	    -drive if=pflash,format=raw,file=$(BUILD_DIR)/OVMF_VARS.fd \
	    -drive format=raw,file=$(USBTEST_IMG) \
	    -m 2048M \
	    -serial stdio \
	    -vga std \
	    -device qemu-xhci,id=xhci \
	    -device usb-hub,bus=xhci.0,port=1 \
	    -device usb-mouse,bus=xhci.0,port=1.1 \
	    -device usb-kbd,bus=xhci.0,port=1.2 \
	    -drive if=none,id=usbstick,format=raw,file=$(BUILD_DIR)/usbstick.img \
	    -device usb-storage,drive=usbstick,bus=xhci.0 \
	    -net none \
	    -s -S

# Rohabbild fuer den emulierten USB-Stick, direkt mit FAT32 als
# "Superfloppy" formatiert (kein Partitionstabellen-Overhead, die
# FAT32-Struktur beginnt direkt bei Sektor 0) — passt genau zu der
# Adressierung, mit der usb_msc.c neu erkannte Sticks automatisch
# einzuhaengen versucht (siehe usb_msc.c: LBA 0). 64MB reichen zum
# Testen von usb_msc.c UND jetzt auch zum Testen, ob er als eigener
# Laufwerksbuchstabe im Explorer auftaucht.
#
# Braucht mkfs.vfat (Paket "dosfstools" — unter WSL/Ubuntu:
# sudo apt install dosfstools). Ohne dieses Tool bricht der Build
# an dieser Stelle ab; qemu-img allein reicht nicht, das erzeugt nur
# eine leere Datei ohne Dateisystem drauf.
$(BUILD_DIR)/usbstick.img: | $(BUILD_DIR)
	qemu-img create -f raw $@ 64M
	mkfs.vfat -F 32 -n WIN95STICK $@

# ── Testlauf mit AHCI (SATA) statt IDE/ATA ──
# Phase 8c: haengt die normale win95os.img als SATA-Platte an einen
# emulierten AHCI-Controller, statt als IDE/ATA wie beim normalen
# "test"-Ziel — testet ahci.c auf demselben, bereits funktionierenden
# Abbild, ohne extra Vorbereitung.
test-ahci: $(BUILD_DIR)/win95os.img $(BUILD_DIR)/OVMF_VARS.fd
	@echo "═══ Win95OS auf q35 (AHCI/SATA statt IDE) ═══"
	qemu-system-x86_64 \
	    -machine q35 \
	    -drive if=pflash,format=raw,readonly=on,file=$(OVMF_CODE) \
	    -drive if=pflash,format=raw,file=$(BUILD_DIR)/OVMF_VARS.fd \
	    -drive if=none,id=satadisk,format=raw,file=$(BUILD_DIR)/win95os.img \
	    -device ahci,id=ahci0 \
	    -device ide-hd,drive=satadisk,bus=ahci0.0 \
	    -m 2048M \
	    -serial stdio \
	    -vga std \
	    -net none

# ── Testlauf mit NVMe statt IDE/ATA ──
# Phase 8c: dasselbe Prinzip wie test-ahci, nur als emulierte
# PCIe-NVMe-SSD statt SATA.
test-nvme: $(BUILD_DIR)/win95os.img $(BUILD_DIR)/OVMF_VARS.fd
	@echo "═══ Win95OS auf q35 (NVMe statt IDE) ═══"
	qemu-system-x86_64 \
	    -machine q35 \
	    -drive if=pflash,format=raw,readonly=on,file=$(OVMF_CODE) \
	    -drive if=pflash,format=raw,file=$(BUILD_DIR)/OVMF_VARS.fd \
	    -drive if=none,id=nvmedisk,format=raw,file=$(BUILD_DIR)/win95os.img \
	    -device nvme,drive=nvmedisk,serial=deadbeef \
	    -m 2048M \
	    -serial stdio \
	    -vga std \
	    -net none

# ── Testlaeufe mit Audio-Hardware (Phase 10a) ──
# Beide starten interaktiv mit Bildschirm — im Desktop eine
# Eingabeaufforderung oeffnen und "tontest" eingeben (siehe shell.c):
# erzeugt eine 1s-440Hz-Testdatei (C:\TONTEST.WAV) und spielt sie ab.
# Boot-Log zeigt vorher schon "[ac97] AC'97-Codec gefunden und bereit."
# bzw. "[hda] Pfad gefunden: ..." wenn der jeweilige Treiber anspringt.
test-audio-ac97: $(BUILD_DIR)/win95os.img $(BUILD_DIR)/OVMF_VARS.fd
	@echo "═══ Win95OS mit AC'97-Audio (QEMU-Testpfad, siehe ac97.h) ═══"
	qemu-system-x86_64 \
	    -drive if=pflash,format=raw,readonly=on,file=$(OVMF_CODE) \
	    -drive if=pflash,format=raw,file=$(BUILD_DIR)/OVMF_VARS.fd \
	    -drive file=$(BUILD_DIR)/win95os.img,format=raw \
	    -device ac97 \
	    -m 256M \
	    -serial stdio \
	    -vga std \
	    -net none

test-audio-hda: $(BUILD_DIR)/win95os.img $(BUILD_DIR)/OVMF_VARS.fd
	@echo "═══ Win95OS mit Intel-HDA-Audio (echter Hardware-Weg, siehe hda.h) ═══"
	qemu-system-x86_64 \
	    -drive if=pflash,format=raw,readonly=on,file=$(OVMF_CODE) \
	    -drive if=pflash,format=raw,file=$(BUILD_DIR)/OVMF_VARS.fd \
	    -drive file=$(BUILD_DIR)/win95os.img,format=raw \
	    -device intel-hda -device hda-duplex \
	    -m 256M \
	    -serial stdio \
	    -vga std \
	    -net none

# ── Dateisystem pruefen ──
# Muss NACH einem Testlauf ausgefuehrt werden, sonst wird nur das
# unveraenderte Ausgangsimage geprueft.
fscheck: $(BUILD_DIR)/win95os.img
	@echo "═══ Pruefe Dateisystem mit fsck.vfat ═══"
	@LOOP=$$(sudo losetup -Pf --show $(BUILD_DIR)/win95os.img); \
	 echo "Loop-Geraet: $$LOOP"; \
	 sudo fsck.vfat -n $${LOOP}p1 || true; \
	 sudo losetup -d $$LOOP; \
	 echo "═══ fertig ═══"

debug: $(BUILD_DIR)/win95os.img $(BUILD_DIR)/OVMF_VARS.fd
	@echo "═══ Debug-Modus: GDB auf localhost:1234 ═══"
	qemu-system-x86_64 \
	    -drive if=pflash,format=raw,readonly=on,file=$(OVMF_CODE) \
	    -drive if=pflash,format=raw,file=$(BUILD_DIR)/OVMF_VARS.fd \
	    -drive format=raw,file=$(BUILD_DIR)/win95os.img \
	    -m 2048M \
	    -serial stdio \
	    -vga std \
	    -net none \
	    -machine q35,i8042=on \
	    -s -S \
	    -d int,cpu_reset

# ═══════════════════════════════════════════════════════════════
# Aufräumen
# ═══════════════════════════════════════════════════════════════

clean:
	rm -f $(KERN_OBJECTS) $(QJS_C_OBJ)
	rm -f kernel/ap_trampoline_offsets.h
	rm -rf $(BUILD_DIR)

# ── Testlauf mit RTL8139-Netzwerkkarte (Phase 8b) ──
# QEMUs eingebautes User-Mode-Networking (SLIRP) braucht keine
# Root-Rechte und kein echtes Host-Netzwerk-Setup. Das virtuelle
# Gateway 10.0.2.2 beantwortet ICMP Echo Requests zuverlaessig —
# "ping 10.0.2.2" in der Win95OS-Shell ist damit der erste end-to-end-
# Test der gesamten Kette (rtl8139.c -> eth.c -> ip.c -> icmp.c).
# Vorher in der Shell: ipconfig 10.0.2.15 255.255.255.0 10.0.2.2
test-net: $(BUILD_DIR)/win95os.img $(BUILD_DIR)/OVMF_VARS.fd
	@echo "═══ Win95OS mit RTL8139 (QEMU User-Mode-Networking) ═══"
	@echo "In der Shell zuerst: ipconfig 10.0.2.15 255.255.255.0 10.0.2.2"
	@echo "Dann: ping 10.0.2.2"
	qemu-system-x86_64 \
	    -drive if=pflash,format=raw,readonly=on,file=$(OVMF_CODE) \
	    -drive if=pflash,format=raw,file=$(BUILD_DIR)/OVMF_VARS.fd \
	    -drive format=raw,file=$(BUILD_DIR)/win95os.img \
	    -m 2048M \
	    -serial stdio \
	    -vga std \
	    -netdev user,id=net0 \
	    -device rtl8139,netdev=net0,id=nic0

# ── Testlauf mit Intel e1000 statt RTL8139 (Phase 8b) ──
# Gleiches Prinzip wie test-net, nur mit dem zweiten unterstuetzten
# Kartentyp — e1000 ist der Weg, der auch auf ECHTER Hardware
# vorkommt (RTL8139 bleibt reiner QEMU-Testweg). QEMUs "-device
# e1000" emuliert einen 82540EM (Geraete-ID 0x100E), genau den Chip,
# den e1000.c als Referenz nennt.
test-net-e1000: $(BUILD_DIR)/win95os.img $(BUILD_DIR)/OVMF_VARS.fd
	@echo "═══ Win95OS mit Intel e1000 (QEMU User-Mode-Networking) ═══"
	@echo "In der Shell zuerst: ipconfig 10.0.2.15 255.255.255.0 10.0.2.2"
	@echo "Dann: ping 10.0.2.2"
	qemu-system-x86_64 \
	    -drive if=pflash,format=raw,readonly=on,file=$(OVMF_CODE) \
	    -drive if=pflash,format=raw,file=$(BUILD_DIR)/OVMF_VARS.fd \
	    -drive format=raw,file=$(BUILD_DIR)/win95os.img \
	    -m 2048M \
	    -serial stdio \
	    -vga std \
	    -netdev user,id=net0 \
	    -device e1000,netdev=net0,id=nic0

# ── Testlauf mit virtio-net statt RTL8139/e1000 (Phase 8b) ──
# Einziger der fuenf Treiber mit einer wirklich offenen Spezifikation
# (OASIS-Norm) — siehe virtio_net.h. disable-modern=true erzwingt den
# reinen Legacy-Transport, den dieser Treiber ausschliesslich
# beherrscht (kein MMIO-Capability-basiertes "Modern"-Virtio).
test-net-virtio: $(BUILD_DIR)/win95os.img $(BUILD_DIR)/OVMF_VARS.fd
	@echo "═══ Win95OS mit virtio-net (QEMU User-Mode-Networking) ═══"
	@echo "In der Shell zuerst: ipconfig 10.0.2.15 255.255.255.0 10.0.2.2"
	@echo "Dann: ping 10.0.2.2"
	qemu-system-x86_64 \
	    -drive if=pflash,format=raw,readonly=on,file=$(OVMF_CODE) \
	    -drive if=pflash,format=raw,file=$(BUILD_DIR)/OVMF_VARS.fd \
	    -drive format=raw,file=$(BUILD_DIR)/win95os.img \
	    -m 2048M \
	    -serial stdio \
	    -vga std \
	    -netdev user,id=net0 \
	    -device virtio-net-pci,netdev=net0,id=nic0,disable-legacy=off,disable-modern=true

# ── Testlauf mit mehreren Kernen (Minimal-SMP, Schritt A) ──
# -smp 4 gibt QEMU vier virtuelle Kerne, jeder mit eigenem Local
# APIC in der emulierten MADT — genau das, was apic_lokale_kerne()
# ausliest. Serielle Konsole zeigt "[smp] Kern hat sich gemeldet."
# einmal PRO zusaetzlich gestartetem Kern (also 3x bei -smp 4), wenn
# alles funktioniert. Siehe SMP_STATUS.md fuer den aktuellen Stand —
# der Trampolin-Code (ap_trampoline.asm) ist bisher NICHT
# assemblertest-verifiziert.
test-smp: $(BUILD_DIR)/win95os.img $(BUILD_DIR)/OVMF_VARS.fd
	@echo "═══ Win95OS mit 4 Kernen (Minimal-SMP) ═══"
	@echo "Serielle Ausgabe beobachten: 3x '[smp] Kern hat sich gemeldet.' erwartet"
	qemu-system-x86_64 \
	    -drive if=pflash,format=raw,readonly=on,file=$(OVMF_CODE) \
	    -drive if=pflash,format=raw,file=$(BUILD_DIR)/OVMF_VARS.fd \
	    -drive format=raw,file=$(BUILD_DIR)/win95os.img \
	    -m 2048M \
	    -smp 4 \
	    -serial stdio \
	    -vga std \
	    -net none

# ── .vmdk fuer VirtualBox erzeugen (kein Boot-Ziel, nur die
# Formatkonvertierung — qemu-img liegt bereits neben qemu-system-x86_64) ──
# Zielort aenderbar: make vmdk VMDK_ZIEL=/pfad/win95os.vmdk
VMDK_ZIEL ?= $(HOME)/win95os.vmdk
vmdk: $(BUILD_DIR)/win95os.img
	qemu-img convert -f raw -O vmdk build/win95os.img $(VMDK_ZIEL)

# ═══════════════════════════════════════════════════════════════
# Hilfe
# ═══════════════════════════════════════════════════════════════

help:
	@echo "Win95OS Build System"
	@echo "═══════════════════"
	@echo "  make          Alles bauen"
	@echo "  make run      In QEMU starten"
	@echo "  make debug    Mit GDB-Debug starten"
	@echo "  make clean    Aufräumen"
	@echo "  make help     Diese Hilfe"
	@echo ""
	@echo "Voraussetzungen:"
	@echo "  gcc, nasm, ld, gnu-efi, qemu-system-x86_64, ovmf, mtools"
	@echo "  → ./scripts/setup-toolchain.sh installiert alles"
