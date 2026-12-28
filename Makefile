SHELL := /bin/sh

PROJECT := RealtekRTL8822C
VERSION := $(strip $(shell cat VERSION))
CONFIG ?= Debug
ARCH ?= x86_64
DEBUG_DRIVER_MACOS_MIN ?= 12.0
RELEASE_DRIVER_MACOS_MIN ?= 15.5
USERSPACE_MACOS_MIN ?= 12.0
SDK_PATH ?= $(shell xcrun --sdk macosx --show-sdk-path)
MAC_KERNEL_SDK ?= MacKernelSDK
LINUX_RTW88 ?= ../rtw88
SKYWALK_MAC_KERNEL_SDK ?= $(MAC_KERNEL_SDK)
SKYWALK_RELEASE_BUILD := 24H350

ifeq ($(filter $(CONFIG),Debug Release),)
$(error CONFIG must be Debug or Release)
endif

ifeq ($(CONFIG),Debug)
DRIVER_MACOS_MIN ?= $(DEBUG_DRIVER_MACOS_MIN)
else
DRIVER_MACOS_MIN ?= $(RELEASE_DRIVER_MACOS_MIN)
endif

BUILD_ROOT := build/$(CONFIG)
OBJ_DIR := $(BUILD_ROOT)/obj
GENERATED_DIR := $(BUILD_ROOT)/generated
KEXT_DIR := $(BUILD_ROOT)/$(PROJECT).kext
KEXT_CONTENTS := $(KEXT_DIR)/Contents
KEXT_BIN_DIR := $(KEXT_CONTENTS)/MacOS
KEXT_BINARY := $(KEXT_BIN_DIR)/$(PROJECT)
DSYM_DIR := $(BUILD_ROOT)/$(PROJECT).dSYM
RTL8822CCTL := $(BUILD_ROOT)/rtl8822cctl
RTL8822CCTL_OBJECT := $(OBJ_DIR)/rtl8822cctl.o
APP_NAME := RealtekRTL8822CMenu
APP_BUILD_ROOT := build/app
APP_DIR := $(APP_BUILD_ROOT)/$(APP_NAME).app
APP_CONTENTS := $(APP_DIR)/Contents
APP_BIN_DIR := $(APP_CONTENTS)/MacOS
APP_RESOURCES_DIR := $(APP_CONTENTS)/Resources
APP_BINARY := $(APP_BIN_DIR)/$(APP_NAME)
APP_ICONSET_SOURCE := app/Assets/AppIcon.appiconset
APP_ICON_PNGS := $(addprefix $(APP_ICONSET_SOURCE)/,mac16.png mac32.png mac64.png \
	mac128.png mac256.png mac512.png mac1024.png)
APP_ICONSET := $(APP_BUILD_ROOT)/obj/AppIcon.iconset
APP_ICON := $(APP_BUILD_ROOT)/obj/AppIcon.icns
APP_BRIDGE_OBJECT := $(APP_BUILD_ROOT)/obj/RTL8822CClient.o
APP_SOURCES := app/RealtekRTL8822CMenu.swift app/WirelessNetwork.swift app/MenuWindows.swift
FIRMWARE := firmware/rtw8822c_fw.bin
RTL8822C_FIRMWARE ?= $(FIRMWARE)
FIRMWARE_HEADER := $(GENERATED_DIR)/rtw8822c_fw.h
FIRMWARE_SHA256 := 3deecb31210986d98cdbfb000391e08d602a6eee4ffc883969faa2b907ab03ba
FIRMWARE_LICENCE := firmware/LICENCE.rtlwifi_firmware.txt
FIRMWARE_LICENCE_SHA256 := a61351665b4f264f6c631364f85b907d8f8f41f8b369533ef4021765f9f3b62e
ETHERNET_NOTICES := LICENSE $(FIRMWARE_LICENCE) skywalk/licenses/rtw88-BSD-3-Clause skywalk/licenses/wireless-regdb

CXX := clang++
CC := clang
PYTHON ?= python3

KERNEL_DEFINES := -DKERNEL -DKERNEL_PRIVATE -DDRIVER_PRIVATE -DAPPLE -DNeXT
KERNEL_INCLUDES := -I$(GENERATED_DIR) -Iinclude -Ifirmware \
	-isystem $(MAC_KERNEL_SDK)/Headers \
	-isystem $(MAC_KERNEL_SDK)/Headers/Kernel \
	-isystem $(MAC_KERNEL_SDK)/Headers/Kernel/i386
