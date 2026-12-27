# KEMOS Makefile
# ビルドからQEMU起動テストまでを一貫して実行

.PHONY: all build loader kernel user sdk disk release runclean help test test-qemu test-all

# === 設定 ===
PROJECT_ROOT := $(shell pwd)
EDK2_DIR := $(HOME)/edk2
BUILD_DIR := $(EDK2_DIR)/Build/LoaderX64/DEBUG_CLANG38/X64
LOADER_EFI := $(BUILD_DIR)/Loader.efi
KERNEL_ELF := kernel.elf
DISK_IMG := disk.img
RELEASE_DIR := $(PROJECT_ROOT)/release
ESP_IMG := $(PROJECT_ROOT)/build/esp.img
LICENSE_FILES := LICENSE.txt=LICENSE \
	THIRD_PARTY_NOTICES.txt=THIRD_PARTY_NOTICES.txt \
	LICENSES/GPL-2.0.txt=LICENSES/GPL-2.0.txt \
	LICENSES/GPL-3.0.txt=LICENSES/GPL-3.0.txt \
	LICENSES/GCC-exception-3.1.txt=LICENSES/GCC-exception-3.1.txt \
	LICENSES/EDK2.txt=LICENSES/EDK2.txt \
	LICENSES/Apache-2.0.txt=LICENSES/Apache-2.0.txt \
	LICENSES/LGPL-2.1.txt=third_party/tinycc/COPYING \
	LICENSES/BearSSL.txt=third_party/bearssl/LICENSE.txt \
	LICENSES/Terminus-OFL-1.1.txt=kernel/graphics/font/OFL.TXT \
	LICENSES/Unifont.txt=third_party/unifont/LICENSE \
	LICENSES/Unifont-OFL-1.1.txt=third_party/unifont/OFL-1.1.txt
LICENSE_SRCS := $(foreach f,$(LICENSE_FILES),$(lastword $(subst =, ,$(f))))

# ソースディレクトリ
LOADER_DIR := $(PROJECT_ROOT)/LoaderPkg
KERNEL_DIR := $(PROJECT_ROOT)/kernel
SCRIPTS_DIR := $(PROJECT_ROOT)/scripts

# ソースファイル
LOADER_SRC := $(LOADER_DIR)/Main.c
GRAPHICS_DIR := $(KERNEL_DIR)/graphics
INTERRUPT_DIR := $(KERNEL_DIR)/interrupt

KERNEL_CXXFLAGS := --target=x86_64-elf -O2 -Wall -g --std=c++17 \
	-ffreestanding -mcmodel=kernel -mno-red-zone -mgeneral-regs-only -fno-exceptions -fno-rtti -I$(KERNEL_DIR) -I$(PROJECT_ROOT)/third_party/bearssl/inc \
	-MMD -MP

FONT_BDF := $(GRAPHICS_DIR)/font/ter-u16n.bdf
FONT_BIN := $(GRAPHICS_DIR)/font/terminus.bin
FONT_DATA_CPP := $(GRAPHICS_DIR)/font/terminus_data.cpp

