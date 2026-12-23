#include "RtwFaultReporter.hpp"
#include <IOKit/IOService.h>
#include <IOKit/IOWorkLoop.h>

// Native CoreCapture data-pipe/stream option extents and the fields used by
// its fault-reporter producer are part of the selected target ABI contract.
struct PipeOptions {
    uint32_t type, policy, verbosity, reserved;
    uint64_t capacity;
    uint8_t reserved18[0x24 - 0x18];
    char file[256], name[256];
    uint8_t reserved224[0x244 - 0x224];
    char directory[256];
    uint8_t reserved344[0x350 - 0x344];
};
struct StreamOptions {
    uint32_t type, reserved;
    uint64_t flags;
    uint8_t tail[0x358 - 0x10];
};
static_assert(sizeof(PipeOptions) == 0x350 && sizeof(StreamOptions) == 0x358, "fault log options");
static_assert(offsetof(PipeOptions, directory) == 0x244, "fault log directory");

// Only call the audited factories. No local definitions of CoreCapture vtables.
class CCPipe : public IOService {};
class CCStream : public IOService {};
class CCDataStream : public CCStream {};
class CCFaultReporter : public IOService {};
extern "C" CCPipe *makeFaultPipe(IOService *, const char *, const char *, const PipeOptions *)
    asm("__ZN6CCPipe21withOwnerNameCapacityEP9IOServicePKcS3_PK13CCPipeOptions");
extern "C" CCDataStream *makeDataStream(CCPipe *, const char *, const StreamOptions *)
    asm("__ZN12CCDataStream15withPipeAndNameEP6CCPipePKcPK15CCStreamOptions");
extern "C" CCFaultReporter *makeCCReporter(CCDataStream *, IOWorkLoop *)
    asm("__ZN15CCFaultReporter18withStreamWorkloopEP12CCDataStreamP10IOWorkLoop");
extern "C" bool startFaultPipe(CCPipe *) asm("__ZN6CCPipe9startPipeEv");
extern "C" void stopFaultPipe(CCPipe *) asm("__ZN6CCPipe8stopPipeEv");

IO80211FaultReporter *rtwCreateFaultReporter(IOService *provider, IOWorkLoop *loop, CCPipe *&pipe) {
    if (!provider || !loop || pipe) return nullptr;
    static const PipeOptions options = {1, 2, 2, 0, 64, {}, "StateSnapshots", "0", {}, "RTL8822C", {}};
    static const StreamOptions streamOptions = {1, 0, UINT64_MAX, {}};
    pipe = makeFaultPipe(provider, "org.flanydev.driver.RTL8822CSkywalk", "StateSnapshots", &options);
    if (!pipe) return nullptr;
    CCDataStream *stream = makeDataStream(pipe, "FaultReporter", &streamOptions);
    CCFaultReporter *cc = stream ? makeCCReporter(stream, loop) : nullptr;
    IO80211FaultReporter *reporter = cc ? IO80211FaultReporter::allocWithParams(cc) : nullptr;
    if (cc) cc->release();
    if (stream) stream->release();
    if (reporter && startFaultPipe(pipe)) return reporter;
    if (reporter) reporter->release();
    if (pipe->getProvider()) stopFaultPipe(pipe);
    pipe->release();
    pipe = nullptr;
    return nullptr;
}

void rtwCloseFaultPipe(CCPipe *&pipe) {
    if (!pipe) return;
    stopFaultPipe(pipe);
    pipe->release();
    pipe = nullptr;
}
