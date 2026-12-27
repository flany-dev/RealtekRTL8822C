#!/usr/bin/env python3
"""Check the bounded join-completion contract against a pinned FILESET."""
import argparse
from pathlib import Path
import re
import struct
import subprocess
import sys
from check_skywalk_vtable import add_kc_arguments, native_from_args, require


def check_bss_info_24h32(native, body, root):
    """exact 24H32 contract of the internal WCL_BSS_INFO (0x1b1) GET."""
    def has(symbol, patterns):
        data = body(symbol)
        for pattern in patterns:
            require(bytes.fromhex(pattern) in data, f"station ABI operand mismatch {symbol}: {pattern}")

    def protocol_load(name):
        prefix = f"{len(name)}{name}E"
        indices = [i for i, key in enumerate(native.expected) if key.startswith(prefix)]
        require(len(indices) == 1, "missing or ambiguous IOUC selector: " + name)
        return "488b80" + struct.pack("<I", indices[0] * 8).hex()

    has("__Z25apple80211getCOUNTRY_CODEP23IO80211SkywalkInterfaceP28apple80211_country_code_data",
        ["be33000000", "488b89e80c0000"])
    has("__ZN16AppleBCMWLANCore15getCOUNTRY_CODEEP23IO80211SkywalkInterfaceP28apple80211_country_code_data",
        ["884206", "66894a04"])
    has("__Z25apple80211setCOUNTRY_CODEP23IO80211SkywalkInterfaceP28apple80211_country_code_data",
        ["be33000000", "488b89f00c0000"])
    has("__ZN16AppleBCMWLANCore29handleCountryCodeChangedEventEP14wl_event_msg_t",
        ["ba0b000000", "41b901000000"])
    has("__ZN16AppleBCMWLANCore7getRATEEP20apple80211_rate_data", ["894308"])
    has("__ZN16AppleBCMWLANCore6getMCSEP19apple80211_mcs_data", ["41894704"])
    has("__ZN16AppleBCMWLANCore10getMCS_VHTEP23apple80211_mcs_vht_data",
        ["41894e04", "41894e08", "41c7460c50000000", "41895610"])
    has("__ZN16AppleBCMWLANCore17getGUARD_INTERVALEP30apple80211_guard_interval_data", ["41c7460420030000"])
    has("__ZN16AppleBCMWLANCore17getVHT_CAPABILITYEP25apple80211_vht_capability",
        ["48894604", "89560c", "66894e10"])
    # CHANNELS_INFO copies the block starting at +0x4d08. The private
    # getter below reads the same country's fields into 8-byte WCL entries.
    has("__ZL14getChannelInfoP17IO80211ControllerP23IO80211SkywalkInterfaceP13apple80211reqb",
        ["4881f920270000", "41b820270000", "bacf000000"])
    has("__ZN16AppleBCMWLANCore16getCHANNELS_INFOEP24apple80211_channels_info",
        ["be084d0000", "ba20270000"])
    has("__ZN16WCLConfigManager15loadChannelInfoEv", ["bf860c0000", "bec1010000", "ba860c0000"])
    has("__Z30apple80211getWCL_CHANNELS_INFOP23IO80211SkywalkInterfaceP21apple80211ChannelInfo",
        ["bec1010000", protocol_load("getWCL_CHANNELS_INFO")])
    has("__ZN16AppleBCMWLANCore20getWCL_CHANNELS_INFOEP21apple80211ChannelInfo",
        ["668986800c0000", "668983820c0000", "888b840c0000", "8883850c0000", "66428904fb", "42884cfb06",
         "0fb780104d0000", "0fb780144d0000", "420fb7b478164d0000", "428a8c3836500000"])
    has("__ZN22WCLDeviceConfiguration19setValidChannelInfoEv", ["664183bd840c000000", "450fb764dd04"])
    has("__Z25ChanSpecGetPrimaryChannel18AppleChannelSpec_t", ["c1e90b", "83e107", "c1ef06", "83e71c"])
    # Native GET/SET operand checks for the bounded station handlers.
    has("__ZN16AppleBCMWLANCore19getCOUNTRY_CHANNELSEP31apple80211_country_channel_data",
        ["410fb74708", "418a470a", "418907", "41894704", "4983c70c", "bac0120000"])
    has("__ZN16AppleBCMWLANCore24getHW_SUPPORTED_CHANNELSEP27apple80211_sup_channel_data",
        ["66c786d01200000100", "c786c8120000ffffffff"])
    has("__ZN16AppleBCMWLANCore30setWCL_SET_SCAN_HOME_AWAY_TIMEEP19scanHomeAndAwayTime", ["8b36"])
    has("__ZN16AppleBCMWLANCore21setWCL_REAL_TIME_MODEEP29apple80211_wcl_real_time_mode", ["803e00"])
    has("__ZN16AppleBCMWLANCore12setPOWERSAVEEP25apple80211_powersave_data", ["8b4e04", "83f901"])
    has("__ZN23AppleBCMWLANJoinAdapter21handleSupplicantEventEP14wl_event_msg_t",
        ["66c78180020000f603", "81caed030000", "66899182020000"])
    has("__ZN14WCLJoinRequest18populateJoinStatusER22apple80211_join_status",
        ["0fb74808", "894b0c", "894b08", "0fb7400a", "8983c8010000"])
    # Validate the consumer of the overall status, including its actual
    # jump table entry for supplicant_timeout (1014 -> association result 22).
    result = body("__ZN17IO80211Controller19getASSOCIATE_RESULTEP23IO80211SkywalkInterfaceP28apple80211_assoc_result_data")
    branch = result.find(bytes.fromhex("8d8818fcffff83f910"))
    require(branch >= 0, "missing native 1000..1016 join status dispatch")
    lea = result.find(bytes.fromhex("488d05"), branch, branch + 32)
    require(lea >= 0 and result[lea+7:lea+11] == bytes.fromhex("48630c88"), "join status table load changed")
    table = lea + 7 + struct.unpack_from('<i', result, lea + 3)[0]
    require(0 <= table <= len(result) - 17*4, "join status table out of bounds")
    entry = table + struct.unpack_from('<i', result, table + 14*4)[0]
    require(entry >= 0 and result[entry:entry+7] == bytes.fromhex("c7430416000000"),
            "native supplicant failure mapping changed")

    # WCL copies an inline 0x94-byte apple80211_key to +0x40 and the
    # selected RSN IE to +0xd6. Native setKey reads cipher/length/bytes
    # at key +8/+4/+16. No pointers are retained by the station.
    has("__ZN14WCLJoinRequest23fillAssocCandidatesListEP25apple80211AssocCandidates29apple80211_battery_save_modesR14wnmStateInfo_tb",
        ["498d7e40", "ba94000000", "66418986d4000000", "498dbed6000000"])
    has("__ZN23AppleBCMWLANJoinAdapter11performJoinEP25apple80211AssocCandidates",
        ["4c8d7b40", "8b4348"])
    has("__ZN23AppleBCMWLANJoinAdapter6setKeyEP14apple80211_keybPht",
        ["458b7708", "458b6704", "4983c710"])
    has("__ZN13WCLNetManager9updateBssEbbbR30apple80211_bssid_change_reason", [
        "bf40080000",    # mov edi, 0x840 (output allocation)
        "beb1010000",    # mov esi, 0x1b1 (WCL_BSS_INFO)
        "488d7b29",      # lea rdi, [rbx+0x29] (BSSID checked after the query)
        "488d5340",      # lea rdx, [rbx+0x40] (IE start)
    ])
    getter = "__Z25apple80211getWCL_BSS_INFOP23IO80211SkywalkInterfaceP21apple80211_beacon_msg"
    has(getter, ["beb1010000", protocol_load("getWCL_BSS_INFO")])  # 0x1b1, then vptr+0x1040
    route = "__Z23apple80211RouteInternaljiP23IO80211SkywalkInterfacePv"
    has(route, ["81ffc96928c0"])                    # cmp edi, 0xc02869c9 (internal GET)
    table_symbol = "__ZL24gInternalGetHandlerTable"
    owners = native.owners.get(table_symbol, [])
    require(len(owners) == 1, "ambiguous/missing internal GET table")
    image = owners[0]
    target = native.decode(struct.unpack_from(
        "<Q", image.data, image.filepos(image.defined[table_symbol] + (0x1b1 - 1) * 8, 8))[0])
    require(getter in native.names_at.get(target, set()), "internal GET 0x1b1 handler mismatch")
    require(route in image.external, "apple80211RouteInternal is not an external symbol")
    source = (root / "src/RTL8822CSkywalk.cpp").read_text()
    require("apple80211RouteInternal(0xc02869c9, 0x1b1, _mySkywalkIf, output)" in source,
            "driver no longer issues the audited internal 0x1b1 GET")
    require("static_assert(sizeof(RtwRxScanResult24G720) == 0x840" in
            (root / "include/RtwRxScanResult24G720.hpp").read_text(), "BSS output size changed")

    # 24H32 WCL_EXTENDED_BSS_INFO (0x1cc) and WCL_TRAFFIC_COUNTERS (0x1b2) GET contracts.
    has("__ZN13WCLNetManager13setCurrentBSSEP12WCLBSSBeaconbR30apple80211_bssid_change_reason", [
        "bfe0010000",    # mov edi, 0x1e0 (extended BSS info size)
        "becc010000",    # mov esi, 0x1cc (WCL_EXTENDED_BSS_INFO)
        "babc000000",    # mov edx, 0xbc (rateset/preamble prefix)
        "498db6dd000000",  # extended BSS RSN starts at +0xdd
        "ba01010000",    # mov edx, 0x101 (RSN IE buffer)
    ])
    has("__ZN13WCLNetManager6linkUpEPv", [
        "beb2010000",    # mov esi, 0x1b2 (WCL_TRAFFIC_COUNTERS)
    ])
    ext_getter = "__Z34apple80211getWCL_EXTENDED_BSS_INFOP23IO80211SkywalkInterfaceP28apple80211_extended_bss_info"
    has(ext_getter, ["becc010000", protocol_load("getWCL_EXTENDED_BSS_INFO")])  # 0x1cc, vptr+0x1080
    ext_target = native.decode(struct.unpack_from(
        "<Q", image.data, image.filepos(image.defined[table_symbol] + (0x1cc - 1) * 8, 8))[0])
    require(ext_getter in native.names_at.get(ext_target, set()), "internal GET 0x1cc handler mismatch")

    traffic_getter = "__Z33apple80211getWCL_TRAFFIC_COUNTERSP23IO80211SkywalkInterfaceP31apple80211_wcl_traffic_counters"
    has(traffic_getter, ["beb2010000", protocol_load("getWCL_TRAFFIC_COUNTERS")])  # 0x1b2, vptr+0x1048
    traffic_target = native.decode(struct.unpack_from(
        "<Q", image.data, image.filepos(image.defined[table_symbol] + (0x1b2 - 1) * 8, 8))[0])
    require(traffic_getter in native.names_at.get(traffic_target, set()), "internal GET 0x1b2 handler mismatch")

    has("__ZN16AppleBCMWLANCore23getWCL_TRAFFIC_COUNTERSEP31apple80211_wcl_traffic_counters", [
        "498b471849034710",            # TX VI and VO
        "488903",                      # TX VI + VO at offset 0
        "488b81302a0000480381282a0000", # RX VI and VO
        "48894308",                    # RX VI + VO
        "48894b10",                    # all TX
        "48895318",                    # all RX
        "48894330",                    # timestampNS
    ])
    has("__Z28mapBcomRatesetToAppleRatesetP24apple80211_rate_set_dataP10wl_rateset", [
        "66894704",      # mov word ptr [rdi + 0x4], ax (num_rates)
        "8957fc",        # mov dword ptr [rdi - 0x4], edx (rateMbps at +0x0c)
        "8917",          # mov dword ptr [rdi], edx (flags at +0x10)
    ])
    require("apple80211RouteInternal(0xc02869c9, 0x1cc, _mySkywalkIf," in source,
            "driver no longer issues the audited internal 0x1cc GET")
    require("apple80211RouteInternal(0xc02869c9, 0x1b2, _mySkywalkIf," in source,
            "driver no longer issues the audited internal 0x1b2 GET")

    # 24H32 Gate 1 link-up (0xd8), SET handlers (0x1a9/0x1c6/0x1f6), and peer manager exports.
    join_header = (root / "include/RtwJoinCompletion24G720.hpp").read_text()
    link_vals = re.findall(r"^constexpr uint32_t kWCLDriverLinkStatusInd24H32 = (0x[0-9a-f]+);$", join_header, re.M)
    require(len(link_vals) == 1, "missing literal kWCLDriverLinkStatusInd24H32")
    link_code = int(link_vals[0], 0)
    config = image.defined["__ZL28gCONFIG_MANAGERCallBackArray"]
    config_end = min(v for v in image.defined.values() if v > config)
    callback = "__ZN16WCLConfigManager18countryCodeChangedER20bulletinBoardMessage"
    matches = []
    for addr in range(config, config_end - 23, 24):
        key, target, adj = struct.unpack_from("<QQQ", image.data, image.filepos(addr, 24))
        if callback in native.names_at.get(native.decode(target), set()):
            matches.append((key, adj))
    require(matches == [(0xe00002, 0)] and "kWCLDriverCountryChanged = 0xe0;" in
            (root / "include/RtwWlanTypes.hpp").read_text(), "country reload event mismatch")
    nm_sym = "__ZL25gNET_MANAGERCallBackArray"
    nm_addr = image.defined[nm_sym]
    nm_end = min(v for v in image.defined.values() if v > nm_addr)
    nm_matches = []
    for off in range(0, nm_end - nm_addr, 24):
        key, target, adj = struct.unpack_from("<QQQ", image.data, image.filepos(nm_addr + off, 24))
        if "__ZN13WCLNetManager13linkStatusIndER20bulletinBoardMessage" in native.names_at.get(native.decode(target), set()):
            nm_matches.append((key, adj))
    require(nm_matches == [((link_code << 16) | 2, 0)], "callback mismatch kWCLDriverLinkStatusInd24H32")

    has("__ZN13WCLNetManager13linkStatusIndER20bulletinBoardMessage", [
        "807a0600",      # cmp byte ptr [rdx + 0x6], 0 (link up flag)
    ])
    has("__ZN22AppleBCMWLANNetAdapter10handleLinkEP14wl_event_msg_t", [
        "41b80c000000",  # mov r8d, 0xc (RtwJoinLinkStatus24H32 payload size)
        "bad8000000",    # mov edx, 0xd8 (kWCLDriverLinkStatusInd24H32)
    ])
    has("__ZN13WCLNetManager12leaveNetworkEPv", [
        "bea9010000",    # mov esi, 0x1a9 (WCL_LEAVE_NETWORK)
    ])

    set_table_sym = "__ZL24gInternalSetHandlerTable"
    set_specs = [
        (0x1a9, "__Z30apple80211setWCL_LEAVE_NETWORKP23IO80211SkywalkInterfaceP24apple80211_leave_network",
         ["bea9010000", protocol_load("setWCL_LEAVE_NETWORK")]),  # 0x1a9, vptr+0x1228
        (0x1c6, "__Z34apple80211setWCL_LINK_STATE_UPDATEP23IO80211SkywalkInterfaceP32apple80211_wcl_update_link_state",
         ["bec6010000", protocol_load("setWCL_LINK_STATE_UPDATE")]),  # 0x1c6, vptr+0x12b0
        (0x1f6, "__Z33apple80211setWCL_UPDATE_FAST_LANEP23IO80211SkywalkInterfaceP19apple80211_fastlane",
         ["bef6010000", protocol_load("setWCL_UPDATE_FAST_LANE")]),  # 0x1f6, vptr+0x1388
    ]
    for code, setter_sym, patterns in set_specs:
        has(setter_sym, patterns)
        target = native.decode(struct.unpack_from(
            "<Q", image.data, image.filepos(image.defined[set_table_sym] + (code - 1) * 8, 8))[0])
        require(setter_sym in native.names_at.get(target, set()), f"internal SET {hex(code)} handler mismatch")

    for exported_sym in (
        "__ZN25IOSkywalkNetworkInterface18setFastlaneCapableEb",
        "__ZN21IO80211InfraInterface19setCurrentApAddressEP10ether_addr",
        "__ZN21IO80211InfraInterface12setLinkStateE16IO80211LinkStatejbj",
        "__ZN23IO80211SkywalkInterface14getPeerManagerEv",
        "__ZN18IO80211PeerManager7addPeerEPh",
        "__ZN18IO80211PeerManager10removePeerEPh",
        "__ZN18IO80211PeerManager14removeAllPeersEv",
        "__ZNK15IOSkywalkPacket21getDataVirtualAddressEv",
        "__ZN15IOSkywalkPacket16prepareWithQueueEP20IOSkywalkPacketQueuejj",
        "__ZNK15IOSkywalkPacket13getDataOffsetEv",
        "__ZNK15IOSkywalkPacket13getDataLengthEv",
        "__ZN15IOSkywalkPacket22setDataOffsetAndLengthEtj",
        "__ZN22IOSkywalkNetworkPacket19setLinkHeaderLengthEh",
        "__ZN25IOSkywalkPacketBufferPool14allocatePacketEPP15IOSkywalkPacketj",
        "__ZN25IOSkywalkPacketBufferPool16deallocatePacketEP15IOSkywalkPacket",
        "__ZN26IOSkywalkRxCompletionQueue14enqueuePacketsEPKP15IOSkywalkPacketjj",
        "__ZN26IOSkywalkTxCompletionQueue8withPoolEP25IOSkywalkPacketBufferPooljjP8OSObjectPFjS3_PS_PP15IOSkywalkPacketjPvES8_j",
        "__ZN26IOSkywalkTxCompletionQueue14enqueuePacketsEPKP15IOSkywalkPacketjj",
        "__ZN26IOSkywalkTxSubmissionQueue14requestDequeueEPvj",
    ):
        require(any(exported_sym in im.external for im in native.images),
                f"required Gate 1/2 BootKC symbol is not exported: {exported_sym}")

    # 24H32 completion array validates count/capacity and attachment before taking ownership.
    has("__ZN26IOSkywalkTxCompletionQueue14enqueuePacketsEPKP15IOSkywalkPacketjj",
        ["3997ac0000007663", "48837b30007468", "807b2801753d"])
    has("__ZN26IOSkywalkTxCompletionQueue15completePacketsEPP15IOSkywalkPacketj",
        ["ff9040010000", "ff9098010000", "ff9048010000"])
    has("__ZN20IOSkywalkPacketQueue14notifySrcQueueEbPS_j", ["ff9038020000", "4401b3c4000000"])
    has("__ZN26IOSkywalkTxSubmissionQueue14requestDequeueEPvj", ["f6c201752d", "ff8348010000"])
    from target_abi import post_office_contract, function
    post_office_contract(native)
    # Decode the audited direct calls at instruction boundaries. A rel32 changes
    # when either image moves, even if the two operations are identical.
    direct = {
        "__ZN26IOSkywalkTxCompletionQueue14enqueuePacketsEPKP15IOSkywalkPacketjj": {
            0x8b: "__ZN26IOSkywalkTxCompletionQueue15completePacketsEPP15IOSkywalkPacketj"},
        "__ZN26IOSkywalkTxCompletionQueue15completePacketsEPP15IOSkywalkPacketj": {
            0x60: "__ZN20IOSkywalkPacketQueue14notifySrcQueueEbPS_j",
            0xcc: "__ZN20IOSkywalkPacketQueue14notifySrcQueueEbPS_j"},
        "__ZN26IOSkywalkTxSubmissionQueue14requestDequeueEPvj": {
            0x57: "__ZN13IOEventSource19signalWorkAvailableEv"},
    }
    for caller, calls in direct.items():
        _, start, data = function(native, caller)
        for pos, callee in calls.items():
            require(data[pos:pos+1] == b"\xe8", f"missing direct call in {caller} at {pos:#x}")
            dest = start + pos + 5 + struct.unpack_from("<i", data, pos + 1)[0]
            require(callee in native.names_at.get(dest, ()), f"{caller} no longer calls {callee}")
    has("__ZN16AppleBCMWLANCore7getRSSIEP20apple80211_rssi_data",
        ["4989472c", "498d770c", "4189471c", "41c7470401000000"])
    has("__ZN16AppleBCMWLANCore16getHT_CAPABILITYEP24apple80211_ht_capability",
        ["48894b04", "89431c"])
    table = "__ZTV16IO80211WorkQueue"
    wlan = native.owners[table][0]
    for slot, method in ((0x138, "__ZNK10IOWorkLoop6inGateEv"),
                         (0x140, "__ZN10IOWorkLoop14addEventSourceEP13IOEventSource"),
                         (0x148, "__ZN10IOWorkLoop17removeEventSourceEP13IOEventSource")):
        target = native.decode(wlan.word(wlan.defined[table] + 16 + slot))
        require(method in native.names_at.get(target, set()), "WLAN timer gate method mismatch: " + method)

    # verify getDataVirtualAddress calls getMemorySegmentOffset (not getDataOffset).
    gdva = body("__ZNK15IOSkywalkPacket21getDataVirtualAddressEv")
    gmso = native.decode(next(im.defined["__ZNK21IOSkywalkPacketBuffer22getMemorySegmentOffsetEv"]
                              for im in native.images
                              if "__ZNK21IOSkywalkPacketBuffer22getMemorySegmentOffsetEv" in im.defined))
    gdo = native.decode(next(im.defined["__ZNK21IOSkywalkPacketBuffer13getDataOffsetEv"]
                             for im in native.images
                             if "__ZNK21IOSkywalkPacketBuffer13getDataOffsetEv" in im.defined))
    gdva_addr = next(im.defined["__ZNK15IOSkywalkPacket21getDataVirtualAddressEv"]
                     for im in native.images
                     if "__ZNK15IOSkywalkPacket21getDataVirtualAddressEv" in im.defined)
    rel_calls = [gdva_addr + i + 5 + struct.unpack_from("<i", gdva, i + 1)[0]
                 for i in range(len(gdva) - 5) if gdva[i] == 0xE8]
    require(gmso in rel_calls and gdo not in rel_calls,
            "IOSkywalkPacket::getDataVirtualAddress does not match getMemorySegmentOffset contract")

    # verify prepareWithQueue populates buffers via acquireWithBufletHandle + _kern_packet_get_next_buflet.
    pwq = body("__ZN15IOSkywalkPacket16prepareWithQueueEP20IOSkywalkPacketQueuejj")
    pwq_addr = next(im.defined["__ZN15IOSkywalkPacket16prepareWithQueueEP20IOSkywalkPacketQueuejj"]
                    for im in native.images
                    if "__ZN15IOSkywalkPacket16prepareWithQueueEP20IOSkywalkPacketQueuejj" in im.defined)
    acq_buflet = native.decode(next(im.defined["__ZN21IOSkywalkPacketBuffer23acquireWithBufletHandleEP13__kern_buflet"]
                                    for im in native.images
                                    if "__ZN21IOSkywalkPacketBuffer23acquireWithBufletHandleEP13__kern_buflet" in im.defined))
    pwq_calls = [pwq_addr + i + 5 + struct.unpack_from("<i", pwq, i + 1)[0]
                 for i in range(len(pwq) - 5) if pwq[i] == 0xE8]
    next_buflet_targets = [c for c in pwq_calls if "_kern_packet_get_next_buflet" in native.names_at.get(c, set())]
    require(acq_buflet in pwq_calls and len(next_buflet_targets) == 1,
            "IOSkywalkPacket::prepareWithQueue does not match buflet attachment contract")

    require("static_assert(sizeof(RtwJoinLinkStatus24H32) == 0x0c" in join_header,
            "link status payload size changed")
    require("static_assert(sizeof(RtwJoinSuccess24H32) == 0xa4" in join_header,
            "join success payload size changed")
    print(f"Join completion ABI {native.build}: WCL_BSS_INFO (0x1b1), WCL_EXTENDED_BSS_INFO (0x1cc), "
          "WCL_TRAFFIC_COUNTERS (0x1b2), 0xd8 link-up, 0x1a9/0x1c6/0x1f6 SET handlers and peer exports match.")


