# RTL8822CSkywalk v0.0.2 release candidate

RealtekRTL8822C v0.1.1 includes Skywalk 0.0.2 for macOS 15. On `24H350`,
Debug testing confirmed WPA2-Personal on both bands at HT20. A later build
carried 2.4 GHz traffic at HT40 with short GI, two streams and Block Ack.
That build refused channel 40 before authentication when macOS sent no
country update. The new fallback fixes admission in host tests. Hardware
qualification of the corrected profiles and 5 GHz VHT80 is pending.

| Band | Primary channels in the station plan | Maximum negotiated operation |
|---|---|---|
| 2.4 GHz | 1–13 | HT20 or HT40 |
| 5 GHz lower | 36, 40, 44, 48 | HT20/40 or VHT20/40/80, center 42 at 80 MHz |
| 5 GHz upper | 149, 153, 157, 161 | HT20/40 or VHT20/40/80, center 155 at 80 MHz |
| 5 GHz upper edge | 165 | 20 MHz |

**Choose the country of operation.** The system Wi-Fi country takes priority
when macOS issues a device SET. On `24H350`, airportd can compute a country
without sending that request. The fallback order is `SKYWALK_REGION`, a
recognized EFUSE country, then US. For Russia, run
`make all SKYWALK_REGION=RU` and keep the same flag for subsequent checks.
An explicit `00` permits TX only on channels 1–11 and retains passive
scanning on the other listed channels. Use the card indoors and verify
local channel and power restrictions. DFS TX and channel-switch following
remain unavailable.

Regional rules and valid EFUSE power data on both paths limit the table
above. An AP label such as DB or US cannot change the local country. When
present, the Country ranges must cover the selected spectrum. Power
Constraint can reduce the ceiling. The driver narrows the proposal if a
wider block fails validation. It checks the AP response before switching
width and programs the radio and rate mask before ordinary data starts.
HT supports MCS 0–15. VHT uses up to two streams, MCS 0–8 at 20 MHz and
MCS 0–9 at 40/80 MHz, subject to the peer's receive map.

The driver accepts Open and WPA2-Personal/CCMP-128 with one WCL candidate
and a 32-byte PMK. It requires GTK delivery in message 3 and handles group
key rotation. WPA1, TKIP, required PMF, Enterprise, SAE, roaming and in-place
PTK replacement remain outside this version.

The protected data port opens after key installation and native link setup.
Repeated M3 and group-key messages can be acknowledged without resetting
packet counters. A fresh challenge requires a successful M2 submission
before password-related errors become eligible. Non-QoS key replies leave
TID 0 sequence numbers intact during Block Ack. Link loss closes the packet
port in the receive batch that detects the disconnect.

While associated, a passive scan visits the requested channels for up to
32 ms each (12 ms in real-time mode), returning home for at least 75 ms
between visits. Busy queues can postpone discovery. A single visit may
miss a beacon. Results for the requested channels remain visible for up to
90 seconds. After 30 seconds the driver requires a matching fresh beacon or
probe response within 250 ms on the selected channel before transmitting.

After M2 submission a missing M3 can indicate either an incorrect password
or packet loss. The driver reports a native supplicant failure after 5.5 s
or a relevant peer rejection. On 24H350 two manual tests with a wrong
passphrase of valid length returned −3925 and triggered the system password
prompt. A local format error can produce −3900 before WCL contacts the
driver. The driver cannot change that dialog.

On a clean boot check the applied country, the WCL channel list and the
negotiated primary, center, rate mask and width. Repeat during a connected
scan. Confirm that traffic resumes at the original width. See the
[integration audit](docs/INTEGRATION_AUDIT.md).

For each profile start with Open on 2.4 GHz, join WPA2 on the same band,
then test Open and WPA2 on an eligible 5 GHz channel. Return to Open on
2.4 GHz in the same boot. At each step verify the native link, a DHCP lease,
and both upload and download against a local peer. Verify rejection with
an incorrect password and recovery with the correct one. Check group traffic
after GTK rotation. Record the OS build, bundle UUID and channel. Keep
credentials, key material and network identifiers out of shared reports.

# RTL8822CSkywalk v0.0.1

First release of the native Skywalk frontend for Realtek RTL8822CE on x86_64
macOS 15. The bundle identifier is `org.flanydev.driver.RTL8822CSkywalk`.

## Features

- Native Wi-Fi interface publication, passive scanning and Open infrastructure
  association on channels 1–11 at HT20.
- Bidirectional IP traffic with WMM and TID 0 Block Ack aggregation.
- Target-specific builds with reviewed ABI profiles for macOS 15 builds
  `24H32` and `24H350`.
- Debug IORegistry diagnostics and a Release build without private Debug keys.

## Validation

The v0.0.1 Debug and Release kexts were validated on macOS 15.8.5
(`24H350`). This is the only build qualified for the release binaries.

## Known limitations

- **Power recovery.** Full Wi-Fi off/on under load and system sleep/wake
  recovery remain outside the validated release scope.
- **Throughput varies by setup.** In a hotspot test, TX throughput was
  approximately 80% of RX on the same link.
- **Open networks only.** WPA/WPA2, 5 GHz, roaming and Wake on WLAN are
  outside this release's scope. A protected network may appear in scan results.
- **Build for the destination system.** Compatibility depends on the exact
  target collection. Rebuild after macOS updates.

[Build and integration guide](docs/BUILD.md) · [IORegistry diagnostics](docs/DIAGNOSTICS.md)
