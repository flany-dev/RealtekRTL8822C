#ifndef RTL8822CSkywalkInterface_hpp
#define RTL8822CSkywalkInterface_hpp

#ifndef __IO80211_TARGET
#define __IO80211_TARGET 150000
#endif

#include <net/ethernet.h>
#include <IOKit/IOService.h>
#include <IOKit/skywalk/IOUserNetworkEthernetNicProxy.h>

struct apple80211_scan_data;
struct apple80211_link_changed_event_data;
struct nicproxy_info_s;
struct apple80211ScanRequest;

#include "IO80211SkywalkABI24G720.hpp"

class RTL8822CSkywalkInterface : public IO80211InfraProtocol {
    OSDeclareDefaultStructors(RTL8822CSkywalkInterface)

private:
    uint8_t _macAddress[6] = {};
    bool _enabled = false;
    IOService *_controller = nullptr;

    static IOReturn prepareBSDOnWorkQueue(OSObject *owner, void *ifnetArg,
                                          void *optionsArg, void *, void *);

public:
    virtual bool init() APPLE_KEXT_OVERRIDE;
    virtual void free() APPLE_KEXT_OVERRIDE;
    virtual IOService* getProvider() const APPLE_KEXT_OVERRIDE;
    virtual bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
    virtual void stop(IOService *provider) APPLE_KEXT_OVERRIDE;
    virtual UInt32 getFeatureFlags() APPLE_KEXT_OVERRIDE;
    virtual void *getController() APPLE_KEXT_OVERRIDE;

    // Overrides for IOSkywalkEthernetInterface / IO80211InfraInterface virtuals to provide local vtable symbols
    virtual void *getInterfaceSubFamily() APPLE_KEXT_OVERRIDE;
    virtual IOReturn getHardwareAddress(ether_addr *addr) APPLE_KEXT_OVERRIDE;
    virtual void *createPeerManager() APPLE_KEXT_OVERRIDE;
    virtual void *getScanManager() APPLE_KEXT_OVERRIDE;
    virtual void setHardwareAddress(ether_addr *addr) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setMacAddress(ether_addr &addr) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setLinkLayerAddress(ether_addr *addr) APPLE_KEXT_OVERRIDE;
    virtual bool configureMulticastFilter(UInt count, ether_addr const *addrs, UInt flags) APPLE_KEXT_OVERRIDE;
    virtual bool setMulticastAddresses(ether_addr const *addrs, UInt count) APPLE_KEXT_OVERRIDE;
    virtual void setAllMulticastModeEnable(bool enable) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setPromiscuousModeEnable(bool enable, UInt flags) APPLE_KEXT_OVERRIDE;
    virtual void reportNicProxyLimits(nicproxy_limits_info_s limits) APPLE_KEXT_OVERRIDE;
    virtual void hwConfigNicProxyData(nicproxy_info_s *info) APPLE_KEXT_OVERRIDE;

    virtual UInt getHardwareAssists(void) APPLE_KEXT_OVERRIDE;
    virtual bool bpfTap(UInt mode, UInt filter) APPLE_KEXT_OVERRIDE;
    virtual SInt64 pendingPackets(unsigned char queue) APPLE_KEXT_OVERRIDE;
    virtual SInt64 packetSpace(unsigned char queue) APPLE_KEXT_OVERRIDE;
    virtual bool isDebounceOnGoing(void) APPLE_KEXT_OVERRIDE;
    virtual bool setLinkState(IO80211LinkState state, UInt reason, bool debounceTimeout = true, UInt code = 0) APPLE_KEXT_OVERRIDE;
    virtual IO80211LinkState linkState(void) APPLE_KEXT_OVERRIDE;
    virtual void setScanningState(UInt state, bool active, apple80211_scan_data *data, int count) APPLE_KEXT_OVERRIDE;
    virtual void setDataPathState(bool active) APPLE_KEXT_OVERRIDE;
    virtual void setWoWEnabled(bool enable) APPLE_KEXT_OVERRIDE;
    virtual bool wowEnabled(void) APPLE_KEXT_OVERRIDE;
    virtual int getAssocState(void) APPLE_KEXT_OVERRIDE;

    // Published hardware and interface state.
    virtual bool isChipInterfaceReady(void) APPLE_KEXT_OVERRIDE;
    virtual bool isInterfaceEnabled(void) APPLE_KEXT_OVERRIDE;

    // BSD overrides
    virtual SInt32 initBSDInterfaceParameters(struct ifnet_init_eparams *params, sockaddr_dl **sdl) APPLE_KEXT_OVERRIDE;
    virtual IOReturn prepareBSDInterface(ifnet_t ifnet, UInt options) APPLE_KEXT_OVERRIDE;
    virtual void finalizeBSDInterface(ifnet_t ifnet, UInt options) APPLE_KEXT_OVERRIDE;
    virtual void setBSDName(char const *name) APPLE_KEXT_OVERRIDE;
    virtual const char *getBSDName() const APPLE_KEXT_OVERRIDE;
    virtual void deferBSDAttach(bool defer) APPLE_KEXT_OVERRIDE;