KERNEL_COMMON := -target $(ARCH)-apple-macos$(DRIVER_MACOS_MIN) -mkernel -fno-builtin \
	-ffreestanding -Wall -Wextra -Wpedantic -Werror -Wno-extra-semi \
	-Wno-zero-length-array -MMD -MP $(KERNEL_DEFINES) \
	$(KERNEL_INCLUDES) -isysroot $(SDK_PATH)
CXX_COMMON := $(KERNEL_COMMON) -x c++ -fno-rtti -fno-exceptions -std=c++14
C_COMMON := $(KERNEL_COMMON) -x c

ifeq ($(CONFIG),Debug)
KERNEL_PROFILE_FLAGS := -O0 -g -DRTW_DEBUG=1 -fdebug-compilation-dir=. \
	-ffile-prefix-map="$(CURDIR)"=.
# Stabilize the linker debug map while keeping object references for dsymutil.
LINK_DEBUG_ENV := ZERO_AR_DATE=1
KERNEL_PROFILE_LDFLAGS := -Wl,-oso_prefix,.
TOOL_PROFILE_FLAGS := $(KERNEL_PROFILE_FLAGS)
TOOL_PROFILE_LDFLAGS := $(KERNEL_PROFILE_LDFLAGS)
else
KERNEL_PROFILE_FLAGS := -O2 -g -DNDEBUG -DRTW_DEBUG=0 -fdebug-compilation-dir=. -ffile-prefix-map="$(CURDIR)"=.
TOOL_PROFILE_FLAGS := -O2 -DNDEBUG -DRTW_DEBUG=0
endif
APP_PROFILE_FLAGS := -O
TOOL_TARGET_FLAGS := -target $(ARCH)-apple-macos$(USERSPACE_MACOS_MIN) -arch $(ARCH) \
	-isysroot $(SDK_PATH)

CXXFLAGS := $(CXX_COMMON) $(KERNEL_PROFILE_FLAGS) -DRTW_VERSION=\"$(VERSION)\" \
	-DRTW_DRIVER_BUILD_TARGET=\"macOS-$(DRIVER_MACOS_MIN)\"
CFLAGS := $(C_COMMON) $(KERNEL_PROFILE_FLAGS) -DRTW_VERSION=\"$(VERSION)\" \
	-DRTW_DRIVER_BUILD_TARGET=\"macOS-$(DRIVER_MACOS_MIN)\"
LDFLAGS := -target $(ARCH)-apple-macos$(DRIVER_MACOS_MIN) -Xlinker -kext -nostdlib \
	-L$(MAC_KERNEL_SDK)/Library/universal -lkmodc++ -lkmod -lcc_kext \
	-isysroot $(SDK_PATH) $(KERNEL_PROFILE_LDFLAGS)

CORE_OBJECTS := $(OBJ_DIR)/RTL8822CScanController.o $(OBJ_DIR)/RTL8822CMgmtQueue.o \
	$(OBJ_DIR)/RtwWpaCrypto.o $(OBJ_DIR)/RtwRegulatoryPolicy.o
DRIVER_OBJECTS := $(OBJ_DIR)/RealtekRTL8822C.o $(CORE_OBJECTS) \
	$(OBJ_DIR)/RealtekRTL8822C_info.o
DEPENDENCIES := $(DRIVER_OBJECTS:.o=.d)

.PHONY: all profile debug release tools app symbols check privacy-check format-check dma-cache-policy-check compatibility-check release-surface-check profile-check tables-check \
	test host-sanitizers reproducibility-check release-check release-assets package package-local \
	package-internal package-kexts package-app verify-publication clean distclean verify-env \
	ethernet ethernet-debug ethernet-release ethernet-clean \
	skywalk skywalk-debug skywalk-release skywalk-config skywalk-check skywalk-source skywalk-clean

ifeq ($(origin CONFIG),command line)
all: ethernet skywalk-config
ethernet: profile app $(if $(filter Release,$(CONFIG)),symbols)
else
all: ethernet skywalk
ethernet: ethernet-debug ethernet-release app
endif

debug: ethernet-debug skywalk-debug

