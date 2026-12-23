#include "RtwBootTarget.h"
#include "RtwTargetABI.h"

#ifdef KERNEL
#include <libkern/libkern.h>
#include <libkern/version.h>
#else
#include <string.h>
extern char osversion[];
#endif

// Keep these in the Mach-O so the final audit can compare them with the target KC.
__attribute__((visibility("hidden"), used)) const char rtwTargetBuild[] = RTW_TARGET_BUILD;
__attribute__((visibility("hidden"), used)) const char rtwTargetKC[] = RTW_TARGET_KC;
__attribute__((visibility("hidden"), used)) const char rtwTargetKernelUUID[] = RTW_TARGET_KERNEL_UUID;
__attribute__((visibility("hidden"), used)) const char rtwTargetBootKCUUID[] = RTW_TARGET_BOOTKC_UUID;

enum { UUIDStringSize = 37 };
// XNU publishes these two canonical strings before matching primary-KC kexts.
// The target audit checks both storage objects. Read them without BSD services.
extern char kernel_uuid_string[UUIDStringSize];
extern char kernelcache_uuid_string[UUIDStringSize];
_Static_assert(sizeof(rtwTargetKernelUUID) == UUIDStringSize &&
               sizeof(rtwTargetBootKCUUID) == UUIDStringSize, "canonical target UUIDs");

bool rtwTargetMatchesBoot(void) {
    // XNU can match a Network-Root personality before it publishes osversion.
    // The kernel and primary collection identities are mandatory in either phase.
    return (!osversion[0] || strcmp(osversion, rtwTargetBuild) == 0) &&
           memcmp(kernel_uuid_string, rtwTargetKernelUUID, UUIDStringSize) == 0 &&
           memcmp(kernelcache_uuid_string, rtwTargetBootKCUUID, UUIDStringSize) == 0;
}
