#ifndef IO80211_SKYWALK_ABI_24G720_HPP
#define IO80211_SKYWALK_ABI_24G720_HPP

// Independently reconstructed declarations for macOS 15.7.7 build 24G720.
// Inherited layout: Experiment 056; complete interface slot audit: Experiment 363.

#include <IOKit/IOService.h>
#include "RtwWlanTypes.hpp"
#include <IOKit/IOReportTypes.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <net/if.h>
#include <net/if_dl.h>
#include "RtwScanResult24G720.hpp"

class IOSkywalkPacketQueue;
class IOSkywalkLogicalLink;
class IOSkywalkPacketBufferPool;
class IO80211PeerManager;
class IO80211Peer;
class IO80211NetworkPacket;
class IO80211APIUserClient;
class PacketSkywalkScratch;
class TxSubmissionDequeueStats;
class TxCompletionEnqueueStats;
class OSString;
class OSSymbol;
struct ifdrv;
struct if_link_status;
struct ether_header;
struct packet_info_tag;
struct userPrintCtx;
struct apple80211_debug_command;
struct apple80211_wme_ac;
struct apple80211_interface_availability;
struct apple80211_cca_report;
struct apple80211_stat_report;
struct apple80211_chip_counters_tx;
struct apple80211_chip_counters_rx;
struct apple80211_chip_error_counters_tx;
struct apple80211_ManagementInformationBasedot11_counters;
struct apple80211_frame_counters;
struct apple80211_infra_specific_stats;
struct apple80211_lqm_summary;
struct apple80211_scan_data;
struct apple80211_data_path_interface_stats;
struct apple80211_data_path_peer_stats;
struct apple80211_latency_all_ac;
struct apple80211_wcl_advisory_info;
struct apple80211_wcl_tx_rx_latency;
struct nicproxy_limits_info_s;
struct nicproxy_info_s;
struct apple80211_channels_info;

struct IO80211FlowQueueHash;

class WCLScanCacheStore;
class IO80211ScanManager;

class IO80211ScanManager : public OSObject {
public:
    void scanDone(bool success);
};

class WCLController : public OSObject {
public:
    WCLScanCacheStore *getScanCacheStore() const;
};

class WCLScanCacheStore : public OSObject {
public:
    void *updateOrAddBeacon(BeaconMetaData &meta, uint8_t *frame_data);
};

// exact CommonGlue builders/consumers and WCL callback array on 24G720.
struct CommonGlueMessage24G720 {
    uint32_t code;
    uint8_t isIOCTL;
    uint8_t isGet;
    uint8_t copyBuffers;
    uint8_t reserved;
    uint64_t inputLength;
    void *input;
    uint64_t outputLength;
    void *output;
    uint8_t handled;
    uint8_t tail[7];
};

static_assert(sizeof(CommonGlueMessage24G720) == 0x30, "CommonGlueMessage size");
static_assert(__builtin_offsetof(CommonGlueMessage24G720, code) == 0, "message code");
static_assert(__builtin_offsetof(CommonGlueMessage24G720, isIOCTL) == 4, "message type");
static_assert(__builtin_offsetof(CommonGlueMessage24G720, isGet) == 5, "message direction");
static_assert(__builtin_offsetof(CommonGlueMessage24G720, copyBuffers) == 6, "message copy flag");
static_assert(__builtin_offsetof(CommonGlueMessage24G720, inputLength) == 8, "message input size");
static_assert(__builtin_offsetof(CommonGlueMessage24G720, input) == 0x10, "message input");
static_assert(__builtin_offsetof(CommonGlueMessage24G720, outputLength) == 0x18, "message output size");
static_assert(__builtin_offsetof(CommonGlueMessage24G720, output) == 0x20, "message output");
static_assert(__builtin_offsetof(CommonGlueMessage24G720, handled) == 0x28, "message handled");
static_assert(sizeof(int) == 4, "WCL scan completion status size");

constexpr uint32_t kWCLDriverScanDone24G720 = 0xed;
constexpr uint32_t kWCLDriverScanResult24G720 = 0xc9;

// Imported Sequoia base. The native metaclass allocates 0xb0 bytes and
// isTerminating accesses the native state pointer at +0xa8. Implementations
// remain in IOSkywalkFamily. The sixteen new slots follow the IOService prefix.
class IOSkywalkInterface : public IOService {
    OSDeclareAbstractStructors(IOSkywalkInterface)
public:
    void free() APPLE_KEXT_OVERRIDE;
    bool init(OSDictionary *) APPLE_KEXT_OVERRIDE;
    bool willTerminate(IOService *, IOOptionBits) APPLE_KEXT_OVERRIDE;
    bool didTerminate(IOService *, IOOptionBits, bool *) APPLE_KEXT_OVERRIDE;
    bool handleOpen(IOService *, IOOptionBits, void *) APPLE_KEXT_OVERRIDE;
    void handleClose(IOService *, IOOptionBits) APPLE_KEXT_OVERRIDE;
    bool handleIsOpen(const IOService *) const APPLE_KEXT_OVERRIDE;

    virtual IOReturn enable(UInt) = 0;
    virtual IOReturn disable(UInt) = 0;
    virtual IOReturn clientConnectWithTask(task_t, IOService *, UInt);
    virtual void clientDisconnect(IOService *, UInt);
    virtual bool isTerminating();
    OSMetaClassDeclareReservedUnused(IOSkywalkInterface, 0);
    OSMetaClassDeclareReservedUnused(IOSkywalkInterface, 1);
    OSMetaClassDeclareReservedUnused(IOSkywalkInterface, 2);
    OSMetaClassDeclareReservedUnused(IOSkywalkInterface, 3);
    OSMetaClassDeclareReservedUnused(IOSkywalkInterface, 4);
    OSMetaClassDeclareReservedUnused(IOSkywalkInterface, 5);
    OSMetaClassDeclareReservedUnused(IOSkywalkInterface, 6);
    OSMetaClassDeclareReservedUnused(IOSkywalkInterface, 7);
    OSMetaClassDeclareReservedUnused(IOSkywalkInterface, 8);
    OSMetaClassDeclareReservedUnused(IOSkywalkInterface, 9);
    OSMetaClassDeclareReservedUnused(IOSkywalkInterface, 10);
private:
    uint8_t _reservedState[0xa8 - sizeof(IOService)];
    void *_nativeState;
};
static_assert(sizeof(IOService) == 0x88, "Sequoia IOService size");
static_assert(sizeof(IOSkywalkInterface) == 0xb0, "Sequoia IOSkywalkInterface size");

