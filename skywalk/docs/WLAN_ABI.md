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

The build checks the target vtables and native class sizes through the ABI
profile, then verifies the compiled interface slots and kext imports.
MacKernelSDK provides the SDK declarations. The builder adapts
IONetworkController in a generated copy after checking the two target slots,
while retaining its original license notice. Source archives contain the
project declarations and the generator. The SDK, generated copy, and BootKC
remain outside those archives.