release: ethernet-release skywalk-release

profile: verify-env $(KEXT_BINARY) tools

ethernet-debug: $(APP_BRIDGE_OBJECT)
	$(MAKE) CONFIG=Debug profile

ethernet-release: $(APP_BRIDGE_OBJECT)
	$(MAKE) CONFIG=Release profile symbols

# The native builder runs from its own source tree. Keep caller-relative paths.
skywalk-path = $(if $(strip $(1)),$(if $(filter /%,$(firstword $(1))),$(1),$(CURDIR)/$(1)))
skywalk-goal = $(patsubst config,build-config,$(patsubst skywalk,all,$(@:skywalk-%=%)))
skywalk skywalk-debug skywalk-release skywalk-config skywalk-check skywalk-source skywalk-clean:
	$(MAKE) -C skywalk $(skywalk-goal) RTW_SKYWALK_LAYOUT=combined \
		MAC_KERNEL_SDK="$(call skywalk-path,$(SKYWALK_MAC_KERNEL_SDK))" \
		RTL8822C_FIRMWARE="$(call skywalk-path,$(RTL8822C_FIRMWARE))" \
		TARGET_ROOT="$(call skywalk-path,$(TARGET_ROOT))" \
		ABI_KC="$(call skywalk-path,$(ABI_KC))" \
		SDK_PATH="$(call skywalk-path,$(SDK_PATH))"

verify-env:
	@test -f VERSION || { echo "missing VERSION"; exit 1; }
	@test -d "$(MAC_KERNEL_SDK)/Headers" || { \
		echo "MacKernelSDK not found at $(MAC_KERNEL_SDK). Run git submodule update --init."; exit 1; }
	@test -d "$(SDK_PATH)" || { echo "macOS SDK not found at $(SDK_PATH)"; exit 1; }

$(FIRMWARE_HEADER): $(FIRMWARE) scripts/embed_firmware.py
	@mkdir -p $(GENERATED_DIR)
	$(PYTHON) scripts/embed_firmware.py $(FIRMWARE) $@ --sha256 $(FIRMWARE_SHA256)

$(OBJ_DIR)/RealtekRTL8822C.o: src/RealtekRTL8822C.cpp include/RtwWpaCapabilities.hpp include/RtwEthernetWpa.hpp include/RtwConnectionLifecycle.hpp include/RtwStationSpectrum.hpp include/RtwFirmwareProtocol.hpp include/RtwRegulatoryPolicy.hpp include/RTL8822CScanController.hpp include/RTL8822CUserClientShared.h $(FIRMWARE_HEADER) VERSION Makefile
	@mkdir -p $(OBJ_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OBJ_DIR)/RTL8822CScanController.o: src/RTL8822CScanController.cpp include/RTL8822CScanController.hpp Makefile
	@mkdir -p $(OBJ_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OBJ_DIR)/RTL8822CMgmtQueue.o: src/RTL8822CMgmtQueue.cpp include/RTL8822CMgmtQueue.hpp Makefile
	@mkdir -p $(OBJ_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OBJ_DIR)/RtwWpaCrypto.o: src/RtwWpaCrypto.cpp include/RtwWpaCrypto.hpp VERSION Makefile
	@mkdir -p $(OBJ_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OBJ_DIR)/RtwRegulatoryPolicy.o: src/RtwRegulatoryPolicy.cpp include/RtwRegulatoryPolicy.hpp include/RtwEthernetRules.hpp Makefile
	@mkdir -p $(OBJ_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OBJ_DIR)/RealtekRTL8822C_info.o: src/RealtekRTL8822C_info.c VERSION Makefile
	@mkdir -p $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(KEXT_BINARY): $(DRIVER_OBJECTS) Info.plist VERSION $(ETHERNET_NOTICES)
	@mkdir -p $(KEXT_BIN_DIR) $(KEXT_CONTENTS)/Resources
	sed 's/@VERSION@/$(VERSION)/g' Info.plist > $(KEXT_CONTENTS)/Info.plist
	cp $(ETHERNET_NOTICES) $(KEXT_CONTENTS)/Resources/
	$(LINK_DEBUG_ENV) $(CXX) $(LDFLAGS) $(DRIVER_OBJECTS) -o $@
	chmod -R 755 $(KEXT_DIR)

symbols: $(DSYM_DIR)

