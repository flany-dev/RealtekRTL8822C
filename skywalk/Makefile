# The default target is the current system volume. ABI_BUILD is an optional assertion.
.DEFAULT_GOAL := all
TARGET_ROOT ?=
MAC_KERNEL_SDK ?=
SDK_PATH ?=
PYTHON ?= /usr/bin/python3
export TARGET_ROOT ABI_BUILD ABI_KC MAC_KERNEL_SDK SDK_PATH CONFIG RTL8822C_FIRMWARE ALLOW_UNTESTED_MACOS
export RTW_SKYWALK_LAYOUT SKYWALK_REGION
MAKEOVERRIDES :=

KEXT_GOALS := all debug release check check-release-abi build-config clean
.PHONY: $(KEXT_GOALS) target-build source
$(KEXT_GOALS): target-build

target-build:
ifneq ($(strip $(foreach flag,n q t,$(findstring $(flag),$(filter-out --%,$(firstword $(MAKEFLAGS)))))),)
	@"$(PYTHON)" -B scripts/build_target.py $(filter $(KEXT_GOALS),$(or $(MAKECMDGOALS),all))
else
	+@"$(PYTHON)" -B scripts/build_target.py $(filter $(KEXT_GOALS),$(or $(MAKECMDGOALS),all))
endif

source: $(if $(filter $(KEXT_GOALS),$(MAKECMDGOALS)),target-build)
	@"$(PYTHON)" -B scripts/package_source.py