class IOSkywalkNetworkInterface : public IOSkywalkInterface {
    OSDeclareAbstractStructors(IOSkywalkNetworkInterface)

public:
    struct RegistrationInfo {
        uint8_t opaque24G720[0x130];
    } __attribute__((packed));
    struct IOSkywalkTSOOptions;

    virtual void free() APPLE_KEXT_OVERRIDE;
    virtual bool init(OSDictionary *) APPLE_KEXT_OVERRIDE;
    virtual void stop(IOService *) APPLE_KEXT_OVERRIDE;
    virtual void joinPMtree(IOService *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setAggressiveness(unsigned long, unsigned long) APPLE_KEXT_OVERRIDE;
    virtual IOReturn enable(UInt) APPLE_KEXT_OVERRIDE;
    virtual IOReturn disable(UInt) APPLE_KEXT_OVERRIDE;
    virtual IOReturn registerNetworkInterfaceWithLogicalLink(const RegistrationInfo *, IOSkywalkLogicalLink *, IOSkywalkPacketBufferPool *, IOSkywalkPacketBufferPool *, UInt32);
    virtual IOReturn deregisterLogicalLink();
    virtual SInt32 initBSDInterfaceParameters(struct ifnet_init_eparams *, sockaddr_dl **) = 0;
    virtual IOReturn prepareBSDInterface(ifnet_t, UInt);
    virtual void finalizeBSDInterface(ifnet_t, UInt);
    virtual ifnet_t getBSDInterface() const;
    virtual void setBSDName(char const *);
    virtual const char *getBSDName() const;
    virtual IOReturn processBSDCommand(ifnet_t, UInt, void *);
    virtual IOReturn processInterfaceCommand(ifdrv *);
    virtual IOReturn interfaceAdvisoryEnable(bool);
    virtual SInt32 setInterfaceEnable(bool);
    virtual SInt32 setRunningState(bool);
    virtual IOReturn handleChosenMedia(UInt);
    virtual void *getSupportedMediaArray(UInt *, UInt *);
    virtual void *getPacketTapInfo(UInt *, UInt *);
    virtual UInt getUnsentDataByteCount(UInt *, UInt *, UInt) const;
    virtual UInt32 getSupportedWakeFlags(UInt *);
    virtual void enableNetworkWake(UInt);
    virtual void calculateRingSizeForQueue(IOSkywalkPacketQueue const *, UInt *) const;
    virtual UInt getMaxTransferUnit();
    virtual void setMaxTransferUnit(UInt);
    virtual UInt getMinPacketSize();
    virtual UInt getHardwareAssists();
    virtual void setHardwareAssists(UInt, UInt);
    virtual void *getInterfaceFamily();
    virtual void *getInterfaceSubFamily();
    virtual UInt getInitialMedia();
    virtual UInt getFeatureFlags();
    virtual UInt getTxDataOffset();
    virtual UInt captureInterfaceState(UInt);
    virtual void restoreInterfaceState(UInt);
    virtual void setMTU(UInt);
    virtual bool bpfTap(UInt, UInt);
    virtual const char *getBSDNamePrefix();
    virtual UInt getBSDUnitNumber();
    virtual const char *classNameOverride();
    virtual void deferBSDAttach(bool);
    virtual void reportDetailedLinkStatus(if_link_status const *);
    virtual UInt getTSOOptions(IOSkywalkTSOOptions *);

    OSMetaClassDeclareReservedUnused(IOSkywalkNetworkInterface, 0);
    OSMetaClassDeclareReservedUnused(IOSkywalkNetworkInterface, 1);
    OSMetaClassDeclareReservedUnused(IOSkywalkNetworkInterface, 2);
    OSMetaClassDeclareReservedUnused(IOSkywalkNetworkInterface, 3);
    OSMetaClassDeclareReservedUnused(IOSkywalkNetworkInterface, 4);
    OSMetaClassDeclareReservedUnused(IOSkywalkNetworkInterface, 5);
    OSMetaClassDeclareReservedUnused(IOSkywalkNetworkInterface, 6);
    OSMetaClassDeclareReservedUnused(IOSkywalkNetworkInterface, 7);
    OSMetaClassDeclareReservedUnused(IOSkywalkNetworkInterface, 8);
    OSMetaClassDeclareReservedUnused(IOSkywalkNetworkInterface, 9);

private:
    uint8_t _reserved24G720[0xd0 - sizeof(IOSkywalkInterface)];
};

class IOSkywalkEthernetInterface : public IOSkywalkNetworkInterface {
    OSDeclareAbstractStructors(IOSkywalkEthernetInterface)

public:
    struct RegistrationInfo {
        uint8_t prefix24G720[0x28];
        UInt32 initialMedia;
        uint8_t middle[0x108 - 0x2c];
        uint8_t stationAddress[6];
        uint8_t suffix24G720[0x130 - 0x10e];
    } __attribute__((packed));

    bool initRegistrationInfo(RegistrationInfo *info, IOOptionBits options, size_t size);
    IOReturn registerEthernetInterface(
        RegistrationInfo const *info,
        IOSkywalkPacketQueue **queues,
        UInt queueOptions,
        IOSkywalkPacketBufferPool *pool1,
        IOSkywalkPacketBufferPool *pool2,
        UInt options
    );