$(DSYM_DIR): $(KEXT_BINARY)
	dsymutil $(KEXT_BINARY) -o $@
	strip -S $(KEXT_BINARY)
	@touch $@

tools: $(RTL8822CCTL)

app: $(APP_BINARY)

$(RTL8822CCTL_OBJECT): tools/rtl8822cctl/main.cpp \
		app/bridge/RTL8822CClient.h include/RTL8822CUserClientShared.h VERSION Makefile
	@mkdir -p $(OBJ_DIR)
	$(CXX) $(TOOL_TARGET_FLAGS) -std=c++14 -Wall -Wextra -Wpedantic -Werror \
		$(TOOL_PROFILE_FLAGS) -Iinclude -Iapp/bridge -DRTW_VERSION=\"$(VERSION)\" -c $< -o $@

$(RTL8822CCTL): $(RTL8822CCTL_OBJECT) $(APP_BRIDGE_OBJECT)
	$(LINK_DEBUG_ENV) $(CXX) $(TOOL_TARGET_FLAGS) $(TOOL_PROFILE_LDFLAGS) $^ \
		-framework CoreFoundation -framework IOKit -o $@
ifeq ($(CONFIG),Debug)
	dsymutil $@ -o $@.dSYM
endif

$(APP_BRIDGE_OBJECT): app/bridge/RTL8822CClient.c \
		app/bridge/RTL8822CClient.h include/RTL8822CUserClientShared.h Makefile
	@mkdir -p $(APP_BUILD_ROOT)/obj
	$(CC) -target $(ARCH)-apple-macos$(USERSPACE_MACOS_MIN) -arch $(ARCH) \
		-isysroot $(SDK_PATH) -Iinclude -Iapp/bridge \
		-Wall -Wextra -Wpedantic -Werror -c $< -o $@

$(APP_ICON): $(APP_ICON_PNGS) Makefile
	@rm -rf $(APP_ICONSET)
	@mkdir -p $(APP_ICONSET)
	cp $(APP_ICONSET_SOURCE)/mac16.png $(APP_ICONSET)/icon_16x16.png
	cp $(APP_ICONSET_SOURCE)/mac32.png $(APP_ICONSET)/icon_16x16@2x.png
	cp $(APP_ICONSET_SOURCE)/mac32.png $(APP_ICONSET)/icon_32x32.png
	cp $(APP_ICONSET_SOURCE)/mac64.png $(APP_ICONSET)/icon_32x32@2x.png
	cp $(APP_ICONSET_SOURCE)/mac128.png $(APP_ICONSET)/icon_128x128.png
	cp $(APP_ICONSET_SOURCE)/mac256.png $(APP_ICONSET)/icon_128x128@2x.png
	cp $(APP_ICONSET_SOURCE)/mac256.png $(APP_ICONSET)/icon_256x256.png
	cp $(APP_ICONSET_SOURCE)/mac512.png $(APP_ICONSET)/icon_256x256@2x.png
	cp $(APP_ICONSET_SOURCE)/mac512.png $(APP_ICONSET)/icon_512x512.png
	cp $(APP_ICONSET_SOURCE)/mac1024.png $(APP_ICONSET)/icon_512x512@2x.png
	iconutil --convert icns --output $@ $(APP_ICONSET)

$(APP_BINARY): $(APP_SOURCES) app/Info.plist $(APP_ICON) \
		$(APP_BRIDGE_OBJECT) VERSION Makefile LICENSE
	@mkdir -p $(APP_BIN_DIR) $(APP_RESOURCES_DIR)
	sed 's/@VERSION@/$(VERSION)/g' app/Info.plist > $(APP_CONTENTS)/Info.plist
	cp $(APP_ICON) $(APP_RESOURCES_DIR)/AppIcon.icns
	cp LICENSE $(APP_RESOURCES_DIR)/
	xcrun swiftc -parse-as-library -target $(ARCH)-apple-macos$(USERSPACE_MACOS_MIN) -sdk $(SDK_PATH) \
		$(APP_PROFILE_FLAGS) $(APP_SOURCES) $(APP_BRIDGE_OBJECT) \
		-framework AppKit -framework Foundation -framework Security \
		-framework ServiceManagement \
		-framework UserNotifications \
		-framework CoreFoundation -framework IOKit -o $@
	chmod -R 755 $(APP_DIR)
	codesign --force --sign - --timestamp=none $(APP_DIR)

