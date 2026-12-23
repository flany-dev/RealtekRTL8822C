#ifndef IO80211_CONTROLLER_24G720_HPP
#define IO80211_CONTROLLER_24G720_HPP

#include "RtwTargetABI.h"
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <sys/errno.h>
#include <IOKit/network/IONetworkController.h>
#include <IOKit/network/IOEthernetController.h>

class IO80211SkywalkInterface;
class IO80211VirtualInterface;
class IO80211WorkQueue;
class IO80211FlowQueue;
class IO80211FlowQueueLegacy;
class IO80211InterfaceAVCAdvisory;
class IO80211IORecursiveLock;
class IO80211PostOffice;
class CCPipe;
class CCLogStream;
class FlowIdMetadata;
class IO80211FaultReporter;
struct apple80211_version_data;
struct apple80211_capability_data;
struct apple80211_power_data;
struct apple80211_country_code_data;
struct apple80211_debug_command;
struct apple80211_platform_config;
struct ether_addr;

enum IO80211CountryCodeOp : int {};
enum IO80211FeatureCode : int {};
enum scanSource : int {
    kScanSourceUser = 0,
    kScanSourceRoam = 3,
    kScanSourceBackground = 8
};
class IO80211Controller;
struct apple80211_scan_data;

class IO80211ControllerMonitor : public OSObject {
    OSDeclareDefaultStructors(IO80211ControllerMonitor)
public:
    static IO80211ControllerMonitor *withControllerAndProvider(IO80211Controller *, IOService *);
    virtual bool initWithControllerAndProvider(IO80211Controller *, IOService *);
    bool getDriverAvailable();
    void setDriverAvailable(void *, unsigned long);
};

/*
 * Reviewed Sequoia controller prefix and target-generated virtual tail.
 * Native init/free own the ivars. This view describes only accessed fields.
 */
class IO80211Controller : public IOEthernetController {
    OSDeclareAbstractStructors(IO80211Controller)

