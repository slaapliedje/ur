# Ur — top-level build orchestration.
#
# Drives TWO toolchains:
#   cc65  -> 6502 targets: atari, c64, apple2
#   z88dk -> Z80 target:   adam
# Plus a host build of src/common for fast unit tests.
#
# Most of this is a SKELETON: there is no game code yet, so the platform targets
# print a notice and exit cleanly until sources exist. See docs/development.md.

include makefiles/common.mk
include makefiles/atari.mk
include makefiles/a5200.mk
include makefiles/adam.mk
include makefiles/msx.mk
include makefiles/sms.mk
include makefiles/gb.mk
include makefiles/nes.mk
include makefiles/st.mk
include makefiles/genesis.mk
include makefiles/amiga.mk
include makefiles/dos.mk
include makefiles/c64.mk
include makefiles/apple2.mk
include makefiles/host-test.mk
include makefiles/release.mk

.PHONY: all clean deps help
.DEFAULT_GOAL := help

all: atari adam c64 apple2 ## Build every platform

deps: $(ATARI_LIB) $(ADAM_LIB) $(EOSLIB) $(C64_LIB) $(APPLE2_LIB) ## Fetch dependencies (fujinet-lib + eoslib for adam)
	@echo "fujinet-lib $(FNLIB_VERSION) ready for: atari adam c64 apple2 (+ eoslib for adam)."

run-atari: atari ## Build the Atari target and launch it in Altirra (via Wine)
	tools/run-atari.sh
.PHONY: run-atari

core-check: | $(BUILD_DIR)/core-check ## Compile-check src/common on BOTH retro toolchains
	@for f in $(wildcard $(COMMON_DIR)/*.c); do \
	  b=$$(basename $$f .c); \
	  echo "cc65 (6502): $$f"; \
	  cl65 -t atari -c $(COMMON_INC) -o $(BUILD_DIR)/core-check/$$b.6502.o $$f || exit 1; \
	  echo "z88dk (Z80): $$f"; \
	  zcc +coleco -subtype=adam -c $(COMMON_INC) $$f -o $(BUILD_DIR)/core-check/$$b.z80.o || exit 1; \
	done
	@echo "[core-check] src/common compiles under cc65 and z88dk"
$(BUILD_DIR)/core-check:
	mkdir -p $@
.PHONY: core-check

clean: ## Remove build output
	rm -rf $(BUILD_DIR)

help: ## Show this help
	@echo "Ur build targets:"
	@grep -hE '^[a-zA-Z_-]+:.*?## .*$$' $(MAKEFILE_LIST) | \
	  sort | awk 'BEGIN{FS=":.*?## "}{printf "  \033[36m%-8s\033[0m %s\n",$$1,$$2}'