    virtual void free() APPLE_KEXT_OVERRIDE;
    virtual bool init(OSDictionary *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn newUserClient(task_t, void *, UInt32, OSDictionary *, IOUserClient **) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setPowerState(unsigned long, IOService *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn enable(UInt) APPLE_KEXT_OVERRIDE;
    virtual SInt32 initBSDInterfaceParameters(struct ifnet_init_eparams *, sockaddr_dl **) APPLE_KEXT_OVERRIDE;
    virtual IOReturn prepareBSDInterface(ifnet_t, UInt) APPLE_KEXT_OVERRIDE;
    virtual IOReturn processBSDCommand(ifnet_t, UInt, void *) APPLE_KEXT_OVERRIDE;
    virtual void *getPacketTapInfo(UInt *, UInt *) APPLE_KEXT_OVERRIDE;
    virtual void enableNetworkWake(UInt) APPLE_KEXT_OVERRIDE;
    virtual UInt getMaxTransferUnit() APPLE_KEXT_OVERRIDE;
    virtual UInt getMinPacketSize() APPLE_KEXT_OVERRIDE;
    virtual void *getInterfaceFamily() APPLE_KEXT_OVERRIDE;
    virtual void *getInterfaceSubFamily() APPLE_KEXT_OVERRIDE;
    virtual UInt getInitialMedia() APPLE_KEXT_OVERRIDE;
    virtual const char *getBSDNamePrefix() APPLE_KEXT_OVERRIDE;
    virtual IOReturn getHardwareAddress(ether_addr *);
    virtual void setHardwareAddress(ether_addr *);
    // 24G720 0x29883e0 returns an IOReturn translated from ifnet_set_lladdr.
    virtual IOReturn setLinkLayerAddress(ether_addr *);
    virtual bool configureMulticastFilter(UInt, ether_addr const *, UInt);
    virtual bool setMulticastAddresses(ether_addr const *, UInt);
    virtual void setAllMulticastModeEnable(bool);
    virtual IOReturn setPromiscuousModeEnable(bool, UInt);
    virtual void reportNicProxyLimits(nicproxy_limits_info_s);
    virtual void hwConfigNicProxyData(nicproxy_info_s *);

    OSMetaClassDeclareReservedUnused(IOSkywalkEthernetInterface, 0);
    OSMetaClassDeclareReservedUnused(IOSkywalkEthernetInterface, 1);
    OSMetaClassDeclareReservedUnused(IOSkywalkEthernetInterface, 2);
    OSMetaClassDeclareReservedUnused(IOSkywalkEthernetInterface, 3);
    OSMetaClassDeclareReservedUnused(IOSkywalkEthernetInterface, 4);
    OSMetaClassDeclareReservedUnused(IOSkywalkEthernetInterface, 5);
    OSMetaClassDeclareReservedUnused(IOSkywalkEthernetInterface, 6);
    OSMetaClassDeclareReservedUnused(IOSkywalkEthernetInterface, 7);
    OSMetaClassDeclareReservedUnused(IOSkywalkEthernetInterface, 8);
    OSMetaClassDeclareReservedUnused(IOSkywalkEthernetInterface, 9);
    OSMetaClassDeclareReservedUnused(IOSkywalkEthernetInterface, 10);

private:
    uint8_t _reserved24G720[0x110 - sizeof(IOSkywalkNetworkInterface)];
};

struct apple80211_phymode_data;
struct apple80211_scan_result;

class IO80211SkywalkInterface : public IOSkywalkEthernetInterface {
    OSDeclareAbstractStructors(IO80211SkywalkInterface)

public:
    virtual bool init() APPLE_KEXT_OVERRIDE;
    virtual void free() APPLE_KEXT_OVERRIDE;
    virtual IOReturn configureReport(IOReportChannelList *, UInt, void *, void *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn updateReport(IOReportChannelList *, UInt, void *, void *) APPLE_KEXT_OVERRIDE;
    virtual const char *stringFromReturn(IOReturn rtn) APPLE_KEXT_OVERRIDE;
    virtual int errnoFromReturn(IOReturn rtn) APPLE_KEXT_OVERRIDE;
    virtual bool start(IOService *) APPLE_KEXT_OVERRIDE;
    virtual void stop(IOService *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setPowerState(unsigned long, IOService *) APPLE_KEXT_OVERRIDE;
    virtual unsigned long maxCapabilityForDomainState(IOPMPowerFlags) APPLE_KEXT_OVERRIDE;
    virtual unsigned long initialPowerStateForDomainState(IOPMPowerFlags) APPLE_KEXT_OVERRIDE;
    virtual IOReturn enable(UInt) APPLE_KEXT_OVERRIDE;
    virtual IOReturn disable(UInt) APPLE_KEXT_OVERRIDE;
    virtual SInt32 initBSDInterfaceParameters(struct ifnet_init_eparams *, sockaddr_dl **) APPLE_KEXT_OVERRIDE;
    virtual IOReturn prepareBSDInterface(ifnet_t, UInt) APPLE_KEXT_OVERRIDE;
    virtual IOReturn processBSDCommand(ifnet_t, UInt, void *) APPLE_KEXT_OVERRIDE;
    virtual SInt32 setInterfaceEnable(bool) APPLE_KEXT_OVERRIDE;
    virtual SInt32 setRunningState(bool) APPLE_KEXT_OVERRIDE;
    virtual IOReturn handleChosenMedia(UInt) APPLE_KEXT_OVERRIDE;
    virtual void *getSupportedMediaArray(UInt *, UInt *) APPLE_KEXT_OVERRIDE;
    virtual UInt32 getFeatureFlags() APPLE_KEXT_OVERRIDE;
    virtual const char *classNameOverride() APPLE_KEXT_OVERRIDE;
    virtual IOReturn setPromiscuousModeEnable(bool, UInt) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getHardwareAddress(ether_addr *) APPLE_KEXT_OVERRIDE;
    virtual void setHardwareAddress(ether_addr *) APPLE_KEXT_OVERRIDE;
    virtual void *createPeerManager();
    virtual IO80211Peer *createPeer(unsigned char const *, IO80211PeerManager *);
    virtual void postMessage(UInt, void *, unsigned long, bool);
    virtual IOReturn reportDataPathEvents(UInt, void *, unsigned long, bool);
    virtual IOReturn recordOutputPackets(TxSubmissionDequeueStats *, TxSubmissionDequeueStats *);
    virtual IOReturn recordOutputPacket(apple80211_wme_ac, int, int);
    virtual void logTxPacket(IO80211NetworkPacket *, PacketSkywalkScratch *, apple80211_wme_ac, bool);
    virtual void logTxCompletionPacket(IO80211NetworkPacket *, PacketSkywalkScratch *, unsigned char *, apple80211_wme_ac, int, UInt, bool, bool);
    virtual IOReturn recordCompletionPackets(TxCompletionEnqueueStats *, TxCompletionEnqueueStats *);
    virtual IOReturn inputPacket(IO80211NetworkPacket *, packet_info_tag *, ether_header *, bool *, bool);
    virtual IOReturn forwardInfraRelayPackets(IO80211NetworkPacket *, ether_header *);
    virtual void logSkywalkTxReqPacket(IO80211NetworkPacket *, PacketSkywalkScratch *, unsigned char *, apple80211_wme_ac, bool);
    virtual SInt64 pendingPackets(unsigned char);
    virtual SInt64 packetSpace(unsigned char);
    virtual bool isChipInterfaceReady();
    virtual bool isDebounceOnGoing();
    virtual bool setLinkState(IO80211LinkState, UInt, bool = true, UInt = 0);
    virtual IO80211LinkState linkState();
    virtual void setScanningState(UInt, bool, apple80211_scan_data *, int);
    virtual void setDataPathState(bool);
    virtual void *getScanManager();
    virtual void *getController();
    virtual void updateLinkParameters(apple80211_interface_availability *);
    virtual void updateInterfaceCoexRiskPct(unsigned long long);
    virtual void setLQM(unsigned long long);
    virtual void updateLinkStatus();
    virtual void updateLinkStatusGated();
    virtual void setInterfaceExtendedCCA(apple80211_channel, apple80211_cca_report *);
    virtual void setInterfaceCCA(apple80211_channel, int);
    virtual IOReturn setInterfaceNF(apple80211_channel, long long);
    virtual void setInterfaceOFDMDesense(apple80211_channel, long long);
    virtual void removePacketQueue(IO80211FlowQueueHash *);
    virtual void setDebugFlags(unsigned long long, UInt);
    virtual SInt64 debugFlags();
    virtual void setInterfaceChipCounters(apple80211_stat_report *, apple80211_chip_counters_tx *, apple80211_chip_error_counters_tx *, apple80211_chip_counters_rx *);
    virtual void setInterfaceMIBdot11(apple80211_stat_report *, apple80211_ManagementInformationBasedot11_counters *);
    virtual void setFrameStats(apple80211_stat_report *, apple80211_frame_counters *);
    virtual void setInfraSpecificFrameStats(apple80211_stat_report *, apple80211_infra_specific_stats *);
    virtual SInt64 getWmeTxCounters(unsigned long long *);
    virtual void setPeerManagerLogFlag(UInt, UInt, UInt);
    virtual void setWoWEnabled(bool);
    virtual bool wowEnabled();
    virtual void printDataPath(userPrintCtx *);
    virtual UInt getDataQueueDepth();
    virtual bool findOrCreateFlowQueue(IO80211FlowQueueHash);
    virtual UInt64 findOrCreateFlowQueueWithCache(IO80211FlowQueueHash, bool *);
    virtual UInt64 findExistingFlowQueue(IO80211FlowQueueHash);
    virtual void removePacketQueue(IO80211FlowQueueHash const *);
    virtual void flushPacketQueues();
    virtual void cachePeer(ether_addr *, UInt *);
    virtual bool shouldLog(unsigned long long);
    virtual void vlogDebug(unsigned long long, char const *, va_list);
    virtual void vlogDebugBPF(unsigned long long, char const *, va_list);
    virtual UInt64 createLinkQualityMonitor(IO80211Peer *, IOService *);
    virtual void releaseLinkQualityMonitor(IO80211Peer *);
    virtual void *getP2PSkywalkPeerMgr();
    virtual bool isCommandProhibited(int);
    virtual IO80211Peer *findPeer(ether_addr &);
    virtual void setNotificationProperty(OSSymbol const *, OSObject const *);
    virtual void *getWorkerMatchingDict(OSString *);
    virtual bool init(IOService *, ether_addr *);
    virtual bool isInterfaceEnabled();
    // 24G720 returns the stored MAC bytes in RAX, not a pointer. Preserve
    // the native value representation; only its low six bytes are address.
    virtual UInt64 getSelfMacAddr();
    virtual IOReturn setMacAddress(ether_addr &) = 0;
    virtual void *getPacketPool(OSString *);
    virtual void *getLogger() const;
    virtual IOReturn handleSIOCSIFADDR();
    virtual IOReturn debugHandler(apple80211_debug_command *);
    virtual void statsDump();
    virtual void powerOnNotification();
    virtual void powerOffNotification();
    virtual UInt64 getTxQueueDepth();
    virtual UInt64 getRxQueueCapacity();
    virtual void updateRxCounter(unsigned long long);
    virtual void *getMultiCastQueue();
    virtual int getAssocState();
    virtual void notifyQueueState(apple80211_wme_ac, unsigned short);
    virtual int getTxHeadroom();
    virtual void *getRxCompQueue();
    virtual void *getTxCompQueue();
    virtual void *getTxSubQueue(apple80211_wme_ac);
    virtual void *getTxPacketPool();
    virtual void *getRxPacketPool();
    virtual void enableDatapath();
    virtual void disableDatapath();
    virtual int getNumTxQueues();
    virtual void *getLQMSummary(apple80211_lqm_summary *);
    virtual int getEventPipeSize();
    virtual UInt64 createEventPipe(IO80211APIUserClient *);
    virtual void destroyEventPipe(IO80211APIUserClient *);
    virtual void setUserBufferInfo(IOMemoryDescriptor *, UInt64);
    virtual void postMessageIOUC(char const *, UInt, void *, unsigned long);
    virtual bool isIOUCPipeOpened();
    virtual void *getRingMD(IO80211APIUserClient *, unsigned long long);
    virtual void attachPeer(ether_addr *);
    virtual void detachPeer(ether_addr *);
    virtual void setDebugTrafficReport(bool);
    virtual void getDataPathInterfaceStats(apple80211_data_path_interface_stats *);
    virtual void getDataPathPeerStats(apple80211_data_path_peer_stats *);
    virtual UInt64 getLastQueuePacketTime(ether_addr *);
    virtual UInt64 getLastRxUnicastLinkActivityTime(ether_addr *);
    virtual void updateInterfaceDataStats(apple80211_data_path_interface_stats *);
    virtual void updatePeerDataStats(apple80211_data_path_peer_stats *);
    virtual void logTxLatency(unsigned char *, UInt, UInt64);
    virtual void logRxLatency(UInt, UInt64);
    virtual void getNClearTxRxLatency(apple80211_latency_all_ac *, apple80211_latency_all_ac *);
    virtual void getLastTxTimeStamp(UInt64 &);
    virtual void getLastRxTimeStamp(UInt64 &);
    OSString *setInterfaceRole(UInt);
    void *setInterfaceId(UInt);

private:
    void *_ivars24G720;
};

class IO80211InfraInterface : public IO80211SkywalkInterface {
    OSDeclareAbstractStructors(IO80211InfraInterface)

public:
    virtual bool init() APPLE_KEXT_OVERRIDE;
    virtual void free() APPLE_KEXT_OVERRIDE;
    virtual IOReturn configureReport(IOReportChannelList *, UInt, void *, void *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn updateReport(IOReportChannelList *, UInt, void *, void *) APPLE_KEXT_OVERRIDE;
    virtual bool start(IOService *) APPLE_KEXT_OVERRIDE;
    virtual SInt32 initBSDInterfaceParameters(struct ifnet_init_eparams *, sockaddr_dl **) APPLE_KEXT_OVERRIDE;
    virtual IOReturn prepareBSDInterface(ifnet_t, UInt) APPLE_KEXT_OVERRIDE;
    virtual IOReturn processBSDCommand(ifnet_t, UInt, void *) APPLE_KEXT_OVERRIDE;
    virtual SInt32 setInterfaceEnable(bool) APPLE_KEXT_OVERRIDE;
    virtual UInt getHardwareAssists() APPLE_KEXT_OVERRIDE;
    virtual bool bpfTap(UInt, UInt) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getHardwareAddress(ether_addr *) APPLE_KEXT_OVERRIDE;
    virtual void setHardwareAddress(ether_addr *) APPLE_KEXT_OVERRIDE;
    virtual void postMessage(UInt, void *, unsigned long, bool) APPLE_KEXT_OVERRIDE;
    virtual IOReturn recordOutputPackets(TxSubmissionDequeueStats *, TxSubmissionDequeueStats *) APPLE_KEXT_OVERRIDE;
    virtual void logTxPacket(IO80211NetworkPacket *, PacketSkywalkScratch *, apple80211_wme_ac, bool) APPLE_KEXT_OVERRIDE;
    virtual void logTxCompletionPacket(IO80211NetworkPacket *, PacketSkywalkScratch *, unsigned char *, apple80211_wme_ac, int, UInt, bool, bool) APPLE_KEXT_OVERRIDE;
    virtual IOReturn recordCompletionPackets(TxCompletionEnqueueStats *, TxCompletionEnqueueStats *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn inputPacket(IO80211NetworkPacket *, packet_info_tag *, ether_header *, bool *, bool) APPLE_KEXT_OVERRIDE;
    virtual SInt64 pendingPackets(unsigned char) APPLE_KEXT_OVERRIDE;
    virtual SInt64 packetSpace(unsigned char) APPLE_KEXT_OVERRIDE;
    virtual bool isDebounceOnGoing() APPLE_KEXT_OVERRIDE;
    virtual bool setLinkState(IO80211LinkState, UInt, bool = true, UInt = 0) APPLE_KEXT_OVERRIDE;
    virtual IO80211LinkState linkState() APPLE_KEXT_OVERRIDE;
    virtual void setScanningState(UInt, bool, apple80211_scan_data *, int) APPLE_KEXT_OVERRIDE;
    virtual void setDataPathState(bool) APPLE_KEXT_OVERRIDE;
    virtual void *getScanManager() APPLE_KEXT_OVERRIDE;
    virtual void updateLinkParameters(apple80211_interface_availability *) APPLE_KEXT_OVERRIDE;
    virtual void updateInterfaceCoexRiskPct(unsigned long long) APPLE_KEXT_OVERRIDE;
    virtual void setLQM(unsigned long long) APPLE_KEXT_OVERRIDE;
    virtual void updateLinkStatus() APPLE_KEXT_OVERRIDE;
    virtual void updateLinkStatusGated() APPLE_KEXT_OVERRIDE;
    virtual void setInterfaceExtendedCCA(apple80211_channel, apple80211_cca_report *) APPLE_KEXT_OVERRIDE;
    virtual void setInterfaceCCA(apple80211_channel, int) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setInterfaceNF(apple80211_channel, long long) APPLE_KEXT_OVERRIDE;
    virtual void setInterfaceOFDMDesense(apple80211_channel, long long) APPLE_KEXT_OVERRIDE;
    virtual void setDebugFlags(unsigned long long, UInt) APPLE_KEXT_OVERRIDE;
    virtual SInt64 debugFlags() APPLE_KEXT_OVERRIDE;
    virtual void setInterfaceChipCounters(apple80211_stat_report *, apple80211_chip_counters_tx *, apple80211_chip_error_counters_tx *, apple80211_chip_counters_rx *) APPLE_KEXT_OVERRIDE;
    virtual void setInterfaceMIBdot11(apple80211_stat_report *, apple80211_ManagementInformationBasedot11_counters *) APPLE_KEXT_OVERRIDE;
    virtual void setFrameStats(apple80211_stat_report *, apple80211_frame_counters *) APPLE_KEXT_OVERRIDE;
    virtual void setInfraSpecificFrameStats(apple80211_stat_report *, apple80211_infra_specific_stats *) APPLE_KEXT_OVERRIDE;
    virtual SInt64 getWmeTxCounters(unsigned long long *) APPLE_KEXT_OVERRIDE;
    virtual void setPeerManagerLogFlag(UInt, UInt, UInt) APPLE_KEXT_OVERRIDE;
    virtual void setWoWEnabled(bool) APPLE_KEXT_OVERRIDE;
    virtual bool wowEnabled() APPLE_KEXT_OVERRIDE;
    virtual UInt64 createLinkQualityMonitor(IO80211Peer *, IOService *) APPLE_KEXT_OVERRIDE;
    virtual void releaseLinkQualityMonitor(IO80211Peer *) APPLE_KEXT_OVERRIDE;
    virtual int getAssocState() APPLE_KEXT_OVERRIDE;
    virtual void *getLQMSummary(apple80211_lqm_summary *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setLinkStateInternal(IO80211LinkState, UInt, bool, UInt);
    virtual void setCurrentApAddress(ether_addr *);
    virtual bool setWCL_ADVISORTY_INFO(apple80211_wcl_advisory_info *);
    virtual IOReturn getWCL_TX_RX_LATENCY(apple80211_wcl_tx_rx_latency *);
    virtual void *createLQMData();

private:
    void *_ivars24G720;
};

// IO80211InfraProtocol adds 190 methods to IO80211InfraInterface on 24G720.
// The vptr address point is the vtable symbol + 0x10. Raw indices include the
// two header words: offset = (raw - 2) * 8. Raw 467..656 are callable;
// raw 657 is the terminal zero, not an additional virtual method.
// Method names and argument types come from the exact-build native tables.
// getSCAN_RESULT/getPHY_MODE belong to IO80211NoneProtocol, not this class.

struct apple80211_channel_data;
struct apple80211_powersave_data;
struct apple80211_txpower_data;
struct apple80211_rate_data;
struct apple80211_opmode_data;
struct apple80211_rssi_data;
struct apple80211_sup_channel_data;
struct apple80211_guard_interval_data;
struct apple80211_mcs_data;
struct apple80211_power_debug_info;
struct apple80211_ht_capability;
struct apple80211_mcs_vht_data;
struct apple80211_channels_info;
struct apple80211_vht_capability;
struct apple80211_roam_profile_all_bands;
struct apple80211_chip_stats;
struct apple80211_dbg_guard_time_params;
struct apple80211_leaky_ap_setting;
struct apple80211_country_channel_data;
struct apple80211_private_mac_data;
struct apple80211_ranging_enable_request_t;
struct apple80211_ranging_start_request_t;
struct apple80211_rsdb_capability;
struct apple80211_tko_params;
struct apple80211_tko_dump;
struct apple80211_btcoex_profile;
struct apple80211_btcoex_profile_active_data;
struct apple80211_trap_info_data;
struct apple80211_thermal_index_t;
struct apple80211_btcoex_max_nss_for_ap_data;
struct apple80211_btcoex_2g_chain_disable;
struct apple80211_power_budget_t;
struct apple80211_offload_tcpka_enable_t;
struct apple80211_ranging_capabilities_t;
struct apple80211_lqm_config_t;
struct apple80211_trap_mini_dump_data;
struct apple80211_beacon_info_t;
struct apple80211_chip_power_limit;
struct apple80211_nss_data;
struct apple80211_hw_mac_address;
struct appl80211_chip_diags_data;
struct apple80211_hp2p_ctrl;
struct bss_blacklist;
struct apple80211_txrx_chain_info;
struct apple80211_mimo_status;
struct apple80211_pmk;
struct apple80211_dynsar_detail;
struct apple80211_lqm_summary;
struct apple80211_slow_wifi_feature_enabled;
struct apple80211_timesync_info;
struct apple80211_sensing_data_t;
struct apple80211_fw_hot_channels;
struct apple80211_low_latency_info;
struct apple80211_beacon_msg;
struct apple80211_wcl_traffic_counters;
struct apple80211_he_counters_ctl;
struct apple80211ChannelInfo;
struct apple80211_rsn_xe_data;
struct apple80211_sib_coex_status;
struct apple80211_wifi_bt_5g_policy_t;
struct apple80211_extended_bss_info;
struct apple80211_wcl_low_latency_stats;
struct apple80211_bgscan_cached_network_data_list;
struct apple80211_wcl_wnm_offload_t;
struct apple80211_noise_per_ant_t;
struct apple80211_fw_clock_info;
struct apple80211_timesync_stats;
struct apple80211_system_sleep_config;
struct apple80211_key;
struct apple80211_network_data;
struct apple80211_apmode_data;
struct apple80211_ie_data;
struct apple80211_wow_test_data;
struct apple80211_virt_if_create_data;
struct apple80211_offload_arp_data;
struct apple80211_offload_ndp_data;
struct apple80211_gas_query_t;
struct apple80211_reset_command;
struct apple80211_crash_command;
struct apple80211_ranging_authenticate_request_t;
struct apple80211_dynamic_rssi_window_config;
struct apple80211_usb_host_notification_data;
struct apple80211_set_property_unserialized_data;
struct apple80211_roam_cache_data;
struct apple80211_pm_mode;
struct apple80211_wifi_assertion_data;
struct apple80211_state_data;
struct apple80211_sensing_enable_t;
struct apple80211_sensing_disable_t;
struct apple80211_6G_mode;
struct apple80211_leave_network;
struct apple80211_reassoc;
struct apple80211_set_roam_lock;
struct apple80211_legacy_roam_profile_config;
struct apple80211_roam_profile_config;
struct apple80211_user_roam_cache;
struct apple80211_wcl_real_time_mode;
struct apple80211_wcl_arp_mode;
struct triggerCC;
struct apple80211ScanRequest;
struct apple80211AssocCandidates;
struct apple80211_wcl_qos_params;
struct scanHomeAndAwayTime;
struct apple80211_voice_ind_state;
struct apple80211_wcl_update_link_state;
struct apple80211_wcl_ulofdma_state;
struct apple80211_wcl_action_frame;
struct apple80211_feature_flags;
struct apple80211_dhcp_renewal_data;
struct apple80211_battery_ps_config;
struct apple80211_mimo_config;
struct apple80211_bg_motion_profile;
struct apple80211_bg_network;
struct apple80211_bg_scan;
struct apple80211_bg_params;
struct apple80211_power_profile;
struct apple80211_interface_setting;
struct apple80211_bypass_tx_power_cap;
struct apple80211_facetime_wificalling_params;
struct apple80211_ipv4_params;
struct apple80211_wcl_wnm_config_t;
struct apple80211_limited_aggregation_config;
struct apple80211_bcn_mute_config;
struct apple80211_eap_filter_config;
struct apple80211_wow_low_power_mode;
struct apple80211_dual_power_mode_params;
struct apple80211_fastlane;
struct apple80211_associated_sleep_config;
struct apple80211_congestion_control_indication;
struct apple80211_standalone_state;
struct apple80211_ipv6_params;
struct apple80211_infra_enumerated;
struct apple80211_lmtpc_config;
struct apple80211_traffic_eng_params;
struct apple80211_le_scan_params;
struct apple80211_timesync_gpio;
struct apple80211_host_clock_info;
struct apple80211_fw_clock_source;
struct apple80211_timesync_tx_policy;
struct apple80211_timesync_rx_policy;
struct apple80211_timestamping_en;
struct appl80211_sleep_on_inactivity_config;
struct apple80211_mws_time_sharing;
struct apple80211_mws_wifi_channel_bitmap;
struct apple80211_mws_rfem_config;
struct apple80211_mws_scan_freq;
struct apple80211_mws_scan_freq_mode;
struct apple80211_mws_condition_id_config;
struct apple80211_mws_antenna_selection;
struct apple80211_ndd_data;
struct apple80211_drbg_entropy;
struct apple80211_sdb_enable;
struct apple80211_mws_accessory_power_limit;

class IO80211InfraProtocol : public IO80211InfraInterface {
    OSDeclareAbstractStructors(IO80211InfraProtocol)

public:
#include "RtwInfraProtocol.inc"
};

static_assert(sizeof(IOSkywalkNetworkInterface) == 0xd0, "24G720 IOSkywalkNetworkInterface size mismatch");
static_assert(sizeof(IOSkywalkNetworkInterface::RegistrationInfo) == 0x130, "24G720 Network RegistrationInfo size mismatch");
static_assert(sizeof(IOSkywalkEthernetInterface::RegistrationInfo) == 0x130, "24G720 RegistrationInfo size mismatch");
static_assert(offsetof(IOSkywalkEthernetInterface::RegistrationInfo, initialMedia) == 0x28,
              "24G720 RegistrationInfo initial medium offset");
static_assert(offsetof(IOSkywalkEthernetInterface::RegistrationInfo, stationAddress) == 0x108,
              "Ethernet registration station address offset");
static_assert(sizeof(IOSkywalkEthernetInterface) == 0x110, "24G720 IOSkywalkEthernetInterface size mismatch");
static_assert(sizeof(IO80211SkywalkInterface) == 0x118, "24G720 IO80211SkywalkInterface size mismatch");
static_assert(sizeof(IO80211InfraInterface) == 0x120, "24G720 IO80211InfraInterface size mismatch");
static_assert(sizeof(IO80211InfraProtocol) == 0x120, "24G720 IO80211InfraProtocol size mismatch (no ivars added)");
extern bool IO80211Controller_attachInterface(IOService *self, OSObject *iface, IOService *provider) asm("__ZN17IO80211Controller15attachInterfaceEP8OSObjectP9IOService");
extern bool IO80211SkywalkInterface_init(IOService *self, IOService *controller, ether_addr *mac) asm("__ZN23IO80211SkywalkInterface4initEP9IOServiceP10ether_addr");
extern void *IOSkywalkPacketBufferPool_withName(const char *name, OSObject *owner, uint32_t capacity, const void *options) asm("__ZN25IOSkywalkPacketBufferPool8withNameEPKcP8OSObjectjPKNS_11PoolOptionsE");
class IOSkywalkPacket;
class IOSkywalkTxSubmissionQueue;
typedef uint32_t (*IOSkywalkTxAction1Callback)(OSObject *, IOSkywalkTxSubmissionQueue *, uint32_t *);
typedef uint32_t (*IOSkywalkTxSubmitCallback)(OSObject *, IOSkywalkTxSubmissionQueue *,
                                               const IOSkywalkPacket **, uint32_t, void *);
extern void *IOSkywalkTxSubmissionQueue_withPool(void *pool, uint32_t capacity, uint32_t queueId,
                                                  OSObject *target, IOSkywalkTxAction1Callback action1,
                                                  IOSkywalkTxSubmitCallback action2,
                                                  void *refcon, uint32_t flags, uint32_t wmmAC) asm("__ZN26IOSkywalkTxSubmissionQueue8withPoolEP25IOSkywalkPacketBufferPooljjP8OSObjectPFjS3_PS_PjEPFjS3_S4_PKP15IOSkywalkPacketjPvESC_jj");

class IOSkywalkRxSubmissionQueue;
typedef uint32_t (*IOSkywalkRxSubmitCallback)(OSObject *, IOSkywalkRxSubmissionQueue *,
                                               const IOSkywalkPacket **, uint32_t, void *);
extern void *IOSkywalkRxSubmissionQueue_withPool(void *pool, uint32_t capacity, uint32_t queueId,
                                                  uint32_t wmmAC,
                                                  OSObject *target, IOSkywalkRxSubmitCallback callback,
                                                  void *refcon, uint32_t flags) asm("__ZN26IOSkywalkRxSubmissionQueue8withPoolEP25IOSkywalkPacketBufferPooljjjP8OSObjectPFjS3_PS_PKP15IOSkywalkPacketjPvES9_j");

class IOSkywalkRxCompletionQueue;
typedef uint32_t (*IOSkywalkRxCompletionCallback)(OSObject *, IOSkywalkRxCompletionQueue *,
                                                   IOSkywalkPacket **, uint32_t, void *);
extern void *IOSkywalkRxCompletionQueue_withPool(void *pool, uint32_t capacity, uint32_t queueId,
                                                 OSObject *target, IOSkywalkRxCompletionCallback callback,
                                                 void *refcon, uint32_t flags) asm("__ZN26IOSkywalkRxCompletionQueue8withPoolEP25IOSkywalkPacketBufferPooljjP8OSObjectPFjS3_PS_PP15IOSkywalkPacketjPvES8_j");

class IOSkywalkTxCompletionQueue;
using RtwTxCompletionCallback = uint32_t (*)(OSObject *, IOSkywalkTxCompletionQueue *, IOSkywalkPacket **, uint32_t, void *);
extern IOSkywalkTxCompletionQueue *IOSkywalkTxCompletionQueue_withPool(void *, uint32_t, uint32_t, OSObject *, RtwTxCompletionCallback, void *, uint32_t)
    asm("__ZN26IOSkywalkTxCompletionQueue8withPoolEP25IOSkywalkPacketBufferPooljjP8OSObjectPFjS3_PS_PP15IOSkywalkPacketjPvES8_j");
extern IOReturn IOSkywalkTxCompletionQueue_enqueuePackets(IOSkywalkTxCompletionQueue *, const IOSkywalkPacket **, uint32_t, uint32_t)
    asm("__ZN26IOSkywalkTxCompletionQueue14enqueuePacketsEPKP15IOSkywalkPacketjj");
extern IOReturn IOSkywalkTxSubmissionQueue_requestDequeue(void *, void *, uint32_t)
    asm("__ZN26IOSkywalkTxSubmissionQueue14requestDequeueEPvj");

extern void *IOSkywalkPacket_getDataVirtualAddress(const IOSkywalkPacket *pkt) asm("__ZNK15IOSkywalkPacket21getDataVirtualAddressEv");
extern IOReturn IOSkywalkPacket_prepareWithQueue(IOSkywalkPacket *pkt, void *queue, uint32_t direction, uint32_t options) asm("__ZN15IOSkywalkPacket16prepareWithQueueEP20IOSkywalkPacketQueuejj");
extern uint16_t IOSkywalkPacket_getDataOffset(const IOSkywalkPacket *pkt) asm("__ZNK15IOSkywalkPacket13getDataOffsetEv");
extern uint32_t IOSkywalkPacket_getDataLength(const IOSkywalkPacket *pkt) asm("__ZNK15IOSkywalkPacket13getDataLengthEv");
extern IOReturn IOSkywalkPacket_setDataOffsetAndLength(IOSkywalkPacket *pkt, uint16_t offset, uint32_t length) asm("__ZN15IOSkywalkPacket22setDataOffsetAndLengthEtj");
extern IOReturn IOSkywalkNetworkPacket_setLinkHeaderLength(IOSkywalkPacket *pkt, uint8_t length) asm("__ZN22IOSkywalkNetworkPacket19setLinkHeaderLengthEh");
extern IOReturn IOSkywalkPacketBufferPool_allocatePacket(void *pool, IOSkywalkPacket **pktOut, uint32_t flags) asm("__ZN25IOSkywalkPacketBufferPool14allocatePacketEPP15IOSkywalkPacketj");
extern void IOSkywalkPacketBufferPool_deallocatePacket(void *pool, IOSkywalkPacket *pkt) asm("__ZN25IOSkywalkPacketBufferPool16deallocatePacketEP15IOSkywalkPacket");
extern IOReturn IOSkywalkRxCompletionQueue_enqueuePackets(void *queue, const IOSkywalkPacket **packets, uint32_t count, uint32_t flags) asm("__ZN26IOSkywalkRxCompletionQueue14enqueuePacketsEPKP15IOSkywalkPacketjj");
extern OSObject *IO80211SkywalkInterface_setInterfaceRole(OSObject *self, uint32_t role) asm("__ZN23IO80211SkywalkInterface16setInterfaceRoleEj");
extern OSObject *IO80211SkywalkInterface_getController(OSObject *self) asm("__ZN23IO80211SkywalkInterface13getControllerEv");
extern void *IO80211Controller_getPrimaryInterfaceScanManager(OSObject *self) asm("__ZN17IO80211Controller30getPrimaryInterfaceScanManagerEv");
class IO80211WorkQueue;
extern IO80211WorkQueue *IO80211WorkQueue_workQueue() asm("__ZN16IO80211WorkQueue9workQueueEv");
using IO80211WorkQueueAction = IOReturn (*)(OSObject *, void *, void *, void *, void *);
extern IOReturn IO80211WorkQueue_runAction(IO80211WorkQueue *, IO80211WorkQueueAction,
                                           OSObject *, void *, void *, void *, void *)
    asm("__ZN16IO80211WorkQueue9runActionEPFiP8OSObjectPvS2_S2_S2_ES1_S2_S2_S2_S2_");

class IO80211IORecursiveLock;
extern IO80211IORecursiveLock *IO80211IORecursiveLock_allocWithParams(IO80211WorkQueue *wq) asm("__ZN22IO80211IORecursiveLock15allocWithParamsEP16IO80211WorkQueue");

extern IOReturn CommonGlue_sendMessage(OSObject *glue, CommonGlueMessage24G720 &message)
    asm("__ZN10CommonGlue11sendMessageER17CommonGlueMessage");
extern void *WCLController_getScanCacheStore(void *wcl) asm("__ZNK13WCLController17getScanCacheStoreEv");
extern void *WCLScanCacheStore_updateOrAddBeaconInternal(void *store, BeaconMetaData &meta, uint8_t *ie_data) asm("__ZN17WCLScanCacheStore25updateOrAddBeaconInternalER14BeaconMetaDataPh");
extern void *IO80211ScanCacheStore_updateScanCache(void *store, BeaconMetaData &meta, uint8_t *ie_data) asm("__ZN21IO80211ScanCacheStore15updateScanCacheER14BeaconMetaDataPh");

#endif
