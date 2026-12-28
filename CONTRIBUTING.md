# Contributing

Changes must preserve the confirmed RTL8822CE hardware order and cite either a
runtime report, a reproducible test, or the pinned Linux rtw88 reference.

Before submitting a change:

```sh
make clean
make test
```

Keep generated files, local SDK copies, binaries, logs, private reports, SSIDs,
BSSIDs, and credentials out of patches. Do not change RF, calibration, DMA,
descriptor, or WPA ordering without a focused explanation and corresponding
hardware validation plan.

Describe validation in impersonal terms and identify the relevant build and
platform. Keep code audits and review evidence in ignored `docs/internal/`.
Record lasting compatibility information in the existing guides.

Keep the README as the project landing page. Present current capabilities,
driver selection, system compatibility, and installation. Record version
changes in the changelog and release notes.

Use US for the standard build wherever a compile-time country fallback
exists. Ethernet reads the macOS region at runtime and requires a recognized
region for 5 GHz transmission. Use US in documentation examples for country
selection and state that operation must follow local regulations.

New Linux-derived code must retain the upstream copyright and compatible SPDX
identifier. Update `THIRD_PARTY_NOTICES.md` when adding a dependency or copied
data.

