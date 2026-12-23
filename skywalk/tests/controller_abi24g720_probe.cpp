#include "../include/IO80211Controller24G720.hpp"

OSDefineMetaClassAndAbstractStructors(IO80211Controller, IOEthernetController)

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winvalid-offsetof"
class IO80211ControllerProbe : public IO80211Controller {
public:
    static constexpr size_t getIvarsOffset() {
        return __builtin_offsetof(IO80211ControllerProbe, ivars);
    }
};
static_assert(IO80211ControllerProbe::getIvarsOffset() == 0x120, "IO80211Controller ivars offset must be 0x120");
#pragma clang diagnostic pop

static IO80211Controller *controllerABI24G720Probe __attribute__((unused));

#include "include/IO80211SkywalkABI24G720.hpp"

__attribute__((used))
static void probe_symbols(IO80211Controller *c) {
    if (c) {
        c->getPrimarySkywalkInterface();
        c->attachInterface(nullptr, nullptr);
        c->attachVirtualInterface(nullptr, nullptr, 0, false);
    }
}