check: ethernet tools app
	plutil -lint $(KEXT_CONTENTS)/Info.plist
	plutil -lint $(APP_CONTENTS)/Info.plist
	@test "`/usr/libexec/PlistBuddy -c 'Print :CFBundleVersion' $(KEXT_CONTENTS)/Info.plist`" = "$(VERSION)"
	@test "`/usr/libexec/PlistBuddy -c 'Print :CFBundleVersion' $(APP_CONTENTS)/Info.plist`" = "$(VERSION)"
	@shasum -a 256 $(FIRMWARE) | grep -q '^$(FIRMWARE_SHA256) '
	@shasum -a 256 $(FIRMWARE_LICENCE) | grep -q '^$(FIRMWARE_LICENCE_SHA256) '
	$(MAKE) privacy-check

privacy-check:
	sh scripts/check_documentation_privacy.sh

format-check:
	sh scripts/check_formatting.sh

dma-cache-policy-check:
	sh scripts/check_dma_cache_policy.sh

compatibility-check: ethernet-debug app
	sh scripts/check_compatibility_surface.sh

release-surface-check:
	sh scripts/check_release_surface.sh

profile-check: ethernet-debug ethernet-release
	sh scripts/check_profile_separation.sh

tables-check:
	@mkdir -p build/Verification
	$(PYTHON) scripts/generate_rtl8822c_tables.py \
		$(LINUX_RTW88)/rtw8822c_table.c \
		build/Verification/rtw8822c_tables.h
	cmp firmware/rtw8822c_tables.h build/Verification/rtw8822c_tables.h
ifneq ($(WIRELESS_REGDB),)
	$(PYTHON) scripts/generate_ethernet_rules.py "$(WIRELESS_REGDB)" "$(LINUX_RTW88)" > build/Verification/RtwEthernetRules.hpp
	cmp include/RtwEthernetRules.hpp build/Verification/RtwEthernetRules.hpp
endif

