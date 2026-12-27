#ifndef RTL8822CSKYWALKRTW_HPP
#define RTL8822CSKYWALKRTW_HPP

#define __IO80211_TARGET 150000

#include <IOKit/IOService.h>
#include <IOKit/IOLocks.h>
#include <kern/thread_call.h>
#include "IO80211Controller24G720.hpp"
#include "IO80211Dependencies.hpp"
#include "RtwScanCompletion.hpp"
#include "RtwRxScanCache.hpp"
#include "RtwPassiveScan.hpp"
#include "RtwStationPolicy.hpp"
#include "RtwTxPower.hpp"
#include "RtwWpaStation.hpp"
#include "RtwRxRing.hpp"
#include "RtwDmaMapping.hpp"
#include "RtwRxSchedule.hpp"
#include "RtwMgmtTx.hpp"
#include "RtwMgmtReport.hpp"
#include "RtwDataPath.hpp"

class IOPCIDevice;
class IOMapper;
class IOInterruptEventSource;
class IO80211Interface;
class RTL8822CSkywalkInterface;
class IOSkywalkPacket;
class IOSkywalkRxSubmissionQueue;
class IOSkywalkRxCompletionQueue;
class IOSkywalkTxSubmissionQueue;
class IOSkywalkTxCompletionQueue;
struct RtwWmmParameters;
class IOTimerEventSource;
struct apple80211_scan_result;
struct RtwJoinStorage;
struct RtwRxDataBatch {
    static constexpr size_t MaxFrames = 64;
    static_assert(MaxFrames >= RtwRxBlockAck::MaxWindow, "RX batch must hold a released BA window");
    using Frame = RtwRxBlockAck::Frame;
    size_t count = 0;
    Frame frames[MaxFrames], scratch;
    RtwRxBlockAck reorder;
    bool blockAckEligible = false;
};
class RTL8822CSkywalk : public IO80211Controller
{
    OSDeclareDefaultStructors(RTL8822CSkywalk)

private:
    static constexpr UInt32 kWMMQueueCount = 4;

    RTL8822CSkywalkInterface * _mySkywalkIf = nullptr;
    IOService *_provider = nullptr;
    bool _nativeInitEntered = false;
    bool _networkControllerStarted = false;
    bool _childStarted = false;
    bool _pmRegistered = false, _changingPower = false;
    RtwStationPolicy::Power _power;
    bool _cleanPowerDown = true, _memoryEnabled = false, _cardEmulation = false, _cardActive = false;
    bool _hasStationAddress = false;
    alignas(uint32_t) uint32_t _stopping = 0, _frontendReady = 0;
    alignas(uint32_t) uint32_t _countryCode = 0;
    uint16_t _boardCountry = RtwStationPolicy::World;
    uint32_t _countryNotice = 0;
    void deliverCountryNotice();
    IOMapper *_dmaMapper = nullptr;
    IOBufferMemoryDescriptor *_bcnDesc = nullptr, *_h2cDesc = nullptr, *_h2cPayload = nullptr;
    IODMACommand *_bcnDma = nullptr, *_h2cDma = nullptr, *_h2cPayloadDma = nullptr;
    uint32_t _bcnIOAddr = 0, _h2cIOAddr = 0, _h2cPayloadIOAddr = 0;
    IO80211FaultReporter * _myFaultReporter = nullptr;
    CCPipe *_faultDataPipe = nullptr;
    mutable IO80211CommandGate * _myCommandGate = nullptr;
    mutable IOWorkLoop * _myWorkLoop = nullptr;
    mutable IO80211WorkQueue * _myWorkQueue = nullptr;
    IO80211PostOffice * _myPostOffice = nullptr;
    void * _mySkywalkPool = nullptr;
    void * _mySkywalkTxQueues[kWMMQueueCount] = {};
    void * _mySkywalkRxQueues[kWMMQueueCount] = {};
    IOSkywalkTxCompletionQueue *_txCompletionQueue = nullptr;
    uint32_t _txEpoch = 0;
    uint32_t _txWaitingQueues = 0; // Protected by _txLock, one bit per submission queue.
    bool _txCompletionFault = false; // Protected by _txLock.
    uint32_t _scanRcr = 0, _previousEdca[4] = {}, _peerEdca[4] = {};
    uint8_t _previousSlotUS = 0;
    bool _linkedRxFilter = false, _wmmApplied = false;
#if RTW_SKYWALK_DEBUG
    uint32_t _hardwareEpoch = 0;
    uint32_t _pmDownCount = 0, _pmUpCount = 0, _pmAckCount = 0, _radioRequests = 0;
    uint64_t _priorReclaimed = 0;
    uint64_t _txCompletedPackets = 0, _txCompletedBytes = 0, _txQueueRestarts = 0;
    uint32_t _txCompletionError = 0;
    uint64_t _dataRxLegacyFrames = 0, _dataRxHtFrames = 0, _dataRxVhtFrames = 0, _joinRequests = 0;
#endif
    uint8_t _macAddress[6] = {};
    bool _stationMacCoherent = true; // Protected by _rxLock after startup.

