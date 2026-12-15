# Bluetooth coexistence audit

The Bluetooth function is separate from this PCIe Wi-Fi kext. This driver
does not load Bluetooth firmware, bind a Bluetooth USB device, or provide a
Bluetooth data path. The coexistence logic concerns shared radio arbitration,
hardware PTA configuration, and power-state handoff only.

The Linux reference is the sibling `rtw88` checkout, principally
`rtw8822c.c`, `coex.c`, `fw.c`, `reg.h`, and `pci.c`.

| Area | Current treatment |
| --- | --- |
| EFUSE & PTA initialization | Parses EFUSE `0xC1` (`btcoex`) and `0xC3` (`share_ant`). When BT coexistence is enabled, configures Linux-aligned hardware PTA (`0x04C6`, `0x0550`, `0x0762`, `0x0778`, `0x0790`, `0x0040`), scoreboard `0x00AA`, LTE-coex indirect registers, and band-aware `GNT_FIX`. Falls back to WLAN-only grants when EFUSE disables BT coexistence. |
| Band & state arbitration | Selects 2.4 GHz (shared vs. dedicated antenna, idle/scan/connect/connected PTA tables) or 5 GHz (`GNT_WL=SW_HIGH`, `GNT_BT=HW_PTA`) policies and updates scoreboard `0x00AA` active/scan/busy bits and `RX CCK` priority. |
| Scan | The scan transaction sends H2C `0x59` only if the firmware advertises `FW_FEATURE_NOTIFY_SCAN`. Completion closes the firmware notification and restores receive/DIG state before a pending association starts. Scan transitions update the scoreboard scan bit and PTA tables without per-channel Debug property churn. |
| RF calibration | IQK/TXGAPK retain the existing `H2C_CMD_WIFI_CALIBRATION` start/stop handshake and BT-idle polling, and re-apply `GNT_FIX` / band coexistence afterward. |
| Lifecycle | On interface disable, system suspend, and driver stop, `coexPowerOffSetting()` clears the Wi-Fi active scoreboard bits and transfers coexistence control / `GNT_BT` to Bluetooth. Resume reloads firmware (preserving LTE indirect `0x38` across MCU reset) and restores the active coexistence state when the interface is enabled. |
| PCI and interrupts | The exact RTL8822CE PCI match, ASPM restriction, DMA policy, RX budget, and Linux RTL8822C interrupt mask remain the active baseline. No Bluetooth USB ownership or interrupt routing is changed. |

Dynamic Linux TDMA (`H2C`) scheduling and `C2H_BT_INFO` Bluetooth-profile
tracking remain unimplemented; arbitration relies on static band/state PTA
tables and scoreboard signaling. Hardware acceptance must compare Bluetooth
availability and traffic before and after loading the Wi-Fi kext, on both Wi-Fi
bands and through scan and sleep/wake cycles, while verifying existing Wi-Fi
throughput and WPA2/BA behavior remain intact.
