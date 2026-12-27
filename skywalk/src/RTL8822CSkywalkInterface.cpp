#include "RTL8822CSkywalkInterface.hpp"
#include <IOKit/IOLib.h>
#include "IO80211Controller24G720.hpp"
#include "RTL8822CSkywalk.hpp"
#include "RtwJoin.hpp"
#include "RtwControlSnapshot24G720.hpp"
#include "RtwStationMac.hpp"
#include "RtwStationPolicy.hpp"

// Direct exported symbol: a qualified virtual base call can bind through the
// imported base vtable in kext builds. No private fields are written here.
extern IOReturn RtwNativeSetLinkLayerAddress(IOSkywalkEthernetInterface *, ether_addr *)
    __asm__("__ZN26IOSkywalkEthernetInterface19setLinkLayerAddressEP10ether_addr");
extern "C" void IOSkywalkNetworkInterface_setFastlaneCapable(IOSkywalkNetworkInterface *, bool)
    __asm__("__ZN25IOSkywalkNetworkInterface18setFastlaneCapableEb");

#define super IO80211InfraProtocol
OSDefineMetaClassAndStructors(RTL8822CSkywalkInterface, IO80211InfraProtocol)

bool RTL8822CSkywalkInterface::init() {
    if (!super::init()) return false;
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Interface.InitCalled", true);
#endif
    return true;
}

void RTL8822CSkywalkInterface::free() {
    _controller = nullptr;
    super::free();
}

IOService* RTL8822CSkywalkInterface::getProvider() const {
    return super::getProvider();
}

bool RTL8822CSkywalkInterface::start(IOService *provider) {
    _controller = provider;
#if RTW_SKYWALK_DEBUG
    if (provider) provider->setProperty("RTL8822C.Debug.Interface.StartCalled", true);

    // Check OSDynamicCast manually to see if it fails
    OSObject *castResult = OSDynamicCast(IO80211Controller, provider);
    if (provider) provider->setProperty("RTL8822C.Debug.Interface.ControllerAvailable", castResult != nullptr);
#endif

    bool result = super::start(provider);
#if RTW_SKYWALK_DEBUG
    if (provider) provider->setProperty("RTL8822C.Debug.Interface.StartResult", result);
#endif

    if (!result) _controller = nullptr;
    return result;
}

void RTL8822CSkywalkInterface::stop(IOService *provider) {
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Interface.StopCalled", true);
#endif
    super::stop(provider);
    __atomic_store_n(&_enabled, false, __ATOMIC_RELEASE);
    _controller = nullptr;
}

IOReturn RTL8822CSkywalkInterface::getHardwareAddress(ether_addr *addr) {
    if (!addr) return kIOReturnBadArgument;
    if (auto *controller = OSDynamicCast(RTL8822CSkywalk, getProvider())) {
        IOEthernetAddress current;
        IOReturn result = controller->getHardwareAddress(&current);
        if (result == kIOReturnSuccess) memcpy(addr->octet, current.bytes, 6);
        return result;
    }
    if (!RtwStationMac::valid(_macAddress)) return kIOReturnNotReady;
    memcpy(addr->octet, _macAddress, 6);
    return kIOReturnSuccess;
}

void *RTL8822CSkywalkInterface::createPeerManager() {
#if RTW_SKYWALK_DEBUG
    if (auto provider = getProvider()) { provider->setProperty("RTL8822C.Debug.Interface.CreatePeerManagerCalled", true); }
#endif
    return super::createPeerManager();
}

void *RTL8822CSkywalkInterface::getScanManager() {
#if RTW_SKYWALK_DEBUG
    if (auto provider = getProvider()) { provider->setProperty("RTL8822C.Debug.Interface.GetScanManagerCalled", true); }
#endif
    return super::getScanManager();
}


void RTL8822CSkywalkInterface::setHardwareAddress(ether_addr *addr) {
    if (addr) {
        memcpy(_macAddress, addr->octet, 6);
    }
}

IOReturn RTL8822CSkywalkInterface::setMacAddress(ether_addr &addr) {
    auto *controller = OSDynamicCast(RTL8822CSkywalk, getProvider());
    if (!controller) return kIOReturnNotReady;
    return controller->requestStationMacAddress(this, addr);
}

IOReturn RTL8822CSkywalkInterface::setLinkLayerAddress(ether_addr *addr) {
    if (!addr || !RtwStationMac::valid(addr->octet)) return kIOReturnBadArgument;
    return RtwNativeSetLinkLayerAddress(this, addr);
}

bool RTL8822CSkywalkInterface::configureMulticastFilter(UInt count, ether_addr const *addrs, UInt flags) {
    (void)count; (void)addrs; (void)flags;
    return false;
}

bool RTL8822CSkywalkInterface::setMulticastAddresses(ether_addr const *addrs, UInt count) {
    (void)addrs; (void)count;
    return false;
}

void RTL8822CSkywalkInterface::setAllMulticastModeEnable(bool enable) {
    (void)enable;
}

IOReturn RTL8822CSkywalkInterface::setPromiscuousModeEnable(bool enable, UInt flags) {
    (void)enable; (void)flags;
    return kIOReturnUnsupported;
}

void RTL8822CSkywalkInterface::reportNicProxyLimits(nicproxy_limits_info_s limits) {
    (void)limits;
}

