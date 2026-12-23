#include "RtwBootTarget.h"
#include "RtwTargetABI.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include <sys/sysctl.h>

// Provide the three kernel data imports to the actual admission function.
char osversion[256];
char kernel_uuid_string[37] = RTW_TARGET_KERNEL_UUID;
char kernelcache_uuid_string[37] = RTW_TARGET_BOOTKC_UUID;

static void readString(const char *name, char *buffer, size_t capacity) {
    size_t length = capacity;
    assert(sysctlbyname(name, buffer, &length, NULL, 0) == 0);
    assert(length > 1 && length <= capacity && buffer[length - 1] == 0);
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--running") == 0) {
        readString("kern.uuid", kernel_uuid_string, sizeof(kernel_uuid_string));
        readString("kern.kernelcacheuuid", kernelcache_uuid_string, sizeof(kernelcache_uuid_string));
        assert(rtwTargetMatchesBoot());
        readString("kern.osversion", osversion, sizeof(osversion));
        assert(rtwTargetMatchesBoot());
        printf("Matched running system %s, kernel %s, BootKC %s, with empty and published build.\n",
               osversion, kernel_uuid_string, kernelcache_uuid_string);
        return 0;
    }
    assert(argc == 1);
    assert(rtwTargetMatchesBoot());
    char *uuids[] = {kernel_uuid_string, kernelcache_uuid_string};
    for (size_t i = 0; i < 2; ++i) {
        char *value = uuids[i];
        char saved[37];
        memcpy(saved, value, sizeof(saved));
        value[0] = 0;
        assert(!rtwTargetMatchesBoot());
        memcpy(value, saved, sizeof(saved));
        value[35] = saved[35] == '0' ? '1' : '0';
        assert(!rtwTargetMatchesBoot());
        strcpy(osversion, RTW_TARGET_BUILD);
        assert(!rtwTargetMatchesBoot());
        osversion[0] = 0;
        memcpy(value, saved, sizeof(saved));
        value[36] = 'X';
        assert(!rtwTargetMatchesBoot());
        memcpy(value, saved, sizeof(saved));
    }
    strcpy(osversion, RTW_TARGET_BUILD);
    assert(rtwTargetMatchesBoot());
    strcat(osversion, "x");
    assert(!rtwTargetMatchesBoot());
    puts("Boot target admission: early and published build, missing/mismatched kernel and KC UUIDs, terminal and build mismatch passed.");
    return 0;
}
