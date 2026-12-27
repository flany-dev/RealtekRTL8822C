# Private compilation rules. Target selection and publication are owned by build_target.py.
ifndef WORK
$(error Use make from the project root)
endif
.DELETE_ON_ERROR:
PROJECT := RTL8822CSkywalk
ARCH := x86_64
CXX := clang++
CC := clang
GENERATED := $(WORK)/generated
COMMON_DEFINES := -DKERNEL -DKERNEL_PRIVATE -D__KERNEL__ -DAPPLE -DNeXT -DXNU_KERNEL_PRIVATE -D__IO80211_TARGET=150000 -D__PRIVATE_SPI__=1
COMMON_INCLUDES := -I"$(GENERATED)" -Iinclude \
	-I"$(MAC_KERNEL_SDK)" \
	-isystem "$(MAC_KERNEL_SDK)/Headers" \
	-isystem "$(MAC_KERNEL_SDK)/Headers/IOKit" \
	-isysroot "$(SDK_PATH)"
COMMON_CXXFLAGS := \
	-target $(ARCH)-apple-macos$(MACOS_TARGET) \
	-arch $(ARCH) \
	-mkernel \
	-fapple-kext \
	-fno-builtin \
	-fno-common \
	-fno-exceptions \
	-fno-rtti \
	-fno-stack-protector \
	-ffreestanding \
	-Wall -Wextra -Werror -Wno-invalid-offsetof \
	$(COMMON_DEFINES) $(COMMON_INCLUDES)
COMMON_CFLAGS := \
	-target $(ARCH)-apple-macos$(MACOS_TARGET) \
	-arch $(ARCH) \
	-mkernel \
	-fno-builtin \
	-fno-common \
	-fno-stack-protector \
	-ffreestanding \
	-Wall -Wextra -Werror \
	$(COMMON_DEFINES) $(COMMON_INCLUDES)
LDFLAGS := \
	-target $(ARCH)-apple-macos$(MACOS_TARGET) \
	-arch $(ARCH) \
	-mkernel \
	-nostdlib \
	-Wl,-kext,-fatal_warnings \
	-lkmodc++ -lkmod -lcc_kext \
	-isysroot "$(SDK_PATH)"

SOURCES_CPP := src/RTL8822CSkywalk.cpp src/RTL8822CSkywalkInterface.cpp src/RtwFaultReporter.cpp src/RtwRxScanResult24G720.cpp
SOURCES_C := src/RTL8822CSkywalk_info.c src/RtwBootTarget.c


.PHONY: Debug Release host-tests
Debug: $(WORK)/Debug/$(PROJECT)
Release: $(WORK)/Release/$(PROJECT)

# Each invocation includes the same generated declarations in both configurations.
define profile
OBJECTS_$(1) := $$(patsubst src/%.cpp,$$(WORK)/$(1)/obj/%.o,$$(SOURCES_CPP)) $$(patsubst src/%.c,$$(WORK)/$(1)/obj/%.o,$$(SOURCES_C))
OBJECTS_$(1) += $$(WORK)/$(1)/obj/RtwWpaCrypto.o
$$(WORK)/$(1)/obj/RtwWpaCrypto.o: $$(GENERATED)/RtwWpaCrypto.cpp mk/kext.mk
	@mkdir -p "$$(@D)"
	$$(CXX) $$(COMMON_CXXFLAGS) $(2) -MD -MP -c "$$<" -o "$$@"
$$(WORK)/$(1)/obj/%.o: src/%.cpp mk/kext.mk
	@mkdir -p "$$(@D)"
	$$(CXX) $$(COMMON_CXXFLAGS) $(2) -MD -MP -c "$$<" -o "$$@"
$$(WORK)/$(1)/obj/%.o: src/%.c mk/kext.mk
	@mkdir -p "$$(@D)"
	$$(CC) $$(COMMON_CFLAGS) $(2) -MD -MP -c "$$<" -o "$$@"
$$(WORK)/$(1)/$$(PROJECT): $$(OBJECTS_$(1)) mk/kext.mk
	$$(CXX) $$(LDFLAGS) $$(OBJECTS_$(1)) -o "$$@.tmp"
	@mv "$$@.tmp" "$$@"