void RTL8822CSkywalkInterface::hwConfigNicProxyData(nicproxy_info_s *info) {
    (void)info;
}

UInt RTL8822CSkywalkInterface::getHardwareAssists(void) {
    return 0;
}

bool RTL8822CSkywalkInterface::bpfTap(UInt mode, UInt filter) {
    (void)mode; (void)filter;
    return false;
}

SInt64 RTL8822CSkywalkInterface::pendingPackets(unsigned char queue) {
    RTL8822CSkywalk *controller = OSDynamicCast(RTL8822CSkywalk, static_cast<const OSMetaClassBase *>(getController()));
    return controller ? controller->getDataTxPending(queue) : 0;
}

SInt64 RTL8822CSkywalkInterface::packetSpace(unsigned char queue) {
    RTL8822CSkywalk *controller = OSDynamicCast(RTL8822CSkywalk, static_cast<const OSMetaClassBase *>(getController()));
    return controller ? controller->getDataTxSpace(queue) : 0;
}

bool RTL8822CSkywalkInterface::isDebounceOnGoing(void) {
    return false;
}

bool RTL8822CSkywalkInterface::setLinkState(IO80211LinkState state, UInt reason, bool debounceTimeout, UInt code) {
    return super::setLinkState(state, reason, debounceTimeout, code);
}

IO80211LinkState RTL8822CSkywalkInterface::linkState(void) {
    return super::linkState();
}

void RTL8822CSkywalkInterface::setScanningState(UInt state, bool active, apple80211_scan_data *data, int count) {
#if RTW_SKYWALK_DEBUG
    if (auto provider = getProvider()) {
        provider->setProperty("RTL8822C.Debug.Scan.State", active ? "scanning" : "idle");
        provider->setProperty("RTL8822C.Debug.Scan.Source", static_cast<uint64_t>(state), 32);
        provider->setProperty("RTL8822C.Debug.Scan.Active", active);
    }
#endif
    super::setScanningState(state, active, data, count);
}

void RTL8822CSkywalkInterface::setDataPathState(bool active) {
    super::setDataPathState(active);
}

void RTL8822CSkywalkInterface::setWoWEnabled(bool enable) {
    (void)enable;
}

bool RTL8822CSkywalkInterface::wowEnabled(void) {
    return false;
}

int RTL8822CSkywalkInterface::getAssocState(void) {
    return super::getAssocState();
}

UInt32 RTL8822CSkywalkInterface::getFeatureFlags() {
    return super::getFeatureFlags();
}

void *RTL8822CSkywalkInterface::getController() {
    return _controller ? _controller : getProvider();
}

bool RTL8822CSkywalkInterface::isChipInterfaceReady(void) {
#if RTW_SKYWALK_DEBUG
    if (auto provider = getProvider()) { provider->setProperty("RTL8822C.Debug.Interface.IsChipInterfaceReadyCalled", true); }
#endif
    auto *controller = OSDynamicCast(RTL8822CSkywalk, getProvider());
    return controller && controller->radioReady();
}

bool RTL8822CSkywalkInterface::isInterfaceEnabled(void) {
#if RTW_SKYWALK_DEBUG
    if (auto provider = getProvider()) { provider->setProperty("RTL8822C.Debug.Interface.IsInterfaceEnabledCalled", true); }
#endif
    return isChipInterfaceReady() && __atomic_load_n(&_enabled, __ATOMIC_ACQUIRE);
}

void *RTL8822CSkywalkInterface::getInterfaceSubFamily() {
    return reinterpret_cast<void *>(3); // IFNET_SUBFAMILY_WIFI = 3
}

SInt32 RTL8822CSkywalkInterface::initBSDInterfaceParameters(struct ifnet_init_eparams *params, sockaddr_dl **sdl) {
#if RTW_SKYWALK_DEBUG
    if (auto provider = getProvider()) { provider->setProperty("RTL8822C.Debug.Interface.InitBSDCalled", true); }
#endif
    if (!params || !sdl) return kIOReturnBadArgument;
    struct BSDParametersHeader { uint32_t version, length; };
    static constexpr BSDParametersHeader header = {2, 0x158};
    static_assert(sizeof(header) == 8, "BSD parameter header size");
    memcpy(params, &header, sizeof(header));
    return IOSkywalkEthernetInterface::initBSDInterfaceParameters(params, sdl);
}

IOReturn RTL8822CSkywalkInterface::prepareBSDInterface(ifnet_t ifnet, UInt options) {
#if RTW_SKYWALK_DEBUG
    if (auto provider = getProvider()) { provider->setProperty("RTL8822C.Debug.Interface.PrepareBSDCalled", true); }
#endif
    auto *controller = OSDynamicCast(RTL8822CSkywalk, getProvider());
    IO80211WorkQueue *workQueue = controller ? controller->getWorkQueue() : nullptr;
#if RTW_SKYWALK_DEBUG
    if (auto provider = getProvider()) {
        provider->setProperty("RTL8822C.Debug.Interface.PrepareBSDWorkQueueNonNull", workQueue != nullptr);
    }
#endif
    if (!workQueue) return kIOReturnNotReady;

    return IO80211WorkQueue_runAction(
        workQueue,
        &RTL8822CSkywalkInterface::prepareBSDOnWorkQueue,
        this,
        reinterpret_cast<void *>(ifnet),
        reinterpret_cast<void *>(static_cast<uintptr_t>(options)),
        nullptr,
        nullptr);
}