    // Hardware persistent members
    IOTimerEventSource *_rxTimer = nullptr;
    IOInterruptEventSource *_msi = nullptr;
    IOTimerEventSource *_irqTimer = nullptr;
    alignas(uint32_t) uint32_t _irqPending = 0;
#if RTW_SKYWALK_DEBUG
    uint64_t _msiServices = 0, _msiFallbacks = 0;
#endif
    void enableRadioInterrupts();
    static void radioInterrupt(OSObject *, IOInterruptEventSource *, int);
    void serviceRadio();
    thread_call_t _pmCall = nullptr;
    RtwStationPolicy::PendingPower _pmRequest;
    alignas(uint32_t) uint32_t _stopQuiesced = 0;
    void schedulePM();
    static void pmCallout(thread_call_param_t, thread_call_param_t);
    static IOReturn applySystemPower(OSObject *, void *, void *, void *, void *);
    RtwRxSchedule _rxSchedule;
    IOTimerEventSource *_scanDoneTimer = nullptr;
    RtwScanCompletion _scanCompletion;
    RtwRxScanStorage *_rxScanStorage = nullptr;
    IOLock *_rxScanCacheLock = nullptr;
    RtwPassiveScan _passiveScan; // Native queue only.
    uint64_t _scanStartedMS = 0;
    uint64_t _scanFinishedMS = 0;
    alignas(uint32_t) uint32_t _scanOwnsRadio = 0;
    alignas(uint32_t) uint32_t _joinOwnsRadio = 0;
    alignas(uint32_t) uint32_t _radioPowerOn = 0;
    // Serializes RX slot ownership and guards post-start hardware resource access.
    IOLock *_rxLock = nullptr;
    bool _rxEntryOpen = false;
    IOVirtualAddress _mmioBase = 0;
    IOMemoryMap *_mmioMap = nullptr;
    IOPCIDevice *_pciDevice = nullptr;

    IOBufferMemoryDescriptor *_rxRingDesc = nullptr;
    IODMACommand *_rxRingDma = nullptr;
    uint32_t _rxRingPhys = 0;
    RtwRxDmaPool<IOBufferMemoryDescriptor, IODMACommand> _rxBuffers;
    RtwRxRing _rxProgress;
    RtwJoinStorage *_joinStorage = nullptr; // Owned by the native work queue.
#if RTW_SKYWALK_DEBUG
    uint64_t _rxInvalidIndex = 0, _rxSyncFailures = 0, _rxTagMismatch = 0;
    uint32_t _rxMaxPending = 0, _rxOverflowLatched = 0;
    uint16_t _rxNextTag = 0;
    uint32_t _rxMaxPendingIdle = 0, _rxMaxPendingScan = 0;
    uint64_t _rxPollCalls = 0, _rxLastPollMS = 0, _rxMaxPollGapMS = 0, _rxLastDiagMS = 0;
    uint64_t _joinDebugGeneration = 0, _joinDebugKey = UINT64_MAX;
    uint32_t _joinAssocSuccessCount = 0;
#endif

    IOBufferMemoryDescriptor *_mgmtDesc = nullptr;
    IODMACommand *_mgmtDma = nullptr;
    uint32_t _mgmtPhys = 0;
    IOBufferMemoryDescriptor *_mgmtPayloadDesc = nullptr;
    IODMACommand *_mgmtPayloadDma = nullptr;
    uint32_t _mgmtPayloadPhys = 0;
    RtwMgmtTx _mgmtTx; // Same RX resource mutex owns submission and reclamation.