-include $$(OBJECTS_$(1):.o=.d)
endef
$(eval $(call profile,Debug,-DRTW_SKYWALK_DEBUG=1 -O0))
$(eval $(call profile,Release,-DRTW_SKYWALK_DEBUG=0 -O2))

host-tests:
	@mkdir -p $(WORK)/checks
	@$(CC) -std=c11 -Wall -Wextra -Werror -Iinclude -I"$(GENERATED)" tests/test_boot_target.c src/RtwBootTarget.c -o $(WORK)/checks/test_boot_target
	@./$(WORK)/checks/test_boot_target
	@$(CXX) -std=c++17 -Wall -Wextra -Werror -Iinclude tests/test_scan_completion.cpp -o $(WORK)/checks/test_scan_completion
	@./$(WORK)/checks/test_scan_completion
	@$(CXX) -std=c++17 -Wall -Wextra -Werror -Iinclude tests/test_scan_result_payload.cpp -o $(WORK)/checks/test_scan_result_payload
	@./$(WORK)/checks/test_scan_result_payload
	@$(CXX) -std=c++17 -Wall -Wextra -Werror -pthread -Iinclude tests/test_rx_scan_result.cpp src/RtwRxScanResult24G720.cpp -lz -o $(WORK)/checks/test_rx_scan_result
	@./$(WORK)/checks/test_rx_scan_result
	@$(CXX) -std=c++17 -Wall -Wextra -Werror -Iinclude tests/test_channel20.cpp -o $(WORK)/checks/test_channel20
	@./$(WORK)/checks/test_channel20
	@$(CXX) -std=c++17 -Wall -Wextra -Werror -Iinclude tests/test_rx_ring.cpp -o $(WORK)/checks/test_rx_ring
	@./$(WORK)/checks/test_rx_ring
	@$(CXX) -std=c++17 -Wall -Wextra -Werror -Iinclude tests/test_join.cpp -o $(WORK)/checks/test_join
	@./$(WORK)/checks/test_join
	@$(CXX) -std=c++17 -Wall -Wextra -Werror -Iinclude tests/test_control_snapshot.cpp -o $(WORK)/checks/test_control_snapshot
	@./$(WORK)/checks/test_control_snapshot
	@$(CXX) -std=c++17 -Wall -Wextra -Werror -Iinclude tests/test_rx_schedule.cpp -o $(WORK)/checks/test_rx_schedule
	@./$(WORK)/checks/test_rx_schedule
	@$(CXX) -std=c++17 -Wall -Wextra -Werror -Iinclude tests/test_dma_mapping.cpp -o $(WORK)/checks/test_dma_mapping
	@./$(WORK)/checks/test_dma_mapping
	@$(CXX) -std=c++17 -Wall -Wextra -Werror -Iinclude tests/test_station_mac.cpp -o $(WORK)/checks/test_station_mac
	@./$(WORK)/checks/test_station_mac
	@$(CXX) -std=c++17 -Wall -Wextra -Werror -Iinclude tests/test_station_policy.cpp -o $(WORK)/checks/test_station_policy
	@./$(WORK)/checks/test_station_policy
	@$(CXX) -std=c++17 -Wall -Wextra -Werror -Iinclude tests/test_mgmt_tx.cpp -o $(WORK)/checks/test_mgmt_tx
	@./$(WORK)/checks/test_mgmt_tx
	@$(CXX) -std=c++17 -Wall -Wextra -Werror -Iinclude tests/test_mgmt_report.cpp -o $(WORK)/checks/test_mgmt_report
	@./$(WORK)/checks/test_mgmt_report
	@$(CXX) -std=c++17 -Wall -Wextra -Werror -Iinclude tests/test_open_join.cpp src/RtwRxScanResult24G720.cpp -lz -o $(WORK)/checks/test_open_join
	@./$(WORK)/checks/test_open_join
	@$(CXX) -std=c++17 -Wall -Wextra -Werror -Iinclude tests/test_data_path.cpp -o $(WORK)/checks/test_data_path
	@./$(WORK)/checks/test_data_path
	@$(CXX) -std=c++17 -Wall -Wextra -Werror -DRTW_WPA_USERSPACE -Iinclude -I"$(GENERATED)" tests/test_wpa_station.cpp $(GENERATED)/RtwWpaCrypto.cpp -o $(WORK)/checks/test_wpa_station
	@./$(WORK)/checks/test_wpa_station
	@./scripts/check_controller_abi24g720.sh