test: ethernet-debug ethernet-release privacy-check format-check dma-cache-policy-check compatibility-check
	plutil -lint build/Debug/$(PROJECT).kext/Contents/Info.plist
	plutil -lint build/Release/$(PROJECT).kext/Contents/Info.plist
	@test "`/usr/libexec/PlistBuddy -c 'Print :CFBundleVersion' build/Debug/$(PROJECT).kext/Contents/Info.plist`" = "$(VERSION)"
	@test "`/usr/libexec/PlistBuddy -c 'Print :CFBundleVersion' build/Release/$(PROJECT).kext/Contents/Info.plist`" = "$(VERSION)"
	@shasum -a 256 $(FIRMWARE) | grep -q '^$(FIRMWARE_SHA256) '
	@shasum -a 256 $(FIRMWARE_LICENCE) | grep -q '^$(FIRMWARE_LICENCE_SHA256) '
	@mkdir -p build/Tests
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror \
		tests/reorder_model.cpp -o build/Tests/reorder_model
	build/Tests/reorder_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror \
		tests/bandwidth_model.cpp -o build/Tests/bandwidth_model
	build/Tests/bandwidth_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror \
		tests/wmm_edca_model.cpp -o build/Tests/wmm_edca_model
	build/Tests/wmm_edca_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror \
		tests/coex_policy_model.cpp -o build/Tests/coex_policy_model
	build/Tests/coex_policy_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror \
		tests/interrupt_selection_model.cpp -o build/Tests/interrupt_selection_model
	build/Tests/interrupt_selection_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror -Iinclude src/RtwRegulatoryPolicy.cpp tests/regulatory_policy_model.cpp -o build/Tests/regulatory_policy_model
	build/Tests/regulatory_policy_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror \
		tests/connected_scan_model.cpp -o build/Tests/connected_scan_model
	build/Tests/connected_scan_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror \
		-Iinclude tests/lifecycle_model.cpp -o build/Tests/lifecycle_model
	build/Tests/lifecycle_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror \
		tests/hotpath_diagnostics_model.cpp -o build/Tests/hotpath_diagnostics_model
	build/Tests/hotpath_diagnostics_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror \
		tests/start_compatibility_model.cpp -o build/Tests/start_compatibility_model
	build/Tests/start_compatibility_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror \
		tests/rx_poll_model.cpp -o build/Tests/rx_poll_model
	build/Tests/rx_poll_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror \
		tests/rx_delivery_model.cpp -o build/Tests/rx_delivery_model
	build/Tests/rx_delivery_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror -Iinclude \
		tests/protocol_validation_model.cpp -o build/Tests/protocol_validation_model
	build/Tests/protocol_validation_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror -Iinclude \
		tests/user_client_model.cpp -o build/Tests/user_client_model
	build/Tests/user_client_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror -Iinclude -Iapp/bridge \
		tests/scan_snapshot_fixture.cpp $(APP_BRIDGE_OBJECT) \
		-framework CoreFoundation -framework IOKit -o build/Tests/scan_snapshot_fixture
	xcrun swiftc -parse-as-library app/WirelessNetwork.swift tests/menu_scan_model.swift \
		-o build/Tests/menu_scan_model
	build/Tests/menu_scan_model build/Tests/scan_snapshot_fixture
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror \
		-Iinclude src/RtwRegulatoryPolicy.cpp tests/scan_bss_model.cpp -o build/Tests/scan_bss_model
	build/Tests/scan_bss_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror \
		tests/probe_request_model.cpp -o build/Tests/probe_request_model
	build/Tests/probe_request_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror -Iinclude \
		src/RTL8822CScanController.cpp tests/scan_controller_model.cpp \
		-o build/Tests/scan_controller_model
	build/Tests/scan_controller_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror \
		tests/scan_cleanup_model.cpp -o build/Tests/scan_cleanup_model
	build/Tests/scan_cleanup_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror -Iinclude \
		tests/firmware_protocol_model.cpp -o build/Tests/firmware_protocol_model
	build/Tests/firmware_protocol_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror -Iinclude \
		src/RTL8822CMgmtQueue.cpp tests/mgmt_queue_model.cpp \
		-o build/Tests/mgmt_queue_model
	build/Tests/mgmt_queue_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror -DRTW_WPA_USERSPACE \
		-Iinclude src/RtwWpaCrypto.cpp tests/wpa_crypto_test.cpp \
		-o build/Tests/wpa_crypto
	build/Tests/wpa_crypto
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror -DRTW_WPA_USERSPACE \
		-Iinclude src/RtwWpaCrypto.cpp tests/ethernet_wpa_test.cpp \
		-o build/Tests/ethernet_wpa
	build/Tests/ethernet_wpa
	@build/Debug/rtl8822cctl --version | grep -q '^rtl8822cctl $(VERSION)$$'
	@build/Debug/rtl8822cctl --help | grep -q '^Usage:'
	@build/Debug/rtl8822cctl invalid-command >/dev/null 2>&1; \
		status=$$?; test $$status -eq 64
	$(MAKE) release-surface-check
	$(MAKE) profile-check

