# rtl8822cctl

`rtl8822cctl` controls the loaded Ethernet driver. Mixed WPA/WPA2 BSSes are
connectable only when their RSN element contains PSK and CCMP. Legacy WPA/TKIP
remains unsupported. The Debug build prints operational state plus the
driver's `Debug_*` registry properties.
The Release build prints only ordinary user-facing state and contains no
`Debug_*` report keys.

```text
rtl8822cctl version
rtl8822cctl availability
rtl8822cctl status
rtl8822cctl report
rtl8822cctl scan
rtl8822cctl bss
rtl8822cctl connect <ssid> [password|--ask-password]
rtl8822cctl cancel-connect
rtl8822cctl disconnect
rtl8822cctl on
rtl8822cctl off
```

Commands use the versioned RTL8822C local-user
client and do not require root privileges. The user client accepts only status,
structured scan snapshots, scan, connect, cancellation, disconnect, and
interface-state commands; it exposes no DMA memory or register access. The
menu app and CLI also pass the country alpha2 code from macOS Language & Region
through a separate bounded selector. `status` shows `SystemRegionCode`, its
policy lookup result, the separate 2.4/5 GHz power domains and DFS region.
DFSRegionEligible indicates whether any passive 5 GHz channel has a candidate
profile. DFSChannelTxEnabled marks a confirmed DFS link or authentication
attempt. ChannelLimitDbm reports the regional and AP ceiling in dBm. It is
not a power measurement. ChannelIndoorOnly and ChannelSwitchState report the
usage restriction and switch progress. The report command reads the existing
state without updating the region. When investigating a hang, capture the
report before running status. Cancellation, disconnect and interface controls
also work independently of region synchronization.
The `availability` command distinguishes a ready driver, compatible PCI hardware without a
loaded service, a recorded initialization failure, and unsupported hardware.
After a failed `start()`, `report` reads the bounded postmortem from the
surviving PCI provider even though no controller service exists. A command failure
against an older kext normally means the required user-client protocol is
unavailable.

`rtl8822cctl off` disables the driver Wi-Fi interface and disconnects the
current network without changing EFI or unloading the kext. `rtl8822cctl on`
enables it again; select a network afterward to reconnect.

`rtl8822cctl scan` starts the same bounded asynchronous channel state machine
whether the interface is connected or disconnected, then waits for its terminal
state. A connected scan returns to the home channel between excursions and
restores the primary channel, center channel, bandwidth, receive filter, WPA
state, and Block Ack sessions. Active probes are restricted to supported
transmit channels. DFS and receive-only channels are visited passively.
The structured snapshot is available during the sweep. When a queued connection
has a fresh matching observation, the driver can close the scan before the
last channel. The terminal scan state records `reason=connect-selected`.
Do not treat new SSIDs alone as success: ordinary traffic must still work after
a connected scan.

`rtl8822cctl bss` prints the structured BSS snapshot as JSON, requesting v3
and falling back to v2 only when the kext lacks the new selector. Each
entry includes BSSID, SSID/hidden state, security, channel, bandwidth, RSSI,
age, and whether the current policy permits connection. This is the preferred
way to inspect same-name, hidden, DFS, and cross-band results.

In v3 the flags byte uses bit 6 for connection eligibility and bit 7 for
passive DFS treatment. Both bits can be set. The CLI selects by SSID and
security. Use the matching menu app to pick a particular BSSID.

In v3, `security` is 0 for Open, 1 for WPA, 2 for WPA2, and 3 for unsupported
protection. Unsupported entries remain visible but cannot be selected in the
matching app. The legacy v2 response uses secured values 1/2 for unsupported
protection so older clients do not mistake it for Open; the kext still rejects
unsupported connection attempts. WPA+RSN mixed advertisements are WPA2 only when the
RSN element validates as PSK/CCMP; the legacy WPA element is never used to
silently select TKIP.

`rtl8822cctl connect <ssid>` automatically asks for a password without echoing it.
Press Enter on the empty prompt for an open network. The equivalent explicit
form `rtl8822cctl connect <ssid> --ask-password` remains available for compatibility.
Both forms avoid placing the credential in shell history or the process argument
list. A positional password remains available for non-interactive callers and
should not be used for ordinary interactive operation. When the driver's scan
cache is older than ten seconds, `rtl8822cctl connect` automatically requests a
directed scan for `<ssid>`, waits for scan completion, and retries the
connection command.

`rtl8822cctl cancel-connect` cancels a pending request during queued discovery,
authentication, association, WPA negotiation or a channel change. Both
`status` and `report` show `ConnectionAttemptID`, `ConnectionPhase`,
`ConnectionResult`, `ConnectionFailureCode` and `ScanState`. Read
`WakeReconnectState` to distinguish a saved link, a wait for full wake or
interface enable, active discovery and a passive wait for a new AP channel.
A report preserves the current state. Status also runs the connection watchdog.

`report` also includes the build target and start result/stage, PCI identity,
silicon cut, RF-path count, RFE option, and failure reason. Debug additionally
includes a stage trace and selected PCI, chip, EFUSE, and RFE evidence. The
Debug kext reports the experimental macOS 12 target used for compatibility
testing and links the pinned MacKernelSDK startup objects. Release retains
its macOS 15.5 build target. See the
[Ethernet support matrix](../README.md#ethernet-support) for tested macOS
versions.

Before sharing `rtl8822cctl report`, redact SSIDs, BSSIDs, local IP addresses, and
other device identifiers. The report must never expose raw PMK/PTK/GTK bytes;
that is a release-blocking defect.

Release intentionally has no diagnostic revision or `RTL8822CDebug*` property:
absence of those deep fields is expected, not a reporting failure. Its bounded
startup properties are written only during initialization and do not affect the
packet path.

The v0.1.1 Ethernet Debug archive includes the matching Debug `rtl8822cctl`, so
`rtl8822cctl availability` and `rtl8822cctl report` can be run without building
the utility locally.