    // Lifecycle and state overrides
    virtual IOReturn enable(UInt) APPLE_KEXT_OVERRIDE;
    virtual IOReturn disable(UInt) APPLE_KEXT_OVERRIDE;
    virtual SInt32 setInterfaceEnable(bool) APPLE_KEXT_OVERRIDE;
    virtual SInt32 setRunningState(bool) APPLE_KEXT_OVERRIDE;

    // Native 24G720 protocol slots; independently checked against the KC.
    virtual IOReturn getCHANNEL(apple80211_channel_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getPOWERSAVE(apple80211_powersave_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getTXPOWER(apple80211_txpower_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getRATE(apple80211_rate_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getOP_MODE(apple80211_opmode_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getRSSI(apple80211_rssi_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getSUPPORTED_CHANNELS(apple80211_sup_channel_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getGUARD_INTERVAL(apple80211_guard_interval_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getMCS(apple80211_mcs_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getPOWER_DEBUG_INFO(apple80211_power_debug_info *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getHT_CAPABILITY(apple80211_ht_capability *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getMCS_VHT(apple80211_mcs_vht_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getCHANNELS_INFO(apple80211_channels_info *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getVHT_CAPABILITY(apple80211_vht_capability *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getROAM_PROFILE(apple80211_roam_profile_all_bands *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getCHIP_COUNTER_STATS(apple80211_chip_stats *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getDBG_GUARD_TIME_PARAMS(apple80211_dbg_guard_time_params *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getLEAKY_AP_STATS_MODE(apple80211_leaky_ap_setting *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getCOUNTRY_CHANNELS(apple80211_country_channel_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getPRIVATE_MAC(apple80211_private_mac_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getRANGING_ENABLE(apple80211_ranging_enable_request_t *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getRANGING_START(apple80211_ranging_start_request_t *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getAWDL_RSDB_CAPS(apple80211_rsdb_capability *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getTKO_PARAMS(apple80211_tko_params *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getTKO_DUMP(apple80211_tko_dump *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getHW_SUPPORTED_CHANNELS(apple80211_sup_channel_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getBTCOEX_PROFILE(apple80211_btcoex_profile *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getBTCOEX_PROFILE_ACTIVE(apple80211_btcoex_profile_active_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getTRAP_INFO(apple80211_trap_info_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getTHERMAL_INDEX(apple80211_thermal_index_t *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getMAX_NSS_FOR_AP(apple80211_btcoex_max_nss_for_ap_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getBTCOEX_2G_CHAIN_DISABLE(apple80211_btcoex_2g_chain_disable *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getPOWER_BUDGET(apple80211_power_budget_t *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getOFFLOAD_TCPKA_ENABLE(apple80211_offload_tcpka_enable_t *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getRANGING_CAPS(apple80211_ranging_capabilities_t *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getLQM_CONFIG(apple80211_lqm_config_t *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getTRAP_CRASHTRACER_MINI_DUMP(apple80211_trap_mini_dump_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getBEACON_INFO(apple80211_beacon_info_t *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getCHIP_POWER_RANGE(apple80211_chip_power_limit *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getNSS(apple80211_nss_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getHW_ADDR(apple80211_hw_mac_address *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getCHIP_DIAGS(appl80211_chip_diags_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getHP2P_CTRL(apple80211_hp2p_ctrl *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getBSS_BLACKLIST(bss_blacklist *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getTXRX_CHAIN_INFO(apple80211_txrx_chain_info *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getMIMO_STATUS(apple80211_mimo_status *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getCUR_PMK(apple80211_pmk *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getDYNSAR_DETAIL(apple80211_dynsar_detail *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getCOUNTRY_CHANNELS_INFO(apple80211_channels_info *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getLQM_SUMMARY(apple80211_lqm_summary *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getSLOW_WIFI_FEATURE_ENABLED(apple80211_slow_wifi_feature_enabled *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getTIMESYNC_INFO(apple80211_timesync_info *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getSENSING_DATA(apple80211_sensing_data_t *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getWCL_FW_HOT_CHANNELS(apple80211_fw_hot_channels *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getWCL_LOW_LATENCY_INFO(apple80211_low_latency_info *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getWCL_BSS_INFO(apple80211_beacon_msg *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getWCL_TRAFFIC_COUNTERS(apple80211_wcl_traffic_counters *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getWCL_GET_TX_BLANKING_STATUS(unsigned int *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getHE_COUNTERS(apple80211_he_counters_ctl *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getWCL_CHANNELS_INFO(apple80211ChannelInfo *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getRSN_XE(apple80211_rsn_xe_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getSIB_COEX_STATUS(apple80211_sib_coex_status *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getWIFI_BT_5G_POLICY(apple80211_wifi_bt_5g_policy_t *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getWCL_EXTENDED_BSS_INFO(apple80211_extended_bss_info *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getWCL_LOW_LATENCY_INFO_STATS(apple80211_wcl_low_latency_stats *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getWCL_BGSCAN_CACHE_RESULT(apple80211_bgscan_cached_network_data_list *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getWCL_WNM_OFFLOAD(apple80211_wcl_wnm_offload_t *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getWIFI_NOISE_PER_ANT(apple80211_noise_per_ant_t *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getFW_CLOCK_INFO(apple80211_fw_clock_info *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getTIMESYNC_STATS(apple80211_timesync_stats *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn getSYSTEM_SLEEP_CONFIG(apple80211_system_sleep_config *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setCIPHER_KEY(apple80211_key *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setCHANNEL(apple80211_channel_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setPOWERSAVE(apple80211_powersave_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setTXPOWER(apple80211_txpower_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setRATE(apple80211_rate_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setIBSS_MODE(apple80211_network_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setAP_MODE(apple80211_apmode_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setIE(apple80211_ie_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWOW_TEST(apple80211_wow_test_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setCLEAR_PMKSA_CACHE(void *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setVIRTUAL_IF_CREATE(apple80211_virt_if_create_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setHT_CAPABILITY(apple80211_ht_capability *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setOFFLOAD_ARP(apple80211_offload_arp_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setOFFLOAD_NDP(apple80211_offload_ndp_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setGAS_REQ(apple80211_gas_query_t *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setVHT_CAPABILITY(apple80211_vht_capability *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setROAM_PROFILE(apple80211_roam_profile_all_bands *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setDBG_GUARD_TIME_PARAMS(apple80211_dbg_guard_time_params *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setLEAKY_AP_STATS_MODE(apple80211_leaky_ap_setting *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setPRIVATE_MAC(apple80211_private_mac_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setRESET_CHIP(apple80211_reset_command *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setCRASH(apple80211_crash_command *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setRANGING_ENABLE(apple80211_ranging_enable_request_t *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setRANGING_START(apple80211_ranging_start_request_t *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setRANGING_AUTHENTICATE(apple80211_ranging_authenticate_request_t *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setTKO_PARAMS(apple80211_tko_params *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setBTCOEX_PROFILE(apple80211_btcoex_profile *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setBTCOEX_PROFILE_ACTIVE(apple80211_btcoex_profile_active_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setTHERMAL_INDEX(apple80211_thermal_index_t *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setBTCOEX_2G_CHAIN_DISABLE(apple80211_btcoex_2g_chain_disable *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setPOWER_BUDGET(apple80211_power_budget_t *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setOFFLOAD_TCPKA_ENABLE(apple80211_offload_tcpka_enable_t *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setLQM_CONFIG(apple80211_lqm_config_t *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setDYNAMIC_RSSI_WINDOW_CONFIG(apple80211_dynamic_rssi_window_config *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setUSB_HOST_NOTIFICATION(apple80211_usb_host_notification_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setHP2P_CTRL(apple80211_hp2p_ctrl *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setBSS_BLACKLIST(bss_blacklist *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setSET_PROPERTY(apple80211_set_property_unserialized_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setROAM_CACHE_UPDATE(apple80211_roam_cache_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setPM_MODE(apple80211_pm_mode *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setSET_WIFI_ASSERTION_STATE(apple80211_wifi_assertion_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setREALTIME_QOS_MSCS(apple80211_state_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setSENSING_ENABLE(apple80211_sensing_enable_t *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setSENSING_DISABLE(apple80211_sensing_disable_t *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn set6G_MODE(apple80211_6G_mode *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_LEAVE_NETWORK(apple80211_leave_network *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_REASSOC(apple80211_reassoc *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_SET_ROAM_LOCK(apple80211_set_roam_lock *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_LEGACY_ROAM_PROFILE_CONFIG(apple80211_legacy_roam_profile_config *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_ROAM_PROFILE_CONFIG(apple80211_roam_profile_config *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_ROAM_USER_CACHE(apple80211_user_roam_cache *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_SCAN_ABORT(void *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_REAL_TIME_MODE(apple80211_wcl_real_time_mode *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_ARP_MODE(apple80211_wcl_arp_mode *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_JOIN_ABORT(void *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_TRIGGER_CC(triggerCC *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_SCAN_REQ(apple80211ScanRequest *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_ASSOCIATE(apple80211AssocCandidates *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_QOS_PARAMS(apple80211_wcl_qos_params *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_LINK_UP_DONE(void *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_SET_SCAN_HOME_AWAY_TIME(scanHomeAndAwayTime *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setVOICE_IND_STATE(apple80211_voice_ind_state *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_LINK_STATE_UPDATE(apple80211_wcl_update_link_state *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setRSN_XE(apple80211_rsn_xe_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWIFI_BT_5G_POLICY(apple80211_wifi_bt_5g_policy_t *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_ULOFDMA_STATE(apple80211_wcl_ulofdma_state *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_ACTION_FRAME(apple80211_wcl_action_frame *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setGAS_ABORT(void *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setOS_FEATURE_FLAGS(apple80211_feature_flags *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setDHCP_RENEWAL_DATA(apple80211_dhcp_renewal_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setBATTERY_POWERSAVE_CONFIG(apple80211_battery_ps_config *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setMIMO_CONFIG(apple80211_mimo_config *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_CONFIG_BG_MOTIONPROFILE(apple80211_bg_motion_profile *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_CONFIG_BG_NETWORK(apple80211_bg_network *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_CONFIG_BGSCAN(apple80211_bg_scan *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_CONFIG_BG_PARAMS(apple80211_bg_params *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setPOWER_PROFILE(apple80211_power_profile *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setHEARTBEAT(void *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setINTERFACE_SETTING(apple80211_interface_setting *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setBYPASS_TX_POWER_CAP(apple80211_bypass_tx_power_cap *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setFACETIME_WIFICALLING_PARAMS(apple80211_facetime_wificalling_params *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setIPV4_PARAMS(apple80211_ipv4_params *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_WNM_OPS(apple80211_wcl_wnm_config_t *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_WNM_OFFLOAD(apple80211_wcl_wnm_offload_t *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_LIMITED_AGGREGATION(apple80211_limited_aggregation_config *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_BCN_MUTE_CONFIG(apple80211_bcn_mute_config *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setEAP_FILTER_CONFIG(apple80211_eap_filter_config *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWOW_LOW_POWER_MODE(apple80211_wow_low_power_mode *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setDUAL_POWER_MODE(apple80211_dual_power_mode_params *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_UPDATE_FAST_LANE(apple80211_fastlane *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_ASSOCIATED_SLEEP(apple80211_associated_sleep_config *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setCONGESTION_CTRL_IND(apple80211_congestion_control_indication *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setSTAND_ALONE_MODE_STATE(apple80211_standalone_state *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setIPV6_PARAMS(apple80211_ipv6_params *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setINFRA_ENUMERATED(apple80211_infra_enumerated *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setLMTPC_CONFIG(apple80211_lmtpc_config *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setTRAFFIC_ENG_PARAMS(apple80211_traffic_eng_params *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setLE_SCAN_PARAM(apple80211_le_scan_params *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setTIMESYNC_GPIO(apple80211_timesync_gpio *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setHOST_CLOCK_INFO(apple80211_host_clock_info *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setFW_CLOCK_SOURCE(apple80211_fw_clock_source *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setTIMESYNC_TX_POLICY(apple80211_timesync_tx_policy *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setTIMESYNC_RX_POLICY(apple80211_timesync_rx_policy *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setTIMESTAMPING_EN(apple80211_timestamping_en *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setWCL_SOI_CONFIG(appl80211_sleep_on_inactivity_config *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setMWS_TIME_SHARING_WIFI_ENH(apple80211_mws_time_sharing *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setMWS_WIFI_TYPE_7_BITMAP_WIFI_ENH(apple80211_mws_wifi_channel_bitmap *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setMWS_COEX_BITMAP_WIFI_ENH(apple80211_mws_wifi_channel_bitmap *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setMWS_DISABLE_OCL_BITMAP_WIFI_ENH(apple80211_mws_wifi_channel_bitmap *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setMWS_RFEM_CONFIG_WIFI_ENH(apple80211_mws_rfem_config *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setMWS_ASSOC_PROTECTION_BITMAP_WIFI_ENH(apple80211_mws_wifi_channel_bitmap *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setMWS_SCAN_FREQ_WIFI_ENH(apple80211_mws_scan_freq *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setMWS_SCAN_FREQ_MODE_WIFI_ENH(apple80211_mws_scan_freq_mode *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setMWS_CONDITION_ID_BITMAP_WIFI_ENH(apple80211_mws_condition_id_config *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setMWS_ANTENNA_SELECTION_WIFI_ENH(apple80211_mws_antenna_selection *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setNDD_REQ(apple80211_ndd_data *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setDBRG_ENTROPY(apple80211_drbg_entropy *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setSDB_ENABLE(apple80211_sdb_enable *) APPLE_KEXT_OVERRIDE;
    virtual IOReturn setMWS_ACCESSORY_POWER_LIMIT_WIFI_ENH(apple80211_mws_accessory_power_limit *) APPLE_KEXT_OVERRIDE;
};

#endif /* RTL8822CSkywalkInterface_hpp */