host-sanitizers:
	@mkdir -p build/Sanitizers
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror -Iinclude -fsanitize=address,undefined -fno-omit-frame-pointer tests/lifecycle_model.cpp -o build/Sanitizers/lifecycle_model
	ASAN_OPTIONS=detect_leaks=0 build/Sanitizers/lifecycle_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror \
		-fsanitize=address,undefined -fno-omit-frame-pointer -Iinclude \
		src/RTL8822CScanController.cpp tests/scan_controller_model.cpp \
		-o build/Sanitizers/scan_controller_model
	ASAN_OPTIONS=detect_leaks=0 build/Sanitizers/scan_controller_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror \
		-fsanitize=address,undefined -fno-omit-frame-pointer \
		tests/scan_cleanup_model.cpp -o build/Sanitizers/scan_cleanup_model
	ASAN_OPTIONS=detect_leaks=0 build/Sanitizers/scan_cleanup_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror -Iinclude -fsanitize=address,undefined -fno-omit-frame-pointer src/RtwRegulatoryPolicy.cpp tests/regulatory_policy_model.cpp -o build/Sanitizers/regulatory_policy_model
	ASAN_OPTIONS=detect_leaks=0 build/Sanitizers/regulatory_policy_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror -Iinclude \
		-fsanitize=address,undefined -fno-omit-frame-pointer \
		src/RTL8822CMgmtQueue.cpp tests/mgmt_queue_model.cpp \
		-o build/Sanitizers/mgmt_queue_model
	ASAN_OPTIONS=detect_leaks=0 build/Sanitizers/mgmt_queue_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror -Iinclude \
		-fsanitize=address,undefined -fno-omit-frame-pointer \
		tests/firmware_protocol_model.cpp -o build/Sanitizers/firmware_protocol_model
	ASAN_OPTIONS=detect_leaks=0 build/Sanitizers/firmware_protocol_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror \
		-fsanitize=address,undefined -fno-omit-frame-pointer \
		-Iinclude \
		tests/protocol_validation_model.cpp -o build/Sanitizers/protocol_validation_model
	ASAN_OPTIONS=detect_leaks=0 build/Sanitizers/protocol_validation_model
	$(CC) -Wall -Wextra -Wpedantic -Werror -Iinclude -Iapp/bridge \
		-fsanitize=address,undefined -fno-omit-frame-pointer \
		-c app/bridge/RTL8822CClient.c -o build/Sanitizers/RTL8822CClient.o
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror -Iinclude -Iapp/bridge \
		-fsanitize=address,undefined -fno-omit-frame-pointer \
		tests/scan_snapshot_fixture.cpp build/Sanitizers/RTL8822CClient.o \
		-framework CoreFoundation -framework IOKit -o build/Sanitizers/scan_snapshot_fixture
	ASAN_OPTIONS=detect_leaks=0 build/Sanitizers/scan_snapshot_fixture >/dev/null
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror \
		-fsanitize=address,undefined -fno-omit-frame-pointer \
		tests/start_compatibility_model.cpp -o build/Sanitizers/start_compatibility_model
	ASAN_OPTIONS=detect_leaks=0 build/Sanitizers/start_compatibility_model
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror \
		-fsanitize=address,undefined -fno-omit-frame-pointer -DRTW_WPA_USERSPACE \
		-Iinclude src/RtwWpaCrypto.cpp tests/wpa_crypto_test.cpp \
		-o build/Sanitizers/wpa_crypto
	ASAN_OPTIONS=detect_leaks=0 build/Sanitizers/wpa_crypto
	$(CXX) -std=c++14 -Wall -Wextra -Wpedantic -Werror \
		-fsanitize=address,undefined -fno-omit-frame-pointer -DRTW_WPA_USERSPACE \
		-Iinclude src/RtwWpaCrypto.cpp tests/ethernet_wpa_test.cpp \
		-o build/Sanitizers/ethernet_wpa
	ASAN_OPTIONS=detect_leaks=0 build/Sanitizers/ethernet_wpa

reproducibility-check:
	sh scripts/check_release_reproducibility.sh

release-check: test host-sanitizers tables-check
	$(MAKE) reproducibility-check
	$(MAKE) package
	sh scripts/check_package_reproducibility.sh
	$(MAKE) ethernet-debug ethernet-release

release-assets: release-check
	$(MAKE) skywalk-check TARGET_ROOT= ABI_KC= ABI_BUILD=$(SKYWALK_RELEASE_BUILD)
	$(PYTHON) -B scripts/collect_release_assets.py $(SKYWALK_RELEASE_BUILD)

verify-publication: release-surface-check
	@shasum -a 256 $(FIRMWARE) | grep -q '^$(FIRMWARE_SHA256) ' || { \
		echo "public packaging blocked: unexpected firmware input"; exit 1; \
	}
	@shasum -a 256 $(FIRMWARE_LICENCE) | grep -q '^$(FIRMWARE_LICENCE_SHA256) ' || { \
		echo "public packaging blocked: missing or modified firmware licence"; exit 1; \
	}

package-local:
	$(MAKE) CONFIG=Release PACKAGE_SUFFIX=-local package-internal

package: verify-publication
	$(MAKE) CONFIG=Release PACKAGE_SUFFIX= package-internal
	$(MAKE) package-kexts
	$(MAKE) package-app

