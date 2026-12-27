# IORegistry diagnostics

Debug builds publish driver diagnostics using
`RTL8822C.Debug.<Subsystem>.<Field>`. Release builds omit these private
properties. Both profiles publish the standard IOKit and Wi-Fi properties
through the native interface. Driver diagnostics live on the controller or
its PCI provider.

| Subsystem | Example key | Meaning |
|---|---|---|
| Startup | `RTL8822C.Debug.Startup.Failure` | Last frontend initialization step that failed |
| Power | `RTL8822C.Debug.Power.TransitionStatus` | Result of the deferred system power transition |
| Link | `RTL8822C.Debug.Link.Connected` | Active native link and peer |
| Data | `RTL8822C.Debug.Data.TxReclaimed` | Device-side BEQ descriptor reclaims, separate from radio acknowledgments |
| Admission | `RTL8822C.Debug.Join.Admission.PowerValid` | Primary-channel power calculation succeeded for both paths |
| Admission | `RTL8822C.Debug.Join.Unsupported.Attempt` | Last unsupported request, retained across fallback connections. Its sibling fields record the selection status and scalar request metadata. Status 2 means unsupported mode and 5 means security mismatch. |
| Radio | `RTL8822C.Debug.Radio.TxPowerMatched` | The required power transition completed successfully |
| Security | `RTL8822C.Debug.Security.State` | 0 idle, 1 waiting for M1, 2 waiting for M3, 3 keys installed, 4 failure |
| Security | `RTL8822C.Debug.Security.GroupUpdates` | Successful GTK rotations in this association |
| Scan | `RTL8822C.Debug.Scan.Cache.PlannedVisits` | Number of off-channel visits scheduled for a connected request after exclusions and cooldown |
| Scan | `RTL8822C.Debug.Scan.Cache.HomeRestored` | Last home-channel readback and TX pause restoration |
| Admission | `RTL8822C.Debug.Join.Admission.NeedsBeacon` | A visible entry exceeded the 30-second freshness window. BeaconConfirmed records successful revalidation. |
| Security | `RTL8822C.Debug.Security.LastM2Sent` | Number of M2 submissions in the previous protected session |
| Join | `RTL8822C.Debug.Join.Transaction.CompletionStatus` | Overall native failure status. Check CompletionExtended, PeerReason and CompletionHandled together. |
| Country | `RTL8822C.Debug.Country.Applied` | Little-endian alpha-2. Compare Fallback, FallbackSource (build, efuse or default), Requested and System. System appears only after an accepted native SET. |
| Country | `RTL8822C.Debug.Country.ReloadHandled` | WCL accepted the country event. WCLCode and WCLCount identify its most recent channel query. |
| PHY | `RTL8822C.Debug.RateControl.WidthMHz` | Negotiated width. Compare Center, PrimaryIndex, VhtNegotiated, ShortGI, RateId and RaMask. |
| PHY | `RTL8822C.Debug.RateControl.ReportMbps` | Last accepted firmware TX rate in whole Mbps. Zero means no report. RxVhtFrames counts received VHT descriptors. |
| Join | `RTL8822C.Debug.Join.Failure.Generation` | Most recent non-abort failure retained across reconnect. Read Channel, Associated, WaitingForProof, Outcome, PeerReason, Status and Handled in the same group. |
| Block Ack | `RTL8822C.Debug.BlockAck.RxEstablished` | Whether the receive agreement is active |

An applied value of 12336 means `00`, 21842 means RU and 21333 means US.
If `Join.Unsupported.ChannelAllowed` is false, the driver rejected the
primary before authentication. PowerValid is absent when the AP or region
already prevents admission. An airportd scan observation alone does not
establish that a native SET reached the device.

Use `python3 -B scripts/capture_station.py --samples 3` to collect a
bounded snapshot. It verifies the loaded bundle version and UUID against
`build/target.json`. Use `--manifest` for a separate target or archived
artifact. From the parent repository, run
`python3 -B skywalk/scripts/capture_station.py --manifest build/target.json --samples 3`.
A missing property means the build or code path did not publish it.
Firmware, kernel collections and runtime captures are excluded from the source
archive.