    IOLock *_txLock = nullptr;
    IOBufferMemoryDescriptor *_beqDesc = nullptr;
    IODMACommand *_beqDma = nullptr;
    uint32_t _beqPhys = 0;
    IOBufferMemoryDescriptor *_beqPayloadDesc = nullptr;
    IODMACommand *_beqPayloadDma = nullptr;
    uint32_t _beqPayloadPhys = 0;
    RtwDataTxRing _dataTx;
    RtwRxDataBatch *_rxDataBatch = nullptr;
    uint8_t _h2cMailboxIdx = 0;
    alignas(uint32_t) uint32_t _dataPathActive = 0;
    uint8_t _dataBssid[6] = {};
    uint8_t _dataChannel = 0;
    RtwDataSequence _dataTxSeq;
    bool _dataHtNegotiated = false;
    bool _protectedTx = false; // _txLock, independent of WLAN session teardown
    uint64_t _txPn = 0;
    RtwWpaStation _wpa;
    struct SecurityIO {
        RTL8822CSkywalk *driver;
        bool nonce(uint8_t *out);
        bool install(uint8_t slot, const uint8_t *key);
        bool erase(uint8_t slot);
        bool send(const uint8_t *eapol, size_t length, bool protect);
    };
    void recordSecurity();
    uint8_t _dataRateId = 6;
    uint8_t _dataInitialRate = 0x04;
    RtwStationPolicy::Width _dataWidth;
    uint32_t _reportedRate = 0;
    RtwBlockAck::Transmit _txBlockAck; // _txLock, acquired after _rxLock if both are needed.
#if RTW_SKYWALK_DEBUG
    uint32_t _baRequests = 0, _baResponses = 0, _rxBaAccepted = 0;
    uint64_t _txAmpduEligible = 0, _rxBlockAckFrames = 0;
#endif
    uint64_t _dataTxPackets = 0, _dataTxBytes = 0, _dataTxDrops = 0, _dataTxFull = 0;
    uint64_t _dataRxPackets = 0, _dataRxBytes = 0, _dataRxDelivered = 0;
    uint64_t _realtimeRxPackets = 0, _realtimeTxPackets = 0;
    uint64_t _dataRxDropAlloc = 0, _dataRxDropEnqueue = 0, _dataRxBatchDrops = 0;
    uint32_t _lastRxEnqueueError = 0;
    IOWorkLoop *_skywalkWorkLoop = nullptr;
    bool _skywalkQueuesAttached = false;
    bool _connectedScanActive = false;
    bool _scanAway = false; // WLAN gate. Changes also hold _txLock for Skywalk producers.
    uint8_t _savedTxPause = 0;
    uint32_t _awayLimitMS = 0;
    uint32_t _realtimeMode = 0;
    RtwPassiveScan::Visits _scanVisits;
    IOReturn visitScanChannel(uint8_t channel);
    bool restoreScanHome();
    void cancelConnectedScan();
    RtwPassiveScan::Plan _connectedScanPlan = {};

    uint8_t _currentTunedChannel = 1;
    RtwTxPower::Efuse _powerTable = {};
    RtwTxPowerState _txPower;
    bool prepareTxPower(uint8_t channel, RtwStationPolicy::Width width = {}, uint16_t region = 0);
    uint16_t localCountry() const {
        const auto country = static_cast<uint16_t>(__atomic_load_n(&_countryCode, __ATOMIC_ACQUIRE));
        return country ? country : _boardCountry;
    }
    uint32_t _totalRxPackets = 0;
    bool _nativeLinkUp = false;
    bool _nativePeerActive = false;
    uint8_t _nativePeerBssid[6] = {};

    bool discoverAndMapPCIMMIO();
    bool allocateDMA(size_t, IOBufferMemoryDescriptor *&, IODMACommand *&, uint32_t &);
    bool reserveStationDMA();
    bool resetStationDMA();
    bool startHardware();
    IOReturn prepareFirmwareEpoch(bool forScan);
    void powerDownHardware();
    IOReturn reconcilePower();
    void quiesceRadio();
    static IOReturn stopRadioAction(OSObject *, void *, void *, void *, void *);
    bool startFrontend(IOService *provider);
    void stopFrontend();
    void releaseHardware();
    void releaseFaultReporter();
    void recordManagementTxState();
    void captureRxScanResult(const uint8_t *slot, uint32_t index, bool initial,
                             const RtwRxCCKCalibration &calibration);
    void stopRx();
    void handleRxTimer(IOTimerEventSource *sender);
    static void rxTimerAction(OSObject *owner, IOTimerEventSource *sender);

