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
| Block Ack | `RTL8822C.Debug.BlockAck.RxEstablished` | Whether the receive agreement is active |

Use `python3 -B scripts/capture_station.py --samples 3` to collect a
bounded snapshot. It verifies the loaded bundle version and UUID against
`build/target.json`. Use `--manifest` for a separate target or archived
artifact. From the parent repository, run
`python3 -B skywalk/scripts/capture_station.py --manifest build/target.json --samples 3`.
A missing property means the build or code path did not publish it.
Firmware, kernel collections and runtime captures are excluded from the source
archive.
