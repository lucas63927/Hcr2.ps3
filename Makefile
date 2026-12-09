# Hill Climb Racing 2 (fan homebrew) - PS3 / PSL1GHT
#
# Requisitos: ps3toolchain instalado e variaveis de ambiente
#   export PS3DEV=/usr/local/ps3dev
#   export PSL1GHT=$PS3DEV
#   export PATH=$PATH:$PS3DEV/bin:$PS3DEV/ppu/bin
#
# Uso:   make        -> gera hcr2ps3.self
#        make pkg    -> gera hcr2ps3.pkg (instalavel via "Install Package Files")
#        make host   -> compila a versao de teste para PC (sem PS3)
#        make clean

ifeq ($(strip $(PS3DEV)),)
$(error Defina PS3DEV e PSL1GHT (veja o comentario no topo do Makefile))
endif
PSL1GHT ?= $(PS3DEV)

TARGET    := hcr2ps3
TITLE     := Hill Climb Racing 2
APPID     := HCRC00002
CONTENTID := UP0001-$(APPID)_00-0000000000000000
SFOXML    := sfo.xml
ICON0     := ICON0.PNG

PREFIX  := $(PS3DEV)/ppu/bin/powerpc64-ps3-elf-
CC      := $(PREFIX)gcc
SPRXLINKER := $(PS3DEV)/bin/sprxlinker
MAKE_SELF  := $(PS3DEV)/bin/make_self
MAKE_SELF_NPDRM := $(PS3DEV)/bin/make_self_npdrm
SFO     := $(PS3DEV)/bin/sfo.py
PKG     := $(PS3DEV)/bin/pkg.py

MACHDEP := -mcpu=cell -mhard-float -fmodulo-sched -ffunction-sections -fdata-sections
CFLAGS  := -O2 -Wall -std=gnu99 $(MACHDEP) -DPS3 -I$(PSL1GHT)/ppu/include -I$(PS3DEV)/portlibs/ppu/include -I.
LDFLAGS := $(MACHDEP) -Wl,--gc-sections -L$(PSL1GHT)/ppu/lib -L$(PS3DEV)/portlibs/ppu/lib
LIBS    := -lrsx -lgcm_sys -lio -lsysutil -lrt -llv2 -lm

SRC := main_ps3.c game.c assets.c
OBJ := $(SRC:.c=.o)

.PHONY: all pkg clean

all: $(TARGET).self

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

$(TARGET).elf: $(OBJ)
	$(CC) $(LDFLAGS) $(OBJ) $(LIBS) -o $@

$(TARGET).self: $(TARGET).elf
	$(SPRXLINKER) $<
	$(MAKE_SELF) $< $@

pkg: $(TARGET).elf
	$(SPRXLINKER) $<
	rm -rf build/pkg && mkdir -p build/pkg/USRDIR
	$(MAKE_SELF_NPDRM) $< build/pkg/USRDIR/EBOOT.BIN $(CONTENTID)
	$(SFO) --title "$(TITLE)" --appid "$(APPID)" -f $(SFOXML) build/pkg/PARAM.SFO
	cp $(ICON0) build/pkg/ICON0.PNG
	$(PKG) --contentid $(CONTENTID) build/pkg/ $(TARGET).pkg
	@echo "PKG pronto: $(TARGET).pkg"

clean:
	rm -rf build $(OBJ) $(TARGET).elf $(TARGET).self $(TARGET).pkg host_test