    enum class ScanAction { Start, Abort, Complete, Stop };
    bool initializeScanCompletion();
    void stopScanCompletion();
    IOReturn runScanAction(ScanAction action, const void *request = nullptr);
    static IOReturn scanActionOnWorkQueue(OSObject *, void *, void *, void *, void *);
    IOReturn handleScanAction(ScanAction action, const void *request);
    bool advancePassiveScan(uint64_t now);
    void finishPassiveScan(IOReturn status);
    IOReturn tunePassiveScanChannel(uint8_t channel);
    IOReturn armScanDoneTimer(uint32_t delayMs, int status, bool abort);
    IOReturn completeWCLScanTransaction(int &status);
    void recordScanCompletionState();
    static IOReturn joinActionOnWorkQueue(OSObject *, void *, void *, void *, void *);
    IOReturn handleJoinRequest(bool abort, const void *request);
    void advanceJoinTransaction(IOReturn rxResult);
#if RTW_SKYWALK_DEBUG
    void recordAssociatedBssQuery(uint64_t generation);
#endif
    void recordJoinTransaction(); // Caller holds RX mutex; bounded Debug snapshots.
    bool sendH2CMailboxCommand(uint32_t w0, uint32_t w1);
    bool attachSkywalkQueuesToWorkLoop();
    void setSkywalkQueuesEnabled(bool enable);
    void detachSkywalkQueuesFromWorkLoop();
    bool activateHardwareAssociation(const uint8_t bssid[6], uint16_t aid, uint8_t channel,
                                     bool ht, uint8_t mcs0, uint8_t mcs1, bool shortGI,
                                     uint8_t ampduParams, RtwStationPolicy::Width width, uint32_t vhtMask,
                                     const RtwWmmParameters &wmm);
    void deactivateHardwareAssociation();
    bool submitBlockAckAction(const uint8_t (&frame)[RtwBlockAck::ActionBytes]);
    void serviceBlockAckRequest(uint64_t nowMS);
    void deliverSkywalkRxBatch(size_t frameCount);
    void recordDataPathState();
    bool serviceTxBackpressure();
    uint32_t txQueueBit(const IOSkywalkTxSubmissionQueue *queue) const;
    static IOReturn stationMacActionOnWorkQueue(OSObject *, void *, void *, void *, void *);
    IOReturn handleStationMacAddress(RTL8822CSkywalkInterface *, const ether_addr &);
    static IOReturn powerActionOnWorkQueue(OSObject *, void *, void *, void *, void *);
    IOReturn handlePowerChange(bool enable);

public:
    IOReturn pollRxPackets();
    uint32_t handleSkywalkTxSpace(IOSkywalkTxSubmissionQueue *queue, uint32_t *availableBytes);
    uint32_t handleSkywalkTxSubmit(IOSkywalkTxSubmissionQueue *queue, const IOSkywalkPacket **packets, uint32_t count);
    SInt64 getDataTxPending(uint8_t ac);
    SInt64 getDataTxSpace(uint8_t ac);
    bool radioReady() const { return __atomic_load_n(&_radioPowerOn, __ATOMIC_ACQUIRE) != 0; }
    uint32_t getDiscoveredBSSCount() const;
    IOReturn getAssociatedRssi(int32_t &dbm) const;
    IOReturn requestWCLScan(bool abort, const void *request = nullptr);
    IOReturn requestWCLJoin(bool abort, const void *request = nullptr);
    IOReturn copyAssociatedBss(const RTL8822CSkywalkInterface *iface, void *output);
    IOReturn copyExtendedBssInfo(const RTL8822CSkywalkInterface *iface, void *output);
    IOReturn copyTrafficCounters(const RTL8822CSkywalkInterface *iface, void *output);
    IOReturn handleLinkStateUpdate(RTL8822CSkywalkInterface *iface, const void *data);
    IOReturn requestWCLLeaveNetwork(RTL8822CSkywalkInterface *iface, const void *data);
    void teardownNativeLinkAndPeer(uint32_t reason);
    uint8_t getActiveChannel() const;
    uint32_t channelFlags(uint8_t ch) const;
    bool txRate(RtwTxRate &out) const {
        return __atomic_load_n(&_dataPathActive,__ATOMIC_ACQUIRE) &&
            out.decode(__atomic_load_n(&_reportedRate,__ATOMIC_ACQUIRE));
    }
    void setScanAwayLimit(uint32_t limit) { __atomic_store_n(&_awayLimitMS, limit, __ATOMIC_RELEASE); }
    void setRealtimeMode(bool on) { __atomic_store_n(&_realtimeMode, on ? 1U : 0U, __ATOMIC_RELEASE); }
    uint16_t stationCountry() const { return localCountry(); }
    bool isStationConnected() const;
    const uint8_t *getMacAddress() const { return _macAddress; }
    IOReturn requestStationMacAddress(RTL8822CSkywalkInterface *, const ether_addr &);
    virtual bool init(OSDictionary *dictionary = nullptr) override;
    virtual IOService* probe(IOService *provider, SInt32 *score) override;
    virtual bool start(IOService *provider) override;
    virtual void stop(IOService *provider) override;
    virtual void free() override;
    IOReturn registerWithPolicyMaker(IOService *policyMaker) override;
    IOReturn setPowerState(unsigned long ordinal, IOService *device) override;
    virtual bool createWorkLoop(void) override;
    virtual IOWorkLoop* getWorkLoop() const override;

