# RealtekRTL8822CMenu

`RealtekRTL8822CMenu.app` is the macOS menu bar frontend for the Ethernet
driver. The native Skywalk driver uses macOS Wi-Fi settings.

## Features

- menu bar icon reflecting enabled, connecting, connected, disconnected, and
  unavailable states, with four connected-signal levels;
- current SSID and driver status;
- 5 GHz channel and power policy from macOS Language & Region,
- BSSID-preserving network list sorted by signal strength, including distinct
  hidden, same-name, receive-only, and DFS BSS entries;
- open and WPA2-Personal connection, including **Join Other Network...** for
  directed visible or hidden SSID discovery;
- mixed WPA/WPA2 entries retain their BSSID and are connectable only when the
  RSN advertisement is PSK/CCMP; unsupported legacy suites remain visible but
  disabled;
- cancellable connection attempts that queue safely behind an active scan;
- password prompt, retry after invalid credentials, explicit replacement or
  forgetting, and per-SSID storage in the macOS user Keychain;
- connected and disconnected scans;
- native connection, disconnection, and actionable failure notifications;
- disconnect and Wi-Fi on/off controls;
- native **Launch at Login** control managed by macOS `SMAppService`;
- Debug-only diagnostic window with refresh and copy actions.
- a distinct initialization-failed state with a copyable compatibility report,
  available even after the controller service has disappeared.

The app has no Dock icon and remains available through the menu bar. Quit it
from the final menu item.

The connected-signal indicator uses RSSI already attached to received Wi-Fi
frames. It does not run pings, throughput tests, active probes, or periodic
full diagnostic reports. The driver publishes a new value only when the
smoothed signal changes materially, at most once every three seconds.

Connected scanning preserves the active link by returning to its home channel
after each bounded off-channel visit. Connected and disconnected operation use
the same asynchronous state machine. Probe Requests are sent only on supported
transmit channels. Channels 12/13 and DFS channels are observed passively.
The matching app enables eligible DFS rows using snapshot v3. Older v2
snapshots keep DFS disabled. Menu 0.0.6 also disables every DFS row even
when a newer driver permits the connection. Quit the old menu before
launching the matching app. In **Debug Info…**, check both `MenuAppVersion`
and `DriverVersion`. The latter identifies only the loaded kext.

The matching kext honors the selected BSSID,
including after a queued scan. Manual SSID entry still selects a matching
security mode and signal level. Hidden DFS networks that never identify
themselves in a beacon cannot be discovered by sending a directed probe.
Opening the menu shows cached results immediately. With the matching kext,
the open menu starts a passive scan at most every 15 seconds while Wi-Fi is
enabled and no scan or connection attempt is running. Click the magnifying glass
in the Wi-Fi header to scan on demand. The network list scrolls within at most
half the visible display height.

The eye next to the magnifying glass toggles hidden BSS entries and networks
the driver cannot connect to. The slashed eye shows only named, connectable
networks, including eligible DFS networks. The app remembers this preference.

During a sweep, the driver announces changed BSS rows at most every 200 ms.
It publishes the final snapshot at the end of the transaction. While the
menu is open, the app checks the generation every 250 ms and reads and decodes
changed snapshots in the background. Rows stay sorted by signal strength.
Existing rows slide to make room before a new row fades in. A removed row fades
out before the gap closes. A spinner takes the place of the magnifying glass
during a scan. The driver expires entries after two completed full sweeps
without an observation. Directed, cancelled and early-completed sweeps leave
that count unchanged.

Active probes use a 55-ms dwell. Passive visits, including DFS, retain 110 ms,
and a connected scan still gives the home channel 65 ms of service between
visits. The receiver disregards scan results buffered before a channel change.

A selection during a scan can close the sweep early when a matching BSSID
was observed within the last ten seconds. The driver drains pending TX,
restores the home channel when connected, and waits for firmware scan closure
before association. An older row requires a fresh observation. DFS still
requires its post-tune beacon. **Cancel Connection** remains available during
discovery, authentication, association, and WPA negotiation. The 32-entry cache
favors stronger and more recent observations and protects the connected AP and
the selected BSSID while a connection is queued.

## Reconnecting after sleep

The matching kext waits for full wake before looking for the previous network.
The menu shows when it is waiting for full wake or interface enable. Both
waits can be cancelled. It also shows discovery, authentication and key
exchange. Select another
available network at any point to replace a pending connection, or choose
**Cancel Connection** to stop. Both actions invalidate older background
requests. An AP changing DFS channels can remain silent during its channel
check. The menu shows this wait separately and permits cancellation.

A handshake timeout, including AP reason 15, preserves the saved password.
A replacement is saved only after a new successful WPA2 exchange. If firmware
scan closure could not be confirmed, turn Wi-Fi off and back on to request
hardware reinitialization.

## Driver requirement

The app requests scan snapshot v3 for explicit unsupported-security
labels and connection eligibility. It falls back to the original v2 selector
with older kexts. A new kext also preserves the v2 response for older apps:
unsupported protection appears as secured WPA/WPA2 instead of Open, but those
apps cannot display the explicit unsupported label. Connection enforcement
remains in the kext. Use the app and Ethernet kext from the same release.

Commands continue to use the fixed-size protocol-v2 `IOUserClient`, available
only to the active local user.
No privileged helper, `sudo`, shell command, arbitrary registry-property write,
DMA mapping, or register-control method is exposed.

Turning Wi-Fi off sets an explicit driver latch. The existing BSD interface may
remain visible, but scan and connection requests are rejected and the network
data path remains disabled until Wi-Fi is turned on again.

## Password handling

Enter 8–63 UTF-8 bytes or a 64-digit hexadecimal PMK.
WPA2 passwords are entered through `NSSecureTextField` and stored as generic
password items in the current user's Keychain only after a successful WPA2
handshake. A saved password is reused on the next selection of the same SSID.
Invalid credentials open a cancellable replacement prompt instead of trapping
the application in an automatic retry loop. Click the gear in the Wi-Fi header
to replace or forget a saved credential. A replacement for a network that
cannot be tested immediately is tried once at the next selection. Failed
attempts discard newly entered passwords. Scan, channel, cancellation,
and missing-SSID failures preserve a previously saved item. The session cache
holds only passwords read from Keychain or verified by a successful connection.

The driver supports WPA2-Personal/CCMP and open networks. WPA1/TKIP, WPA3/SAE,
Enterprise authentication, and required PMF remain unsupported.

## Debug and Release

The distributed app is one binary. When the attached kext reports
`BuildConfiguration=Debug`, it adds **Debug Info…**, which displays ordinary
operational properties plus `Debug_*` and deep startup diagnostics. Opening
the window reads the existing report. Copy it before using **Refresh** when
investigating a stalled connection. Refresh requests an updated driver
snapshot on a background thread. If that
Debug kext fails before registering its controller, the same app instead shows
**Fail Info…** and reads the saved `RTL8822CDebug*` startup properties directly
from the PCI provider. Neither window requires a surviving controller service.
Release kexts never publish those diagnostic properties, so both buttons remain
hidden for a Release kext; a failed Release start exposes only **Copy
Compatibility Report** with bounded public fields.

## Build output

```text
build/app/RealtekRTL8822CMenu.app
```

The release archive `RealtekRTL8822CMenu-0.1.1.zip` contains the application
bundle. Install the matching Ethernet Release or Debug kext separately.

There is no install target. Copy the selected app manually to `/Applications`
after installing the matching kext through the existing bootloader workflow.
The app is ad-hoc signed. On first launch, use Finder's **Open** confirmation
if Gatekeeper asks for approval.