IOReturn RTL8822CSkywalkInterface::prepareBSDOnWorkQueue(
    OSObject *owner, void *ifnetArg, void *optionsArg, void *, void *) {
    if (!owner) return kIOReturnBadArgument;
    auto *self = static_cast<RTL8822CSkywalkInterface *>(owner);
#if RTW_SKYWALK_DEBUG
    if (auto provider = self->getProvider()) {
        provider->setProperty("RTL8822C.Debug.Interface.PrepareBSDWorkQueueActionEntered", true);
    }
#endif
    return self->IO80211InfraInterface::prepareBSDInterface(
        reinterpret_cast<ifnet_t>(ifnetArg),
        static_cast<UInt>(reinterpret_cast<uintptr_t>(optionsArg)));
}

void RTL8822CSkywalkInterface::finalizeBSDInterface(ifnet_t ifnet, UInt options) {
#if RTW_SKYWALK_DEBUG
    if (auto provider = getProvider()) { provider->setProperty("RTL8822C.Debug.Interface.FinalizeBSDCalled", true); }
#endif
    super::finalizeBSDInterface(ifnet, options);
}

void RTL8822CSkywalkInterface::setBSDName(char const *name) {
#if RTW_SKYWALK_DEBUG
    if (auto provider = getProvider()) {
        if (name) {
            provider->setProperty("RTL8822C.Debug.Interface.SetBSDNameValue", name);
        }
        provider->setProperty("RTL8822C.Debug.Interface.SetBSDNameCalled", true);
    }
#endif
    super::setBSDName(name);
}

const char *RTL8822CSkywalkInterface::getBSDName() const {
    const char *name = super::getBSDName();
#if RTW_SKYWALK_DEBUG
    if (auto provider = getProvider()) {
        if (name) {
            provider->setProperty("RTL8822C.Debug.Interface.GetBSDNameValue", name);
        }
        provider->setProperty("RTL8822C.Debug.Interface.GetBSDNameCalled", true);
    }
#endif
    return name;
}

void RTL8822CSkywalkInterface::deferBSDAttach(bool defer) {
#if RTW_SKYWALK_DEBUG
    if (auto provider = getProvider()) { provider->setProperty("RTL8822C.Debug.Interface.DeferBSDAttachCalled", defer); }
#endif
    super::deferBSDAttach(defer);
}

