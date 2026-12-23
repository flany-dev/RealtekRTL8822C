#include <mach/mach_types.h>
#include "RtwBootTarget.h"
#include "RtwTargetABI.h"

extern kern_return_t _start(kmod_info_t *ki, void *data);
extern kern_return_t _stop(kmod_info_t *ki, void *data);

_Static_assert(__builtin_offsetof(kmod_info_t, name) == 0x10, "x86_64 kmod identifier offset");
_Static_assert(__builtin_offsetof(kmod_info_t, version) == 0x50, "x86_64 kmod version offset");

KMOD_EXPLICIT_DECL(org.flanydev.driver.RTL8822CSkywalk,
                   RTW_KEXT_VERSION,
                   _start,
                   _stop)

static kern_return_t checkTargetBuild(kmod_info_t *module, void *data) {
    (void)module;
    (void)data;
    return rtwTargetMatchesBoot() ? KERN_SUCCESS : KERN_FAILURE;
}

__private_extern__ kmod_start_func_t *_realmain = checkTargetBuild;
__private_extern__ kmod_stop_func_t *_antimain = 0;
__private_extern__ int _kext_apple_cc = __APPLE_CC__;
