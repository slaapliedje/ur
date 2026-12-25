# Nintendo Entertainment System / Famicom — 6502 (Ricoh 2A03), built with cc65.
#
# The NES is a 6502 machine, so it reuses the shared C core via cc65 (just like the
# Atari/C64/Apple II). cc65's `nes` target emits a standard iNES NROM cartridge
# (32K PRG + 8K CHR, mapper 0). The plain build is local (hot-seat + vs-AI);
# ONLINE=1 adds FujiNet through the FujiNet NES cartridge.
NES_OUT     := $(BUILD_DIR)/nes
CL65        ?= cl65
# C (game) + any .s (hand-tuned asm) under src/nes.
NES_SOURCES := $(COMMON_SOURCES) $(UR_GAME_SRC) \
               $(wildcard $(SRC_DIR)/nes/*.c) $(wildcard $(SRC_DIR)/nes/*.s)
NES_FLAGS   := -t nes -O -I$(SRC_DIR)/nes $(COMMON_INC)
# The PixelLab title splash (tools/nes-title.py -> title_pic.h + title_chr.s,
# whose tiles fill CHR pattern table 1).
ifneq ($(wildcard $(SRC_DIR)/nes/title_pic.h),)
NES_FLAGS   += -DUR_NES_TITLE
endif

# ONLINE=1: the FujiNet-cartridge build (-DUR_NES_NET) -> ur-fujinet.nes. Links
# fujinet-lib's nes target (first shipped in v5.1.1, newer than the A8's pin) with
# its linker config, which keeps $FFF0-$FFF9 free for the "FUJI" claim; the cart
# paints its mailbox at $5000-$57FF and serves the 8K RAM at $6000.
# tools/nes-romstamp.py writes the claim and rejects read-modify-write
# instructions aimed at the mailbox's write-only pages ($5500-$57FF).
NES_FNLIB_VERSION ?= 5.1.1
NES_FNLIB_DIR := $(LIB_DIR)/fujinet-lib/nes
NES_FNLIB     := $(NES_FNLIB_DIR)/fujinet-nes-$(NES_FNLIB_VERSION).lib
NES_FNLIB_URL := https://github.com/FujiNetWIFI/fujinet-lib/releases/download/v$(NES_FNLIB_VERSION)/fujinet-lib-nes-$(NES_FNLIB_VERSION).zip

NES_NET_SOURCES := $(NES_SOURCES)
ifeq ($(CSP_COMPAT),1)   # old cc65: c_sp + the ldptr helpers fujinet-lib 5.1 calls
NES_NET_SOURCES += $(SRC_DIR)/atari/csp_compat.s $(SRC_DIR)/atari/ldptr_compat.s
endif

.PHONY: nes
ifeq ($(ONLINE),1)
nes: $(NES_FNLIB) | $(NES_OUT) ## Build the NES / Famicom target (ONLINE=1: FujiNet cart)
	$(CL65) $(NES_FLAGS) -DUR_NES_NET -I$(NES_FNLIB_DIR) \
	    -C $(SRC_DIR)/nes/nes-fujinet.cfg -m $(NES_OUT)/ur-fujinet.map \
	    -o $(NES_OUT)/ur-fujinet.nes $(NES_NET_SOURCES) $(NES_FNLIB)
	python3 -I tools/nes-romstamp.py --stamp --map $(NES_OUT)/ur-fujinet.map $(NES_OUT)/ur-fujinet.nes
	@echo "[nes] built $(NES_OUT)/ur-fujinet.nes — FujiNet NES cartridge build"
else
nes: | $(NES_OUT) ## Build the NES / Famicom target (.nes iNES ROM)
	$(CL65) $(NES_FLAGS) -o $(NES_OUT)/ur.nes $(NES_SOURCES)
	@echo "[nes] built $(NES_OUT)/ur.nes — run in MAME (nes) / Mesen / FCEUX"
endif

$(NES_FNLIB):
	mkdir -p $(NES_FNLIB_DIR)
	curl -fsSL $(NES_FNLIB_URL) -o $(NES_FNLIB_DIR)/fujinet-lib.zip
	cd $(NES_FNLIB_DIR) && unzip -o -q fujinet-lib.zip

$(NES_OUT):
	mkdir -p $@