IOReturn RTL8822CSkywalkInterface::enable(UInt flags) {
    (void)flags;
    if (!isChipInterfaceReady()) return kIOReturnNotReady;
    __atomic_store_n(&_enabled, true, __ATOMIC_RELEASE);
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalkInterface::disable(UInt flags) {
    (void)flags;
    __atomic_store_n(&_enabled, false, __ATOMIC_RELEASE);
    return kIOReturnSuccess;
}

SInt32 RTL8822CSkywalkInterface::setInterfaceEnable(bool enable) {
    const bool previous = __atomic_load_n(&_enabled, __ATOMIC_ACQUIRE);
    const SInt32 result = super::setInterfaceEnable(enable);
    __atomic_store_n(&_enabled, result == kIOReturnSuccess ? enable : previous, __ATOMIC_RELEASE);
    return result;
}

SInt32 RTL8822CSkywalkInterface::setRunningState(bool running) {
    return super::setRunningState(running);
}

extern "C" IOSkywalkPacketQueue *RTL8822CSkywalkInterface_getPacketQueue_impl(RTL8822CSkywalkInterface *self, UInt index) {
#if RTW_SKYWALK_DEBUG
    if (auto provider = self->getProvider()) {
        provider->setProperty("RTL8822C.Debug.Interface.GetPacketQueueCalled", true);
        provider->setProperty("RTL8822C.Debug.Interface.GetPacketQueueIndex", static_cast<unsigned long long>(index), 32);
    }
#endif
    if (auto controller = OSDynamicCast(RTL8822CSkywalk, self->getProvider())) {
        if (index == 0) {
            return reinterpret_cast<IOSkywalkPacketQueue *>(controller->getRxQueue());
        } else if (index == 1) {
            return reinterpret_cast<IOSkywalkPacketQueue *>(controller->getTxQueue());
        }
    }
    return nullptr;
}

// Native 24G720 protocol handlers. Newly restored operations fail closed.

IOReturn RTL8822CSkywalkInterface::getCHANNEL(apple80211_channel_data *data) {
    if (!data) return kIOReturnBadArgument;
    auto *controller = OSDynamicCast(RTL8822CSkywalk, getProvider());
    const uint8_t ch = controller ? controller->getActiveChannel() : 0;
    if (!RtwStationPolicy::allows(ch)) return kIOReturnNotReady;
    data->version = 1;
    data->channel.version = 1;
    data->channel.channel = ch;
    data->channel.flags = controller->channelFlags(ch);
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalkInterface::getPOWERSAVE(apple80211_powersave_data *data) {
    if (!data) return kIOReturnBadArgument;
    data->version = 1;
    data->powersave_level = 0;
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalkInterface::getTXPOWER(apple80211_txpower_data *data) {
    return data ? kIOReturnUnsupported : kIOReturnBadArgument;
}

IOReturn RTL8822CSkywalkInterface::getRATE(apple80211_rate_data *data) {
    if (!data) return kIOReturnBadArgument;
    auto *controller = OSDynamicCast(RTL8822CSkywalk, getProvider());
    RtwTxRate rate;
    if (!controller || !controller->txRate(rate)) return kIOReturnNotReady;
    *data = {1,1,rate.mbps};
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalkInterface::getOP_MODE(apple80211_opmode_data *data) {
    if (!data) return kIOReturnBadArgument;
    data->version = 1;
    data->op_mode = 1; // APPLE80211_M_STA
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalkInterface::getRSSI(apple80211_rssi_data *data) {
    if (!data) return kIOReturnBadArgument;
    static_assert(sizeof(*data) == 0x34 && offsetof(apple80211_rssi_data, aggregate_rssi) == 0x1c,
                  "24H32 RSSI output");
    auto *controller = OSDynamicCast(RTL8822CSkywalk, getProvider());
    int32_t dbm = 0;
    IOReturn rc = controller ? controller->getAssociatedRssi(dbm) : kIOReturnNotReady;
    if (rc != kIOReturnSuccess) return rc;
    bzero(data, sizeof(*data));
    data->version = 1;
    data->num_radios = 1;
    data->rssi[0] = data->aggregate_rssi = dbm;
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalkInterface::getSUPPORTED_CHANNELS(apple80211_sup_channel_data *data) {
    if (!data) return kIOReturnBadArgument;
    auto *controller = OSDynamicCast(RTL8822CSkywalk, getProvider());
    if (!controller) return kIOReturnNotReady;
    const auto local = controller->stationCountry();
    bzero(data,sizeof(*data));
    data->version = 1;
    for (auto ch : RtwStationPolicy::Channels) {
        if (RtwStationPolicy::visible(ch,local))
            data->supported_channels[data->num_channels++] = {1,ch,rtwChannelFlags20(ch)};
    }
#if RTW_SKYWALK_DEBUG
    if (auto provider = getProvider()) { provider->setProperty("RTL8822C.Debug.Interface.GetSupportChannelsCalled", true); }
#endif
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalkInterface::getGUARD_INTERVAL(apple80211_guard_interval_data *data) {
    if (!data) return kIOReturnBadArgument;
    auto *controller = OSDynamicCast(RTL8822CSkywalk, getProvider());
    RtwTxRate rate;
    if (!controller || !controller->txRate(rate) || !rate.gi) return kIOReturnNotReady;
    *data = {1,rate.gi};
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalkInterface::getMCS(apple80211_mcs_data *data) {
    if (!data) return kIOReturnBadArgument;
    auto *controller = OSDynamicCast(RTL8822CSkywalk, getProvider());
    RtwTxRate rate;
    if (!controller || !controller->txRate(rate) || !rate.streams) return kIOReturnNotReady;
    *data = {1,rate.mcs};
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalkInterface::getPOWER_DEBUG_INFO(apple80211_power_debug_info *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getHT_CAPABILITY(apple80211_ht_capability *data) {
    if (!data) return kIOReturnBadArgument;
    static_assert(offsetof(apple80211_ht_capability, hc_id) == 4 &&
                  sizeof(*data) == 4 + sizeof(RtwJoinPolicy::StationHt20IE), "24H32 HT output");
    data->version = 1;
    RtwJoinPolicy::htCapability(reinterpret_cast<uint8_t *>(data)+4,true);
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalkInterface::getMCS_VHT(apple80211_mcs_vht_data *data) {
    if (!data) return kIOReturnBadArgument;
    auto *controller = OSDynamicCast(RTL8822CSkywalk, getProvider());
    RtwTxRate rate;
    if (!controller || !controller->txRate(rate) || !rate.vht) return kIOReturnNotReady;
    *data = {1,rate.mcs,rate.streams,rate.mhz,rate.gi};
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalkInterface::getCHANNELS_INFO(apple80211_channels_info *data) {
    return getCOUNTRY_CHANNELS_INFO(data);
}

IOReturn RTL8822CSkywalkInterface::getVHT_CAPABILITY(apple80211_vht_capability *data) {
    if (!data) return kIOReturnBadArgument;
    data->version = 1;
    memcpy(data->ie,RtwJoinPolicy::StationVhtIE,sizeof(data->ie));
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalkInterface::getROAM_PROFILE(apple80211_roam_profile_all_bands *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getCHIP_COUNTER_STATS(apple80211_chip_stats *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getDBG_GUARD_TIME_PARAMS(apple80211_dbg_guard_time_params *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getLEAKY_AP_STATS_MODE(apple80211_leaky_ap_setting *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getCOUNTRY_CHANNELS(apple80211_country_channel_data *data) {
    if (!data) return kIOReturnBadArgument;
    auto *controller = OSDynamicCast(RTL8822CSkywalk, getProvider());
    if (!controller) return kIOReturnNotReady;
    const auto local = controller->stationCountry();
    const auto country = RtwStationPolicy::normalize(data->country[0], data->country[1]);
    const auto requested = country ? country : local;
    if (!RtwStationPolicy::profile(requested)) return kIOReturnUnsupported;
    data->version = 1;
    data->num_channels = 0;
    data->reserved = 0;
    bzero(data->channels, sizeof(data->channels));
    for (auto ch : RtwStationPolicy::Channels) {
        if (!RtwStationPolicy::countryChannel(ch, requested, local)) continue;
        data->channels[data->num_channels++] = {1, ch, rtwChannelFlags20(ch)};
    }
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalkInterface::getPRIVATE_MAC(apple80211_private_mac_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getRANGING_ENABLE(apple80211_ranging_enable_request_t *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getRANGING_START(apple80211_ranging_start_request_t *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getAWDL_RSDB_CAPS(apple80211_rsdb_capability *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getTKO_PARAMS(apple80211_tko_params *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getTKO_DUMP(apple80211_tko_dump *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getHW_SUPPORTED_CHANNELS(apple80211_sup_channel_data *data) {
    if (!data) return kIOReturnBadArgument;
    bzero(data,sizeof(*data));
    data->version = 1;
    for (auto ch : RtwStationPolicy::Channels)
        data->supported_channels[data->num_channels++] = {1,ch,rtwChannelFlags20(ch)};
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalkInterface::getBTCOEX_PROFILE(apple80211_btcoex_profile *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getBTCOEX_PROFILE_ACTIVE(apple80211_btcoex_profile_active_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getTRAP_INFO(apple80211_trap_info_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getTHERMAL_INDEX(apple80211_thermal_index_t *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getMAX_NSS_FOR_AP(apple80211_btcoex_max_nss_for_ap_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getBTCOEX_2G_CHAIN_DISABLE(apple80211_btcoex_2g_chain_disable *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getPOWER_BUDGET(apple80211_power_budget_t *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getOFFLOAD_TCPKA_ENABLE(apple80211_offload_tcpka_enable_t *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getRANGING_CAPS(apple80211_ranging_capabilities_t *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getLQM_CONFIG(apple80211_lqm_config_t *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getTRAP_CRASHTRACER_MINI_DUMP(apple80211_trap_mini_dump_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getBEACON_INFO(apple80211_beacon_info_t *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getCHIP_POWER_RANGE(apple80211_chip_power_limit *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getNSS(apple80211_nss_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getHW_ADDR(apple80211_hw_mac_address *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getCHIP_DIAGS(appl80211_chip_diags_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getHP2P_CTRL(apple80211_hp2p_ctrl *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getBSS_BLACKLIST(bss_blacklist *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getTXRX_CHAIN_INFO(apple80211_txrx_chain_info *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getMIMO_STATUS(apple80211_mimo_status *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getCUR_PMK(apple80211_pmk *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getDYNSAR_DETAIL(apple80211_dynsar_detail *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getCOUNTRY_CHANNELS_INFO(apple80211_channels_info *data) {
    if (!data) return kIOReturnBadArgument;
    auto *controller = OSDynamicCast(RTL8822CSkywalk, getProvider());
    if (!controller) return kIOReturnNotReady;
    const auto local = controller->stationCountry();
    auto *ci = data;
    // Only populate the proven common prefix of CHANNELS_INFO and
    // COUNTRY_CHANNELS_INFO. The optional trailing metadata is opaque.
    bzero(ci, offsetof(apple80211_channels_info,reserved4be));
    ci->version = 1;
    ci->country[0] = uint8_t(local);
    ci->country[1] = uint8_t(local >> 8);
    uint16_t count = 0;
    RtwStationPolicy::channelInfo(local,[&](uint8_t ch, RtwStationPolicy::Width width) {
        if (count >= 400) return;
        ci->chan_spec[count] = width.appleSpec();
        ci->chan_num[count++] = ch;
    });
    ci->num_chan_specs = count;
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalkInterface::getLQM_SUMMARY(apple80211_lqm_summary *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getSLOW_WIFI_FEATURE_ENABLED(apple80211_slow_wifi_feature_enabled *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getTIMESYNC_INFO(apple80211_timesync_info *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getSENSING_DATA(apple80211_sensing_data_t *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getWCL_FW_HOT_CHANNELS(apple80211_fw_hot_channels *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getWCL_LOW_LATENCY_INFO(apple80211_low_latency_info *data) {
    if (!rtwWriteInactiveLowLatencyInfo24G720(data, 4)) return kIOReturnBadArgument;
#if RTW_SKYWALK_DEBUG
    if (auto *provider = getProvider())
        provider->setProperty("RTL8822C.Debug.Interface.LowLatency.Information", data, 4);
#endif
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalkInterface::getWCL_BSS_INFO(apple80211_beacon_msg *data) {
    auto *controller = OSDynamicCast(RTL8822CSkywalk, getProvider());
    return controller ? controller->copyAssociatedBss(this, data) : kIOReturnNotReady;
}

IOReturn RTL8822CSkywalkInterface::getWCL_TRAFFIC_COUNTERS(apple80211_wcl_traffic_counters *data) {
    auto *controller = OSDynamicCast(RTL8822CSkywalk, getProvider());
    return controller ? controller->copyTrafficCounters(this, data) : kIOReturnNotReady;
}

IOReturn RTL8822CSkywalkInterface::getWCL_GET_TX_BLANKING_STATUS(unsigned int *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getHE_COUNTERS(apple80211_he_counters_ctl *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getWCL_CHANNELS_INFO(apple80211ChannelInfo *data) {
    if (!data) return kIOReturnBadArgument;
    auto *controller = OSDynamicCast(RTL8822CSkywalk,getProvider());
    if (!controller) return kIOReturnNotReady;
    const auto country = controller->stationCountry();
    bzero(data,sizeof(*data));
    data->country[0] = uint8_t(country);
    data->country[1] = uint8_t(country >> 8);
    RtwStationPolicy::channelInfo(country,[&](uint8_t ch, RtwStationPolicy::Width width) {
        if (data->count >= 400) return;
        auto &entry = data->entries[data->count++];
        entry.spec = width.appleSpec();
        entry.primary = ch;
    });
#if RTW_SKYWALK_DEBUG
    controller->setProperty("RTL8822C.Debug.Country.WCLCount",data->count,32);
    controller->setProperty("RTL8822C.Debug.Country.WCLCode",country,32);
#endif
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalkInterface::getRSN_XE(apple80211_rsn_xe_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getSIB_COEX_STATUS(apple80211_sib_coex_status *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getWIFI_BT_5G_POLICY(apple80211_wifi_bt_5g_policy_t *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getWCL_EXTENDED_BSS_INFO(apple80211_extended_bss_info *data) {
    auto *controller = OSDynamicCast(RTL8822CSkywalk, getProvider());
    return controller ? controller->copyExtendedBssInfo(this, data) : kIOReturnNotReady;
}

IOReturn RTL8822CSkywalkInterface::getWCL_LOW_LATENCY_INFO_STATS(apple80211_wcl_low_latency_stats *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getWCL_BGSCAN_CACHE_RESULT(apple80211_bgscan_cached_network_data_list *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getWCL_WNM_OFFLOAD(apple80211_wcl_wnm_offload_t *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getWIFI_NOISE_PER_ANT(apple80211_noise_per_ant_t *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getFW_CLOCK_INFO(apple80211_fw_clock_info *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getTIMESYNC_STATS(apple80211_timesync_stats *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::getSYSTEM_SLEEP_CONFIG(apple80211_system_sleep_config *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setCIPHER_KEY(apple80211_key *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setCHANNEL(apple80211_channel_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setPOWERSAVE(apple80211_powersave_data *data) {
    if (!data || data->powersave_level > 1) return kIOReturnBadArgument;
    // Firmware always runs awake. A request to disable PS is idempotent.
    return data->powersave_level == 0 ? kIOReturnSuccess : kIOReturnUnsupported;
}

IOReturn RTL8822CSkywalkInterface::setTXPOWER(apple80211_txpower_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setRATE(apple80211_rate_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setIBSS_MODE(apple80211_network_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setAP_MODE(apple80211_apmode_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setIE(apple80211_ie_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setWOW_TEST(apple80211_wow_test_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setCLEAR_PMKSA_CACHE(void *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setVIRTUAL_IF_CREATE(apple80211_virt_if_create_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setHT_CAPABILITY(apple80211_ht_capability *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setOFFLOAD_ARP(apple80211_offload_arp_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setOFFLOAD_NDP(apple80211_offload_ndp_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setGAS_REQ(apple80211_gas_query_t *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setVHT_CAPABILITY(apple80211_vht_capability *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setROAM_PROFILE(apple80211_roam_profile_all_bands *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setDBG_GUARD_TIME_PARAMS(apple80211_dbg_guard_time_params *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setLEAKY_AP_STATS_MODE(apple80211_leaky_ap_setting *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setPRIVATE_MAC(apple80211_private_mac_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setRESET_CHIP(apple80211_reset_command *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setCRASH(apple80211_crash_command *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setRANGING_ENABLE(apple80211_ranging_enable_request_t *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setRANGING_START(apple80211_ranging_start_request_t *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setRANGING_AUTHENTICATE(apple80211_ranging_authenticate_request_t *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setTKO_PARAMS(apple80211_tko_params *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setBTCOEX_PROFILE(apple80211_btcoex_profile *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setBTCOEX_PROFILE_ACTIVE(apple80211_btcoex_profile_active_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setTHERMAL_INDEX(apple80211_thermal_index_t *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setBTCOEX_2G_CHAIN_DISABLE(apple80211_btcoex_2g_chain_disable *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setPOWER_BUDGET(apple80211_power_budget_t *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setOFFLOAD_TCPKA_ENABLE(apple80211_offload_tcpka_enable_t *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setLQM_CONFIG(apple80211_lqm_config_t *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setDYNAMIC_RSSI_WINDOW_CONFIG(apple80211_dynamic_rssi_window_config *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setUSB_HOST_NOTIFICATION(apple80211_usb_host_notification_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setHP2P_CTRL(apple80211_hp2p_ctrl *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setBSS_BLACKLIST(bss_blacklist *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setSET_PROPERTY(apple80211_set_property_unserialized_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setROAM_CACHE_UPDATE(apple80211_roam_cache_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setPM_MODE(apple80211_pm_mode *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setSET_WIFI_ASSERTION_STATE(apple80211_wifi_assertion_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setREALTIME_QOS_MSCS(apple80211_state_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setSENSING_ENABLE(apple80211_sensing_enable_t *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setSENSING_DISABLE(apple80211_sensing_disable_t *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::set6G_MODE(apple80211_6G_mode *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setWCL_LEAVE_NETWORK(apple80211_leave_network *data) {
    auto *controller = OSDynamicCast(RTL8822CSkywalk, getProvider());
    return controller ? controller->requestWCLLeaveNetwork(this, data) : kIOReturnNotReady;
}

IOReturn RTL8822CSkywalkInterface::setWCL_REASSOC(apple80211_reassoc *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setWCL_SET_ROAM_LOCK(apple80211_set_roam_lock *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setWCL_LEGACY_ROAM_PROFILE_CONFIG(apple80211_legacy_roam_profile_config *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setWCL_ROAM_PROFILE_CONFIG(apple80211_roam_profile_config *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setWCL_ROAM_USER_CACHE(apple80211_user_roam_cache *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setWCL_SCAN_ABORT(void *data) {
    (void)data;
    auto *controller = OSDynamicCast(RTL8822CSkywalk, getProvider());
    return controller ? controller->requestWCLScan(true) : kIOReturnNotReady;
}

IOReturn RTL8822CSkywalkInterface::setWCL_REAL_TIME_MODE(apple80211_wcl_real_time_mode *data) {
    if (!data || data->enabled > 1) return kIOReturnBadArgument;
    auto *controller = OSDynamicCast(RTL8822CSkywalk, getProvider());
    if (!controller) return kIOReturnNotReady;
    controller->setRealtimeMode(data->enabled != 0);
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalkInterface::setWCL_ARP_MODE(apple80211_wcl_arp_mode *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setWCL_JOIN_ABORT(void *data) {
    (void)data;
    auto *controller = OSDynamicCast(RTL8822CSkywalk, getProvider());
    return controller ? controller->requestWCLJoin(true) : kIOReturnNotReady;
}

IOReturn RTL8822CSkywalkInterface::setWCL_TRIGGER_CC(triggerCC *data) { return data ? kIOReturnUnsupported : kIOReturnBadArgument; }

#if RTW_SKYWALK_DEBUG
static uint32_t s_scanTransactionCount = 0;
#endif

IOReturn RTL8822CSkywalkInterface::setWCL_SCAN_REQ(apple80211ScanRequest *data) {
    (void)data;
#if RTW_SKYWALK_DEBUG
    if (auto *provider = getProvider()) {
        provider->setProperty("RTL8822C.Debug.Interface.SetWCLSCANREQCalled", true);
        provider->setProperty("RTL8822C.Debug.Scan.TransactionCount",
                              static_cast<uint64_t>(++s_scanTransactionCount), 32);
    }
#endif
    auto *controller = OSDynamicCast(RTL8822CSkywalk, getProvider());
    return controller ? controller->requestWCLScan(false, data) : kIOReturnNotReady;
}
IOReturn RTL8822CSkywalkInterface::setWCL_ASSOCIATE(apple80211AssocCandidates *data) {
    auto *controller = OSDynamicCast(RTL8822CSkywalk, getProvider());
    return controller ? controller->requestWCLJoin(false, data) : kIOReturnNotReady;
}

IOReturn RTL8822CSkywalkInterface::setWCL_QOS_PARAMS(apple80211_wcl_qos_params *data) { return data ? kIOReturnUnsupported : kIOReturnBadArgument; }

IOReturn RTL8822CSkywalkInterface::setWCL_LINK_UP_DONE(void *data) {
    (void)data;
    auto *controller = OSDynamicCast(RTL8822CSkywalk, getProvider());
    return (controller && controller->isStationConnected()) ? kIOReturnSuccess : kIOReturnNotReady;
}

IOReturn RTL8822CSkywalkInterface::setWCL_SET_SCAN_HOME_AWAY_TIME(scanHomeAndAwayTime *data) {
    if (!data) return kIOReturnBadArgument;
    auto *controller = OSDynamicCast(RTL8822CSkywalk, getProvider());
    if (!controller) return kIOReturnNotReady;
    controller->setScanAwayLimit(data->milliseconds);
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalkInterface::setVOICE_IND_STATE(apple80211_voice_ind_state *data) { return data ? kIOReturnUnsupported : kIOReturnBadArgument; }

IOReturn RTL8822CSkywalkInterface::setWCL_LINK_STATE_UPDATE(apple80211_wcl_update_link_state *data) {
    // 24H32 WCLNetManager::updateLinkState, IOUC 0x1c6, length 0x10.
    auto *controller = OSDynamicCast(RTL8822CSkywalk, getProvider());
    return controller ? controller->handleLinkStateUpdate(this, data) : kIOReturnNotReady;
}

IOReturn RTL8822CSkywalkInterface::setRSN_XE(apple80211_rsn_xe_data *data) { return data ? kIOReturnUnsupported : kIOReturnBadArgument; }

IOReturn RTL8822CSkywalkInterface::setWIFI_BT_5G_POLICY(apple80211_wifi_bt_5g_policy_t *data) { return data ? kIOReturnUnsupported : kIOReturnBadArgument; }

IOReturn RTL8822CSkywalkInterface::setWCL_ULOFDMA_STATE(apple80211_wcl_ulofdma_state *data) { return data ? kIOReturnUnsupported : kIOReturnBadArgument; }

IOReturn RTL8822CSkywalkInterface::setWCL_ACTION_FRAME(apple80211_wcl_action_frame *data) { return data ? kIOReturnUnsupported : kIOReturnBadArgument; }

IOReturn RTL8822CSkywalkInterface::setGAS_ABORT(void *data) { return data ? kIOReturnUnsupported : kIOReturnBadArgument; }

IOReturn RTL8822CSkywalkInterface::setOS_FEATURE_FLAGS(apple80211_feature_flags *data) {
    return data ? kIOReturnUnsupported : kIOReturnBadArgument;
}

IOReturn RTL8822CSkywalkInterface::setDHCP_RENEWAL_DATA(apple80211_dhcp_renewal_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setBATTERY_POWERSAVE_CONFIG(apple80211_battery_ps_config *data) { return data ? kIOReturnUnsupported : kIOReturnBadArgument; }

IOReturn RTL8822CSkywalkInterface::setMIMO_CONFIG(apple80211_mimo_config *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setWCL_CONFIG_BG_MOTIONPROFILE(apple80211_bg_motion_profile *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setWCL_CONFIG_BG_NETWORK(apple80211_bg_network *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setWCL_CONFIG_BGSCAN(apple80211_bg_scan *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setWCL_CONFIG_BG_PARAMS(apple80211_bg_params *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setPOWER_PROFILE(apple80211_power_profile *data) { return data ? kIOReturnUnsupported : kIOReturnBadArgument; }

IOReturn RTL8822CSkywalkInterface::setHEARTBEAT(void *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setINTERFACE_SETTING(apple80211_interface_setting *data) { return data ? kIOReturnUnsupported : kIOReturnBadArgument; }

IOReturn RTL8822CSkywalkInterface::setBYPASS_TX_POWER_CAP(apple80211_bypass_tx_power_cap *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setFACETIME_WIFICALLING_PARAMS(apple80211_facetime_wificalling_params *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setIPV4_PARAMS(apple80211_ipv4_params *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setWCL_WNM_OPS(apple80211_wcl_wnm_config_t *data) { return data ? kIOReturnUnsupported : kIOReturnBadArgument; }

IOReturn RTL8822CSkywalkInterface::setWCL_WNM_OFFLOAD(apple80211_wcl_wnm_offload_t *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setWCL_LIMITED_AGGREGATION(apple80211_limited_aggregation_config *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setWCL_BCN_MUTE_CONFIG(apple80211_bcn_mute_config *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setEAP_FILTER_CONFIG(apple80211_eap_filter_config *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setWOW_LOW_POWER_MODE(apple80211_wow_low_power_mode *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setDUAL_POWER_MODE(apple80211_dual_power_mode_params *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setWCL_UPDATE_FAST_LANE(apple80211_fastlane *data) {
    if (!data) return kIOReturnBadArgument;
    IOSkywalkNetworkInterface_setFastlaneCapable(
        this, *reinterpret_cast<const uint8_t *>(data) != 0);
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalkInterface::setWCL_ASSOCIATED_SLEEP(apple80211_associated_sleep_config *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setCONGESTION_CTRL_IND(apple80211_congestion_control_indication *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setSTAND_ALONE_MODE_STATE(apple80211_standalone_state *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setIPV6_PARAMS(apple80211_ipv6_params *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setINFRA_ENUMERATED(apple80211_infra_enumerated *data) {
    return data ? kIOReturnUnsupported : kIOReturnBadArgument;
}

IOReturn RTL8822CSkywalkInterface::setLMTPC_CONFIG(apple80211_lmtpc_config *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setTRAFFIC_ENG_PARAMS(apple80211_traffic_eng_params *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setLE_SCAN_PARAM(apple80211_le_scan_params *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setTIMESYNC_GPIO(apple80211_timesync_gpio *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setHOST_CLOCK_INFO(apple80211_host_clock_info *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setFW_CLOCK_SOURCE(apple80211_fw_clock_source *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setTIMESYNC_TX_POLICY(apple80211_timesync_tx_policy *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setTIMESYNC_RX_POLICY(apple80211_timesync_rx_policy *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setTIMESTAMPING_EN(apple80211_timestamping_en *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setWCL_SOI_CONFIG(appl80211_sleep_on_inactivity_config *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setMWS_TIME_SHARING_WIFI_ENH(apple80211_mws_time_sharing *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setMWS_WIFI_TYPE_7_BITMAP_WIFI_ENH(apple80211_mws_wifi_channel_bitmap *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setMWS_COEX_BITMAP_WIFI_ENH(apple80211_mws_wifi_channel_bitmap *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setMWS_DISABLE_OCL_BITMAP_WIFI_ENH(apple80211_mws_wifi_channel_bitmap *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setMWS_RFEM_CONFIG_WIFI_ENH(apple80211_mws_rfem_config *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setMWS_ASSOC_PROTECTION_BITMAP_WIFI_ENH(apple80211_mws_wifi_channel_bitmap *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setMWS_SCAN_FREQ_WIFI_ENH(apple80211_mws_scan_freq *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setMWS_SCAN_FREQ_MODE_WIFI_ENH(apple80211_mws_scan_freq_mode *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setMWS_CONDITION_ID_BITMAP_WIFI_ENH(apple80211_mws_condition_id_config *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setMWS_ANTENNA_SELECTION_WIFI_ENH(apple80211_mws_antenna_selection *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setNDD_REQ(apple80211_ndd_data *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setDBRG_ENTROPY(apple80211_drbg_entropy *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setSDB_ENABLE(apple80211_sdb_enable *data) { (void)data; return kIOReturnUnsupported; }

IOReturn RTL8822CSkywalkInterface::setMWS_ACCESSORY_POWER_LIMIT_WIFI_ENH(apple80211_mws_accessory_power_limit *data) { (void)data; return kIOReturnUnsupported; }