package-kexts: ethernet-debug ethernet-release
	$(PYTHON) scripts/create_release_archive.py \
		build/Release/$(PROJECT).kext \
		build/package/$(PROJECT)-$(VERSION)-Release.zip
	@rm -rf build/package/$(PROJECT)-$(VERSION)-Debug
	@mkdir -p build/package/$(PROJECT)-$(VERSION)-Debug
	ditto build/Debug/$(PROJECT).kext \
		build/package/$(PROJECT)-$(VERSION)-Debug/$(PROJECT).kext
	ditto build/Debug/rtl8822cctl \
		build/package/$(PROJECT)-$(VERSION)-Debug/rtl8822cctl
	$(PYTHON) scripts/create_release_archive.py \
		build/package/$(PROJECT)-$(VERSION)-Debug \
		build/package/$(PROJECT)-$(VERSION)-Debug.zip

package-app: app
	$(PYTHON) scripts/create_release_archive.py \
		build/app/$(APP_NAME).app \
		build/package/$(APP_NAME)-$(VERSION).zip

package-internal: check symbols
	@rm -rf build/package/$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX)
	@mkdir -p build/package/$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX)
	ditto $(KEXT_DIR) build/package/$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX)/$(PROJECT).kext
	ditto $(RTL8822CCTL) build/package/$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX)/rtl8822cctl
	ditto $(APP_DIR) build/package/$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX)/$(APP_NAME).app
	@if [ -d "$(DSYM_DIR)" ]; then \
		mkdir -p build/package/$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX)/Symbols; \
		ditto $(DSYM_DIR) \
			build/package/$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX)/Symbols/$(PROJECT).dSYM; \
	fi
	ditto README.md RELEASE_NOTES.md LICENSE THIRD_PARTY_NOTICES.md CHANGELOG.md SECURITY.md \
		CODE_OF_CONDUCT.md CONTRIBUTING.md ROADMAP.md SKYWALK.md \
		build/package/$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX)/
	@mkdir -p build/package/$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX)/docs
	ditto docs/RTL8822CCTL.md \
		build/package/$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX)/docs/RTL8822CCTL.md
	ditto docs/MENU_APP.md \
		build/package/$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX)/docs/MENU_APP.md
	ditto docs/ARCHITECTURE.md \
		build/package/$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX)/docs/ARCHITECTURE.md
	ditto docs/HARDWARE_ACCEPTANCE.md \
		build/package/$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX)/docs/HARDWARE_ACCEPTANCE.md
	@mkdir -p build/package/$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX)/skywalk/docs
	@mkdir -p build/package/$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX)/skywalk/licenses
	ditto skywalk/licenses/wireless-regdb skywalk/licenses/Realtek-firmware skywalk/licenses/rtw88-BSD-3-Clause \
		build/package/$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX)/skywalk/licenses/
	ditto skywalk/RELEASE_NOTES.md skywalk/THIRD_PARTY_NOTICES.md \
		build/package/$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX)/skywalk/
	ditto skywalk/docs/BUILD.md skywalk/docs/DIAGNOSTICS.md skywalk/docs/WLAN_ABI.md \
		build/package/$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX)/skywalk/docs/
	@mkdir -p build/package/$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX)/firmware
	ditto firmware/README.md \
		build/package/$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX)/firmware/README.md
	ditto $(FIRMWARE_LICENCE) \
		build/package/$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX)/firmware/LICENCE.rtlwifi_firmware.txt
	sh scripts/create_manifest.sh $(VERSION) $(KEXT_DIR) $(RTL8822CCTL) $(APP_DIR) \
		build/package/$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX)/MANIFEST.txt
	$(PYTHON) scripts/create_release_archive.py \
		build/package/$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX) \
		build/package/$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX).zip
	cd build/package && shasum -a 256 \
		$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX).zip > \
		$(PROJECT)-$(VERSION)$(PACKAGE_SUFFIX).sha256

ETHERNET_BUILD_DIRS := build/Tests build/Sanitizers build/Verification build/package $(APP_BUILD_ROOT)
ETHERNET_PROFILE_FILES := obj generated $(PROJECT).kext $(PROJECT).dSYM rtl8822cctl rtl8822cctl.dSYM

ethernet-clean:
	rm -rf $(foreach profile,Debug Release,$(addprefix build/$(profile)/,$(ETHERNET_PROFILE_FILES))) \
		$(ETHERNET_BUILD_DIRS)

clean: skywalk-clean
	rm -rf build/Debug build/Release build/release-assets $(ETHERNET_BUILD_DIRS)

distclean: clean
	rm -rf build

-include $(DEPENDENCIES)
