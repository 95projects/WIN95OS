# Win95OS Programm-SDK — eigene Programme (.ELF) und Pakete (.PKG) bauen.
# Anleitung: README.md. Laeuft auf einem Linux-Host (auch WSL) mit gcc.
#
#   make                         baut die Vorlage            -> build/TEXTANZEIGE.ELF
#   make PROG=vorlage/tonprobe   baut die Ton-Vorlage        -> build/TONPROBE.ELF
#   make PROG=vorlage/dreidprobe baut die 3D-Vorlage         -> build/DREIDPROBE.ELF
#   make PROG=eigene/meinprog    baut eigene/meinprog.c      -> build/MEINPROG.ELF
#   make paket [PROG=...]        baut zusaetzlich das Paket  -> build/<NAME>.PKG (braucht <PROG>.inf)
#   make neu NAME=meinprog       legt eigene/meinprog.c + .inf als Kopie der Vorlage an
#   make referenz                schreibt REFERENZ.md neu (aus den Headern unten)
#   make clean
#
# Die Bibliothek wird NICHT kopiert: das SDK benutzt dieselben Quellen wie das
# System (../userlib, ../kernel). So passt ein Programm immer zum Stand des
# Quellbaums, mit dem es gebaut wurde.

WIN95OS ?= ..
PROG    ?= vorlage/textanzeige
BUILD   ?= build

NAME  := $(notdir $(PROG))
GROSS := $(shell echo $(NAME) | tr 'a-z' 'A-Z')
ELF   := $(BUILD)/$(GROSS).ELF
PKG   := $(BUILD)/$(GROSS).PKG

CC     ?= gcc
CFLAGS  = -ffreestanding -nostdlib -static -I$(WIN95OS)/userlib -I$(WIN95OS)/kernel -mno-red-zone \
          -fno-stack-protector -msse2 -mfpmath=sse -fno-math-errno -Wall -O2 $(EXTRA_CFLAGS)

# Laufzeit jedes Programms (dieselben Dateien wie im Makefile des Systems)
LIB_SRC = $(WIN95OS)/userlib/w95lib.c $(WIN95OS)/userlib/framebuffer_user.c \
          $(WIN95OS)/kernel/widgets.c $(WIN95OS)/kernel/font.c $(WIN95OS)/kernel/font_gross.c \
          $(WIN95OS)/kernel/textedit.c
LIB_HDR = $(WIN95OS)/userlib/w95lib.h $(WIN95OS)/userlib/leiste.h $(WIN95OS)/userlib/dateidialog.h $(WIN95OS)/userlib/braucht.h $(WIN95OS)/userlib/dreid.h \
          $(WIN95OS)/userlib/framebuffer.h $(WIN95OS)/kernel/widgets.h

.PHONY: all paket neu referenz clean

all: $(ELF)

$(BUILD):
	mkdir -p $(BUILD)

# Grenze 0x600000: Code + statische Daten eines Programms muessen darunter enden
# (darueber liegen Stapel und sys_alloc). Grosse Puffer also mit sys_alloc() holen.
$(ELF): $(PROG).c $(LIB_SRC) $(LIB_HDR) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $(PROG).c $(LIB_SRC)
	@readelf -lW $@ | awk '/^ *LOAD/ { print $$3, $$6 }' | while read a b; do \
	    e=$$(( a + b )); if [ $$e -gt 6291456 ]; then echo "FEHLER: $@ ragt bis $$(printf 0x%X $$e) (Grenze 0x600000) - grosse Felder mit sys_alloc() holen"; rm -f $@; exit 1; fi; done
	@echo "fertig: $@ ($$(stat -c %s $@) Bytes)"

$(BUILD)/pkgbau: $(WIN95OS)/tools/pkgbau.c $(WIN95OS)/kernel/paketfmt.h | $(BUILD)
	gcc -O2 -iquote $(WIN95OS)/kernel -o $@ $(WIN95OS)/tools/pkgbau.c

# Zusaetzliche Dateien ins Paket: make paket DATEIEN="hilfe.txt=HILFE.TXT symbol.png=SYMBOL.PNG"
paket: $(PKG)
$(PKG): $(ELF) $(PROG).inf $(BUILD)/pkgbau
	$(BUILD)/pkgbau $@ $(PROG).inf $(ELF)=$(GROSS).ELF $(DATEIEN)
	@echo "fertig: $@"

neu:
	@test "$(origin NAME)" = "command line" || { echo "Bitte: make neu NAME=meinprog"; exit 1; }
	@n="$(NAME)"; g=$$(echo $$n | tr 'a-z' 'A-Z'); mkdir -p eigene; \
	 if [ -e eigene/$$n.c ]; then echo "eigene/$$n.c gibt es schon - nichts geaendert"; exit 1; fi; \
	 sed -e "s/TEXTANZEIGE/$$g/g" -e "s/textanzeige/$$n/g" vorlage/textanzeige.c > eigene/$$n.c; \
	 sed -e "s/TEXTANZEIGE/$$g/g" -e "s/^Name=Textanzeige/Name=$$n/" -e "s/|Textanzeige/|$$n/" vorlage/textanzeige.inf > eigene/$$n.inf; \
	 echo "angelegt: eigene/$$n.c und eigene/$$n.inf"; echo "bauen:    make PROG=eigene/$$n   (Paket: make paket PROG=eigene/$$n)"

referenz:
	python3 referenz_erzeugen.py $(WIN95OS) > REFERENZ.md
	@echo "fertig: REFERENZ.md"

clean:
	rm -rf $(BUILD)