USER_DIR := $(PROJECT_ROOT)/user
USER_BUILD := $(USER_DIR)/build
USER_PROGS := hello fault sleeper spin ask fpu cat ls writefile launch mkdir rm tail fsloop errtest nicdrv e1000d rtl8168d httpget svcdemo libctest shellrun cfgtest sockfault edit termtest iobench cwdtest yes head wc more grep sort find du ksh trusttest
USER_ELFS := $(USER_PROGS:%=$(USER_BUILD)/%.elf) $(USER_BUILD)/agent.elf
AGENT_SRCS := $(wildcard $(USER_DIR)/agent/*.c)
AGENT_OBJS := $(AGENT_SRCS:$(USER_DIR)/agent/%.c=$(USER_BUILD)/agent_%.o)
USER_LIBC_SRCS := $(filter-out $(USER_DIR)/lib/crt0.c,$(wildcard $(USER_DIR)/lib/*.c))
USER_LIBC := $(USER_BUILD)/libc.a
USER_CFLAGS := --target=x86_64-elf -O2 -Wall -ffreestanding -nostdlib -static \
	-fno-pic -fno-stack-protector \
	-I$(KERNEL_DIR)/proc -I$(USER_DIR)/lib/include -I$(USER_DIR)/lib -MMD -MP

EDITION ?= server
ifeq ($(filter $(EDITION),server desktop),)
$(error EDITION must be server or desktop)
endif
EDITION_STAMP := .edition
GUI_SRCS := $(shell find $(KERNEL_DIR)/gui -name '*.cpp')

KERNEL_SRCS := $(filter-out $(FONT_DATA_CPP),$(shell find $(KERNEL_DIR) -name '*.cpp')) $(FONT_DATA_CPP)
ifeq ($(EDITION),server)
KERNEL_SRCS := $(filter-out $(GUI_SRCS),$(KERNEL_SRCS))
endif
KERNEL_ASM_SRCS := $(shell find $(KERNEL_DIR) -name '*.asm')
KERNEL_OBJS := $(KERNEL_SRCS:.cpp=.o) $(KERNEL_ASM_SRCS:.asm=.o)

BEARSSL_DIR := $(PROJECT_ROOT)/third_party/bearssl
BEARSSL_BUILD := $(PROJECT_ROOT)/build/bearssl
BEARSSL_SRCS := $(shell find $(BEARSSL_DIR)/src -name '*.c')
BEARSSL_OBJS := $(patsubst $(BEARSSL_DIR)/src/%.c,$(BEARSSL_BUILD)/%.o,$(BEARSSL_SRCS))
BEARSSL_LIB := $(BEARSSL_BUILD)/libbearssl.a
BEARSSL_CFLAGS := --target=x86_64-elf -O2 -w -std=c99 -ffreestanding \
	-mcmodel=kernel -mno-red-zone -mgeneral-regs-only -fno-stack-protector \
	-I$(BEARSSL_DIR)/inc -I$(BEARSSL_DIR)/src -MMD -MP \
	-DBR_USE_URANDOM=0 -DBR_USE_GETENTROPY=0 -DBR_USE_WIN32_RAND=0 \
	-DBR_USE_UNIX_TIME=0 -DBR_USE_WIN32_TIME=0 -DBR_RDRAND=0 \
	-DBR_AES_X86NI=0 -DBR_SSE2=0 -DBR_POWER8=0

# === デフォルトターゲット ===
all: build

# === ヘルプ ===
help:
	@echo "KEMOS Build System"
	@echo ""
	@echo "Usage:"
	@echo "  make build      - Build bootloader and kernel"
	@echo "  make loader     - Build bootloader only"
	@echo "  make kernel     - Build kernel only (EDITION=server|desktop, default server)"
	@echo "  make user       - Build user programs"
	@echo "  make disk       - Create disk image"
	@echo "  make release    - Create release/ (disk image, ISO, SHA256SUMS)"
	@echo "  make run        - Run on QEMU"
	@echo "  make test-qemu  - Headless QEMU test over serial (CMDS=\"echo hi\")"
	@echo "  make test-all   - JSON test suite: server on pc, q35-full, q35-fs, q35-sata; desktop on q35-full"
	@echo "  make test       - Full test (clean -> build -> disk -> QEMU)"
	@echo "  make clean      - Remove build artifacts"
	@echo "  make help       - Show this help"
	@echo ""
	@echo "Environment:"
	@echo "  EDK2_DIR       = $(EDK2_DIR)"
	@echo "  PROJECT_ROOT   = $(PROJECT_ROOT)"

# === ブートローダービルド ===
loader: $(LOADER_EFI)
	@echo "[DONE] Bootloader build completed"
	@cp $(LOADER_EFI) $(PROJECT_ROOT)/Loader.efi
	@ls -lh $(PROJECT_ROOT)/Loader.efi

$(LOADER_EFI): $(LOADER_SRC) $(LOADER_DIR)/Loader.inf $(LOADER_DIR)/LoaderPkg.dsc
	@echo "[BUILD] Building bootloader..."
	@if [ ! -d $(EDK2_DIR) ]; then \
		echo "[ERROR] EDK2 not found: $(EDK2_DIR)"; \
		exit 1; \
	fi
	@if [ ! -L $(EDK2_DIR)/LoaderPkg ]; then \
		echo "[INFO] Linking LoaderPkg to EDK2..."; \
		ln -s $(LOADER_DIR) $(EDK2_DIR)/LoaderPkg; \
	fi
	@cd $(EDK2_DIR) && \
		bash -c "source edksetup.sh > /dev/null 2>&1 && build -p LoaderPkg/LoaderPkg.dsc -a X64 -t CLANG38 -b DEBUG" || \
		(echo "[ERROR] Build failed"; exit 1)

# === カーネルビルド ===
kernel: $(KERNEL_ELF)
	@echo "[DONE] Kernel build completed"

$(FONT_BIN) $(FONT_DATA_CPP): $(FONT_BDF) $(GRAPHICS_DIR)/font/bdf2bin.py
	@echo "[BUILD] Converting Terminus BDF..."
	@python3 $(GRAPHICS_DIR)/font/bdf2bin.py $(FONT_BDF) $(FONT_BIN) --cpp $(FONT_DATA_CPP)

$(KERNEL_DIR)/%.o: $(KERNEL_DIR)/%.cpp Makefile devenv/buildenv.sh
	@bash -c "source devenv/buildenv.sh && \
		clang++ \$$CPPFLAGS $(KERNEL_CXXFLAGS) -c $< -o $@"

$(BEARSSL_BUILD)/%.o: $(BEARSSL_DIR)/src/%.c Makefile devenv/buildenv.sh
	@mkdir -p $(dir $@)
	@bash -c "source devenv/buildenv.sh && \
		clang \$$CPPFLAGS $(BEARSSL_CFLAGS) -c $< -o $@"

$(BEARSSL_LIB): $(BEARSSL_OBJS)
	@rm -f $@
	@llvm-ar rcs $@ $^

$(GRAPHICS_DIR)/font/unifont.o: $(GRAPHICS_DIR)/font/unifont.bin

$(KERNEL_DIR)/%.o: $(KERNEL_DIR)/%.asm Makefile
	@nasm -f elf64 -I $(USER_BUILD)/ -o $@ $<

# ユーザプログラムのELFをカーネルへ埋め込む(将来ファイルシステムからの読み込みに置き換える)
$(KERNEL_DIR)/proc/program_images.o: $(USER_ELFS)

$(USER_BUILD)/%.o: $(USER_DIR)/prog/%.c Makefile
	@mkdir -p $(USER_BUILD)
	@clang $(USER_CFLAGS) -c $< -o $@

$(USER_BUILD)/agent_%.o: $(USER_DIR)/agent/%.c Makefile
	@mkdir -p $(USER_BUILD)
	@clang $(USER_CFLAGS) -I$(USER_DIR)/agent -c $< -o $@

$(USER_BUILD)/agent.elf: $(AGENT_OBJS) $(USER_BUILD)/crt0.o $(USER_LIBC) $(USER_DIR)/user.ld
	@ld.lld -T $(USER_DIR)/user.ld -z norelro --static -o $@ $(AGENT_OBJS) $(USER_BUILD)/crt0.o $(USER_LIBC)

$(USER_BUILD)/%.o: $(USER_DIR)/lib/%.c Makefile
	@mkdir -p $(USER_BUILD)
	@clang $(USER_CFLAGS) -c $< -o $@

$(USER_LIBC): $(USER_LIBC_SRCS:$(USER_DIR)/lib/%.c=$(USER_BUILD)/%.o)
	@rm -f $@
	@llvm-ar rcs $@ $^

$(USER_BUILD)/%.elf: $(USER_BUILD)/%.o $(USER_BUILD)/crt0.o $(USER_LIBC) $(USER_DIR)/user.ld
	@ld.lld -T $(USER_DIR)/user.ld -z norelro --static -o $@ $< $(USER_BUILD)/crt0.o $(USER_LIBC)

.SECONDARY:

user: $(USER_ELFS)

TCC_DIR := $(PROJECT_ROOT)/third_party/tinycc
TCC_BUILD := $(PROJECT_ROOT)/build/tcc
TCC_CFLAGS := --target=x86_64-elf -O2 -w -ffreestanding -nostdlib -static \
	-fno-pic -fno-stack-protector -I$(USER_DIR)/tcc -I$(TCC_BUILD) -I$(TCC_DIR) \
	-I$(KERNEL_DIR)/proc -I$(USER_DIR)/lib/include
TCC_LIB1_SRCS := libtcc1.c stdatomic.c builtin.c va_list.c dsohandle.c alloca.S alloca-bt.S atomic.S
TCC_LIB1_OBJS := $(patsubst %,$(TCC_BUILD)/lib1/%.o,$(TCC_LIB1_SRCS))
TCC_HEADERS := $(wildcard $(TCC_DIR)/include/*.h)
SDK_TAR := $(PROJECT_ROOT)/build/sdk.tar

$(TCC_BUILD)/c2str: $(TCC_DIR)/conftest.c
	@mkdir -p $(dir $@)
	@cc -DC2STR $< -o $@

$(TCC_BUILD)/tccdefs_.h: $(TCC_DIR)/include/tccdefs.h $(TCC_BUILD)/c2str
	@$(TCC_BUILD)/c2str $< $@

$(TCC_BUILD)/tcc.o: $(wildcard $(TCC_DIR)/*.c $(TCC_DIR)/*.h) $(USER_DIR)/tcc/config.h $(TCC_BUILD)/tccdefs_.h Makefile
	@clang $(TCC_CFLAGS) -c $(TCC_DIR)/tcc.c -o $@

$(TCC_BUILD)/shim.o: $(USER_DIR)/tcc/shim.c Makefile
	@clang $(USER_CFLAGS) -c $< -o $@

$(USER_BUILD)/tcc.elf: $(TCC_BUILD)/tcc.o $(TCC_BUILD)/shim.o $(USER_BUILD)/crt0.o $(USER_LIBC) $(USER_DIR)/user.ld
	@mkdir -p $(USER_BUILD)
	@ld.lld -T $(USER_DIR)/user.ld -z norelro --static -o $@ $(TCC_BUILD)/tcc.o $(TCC_BUILD)/shim.o $(USER_BUILD)/crt0.o $(USER_LIBC)

$(TCC_BUILD)/lib1/%.o: $(TCC_DIR)/lib/% Makefile
	@mkdir -p $(dir $@)
	@clang --target=x86_64-elf -O2 -w -ffreestanding -fno-builtin -fno-pic -fno-stack-protector -c $< -o $@

$(TCC_BUILD)/libtcc1.a: $(TCC_LIB1_OBJS)
	@rm -f $@
	@llvm-ar rcs $@ $^

$(TCC_BUILD)/crtn.o: Makefile
	@mkdir -p $(dir $@)
	@clang --target=x86_64-elf -x c -c /dev/null -o $@

SKK_DIC := $(PROJECT_ROOT)/build/skk.dic
SKK_DIR := $(PROJECT_ROOT)/third_party/skk

$(SKK_DIC): $(SKK_DIR)/SKK-JISYO.L $(SCRIPTS_DIR)/make_skk.py
	@mkdir -p $(dir $@)
	@python3 $(SCRIPTS_DIR)/make_skk.py $@ $<

$(SDK_TAR): $(SKK_DIC) $(SKK_DIR)/COPYING $(USER_BUILD)/tcc.elf $(TCC_BUILD)/libtcc1.a $(TCC_BUILD)/crtn.o $(USER_BUILD)/crt0.o $(USER_LIBC) \
		$(TCC_HEADERS) $(wildcard $(USER_DIR)/lib/include/*.h $(USER_DIR)/lib/include/sys/*.h $(USER_DIR)/tcc/include/*.h) \
		$(USER_DIR)/lib/ulib.h $(USER_DIR)/lib/udrv.h $(KERNEL_DIR)/proc/syscall_numbers.h $(KERNEL_DIR)/proc/udrv_abi.h \
		$(SCRIPTS_DIR)/make_sdk.py
	@python3 $(SCRIPTS_DIR)/make_sdk.py $@ \
		bin/tcc=$(USER_BUILD)/tcc.elf \
		lib/skk.dic=$(SKK_DIC) \
		lib/skk.COPYING=$(SKK_DIR)/COPYING \
		lib/tcc/crt1.o=$(USER_BUILD)/crt0.o \
		lib/tcc/crti.o=$(TCC_BUILD)/crtn.o \
		lib/tcc/crtn.o=$(TCC_BUILD)/crtn.o \
		lib/tcc/libc.a=$(USER_LIBC) \
		lib/tcc/libtcc1.a=$(TCC_BUILD)/libtcc1.a \
		$(foreach f,$(TCC_HEADERS),lib/tcc/include/$(notdir $(f))=$(f)) \
		$(foreach f,$(wildcard $(USER_DIR)/tcc/include/*.h),lib/tcc/include/$(notdir $(f))=$(f)) \
		$(foreach f,$(wildcard $(USER_DIR)/lib/include/*.h),lib/tcc/include/$(notdir $(f))=$(f)) \
		$(foreach f,$(wildcard $(USER_DIR)/lib/include/sys/*.h),lib/tcc/include/sys/$(notdir $(f))=$(f)) \
		lib/tcc/include/ulib.h=$(USER_DIR)/lib/ulib.h \
		lib/tcc/include/udrv.h=$(USER_DIR)/lib/udrv.h \
		lib/tcc/include/syscall_numbers.h=$(KERNEL_DIR)/proc/syscall_numbers.h \
		lib/tcc/include/udrv_abi.h=$(KERNEL_DIR)/proc/udrv_abi.h

sdk: $(SDK_TAR)

$(EDITION_STAMP): FORCE
	@echo $(EDITION) | cmp -s - $@ || echo $(EDITION) > $@

.PHONY: FORCE
FORCE:

$(KERNEL_ELF): $(KERNEL_OBJS) $(BEARSSL_LIB) $(KERNEL_DIR)/kernel.ld devenv/buildenv.sh $(EDITION_STAMP)
	@echo "[BUILD] Linking kernel ($(EDITION))..."
	@bash -c "source devenv/buildenv.sh && \
		ld.lld \$$LDFLAGS -T $(KERNEL_DIR)/kernel.ld -z norelro \
		--static -o $(PROJECT_ROOT)/$(KERNEL_ELF) $(KERNEL_OBJS) $(BEARSSL_LIB)" || \
		(echo "[ERROR] Kernel build failed"; exit 1)
	@ls -lh $(KERNEL_ELF)

# === 統合ビルド ===
build: loader kernel
	@echo ""
	@echo "[SUCCESS] All build completed"
	@echo "  Bootloader: $(PROJECT_ROOT)/Loader.efi"
	@echo "  Kernel:     $(PROJECT_ROOT)/$(KERNEL_ELF)"

# === ディスクイメージ作成 ===
disk: build $(DISK_IMG)
	@echo "[DONE] Disk image created"

$(DISK_IMG): Loader.efi $(KERNEL_ELF) $(USER_ELFS) $(SDK_TAR) $(SCRIPTS_DIR)/make_disk.py \
		$(LICENSE_SRCS)
	@echo "[BUILD] Creating disk image..."
	@python3 $(SCRIPTS_DIR)/make_disk.py $(DISK_IMG) --size-mib 64 \
		--file EFI/BOOT/BOOTX64.EFI=Loader.efi --file kernel.elf=$(KERNEL_ELF) --file sdk.tar=$(SDK_TAR) \
		$(addprefix --file ,$(LICENSE_FILES)) --live || \
		(echo "[ERROR] Disk image creation failed"; exit 1)

# === 配布物作成 ===
release: disk
	@sh $(SCRIPTS_DIR)/make_release.sh $(DISK_IMG) $(ESP_IMG) $(USER_BUILD) \
		$(RELEASE_DIR) $$(git describe --tags --always) \
		EFI/BOOT/BOOTX64.EFI=Loader.efi kernel.elf=$(KERNEL_ELF) sdk.tar=$(SDK_TAR) \
		$(LICENSE_FILES)
	@ls -lh $(RELEASE_DIR)

# === QEMU実行 ===
run: disk
	@echo "[RUN] Starting QEMU..."
	@if [ ! -f $(SCRIPTS_DIR)/run_image.sh ]; then \
		echo "[ERROR] Script not found: $(SCRIPTS_DIR)/run_image.sh"; \
		exit 1; \
	fi
	@bash $(SCRIPTS_DIR)/run_image.sh $(DISK_IMG)

# === 一貫テスト（ビルド→ディスク→QEMU） ===
test: clean build disk
	@echo ""
	@echo "[TEST] Starting integration test..."
	@echo "  1. Clean build completed"
	@echo "  2. Disk image created"
	@echo "  3. Starting QEMU..."
	@echo ""
	@bash $(SCRIPTS_DIR)/run_image.sh $(DISK_IMG)

# === ヘッドレステスト（シリアル経由） ===
test-qemu: kernel
	@python3 $(SCRIPTS_DIR)/test_qemu.py $(CMDS)

test-all:
	@$(MAKE) --no-print-directory sdk
	@$(MAKE) --no-print-directory kernel EDITION=server
	@for m in pc q35-full q35-fs q35-sata; do \
		echo "== server $$m =="; \
		python3 $(SCRIPTS_DIR)/test_json.py --machine $$m || exit 1; \
	done
	@$(MAKE) --no-print-directory kernel EDITION=desktop
	@echo "== desktop q35-full =="; \
		python3 $(SCRIPTS_DIR)/test_json.py --machine q35-full || exit 1
	@$(MAKE) --no-print-directory kernel EDITION=server

# === クリーンアップ ===
clean:
	@echo "[CLEAN] Cleaning up..."
	@rm -f Loader.efi $(KERNEL_ELF) $(DISK_IMG) $(EDITION_STAMP)
	@rm -f $(KERNEL_OBJS) $(KERNEL_OBJS:.o=.d)
	@rm -f $(FONT_BIN) $(FONT_DATA_CPP)
	@rm -rf $(USER_BUILD) $(BEARSSL_BUILD) $(TCC_BUILD) $(SDK_TAR) $(SKK_DIC)
	@rm -rf $(RELEASE_DIR) $(ESP_IMG)
	@if [ -d $(BUILD_DIR) ]; then \
		echo "  Cleaning EDK2 build directory..."; \
		rm -rf $(EDK2_DIR)/Build/LoaderX64; \
	fi
	@echo "[DONE] Cleanup completed"

# === 環境チェック ===
check-env:
	@echo "[CHECK] Checking environment..."
	@echo ""
	@echo "=== Required Tools ==="
	@which clang > /dev/null 2>&1 && echo "  [OK] clang: $$(clang --version | head -1)" || echo "  [NG] clang: NOT FOUND"
	@which ld.lld > /dev/null 2>&1 && echo "  [OK] ld.lld: $$(ld.lld --version | head -1)" || echo "  [NG] ld.lld: NOT FOUND"
	@which qemu-system-x86_64 > /dev/null 2>&1 && echo "  [OK] qemu: $$(qemu-system-x86_64 --version | head -1)" || echo "  [NG] qemu: NOT FOUND"
	@which nasm > /dev/null 2>&1 && echo "  [OK] nasm: $$(nasm -v)" || echo "  [NG] nasm: NOT FOUND"
	@echo ""
	@echo "=== Directories ==="
	@test -d $(EDK2_DIR) && echo "  [OK] EDK2: $(EDK2_DIR)" || echo "  [NG] EDK2: NOT FOUND"
	@test -d devenv/x86_64-elf && echo "  [OK] Toolchain: devenv/x86_64-elf" || echo "  [NG] Toolchain: NOT FOUND"
	@test -f $(SCRIPTS_DIR)/OVMF_CODE.fd && echo "  [OK] OVMF: $(SCRIPTS_DIR)/OVMF_CODE.fd" || echo "  [NG] OVMF: NOT FOUND"
	@echo ""

# === EDK2環境セットアップ補助 ===
setup-edk2:
	@echo "[SETUP] Setting up EDK2 environment..."
	@if [ ! -d $(EDK2_DIR) ]; then \
		echo "  Cloning EDK2..."; \
		cd $(HOME) && git clone https://github.com/tianocore/edk2.git; \
		cd $(EDK2_DIR) && git checkout edk2-stable202208 && git submodule update --init; \
	fi
	@echo "  Building BaseTools..."
	@make -C $(EDK2_DIR)/BaseTools/Source/C
	@echo "[DONE] EDK2 setup completed"

-include $(KERNEL_OBJS:.o=.d)
-include $(wildcard $(USER_BUILD)/*.d)
-include $(BEARSSL_OBJS:.o=.d)