    // IONetworkController pure virtuals
    virtual IOReturn enable(IONetworkInterface *netif) override;
    virtual IOReturn disable(IONetworkInterface *netif) override;
    virtual IOReturn getHardwareAddress(IOEthernetAddress *addrP) override;
    virtual IOReturn getMaxPacketSize(UInt32 *maxSize) const override;
    virtual IOReturn getMinPacketSize(UInt32 *minSize) const override;
    virtual void getPacketBufferConstraints(IOPacketBufferConstraints *constraints) const override;

    // Controller-owned dependencies used by the native interface lifecycle.
    virtual bool createWorkQueue() APPLE_KEXT_OVERRIDE;
    virtual IO80211PostOffice *getPostOffice() APPLE_KEXT_OVERRIDE;
    virtual IO80211PostOffice *CreatePostOffice() APPLE_KEXT_OVERRIDE;
    virtual IO80211SkywalkInterface* getPrimarySkywalkInterface(void) APPLE_KEXT_OVERRIDE;
    // Must override pure virtual from IO80211Controller — routes to IO80211Family via extern asm()
    virtual bool attachInterface(OSObject *iface, IOService *provider) APPLE_KEXT_OVERRIDE;

    // Existing overrides for controller lifecycle
    virtual IO80211FaultReporter *getFaultReporterFromDriver() APPLE_KEXT_OVERRIDE;
    virtual IOCommandGate *getIO80211CommandGate() const APPLE_KEXT_OVERRIDE;
    virtual IO80211IORecursiveLock *allocIO80211RecursiveLock() APPLE_KEXT_OVERRIDE;

    // Dependencies
    virtual IO80211WorkQueue *getWorkQueue() const override;
    IOSkywalkRxCompletionQueue *getRxQueue() const { return reinterpret_cast<IOSkywalkRxCompletionQueue *>(_mySkywalkRxQueues[0]); }
    IOSkywalkTxSubmissionQueue *getTxQueue() const { return reinterpret_cast<IOSkywalkTxSubmissionQueue *>(_mySkywalkTxQueues[0]); }

    // Preserve the controller pipe ABI and expose the primary interface logger.
    virtual void getLogPipes(CCPipe **textPipe, CCPipe **faultPipe, CCPipe **dataPipe) override;
    virtual CCLogStream *getLogger() const override;

    // apple80211 ioctl overrides
    virtual IOReturn getDRIVER_VERSION(IO80211SkywalkInterface *iface, apple80211_version_data *data) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getHARDWARE_VERSION(IO80211SkywalkInterface *iface, apple80211_version_data *data) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getCARD_CAPABILITIES(IO80211SkywalkInterface *iface, apple80211_capability_data *data) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getPOWER(IO80211SkywalkInterface *iface, apple80211_power_data *data) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setPOWER(IO80211SkywalkInterface *iface, apple80211_power_data *data) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getCOUNTRY_CODE(IO80211SkywalkInterface *iface, apple80211_country_code_data *data) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setCOUNTRY_CODE(IO80211SkywalkInterface *iface, apple80211_country_code_data *data) APPLE_KEXT_OVERRIDE;

    static void scanDoneTimerAction(OSObject *owner, IOTimerEventSource *sender);
    void handleScanDoneTimer(IOTimerEventSource *sender);
};

#endif // RTL8822CSKYWALKRTW_HPP
