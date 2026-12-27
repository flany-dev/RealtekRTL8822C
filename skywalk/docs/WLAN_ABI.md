# WLAN ABI declarations

The frontend declares the Sequoia interfaces it uses in
`include/IO80211SkywalkABI24G720.hpp`.
Its declaration of the base class IOSkywalkInterface comes from the
target collection's vtable and native metaclass. Implementations are provided
by macOS IOSkywalkFamily and IO80211Family.

The reference was the x86_64 macOS 15.8.5 BootKC, build `24H350`.

| Evidence | Observed contract |
|---|---|
| IOService and IOSkywalkInterface metaclass constructors | Instance sizes 0x88 and 0xb0 respectively. |
| IOSkywalkInterface::init and isTerminating | The native state pointer is at instance offset 0xa8. |
| IOSkywalkInterface and IOSkywalkNetworkInterface vtables | Sixteen slots follow the IOService prefix. The network subclass identifies the first two pure slots as enable and disable. |
| Native getRSSI, getHT_CAPABILITY and getDRIVER_VERSION | The RSSI values start at 0xc and the aggregate is at 0x1c. HT capability data starts at 4. Driver version length is a 16-bit value at 4 and the string starts at 6. |

`include/RtwWlanTypes.hpp` declares the fields accessed by
the frontend. Sizes and writes of the remaining bounded payloads, including
the shorter channel-list output and the capabilities field, were checked
against the original v0.0.1 binary. These bounds describe this driver's
behavior. The native Broadcom implementation has larger channel-list records.
Pointer-only arguments keep their existing incomplete types.

The 0.0.2 builder checks WCLJoinRequest::fillAssocCandidatesList,
AppleBCMWLANJoinAdapter::performJoin and setKey against the destination
BootKC. The 0x3dc-byte candidate request contains the 0x94-byte key record
at 0x40, with length at 0x44, cipher at 0x48 and inline bytes at 0x50.
The selected RSN length and IE start at 0xd4 and 0xd6. WCLNetManager
reads the extended BSS RSN field at 0xdd with a 0x101-byte bound.
The decoded request excludes key bytes. Only the admitted WPA2 session
owns a PMK copy. The key never enters scan snapshots or diagnostics.

On 24H350 the native WPA2-Personal request supplied 4 at offset 0x210
with upper auth 8, PMK cipher 6, key length 32 and RSN length 22.
The admission policy accepts that context only for WPA2-PSK. Context 0
remains valid for Open and WPA2-PSK. Both RSN checks still apply to PSK.

The build checks the target vtables and native class sizes through the ABI
profile, then verifies the compiled interface slots and kext imports.
MacKernelSDK provides the SDK declarations. The builder adapts
IONetworkController in a generated copy after checking the two target slots,
while retaining its original license notice. Source archives contain the
project declarations and the generator. The SDK, generated copy, and BootKC
remain outside those archives.

## Join failure and scan controls on 24H350

The native connect-complete event (0xd5) carries the overall and extended
status at offsets 0 and 2. WCLJoinRequest copies these values into the join
status. IO80211Controller maps 1014 (supplicant timeout) to association
result 22. The builder checks the producer and consumer operands including
the jump-table entry. Only a submitted M2 with no verified M3 can take this
path. A protocol timeout cannot prove which password was entered.

On 24H350 the IO80211 framework maps result 22 to −3925. In Wi-Fi.appex
the manual association error handler tests a bitmap 0x82003 after adding
0xf55. It selects the password branch for −3925, −3924, −3912 and −3906.
The generic −3900 falls outside that branch. Apple80211ParseWPAPassword can
return it before dispatch. A legitimate credential failure after M2 must
remain distinguishable from cancellation or a missing first key message.

## Regulatory and PHY integration on 24H350

Airportd triggers a fresh decision on driver availability and IFF_UP.
CWXPCInterfaceContext forwards scan observations to RegulatoryDomain.
WiFiLocaleManagerUser::setDeviceCountryCode uses Apple80211Set 0x33 with
an eight-byte record. An accepted SET overrides the fallback.
Observing RDUpdateCountryCodeFromWiFiAPs alone does not establish delivery
of the device request. On the reference boot the driver received no SET
and retained its fallback. A country advertised
by one AP is advisory for admission and may further restrict power and
coverage. Its label never selects a local power table.

The native country event is callback 0xe0 of the WCL configuration manager.
The driver sends it on the WLAN queue after releasing hardware locks.
WCLConfigManager::countryCodeChanged calls loadChannelInfo, which issues
0x1c1 for 0xc86 bytes. There are 400 eight-byte entries, count at 0xc80,
country at 0xc82 and a 6E flag at 0xc85. IO80211InfraInterface handles
message 11 separately to update the privacy-filtered registry property.
The public 0xcf record has size 0x2720 with count at 0xc, specifications
at 0xe and primaries at 0x32e. Unverified metadata stays unused. The
Apple sideband numbering runs from low to high. The RTL8822C indices at
80 MHz from low to high are 4, 2, 1 and 3.

RATE uses the integer Mbps at +8. MCS and guard interval use +4. MCS_VHT
returns MCS, streams, width in MHz and GI in ns at +4 through +16. VHT
capability contains a 14-byte IE at +4. These offsets are checked at build
time. Current values use rtw88 C2H_RA_RPT for MACID 0. Until a valid report
arrives they return not-ready. The descriptor seed is never used as an
observed TX rate.

The country-channel GET reads the three-byte country string at offset 8
and returns channel records at offset 12. Hardware channel discovery uses
the same bounded prefix as the supported-channel GET. Neither changes the
local transmit policy. WCL scan home-away time reads a 32-bit value at 0,
real-time mode reads a byte at 0 and the power-save request reads a word
at offset 4. Only disabling power saving is supported. No firmware power
saving, private-MAC offload or background scan offload is advertised here.