    // Mangling omits return types. Check the two generated SDK slots with Clang.
    static_assert(__is_same(decltype(&IO80211Controller::allocatePacketNoWait),
                            mbuf_t (IONetworkController::*)(UInt32)), "allocatePacketNoWait signature");
    static_assert(__is_same(decltype(&IO80211Controller::setHardwareAssists),
                            IOReturn (IONetworkController::*)(UInt32, UInt32)), "setHardwareAssists signature");

public:
    bool init(OSDictionary *) APPLE_KEXT_OVERRIDE;
    void free() APPLE_KEXT_OVERRIDE;
    virtual IOReturn configureReport(IOReportChannelList *, UInt, void *, void *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn updateReport(IOReportChannelList *, UInt, void *, void *) APPLE_KEXT_OVERRIDE;
    virtual const char *stringFromReturn(IOReturn rtn) APPLE_KEXT_OVERRIDE;
    virtual int errnoFromReturn(IOReturn rtn) APPLE_KEXT_OVERRIDE;
    IOReturn getHardwareAddress(IOEthernetAddress *) override { return kIOReturnUnsupported; }
    virtual bool isCommandProhibited(int) { return false; }
    virtual bool createWorkQueue() { return false; }
    virtual void debugStateInit() {}
    virtual IO80211WorkQueue *getWorkQueue() const { return nullptr; }
    // Non-virtual methods identified in Apple binary
    void logDebug(char const*, ...);
    void vlogDebug(unsigned long long, char const*, char*);
    void scanStarted(scanSource source, apple80211_scan_data *scanData);
    void scanDone(scanSource source, int status);

struct IO80211ControllerIvars {
    uint8_t pad0[0x30];
    IO80211ControllerMonitor *controllerMonitor; // 0x30
    CCPipe *coreCaptureLogPipe; // 0x38
    void *coreCaptureStream0; // 0x40
    void *coreCaptureStream1; // 0x48
    CCLogStream *driverTextLog; // 0x50
    IO80211FaultReporter *faultReporter; // 0x58
    uint8_t pad1[768]; // 0x60 to 0x360
    IOService *provider; // 0x360
    uint8_t pad2[RTW_POST_OFFICE_FIELD - 0x368];
    IO80211PostOffice *postOffice;
};
static_assert(offsetof(IO80211ControllerIvars, controllerMonitor) == 0x30, "controllerMonitor offset mismatch");
static_assert(offsetof(IO80211ControllerIvars, coreCaptureLogPipe) == 0x38, "CoreCapture pipe offset mismatch");
static_assert(offsetof(IO80211ControllerIvars, driverTextLog) == 0x50, "driver text log offset mismatch");
static_assert(offsetof(IO80211ControllerIvars, faultReporter) == 0x58, "faultReporter offset mismatch");
static_assert(offsetof(IO80211ControllerIvars, provider) == 0x360, "provider offset mismatch");
static_assert(offsetof(IO80211ControllerIvars, postOffice) == RTW_POST_OFFICE_FIELD, "post office field");

protected:
    void *pad_0x118;
    IO80211ControllerIvars *ivars;
public:
    virtual void requestPacketTx(void *, UInt) {}
    virtual IOCommandGate *getIO80211CommandGate() const { return nullptr; }
    virtual IO80211SkywalkInterface *getPrimarySkywalkInterface() { return nullptr; }
    virtual int bpfOutputPacket(OSObject *, UInt, mbuf_t) { return EOPNOTSUPP; }
    virtual SInt32 monitorModeSetEnabled(bool, UInt) { return kIOReturnUnsupported; }
    virtual SInt32 handleCardSpecific(IO80211SkywalkInterface *, unsigned long, void *, bool) { return kIOReturnUnsupported; }
    virtual UInt32 hardwareOutputQueueDepth() { return 0; }
    virtual SInt32 performCountryCodeOperation(IO80211CountryCodeOp) { return kIOReturnUnsupported; }
    virtual void dataLinkLayerAttachComplete() {}
    virtual SInt32 enableFeature(IO80211FeatureCode, void *) { return kIOReturnUnsupported; }
    virtual IOReturn getDRIVER_VERSION(IO80211SkywalkInterface *, apple80211_version_data *) { return kIOReturnUnsupported; }
    virtual IOReturn getHARDWARE_VERSION(IO80211SkywalkInterface *, apple80211_version_data *) { return kIOReturnUnsupported; }
    virtual IOReturn getCARD_CAPABILITIES(IO80211SkywalkInterface *, apple80211_capability_data *) { return kIOReturnUnsupported; }
    virtual IOReturn getPOWER(IO80211SkywalkInterface *, apple80211_power_data *) { return kIOReturnUnsupported; }
    virtual IOReturn setPOWER(IO80211SkywalkInterface *, apple80211_power_data *) { return kIOReturnUnsupported; }
    virtual IOReturn getCOUNTRY_CODE(IO80211SkywalkInterface *, apple80211_country_code_data *) { return kIOReturnUnsupported; }
    virtual IOReturn setCOUNTRY_CODE(IO80211SkywalkInterface *, apple80211_country_code_data *) { return kIOReturnUnsupported; }
    virtual IOReturn setGET_DEBUG_INFO(IO80211SkywalkInterface *, apple80211_debug_command *) { return kIOReturnUnsupported; }
    virtual SInt32 getPLATFORM_CONFIG(IO80211SkywalkInterface *, apple80211_platform_config *) { return kIOReturnUnsupported; }
    virtual SInt32 enableVirtualInterface(IO80211VirtualInterface *) { return kIOReturnUnsupported; }
    virtual SInt32 disableVirtualInterface(IO80211VirtualInterface *) { return kIOReturnUnsupported; }
    virtual bool requiresExplicitMBufRelease() { return false; }
    virtual bool flowIdSupported() { return false; }
    virtual IO80211FlowQueueLegacy *requestFlowQueue(const FlowIdMetadata *) { return nullptr; }
    virtual void releaseFlowQueue(IO80211FlowQueue *) {}
    virtual void getLogPipes(CCPipe **, CCPipe **, CCPipe **) {}
    virtual CCLogStream *getLogger() const { return nullptr; }
    virtual void enableFeatureForLoggingFlags(unsigned long long) {}
    virtual IOReturn requestQueueSizeAndTimeout(unsigned short *, unsigned short *) { return kIOReturnUnsupported; }
    virtual IOReturn enablePacketTimestamping() { return kIOReturnUnsupported; }
    virtual IOReturn disablePacketTimestamping() { return kIOReturnUnsupported; }
    virtual UInt getPacketTSCounter() { return 0; }
    virtual CCLogStream *getDriverTextLog();
    virtual UInt32 selfDiagnosticsReport(int, const char *, UInt) { return 0; }
    virtual IO80211FaultReporter *getFaultReporterFromDriver() { return nullptr; }
    virtual IO80211IORecursiveLock *allocIO80211RecursiveLock() { return nullptr; }
    virtual UInt32 getDataQueueDepth(OSObject *) { return 0; }
    virtual bool wasDynSARInFailSafeMode() { return false; }
    virtual void updateAdvisoryScoresIfNeed() {}
    virtual UInt64 getAVCAdvisoryInfo(IO80211InterfaceAVCAdvisory *) { return 0; }
    virtual UInt32 getActionFramePoolCapacity() { return 0; }
    virtual IO80211PostOffice *getPostOffice() { return nullptr; }
    virtual IO80211PostOffice *CreatePostOffice() { return nullptr; }
    virtual bool attachInterface(OSObject *, IOService *) { return false; }
    virtual void detachInterface(OSObject *, bool) {}
    virtual IO80211VirtualInterface *createVirtualInterface(ether_addr *, UInt) { return nullptr; }
    virtual bool attachVirtualInterface(IO80211VirtualInterface **, ether_addr *, UInt, bool) { return false; }
    virtual bool detachVirtualInterface(IO80211VirtualInterface *, bool) { return false; }

    // Ordered, named native tail from the target controller table.
#include "RtwControllerTail.inc"

};

static_assert(sizeof(IO80211Controller) == 0x128, "incompatible controller superclass size");

#endif // IO80211_CONTROLLER_24G720_HPP
