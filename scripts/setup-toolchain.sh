#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Win95OS — Toolchain Setup Script
# Unterstützt: Ubuntu/Debian, Fedora, Arch Linux, macOS (Homebrew)

set -e

RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
NC='\033[0m'

echo -e "${GREEN}╔══════════════════════════════════════╗${NC}"
echo -e "${GREEN}║   Win95OS Toolchain Setup            ║${NC}"
echo -e "${GREEN}╚══════════════════════════════════════╝${NC}"
echo ""

# Detect OS
if [ -f /etc/os-release ]; then
    . /etc/os-release
    OS=$ID
elif [ "$(uname)" == "Darwin" ]; then
    OS="macos"
else
    echo -e "${RED}Unbekanntes Betriebssystem!${NC}"
    exit 1
fi

echo -e "${YELLOW}Erkannt: $OS${NC}"
echo ""

case $OS in
    ubuntu|debian)
        echo -e "${GREEN}[1/4] Pakete installieren (apt)...${NC}"
        sudo apt update
        sudo apt install -y \
            build-essential \
            nasm \
            qemu-system-x86 \
            ovmf \
            gnu-efi \
            mtools \
            dosfstools \
            fdisk \
            sbsigntool \
            xorriso \
            gdb \
            git

        OVMF_PATH="/usr/share/OVMF/OVMF_CODE.fd"
        ;;

    fedora)
        echo -e "${GREEN}[1/4] Pakete installieren (dnf)...${NC}"
        sudo dnf install -y \
            gcc \
            make \
            nasm \
            qemu-system-x86 \
            edk2-ovmf \
            gnu-efi-devel \
            mtools \
            xorriso \
            gdb \
            git

        OVMF_PATH="/usr/share/edk2/ovmf/OVMF_CODE.fd"
        ;;

    arch|manjaro)
        echo -e "${GREEN}[1/4] Pakete installieren (pacman)...${NC}"
        sudo pacman -Sy --noconfirm \
            base-devel \
            nasm \
            qemu-system-x86 \
            edk2-ovmf \
            gnu-efi-libs \
            mtools \
            xorriso \
            gdb \
            git

        OVMF_PATH="/usr/share/edk2/x64/OVMF_CODE.fd"
        ;;

    macos)
        echo -e "${GREEN}[1/4] Pakete installieren (Homebrew)...${NC}"
        if ! command -v brew &> /dev/null; then
            echo -e "${RED}Homebrew nicht gefunden! Bitte installieren: https://brew.sh${NC}"
            exit 1
        fi
        brew install \
            x86_64-elf-gcc \
            nasm \
            qemu \
            mtools \
            xorriso

        # OVMF muss manuell heruntergeladen werden auf macOS
        echo -e "${YELLOW}Hinweis: OVMF muss auf macOS manuell installiert werden.${NC}"
        echo "Download: https://retrage.github.io/edk2-nightly/"
        OVMF_PATH="./OVMF_CODE.fd"
        ;;

    *)
        echo -e "${RED}Distribution '$OS' nicht unterstützt.${NC}"
        echo "Benötigte Pakete: gcc, nasm, qemu-system-x86, ovmf, gnu-efi, mtools"
        exit 1
        ;;
esac

# Verify installations
echo ""
echo -e "${GREEN}[2/4] Installation prüfen...${NC}"

TOOLS=("gcc" "nasm" "qemu-system-x86_64" "mtools" "ld")
ALL_OK=true

for tool in "${TOOLS[@]}"; do
    if command -v $tool &> /dev/null; then
        echo -e "  ${GREEN}✓${NC} $tool"
    else
        echo -e "  ${RED}✗${NC} $tool FEHLT!"
        ALL_OK=false
    fi
done

# Check for OVMF
echo ""
echo -e "${GREEN}[3/4] OVMF (UEFI Firmware) prüfen...${NC}"

OVMF_SEARCH_PATHS=(
    "tools/ovmf/OVMF_CODE_4M.fd"
    "/usr/share/OVMF/OVMF_CODE_4M.fd"
    "/usr/share/OVMF/OVMF_CODE.fd"
    "/usr/share/edk2/ovmf/OVMF_CODE.fd"
    "/usr/share/edk2/x64/OVMF_CODE.fd"
    "/usr/share/qemu/OVMF_CODE.fd"
    "./OVMF_CODE.fd"
)

OVMF_FOUND=""
for path in "${OVMF_SEARCH_PATHS[@]}"; do
    if [ -f "$path" ]; then
        OVMF_FOUND=$path
        break
    fi
done

if [ -n "$OVMF_FOUND" ]; then
    echo -e "  ${GREEN}✓${NC} OVMF gefunden: $OVMF_FOUND"
else
    echo -e "  ${RED}✗${NC} OVMF nicht gefunden!"
    echo "    Bitte manuell installieren oder OVMF_CODE.fd ins Projektverzeichnis legen."
    ALL_OK=false
fi

# Check gnu-efi headers
echo ""
echo -e "${GREEN}[4/4] GNU-EFI Headers prüfen...${NC}"

EFI_SEARCH_PATHS=(
    "/usr/include/efi"
    "/usr/local/include/efi"
)

EFI_FOUND=""
for path in "${EFI_SEARCH_PATHS[@]}"; do
    if [ -d "$path" ]; then
        EFI_FOUND=$path
        break
    fi
done

if [ -n "$EFI_FOUND" ]; then
    echo -e "  ${GREEN}✓${NC} GNU-EFI Headers: $EFI_FOUND"
else
    echo -e "  ${YELLOW}!${NC} GNU-EFI Headers nicht unter Standardpfaden gefunden."
    echo "    Das Makefile sucht automatisch weitere Pfade."
fi

echo ""
echo "════════════════════════════════════════"
if [ "$ALL_OK" = true ]; then
    echo -e "${GREEN}Alles bereit! Du kannst jetzt bauen:${NC}"
    echo ""
    echo "  cd win95os"
    echo "  make run"
else
    echo -e "${YELLOW}Einige Tools fehlen noch. Bitte oben prüfen.${NC}"
fi
echo "════════════════════════════════════════"
