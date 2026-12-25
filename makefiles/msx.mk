# MSX1 — Z80 + TMS9918A + AY-3-8910, built with z88dk (zcc +msx). A 32 KB
# cartridge ROM ($4000-$BFFF), so it boots on any MSX with 16 KB of RAM or more.
#
# It shares the Adam/ColecoVision layer (src/adam/main.c, -DUR_MSX): the same
# Graphics II board, title splash and online code, since the video chip is the
# same family. Only sound (src/msx/sound.c, AY-3-8910) and input (BIOS keyboard
# + joystick port 1) are MSX-specific. Two z88dk settings make the shared code
# run as on the ColecoVision: start in Graphics II, and print through z88dk's
# generic TMS9918 console instead of the MSX BIOS (whose text output does not
# draw in Graphics II).
#
# ONLINE=1 adds FujiNet through MSX-UNAPI (the FujiNet MSX board, prototype as of
# Dec 2026) with fujinet-lib's msx target, first released in 5.1.1.
MSX_OUT     := $(BUILD_DIR)/msx
MSX_SOURCES := $(COMMON_SOURCES) $(UR_GAME_SRC) $(SRC_DIR)/adam/main.c $(SRC_DIR)/msx/sound.c
MSX_FLAGS   := +msx -subtype=rom -DUR_MSX $(TMS_TITLE) \
               -pragma-define:CLIB_DEFAULT_SCREEN_MODE=2 \
               -pragma-redirect:fputc_cons=fputc_cons_generic \
               -I$(SRC_DIR)/msx -I$(SRC_DIR)/adam $(COMMON_INC)

MSX_FNLIB_VERSION ?= 5.1.1
MSX_FNLIB_DIR := $(LIB_DIR)/fujinet-lib/msx
MSX_FNLIB     := $(MSX_FNLIB_DIR)/fujinet-msx-$(MSX_FNLIB_VERSION).lib
MSX_FNLIB_URL := https://github.com/FujiNetWIFI/fujinet-lib/releases/download/v$(MSX_FNLIB_VERSION)/fujinet-lib-msx-$(MSX_FNLIB_VERSION).zip

.PHONY: msx
ifeq ($(ONLINE),1)
msx: $(MSX_FNLIB) | $(MSX_OUT) ## Build the MSX cartridge (ONLINE=1: + FujiNet via MSX-UNAPI)
	$(ZCC) $(MSX_FLAGS) -DUR_MSX_NET -I$(MSX_FNLIB_DIR) $(MSX_SOURCES) $(NET_SOURCES) \
		-o $(MSX_OUT)/ur-fujinet -L$(MSX_FNLIB_DIR) \
		-lfujinet-msx-$(MSX_FNLIB_VERSION).lib -create-app
	@echo "[msx] built $(MSX_OUT)/ur-fujinet.rom — needs a FujiNet MSX for online play"
else
msx: | $(MSX_OUT) ## Build the MSX cartridge (z88dk; 32 KB ROM, keyboard + joystick)
	$(ZCC) $(MSX_FLAGS) $(MSX_SOURCES) -o $(MSX_OUT)/ur -create-app
	@echo "[msx] built $(MSX_OUT)/ur.rom — run in MAME (e.g. hb75p -cart1) / openMSX"
endif

$(MSX_FNLIB):
	@mkdir -p $(MSX_FNLIB_DIR)
	curl -fsSL $(MSX_FNLIB_URL) -o $(MSX_FNLIB_DIR)/fujinet-lib.zip
	cd $(MSX_FNLIB_DIR) && unzip -o -q fujinet-lib.zip
	@test -f $(MSX_FNLIB) || { echo "ERROR: $(MSX_FNLIB) missing after unzip"; exit 1; }

$(MSX_OUT):
	mkdir -p $@