def check(native, *, full=None):
    root = Path(__file__).resolve().parents[1]
    header = (root / "include/RtwJoinCompletion24G720.hpp").read_text()
    symbol = "__ZL26gJOIN_MANAGERCallBackArray"
    owners = native.owners.get(symbol, [])
    require(len(owners) == 1, "ambiguous/missing native join callback array")
    owner = owners[0]
    base = owner.filepos(owner.defined[symbol], 18 * 24)
    callbacks = []
    for index in range(18):
        key, target, adjustment = struct.unpack_from("<QQQ", owner.data, base + index * 24)
        callbacks.append((key, native.decode(target), adjustment))
    for constant, handler in {
        "kWCLDriverAuthAssocComplete24G720": "__ZN14WCLJoinManager29authAssocCompleteEventHandlerER20bulletinBoardMessage",
        "kWCLDriverConnectComplete24G720": "__ZN14WCLJoinManager27connectCompleteEventHandlerER20bulletinBoardMessage",
        "kWCLDriverJoinAbort24G720": "__ZN14WCLJoinManager16joinAbortHandlerER20bulletinBoardMessage",
    }.items():
        values = re.findall(rf"^constexpr uint32_t {constant} = (0x[0-9a-f]+);$", header, re.M)
        require(len(values) == 1, "missing literal " + constant)
        code = int(values[0], 0)
        matches = [(key, adjustment) for key, target, adjustment in callbacks
                   if handler in native.names_at.get(target, set())]
        require(matches == [((code << 16) | 2, 0)], "callback mismatch " + constant)

    context = owner.defined["__ZL23gfsmJOIN_MANAGERcontext"]
    expected = {(1, 5): (4, 6), (2, 5): (4, 6), (4, 6): (0, 7),
                (5, 3): (5, 4), (6, 3): (0, 4)}
    for (state, event), transition in expected.items():
        offset = owner.filepos(context + (state * 14 + event) * 2, 2)
        require(struct.unpack_from("<BB", owner.data, offset) == transition,
                f"join FSM mismatch state={state} event={event}")
    actions = {
        4: "__ZN14WCLJoinManager23handleJoinAbortCompleteEPv",
        6: "__ZN14WCLJoinManager25handleJoinConnectCompleteEPv",
        7: "__ZN14WCLJoinManager18handleJoinCompleteEPv",
    }
    for action, target_name in actions.items():
        offset = owner.filepos(context + 0xc8 + action * 16, 16)
        target, adjustment = struct.unpack_from("<QQ", owner.data, offset)
        require(adjustment == 0 and target_name in native.names_at.get(native.decode(target), set()),
                "join action mismatch " + target_name)

    def body(symbol):
        choices = native.owners.get(symbol, [])
        require(len(choices) == 1, "missing/ambiguous function " + symbol)
        image = choices[0]
        start = image.defined[symbol]
        end = min(value for value in image.defined.values() if value > start)
        offset = image.filepos(start, end - start)
        return image.data[offset:offset + end - start]

    # Instruction bytes from the recorded exact-build disassembly. These are
    # operand checks, not a claim about unaudited success-path transitive calls.
    checks = {
        "__ZN14WCLJoinManager29authAssocCompleteEventHandlerER20bulletinBoardMessage": [
            # The 24G720 compiler uses the sign-extended imm8 encoding here
            # (cmp qword [rbx+8], 0x1c), unlike the connect path below.
            "48837b081c",  # cmp qword [rbx+8], 0x1c
        ],
        "__ZN14WCLJoinManager27connectCompleteEventHandlerER20bulletinBoardMessage": [
            "48817b08a4000000",  # cmp qword [rbx+8], 0xa4
        ],
        "__ZN14WCLJoinRequest26updateConnectCompleteEventEP36apple80211_connection_complete_event": [
            "488b560c",          # mov rdx, [rsi+0xc] (first status/reason)
            "0fb70e",            # movzx ecx, word [rsi] (overall IEEE status)
            "0fb74e02",          # movzx ecx, word [rsi+2]
        ],
        "__ZN14WCLJoinManager15notifyAssocDoneEv": [
            "c70202000900",      # native bulletin 0x90002
            "48c74208cc010000",  # native join-status length 0x1cc
        ],
        "__ZN11IO80211Glue22receiveMessageInternalER17CommonGlueMessage": [
            "4c8b4608",          # r8 = input length
            "488b4e10",          # rcx = payload when length != 0
        ],
    }
    for symbol, patterns in checks.items():
        data = body(symbol)
        for pattern in patterns:
            require(bytes.fromhex(pattern) in data, "native operand mismatch " + symbol + ": " + pattern)
    require("uint8_t bytes[0x1c]" in header, "authentication/association payload size changed")
    require("uint8_t bytes[0xa4]" in header, "connection payload size changed")
    require("bytes[2] = 0xff" in header and "bytes[3] = 0xff" in header,
            "authentication/association internal sentinel changed")
    require("bytes[4] = 1" in header and "memcpy(bytes + 5, bssid, 6)" in header,
            "authentication/association BSSID/update layout changed")

    if full is None:
        full = native.build == "24H32"  # Historical pinned-KC audit entry point.
    if full:
        check_bss_info_24h32(native, body, root)
    print(f"Join completion ABI {native.build}: auth/assoc and connect/abort callback keys, "
          "FSM transitions, payload fields and native 0x09/0x1cc route match.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    add_kc_arguments(parser)
    try:
        check(native_from_args(parser.parse_args()))
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print("Join completion ABI check failed: " + str(error), file=sys.stderr)
        sys.exit(1)
