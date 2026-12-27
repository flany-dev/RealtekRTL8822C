// SPDX-License-Identifier: BSD-3-Clause
// RTL8822C CAM programming derived from rtw88 sec.c, copyright (c) 2018-2019 Realtek Corporation.
#include "RtwFaultReporter.hpp"
#include "RTL8822CSkywalk.hpp"
#include "RTL8822CSkywalkInterface.hpp"
#include "IO80211SkywalkABI24G720.hpp"
#include "IO80211FaultReporter.hpp"
#include "RtwChannel20.hpp"
#include "RtwOpenJoin.hpp"
#include "RtwJoinCompletion24G720.hpp"
#include "RtwStationMac.hpp"
#include "power_seq.h"
#include "rtw8822c_fw.h"
#ifndef MASKDWORD
#define MASKDWORD 0xffffffffU
#endif
#ifndef GENMASK
#define GENMASK(h, l) (((1U << ((h) - (l) + 1U)) - 1U) << (l))
#endif
#include "rtw8822c_tables.h"

#include <IOKit/IOLib.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODMACommand.h>
#include <IOKit/IOMapper.h>
#include <IOKit/network/IONetworkInterface.h>
#include <IOKit/pci/IOPCIDevice.h>
#include <IOKit/IOEventSource.h>
#include <IOKit/IOInterruptEventSource.h>
#include <IOKit/IOTimerEventSource.h>
#include "RtwWlanTypes.hpp"
#include <IOKit/network/IONetworkMedium.h>
#include <kern/clock.h>
#include <libkern/crypto/rand.h>
#include <mach/mach_time.h>
#include "RtwBootTarget.h"
#include "RtwTargetABI.h"
extern "C" bool nativeControllerInit(IO80211Controller *, OSDictionary *)
    asm("__ZN17IO80211Controller4initEP12OSDictionary");
extern "C" void nativeControllerFree(IO80211Controller *) asm("__ZN17IO80211Controller4freeEv");

#if RTW_SKYWALK_DEBUG
extern IOReturn apple80211RouteInternal(unsigned int, int, IO80211SkywalkInterface *, void *);
#endif
extern "C" void *IO80211SkywalkInterface_getPeerManager(IO80211SkywalkInterface *)
    __asm__("__ZN23IO80211SkywalkInterface14getPeerManagerEv");
extern "C" void *IO80211PeerManager_addPeer(void *peerManager, uint8_t *addr)
    __asm__("__ZN18IO80211PeerManager7addPeerEPh");
extern "C" IOReturn IO80211PeerManager_removePeer(void *peerManager, uint8_t *addr)
    __asm__("__ZN18IO80211PeerManager10removePeerEPh");
extern "C" void IO80211PeerManager_removeAllPeers(void *peerManager)
    __asm__("__ZN18IO80211PeerManager14removeAllPeersEv");

#define super IO80211Controller

OSDefineMetaClassAndStructors(RTL8822CSkywalk, IO80211Controller)

namespace {

class RtwRxTryLock {
public:
    explicit RtwRxTryLock(IOLock *lock)
        : _lock(lock && IOLockTryLock(lock) ? lock : nullptr) {}
    ~RtwRxTryLock() { if (_lock) IOLockUnlock(_lock); }
    bool acquired() const { return _lock != nullptr; }
    RtwRxTryLock(const RtwRxTryLock &) = delete;
    RtwRxTryLock &operator=(const RtwRxTryLock &) = delete;

private:
    IOLock *_lock;
};

// Exact PoolOptions layout declared by the matching Skywalk SDK generation.
// The current runtime-confirmed layout keeps maxBuffersPerPacket at one and
// uses poolType 1 plus poolFlags 3 for the single shared no-hardware pool.
struct RtwPoolOptions24G720 {
    uint32_t packetCount;
    uint32_t bufferCount;
    uint32_t bufferSize;
    uint32_t maxBuffersPerPacket;
    uint32_t poolType;
    uint32_t poolFlags;
    uint64_t reserved;
};

static_assert(sizeof(RtwPoolOptions24G720) == 0x20, "PoolOptions ABI size mismatch");

uint32_t RtwTxAction1(OSObject *target, IOSkywalkTxSubmissionQueue *queue, uint32_t *availableBytes) {
    if (availableBytes) *availableBytes = 0;
    auto *iface = OSDynamicCast(RTL8822CSkywalkInterface, target);
    auto *driver = iface ? OSDynamicCast(RTL8822CSkywalk, static_cast<const OSMetaClassBase *>(iface->getController())) : nullptr;
    return driver ? driver->handleSkywalkTxSpace(queue, availableBytes) : 0;
}

uint32_t RtwTxSubmit(OSObject *target, IOSkywalkTxSubmissionQueue *queue,
                     const IOSkywalkPacket **packets, uint32_t count, void *refcon) {
    auto *iface = OSDynamicCast(RTL8822CSkywalkInterface, target);
    auto *driver = iface ? OSDynamicCast(RTL8822CSkywalk, static_cast<const OSMetaClassBase *>(iface->getController())) : nullptr;
    if (!driver || (refcon && driver != refcon)) return 0;
    // Native completion runs after dropping the DMA lock. Keep the controller
    // and its host-side pool alive across a concurrent stop.
    driver->retain();
    const auto accepted = driver->handleSkywalkTxSubmit(queue, packets, count);
    driver->release();
    return accepted;
}

// Completion is pushed with enqueuePackets. A pull request has no packets to supply.
uint32_t RtwTxCompletePull(OSObject *, IOSkywalkTxCompletionQueue *, IOSkywalkPacket **, uint32_t, void *) {
    return 0;
}

uint32_t RtwRxCompleteUnsupported(OSObject *, IOSkywalkRxCompletionQueue *,
                                  IOSkywalkPacket **, uint32_t, void *) {
    return 0;
}

bool RtwReadPublishedPCIValue(OSObject *property, UInt32 *value) {
    if (!property || !value) return false;

    if (OSNumber *number = OSDynamicCast(OSNumber, property)) {
        *value = number->unsigned32BitValue();
        return true;
    }

    OSData *data = OSDynamicCast(OSData, property);
    if (!data || data->getLength() != sizeof(UInt32)) return false;

    const UInt8 *bytes = static_cast<const UInt8 *>(data->getBytesNoCopy());
    if (!bytes) return false;
    *value = static_cast<UInt32>(bytes[0]) |
             (static_cast<UInt32>(bytes[1]) << 8) |
             (static_cast<UInt32>(bytes[2]) << 16) |
             (static_cast<UInt32>(bytes[3]) << 24);
    return true;
}

[[maybe_unused]] inline uint8_t mmioRead8(IOVirtualAddress base, uint32_t offset) {
    return *reinterpret_cast<const volatile uint8_t *>(base + offset);
}

[[maybe_unused]] inline void mmioWrite8(IOVirtualAddress base, uint32_t offset, uint8_t val) {
    *reinterpret_cast<volatile uint8_t *>(base + offset) = val;
}

[[maybe_unused]] inline uint16_t mmioRead16(IOVirtualAddress base, uint32_t offset) {
    return *reinterpret_cast<const volatile uint16_t *>(base + offset);
}

[[maybe_unused]] inline void mmioWrite16(IOVirtualAddress base, uint32_t offset, uint16_t val) {
    *reinterpret_cast<volatile uint16_t *>(base + offset) = val;
}

[[maybe_unused]] inline uint32_t mmioRead32(IOVirtualAddress base, uint32_t offset) {
    return *reinterpret_cast<const volatile uint32_t *>(base + offset);
}

// Called only by the RX owner (or the exclusive startup owner), once per batch.
static RtwRxCCKCalibration readRxCCKCalibration(IOVirtualAddress base) {
    return rtwRxCCKCalibration(mmioRead32(base, 0x1a98), mmioRead32(base, 0x1aa8),
                               mmioRead32(base, 0x1a70));
}

[[maybe_unused]] inline void mmioWrite32(IOVirtualAddress base, uint32_t offset, uint32_t val) {
    *reinterpret_cast<volatile uint32_t *>(base + offset) = val;
}

struct DataTxIO {
    IOVirtualAddress base;
    IODMACommand *payloadDMA, *ringDMA;
    bool syncPayload() { return payloadDMA->synchronize(kIODirectionOut) == kIOReturnSuccess; }
    bool syncRing() { return ringDMA->synchronize(kIODirectionOut) == kIOReturnSuccess; }
    void publishWrite(uint16_t index) {
        OSSynchronizeIO();
        mmioWrite16(base, 0x03A8, index);
        OSSynchronizeIO();
    }
    uint32_t readIndices() { return mmioRead32(base, 0x03a8); }
};

// rtw88 sec.c, default-key search. Invalidate before changing any live
// entry, write word zero last, and bound each device polling operation.
bool writeCamWord(IOVirtualAddress base, unsigned word, uint32_t value) {
    mmioWrite32(base, 0x0674, value);
    mmioWrite32(base, 0x0670, (1U << 31) | (1U << 16) | word);
    OSSynchronizeIO();
    for (unsigned retry = 0; retry < 100; ++retry) {
        if (!(mmioRead32(base, 0x0670) & (1U << 31))) return true;
        IODelay(1);
    }
    return false;
}

bool eraseCam(IOVirtualAddress base, unsigned slot) {
    if (slot >= 32 || !writeCamWord(base, slot * 8, 0)) return false;
    for (unsigned i = 2; i <= 5; ++i)
        if (!writeCamWord(base, slot * 8 + i, 0)) return false;
    return true;
}

bool clearStationKeys(IOVirtualAddress base) {
    // A timeout on one group slot must not skip the pairwise key.
    bool cleared = true;
    for (unsigned slot = 0; slot <= 4; ++slot)
        if (!eraseCam(base, slot)) cleared = false;
    return cleared;
}

bool prepareSecurity(IOVirtualAddress base) {
    const auto cr = mmioRead16(base, 0x0100), cfg = mmioRead16(base, 0x0680);
    if (cr == UINT16_MAX || cfg == UINT16_MAX) return false;
    mmioWrite16(base, 0x0100, cr | (1U << 9));
    mmioWrite16(base, 0x0680, cfg | 0xcfU);
    for (unsigned slot = 0; slot < 32; ++slot)
        if (!writeCamWord(base, slot * 8, 0)) return false;
    const auto active = mmioRead16(base, 0x0100), mode = mmioRead16(base, 0x0680);
    return active != UINT16_MAX && mode != UINT16_MAX && (active & (1U << 9)) && (mode & 0xcfU) == 0xcfU;
}

bool parsePowerSeq(IOVirtualAddress base, const struct rtw_pwr_seq_cmd *cmd_seq) {
    const struct rtw_pwr_seq_cmd *cmd = cmd_seq;
    while (cmd->cmd != RTW_PWR_CMD_END) {
        if (!(cmd->intf_msk & RTW_PWR_INTF_PCI_MSK)) {
            cmd++;
            continue;
        }
        if (cmd->base_addr != RTW_PWR_ADDR_MAC) {
            cmd++;
            continue;
        }

        const uint16_t offset = cmd->offset;
        uint8_t value;
        int poll = 1000;

        switch (cmd->cmd) {
            case RTW_PWR_CMD_WRITE:
                value = mmioRead8(base, offset);
                value &= ~(cmd->mask);
                value |= (cmd->value & cmd->mask);
                mmioWrite8(base, offset, value);
                break;
            case RTW_PWR_CMD_POLLING:
                do {
                    value = mmioRead8(base, offset);
                    if ((value & cmd->mask) == (cmd->value & cmd->mask))
                        break;
                    IODelay(100);
                    poll--;
                } while (poll > 0);
                if (poll == 0) return false;
                break;
            default:
                break;
        }
        cmd++;
    }
    return true;
}

struct EfuseData {
    RtwTxPower::Efuse power;
    uint8_t macAddr[6];
    uint16_t country;
    uint8_t rfeOption;
    uint8_t crystalCap;
    uint8_t thermA;
    uint8_t thermB;
    uint8_t paBias2gA;
    uint8_t paBias2gB;
    uint8_t paBias5gA;
    uint8_t paBias5gB;
};

bool readEfuse(IOVirtualAddress base, EfuseData &efuseData) {
    memset(&efuseData, 0xFF, sizeof(efuseData));
    memset(efuseData.macAddr, 0, 6);

    // 1. Switch bank to WiFi (bank 0)
    uint32_t ldo_efuse = mmioRead32(base, 0x0034);
    ldo_efuse &= ~(0x3U << 8); // clear BIT_MASK_EFUSE_BANK_SEL (bits 8-9)
    mmioWrite32(base, 0x0034, ldo_efuse);

    // 2. Disable 2.5V LDO (cfg_ldo25(false))
    uint8_t ldo_pwr = mmioRead8(base, 0x0029); // REG_ANAPARLDO_POW_MAC
    ldo_pwr &= ~0x01; // clear BIT_LDOE25_PON (bit 0)
    mmioWrite8(base, 0x0029, ldo_pwr);

    // 3. Dump physical EFUSE (512 bytes)
    uint8_t phy_map[512];
    memset(phy_map, 0, sizeof(phy_map));

    uint32_t efuse_ctl = mmioRead32(base, 0x0030); // REG_EFUSE_CTRL

    for (uint32_t addr = 0; addr < 512; addr++) {
        efuse_ctl &= ~0x3FF00U; // clear BITS_EF_ADDR (bits 8-17)
        efuse_ctl &= ~0xFFU;    // clear BIT_MASK_EF_DATA (bits 0-7)
        efuse_ctl |= (addr & 0x3FF) << 8;
        mmioWrite32(base, 0x0030, efuse_ctl & ~0x80000000U); // clear BIT_EF_FLAG (bit 31)

        int cnt = 1000;
        bool done = false;
        while (cnt > 0) {
            IODelay(1);
            efuse_ctl = mmioRead32(base, 0x0030);
            if (efuse_ctl & 0x80000000U) { // BIT_EF_FLAG
                done = true;
                break;
            }
            cnt--;
        }
        if (!done) {
            return false;
        }
        phy_map[addr] = static_cast<uint8_t>(efuse_ctl & 0xFF);
    }

    // 4. Decode physical map to logical map (768 bytes)
    uint8_t log_map[768];
    memset(log_map, 0xFF, sizeof(log_map));

    uint32_t phy_idx = 0;
    while (phy_idx < 388) {
        uint8_t hdr1 = phy_map[phy_idx];
        uint8_t hdr2 = phy_idx + 1 < 388 ? phy_map[phy_idx + 1] : 0xff;
        if (hdr1 == 0xFF || ((hdr1 & 0x1F) == 0x0F && hdr2 == 0xFF)) {
            break;
        }

        uint8_t blk_idx;
        uint8_t word_en;
        if ((hdr1 & 0x1F) == 0x0F) {
            /* 2-byte header format */
            blk_idx = static_cast<uint8_t>(((hdr2 & 0xF0) >> 1) | ((hdr1 >> 5) & 0x07));
            word_en = hdr2 & 0x0F;
            phy_idx += 2;
        } else {
            /* 1-byte header format */
            blk_idx = (hdr1 & 0xF0) >> 4;
            word_en = hdr1 & 0x0F;
            phy_idx += 1;
        }

        for (uint32_t i = 0; i < 4; i++) {
            if (((static_cast<uint32_t>(word_en)) & (1U << i)) != 0) {
                continue; // 1 -> not write
            }

            uint32_t log_idx = (static_cast<uint32_t>(blk_idx) << 3) + (i << 1);
            if (phy_idx + 1 >= 388 || log_idx + 1 >= sizeof(log_map)) {
                return false;
            }

            log_map[log_idx] = phy_map[phy_idx];
            log_map[log_idx + 1] = phy_map[phy_idx + 1];
            phy_idx += 2;
        }
    }

    // 5. Extract Unicast MAC address and trims
    memcpy(efuseData.macAddr, &log_map[0x120], 6);
    static_assert(sizeof(efuseData.power.path[0]) == 22 && sizeof(efuseData.power.low[0]) == 13,
                  "logical EFUSE power prefixes");
    for (unsigned i=0; i<2; ++i) {
        memcpy(&efuseData.power.low[i],log_map+0x10+i*0x2a,sizeof(efuseData.power.low[i]));
        memcpy(&efuseData.power.path[i],log_map+0x22+i*0x2a,sizeof(efuseData.power.path[i]));
    }
    efuseData.rfeOption = log_map[0xCA];
    efuseData.country = RtwStationPolicy::normalize(log_map[0xcb], log_map[0xcc]);
    efuseData.crystalCap = log_map[0xB9] & 0x7F;
    efuseData.thermA = phy_map[0x1EF];
    efuseData.thermB = phy_map[0x1B0];
    efuseData.paBias2gA = phy_map[0x1D6];
    efuseData.paBias2gB = phy_map[0x1D5];
    efuseData.paBias5gA = phy_map[0x1D8];
    efuseData.paBias5gB = phy_map[0x1D7];

    // 6. Validate MAC Address
    bool is_valid = false;
    for (int i = 0; i < 6; i++) {
        if (efuseData.macAddr[i] != 0x00 && efuseData.macAddr[i] != 0xFF) {
            is_valid = true;
            break;
        }
    }
    if (efuseData.macAddr[0] & 0x01) { // Multicast address
        is_valid = false;
    }

    return is_valid;
}

bool macPreSystemCfg(IOVirtualAddress base) {
    mmioWrite8(base, 0x001C, 0); // REG_RSV_CTRL (0x001C)
    mmioWrite32(base, 0x0074, mmioRead32(base, 0x0074) | (1 << 4)); // BIT_USB_SUS_DIS
    mmioWrite32(base, 0x0064, mmioRead32(base, 0x0064) | (1U << 29) | (1U << 28));
    mmioWrite32(base, 0x004C, mmioRead32(base, 0x004C) & ~((1U << 25) | (1U << 26)));
    mmioWrite32(base, 0x0040, mmioRead32(base, 0x0040) | (1U << 2));
    mmioWrite8(base, 0x0002, mmioRead8(base, 0x0002) & ~((1 << 1) | (1 << 0)));
    mmioWrite8(base, 0x001F, mmioRead8(base, 0x001F) & ~((1 << 2) | (1 << 1) | (1 << 0)));
    mmioWrite32(base, 0x00EC, mmioRead32(base, 0x00EC) & ~((1U << 24) | (1U << 25) | (1U << 26)));
    return true;
}

bool macInitSystemCfg(IOVirtualAddress base) {
    uint32_t cpu_dmem = mmioRead32(base, 0x1080);
    cpu_dmem |= (1 << 16) | (1 << 8);
    mmioWrite32(base, 0x1080, cpu_dmem);
    mmioWrite8(base, 0x0003, mmioRead8(base, 0x0003) | 0xD8);
    mmioWrite8(base, 0x1103, (mmioRead8(base, 0x1103) & 0xF0) | 0x0C);
    uint32_t mcufw_ctrl = mmioRead32(base, 0x0080);
    if (mcufw_ctrl & (1 << 20)) {
        mmioWrite32(base, 0x0080, mcufw_ctrl & ~(1U << 20));
        uint32_t gpio_mux = mmioRead32(base, 0x0040);
        mmioWrite32(base, 0x0040, gpio_mux & ~(1U << 19));
    }
    return true;
}

bool sendFirmwarePacket(IOVirtualAddress base, IOBufferMemoryDescriptor *bcnqDesc, IODMACommand *bcnqDmaCmd,
                        addr64_t bcnqPhysAddr, uint16_t page, const uint8_t *data, uint32_t size) {
    if (!bcnqDesc || !bcnqDmaCmd || !data || !size || size > 4096 ||
        bcnqDesc->getLength() < 512U + 48U + size) return false;

    uint8_t *bcnqVirtAddr = static_cast<uint8_t *>(bcnqDesc->getBytesNoCopy());
    if (!bcnqVirtAddr) return false;

    uint32_t payload_offset = 512;
    uint8_t *payload_virt = bcnqVirtAddr + payload_offset;
    uint32_t payload_phys = static_cast<uint32_t>((bcnqPhysAddr + payload_offset) & 0xFFFFFFFF);

    volatile uint32_t *buf_desc = reinterpret_cast<volatile uint32_t *>(bcnqVirtAddr);
    uint32_t psb_len = ((size + 48 + 127) / 128) | 0x8000;

    buf_desc[0] = (48 & 0xFFFF) | (psb_len << 16);
    buf_desc[1] = payload_phys;
    buf_desc[2] = (size & 0xFFFF);
    buf_desc[3] = payload_phys + 48;

    volatile uint32_t *next_desc = reinterpret_cast<volatile uint32_t *>(bcnqVirtAddr + 16);
    next_desc[0] &= ~0x80000000U;

    volatile uint32_t *tx_desc = reinterpret_cast<volatile uint32_t *>(payload_virt);
    memset(reinterpret_cast<void *>(const_cast<uint32_t *>(tx_desc)), 0, 48);

    tx_desc[0] = (size & 0xFFFF) | (48 << 16) | (1U << 26) | (1U << 31);
    tx_desc[1] = (16 << 8); // QSEL = BEACON
    tx_desc[3] = (1 << 8) | (1 << 10);
    tx_desc[4] = 0x00;
    tx_desc[8] = (1U << 15);

    tx_desc[7] &= ~0x0000FFFFU;
    uint16_t chksum = 0;
    volatile uint16_t *desc_words = reinterpret_cast<volatile uint16_t *>(tx_desc);
    for (int i = 0; i < 24; i++) {
        chksum ^= desc_words[i];
    }
    tx_desc[7] |= chksum;

    memcpy(payload_virt + 48, data, size);

    if (bcnqDmaCmd->synchronize(kIODirectionOut) != kIOReturnSuccess) return false;
    uint8_t bckp_bcn_ctrl = mmioRead8(base, 0x0550);
    uint16_t pg_addr = page & 0x0FFF;

    mmioWrite16(base, 0x0204, pg_addr | 0x8000);
    OSSynchronizeIO();

    uint8_t bckp_cr1 = mmioRead8(base, 0x0101);
    mmioWrite8(base, 0x0101, bckp_cr1 | 0x01);

    mmioWrite8(base, 0x0550, (bckp_bcn_ctrl & ~0x08) | 0x10);

    uint8_t bckp_txq = mmioRead8(base, 0x0422);
    mmioWrite8(base, 0x0422, bckp_txq & ~0x40);

    OSSynchronizeIO();

    // Doorbell bit 4 = 0x10 (BIT_BCNQ_WORK)
    mmioWrite8(base, 0x0383, mmioRead8(base, 0x0383) | 0x10);
    OSSynchronizeIO();

    bool bcn_ok = false;
    for (int i = 0; i < 1000; i++) {
        uint16_t val = mmioRead16(base, 0x0204);
        if (val & (1 << 15)) {
            bcn_ok = true;
            break;
        }
        IODelay(10);
    }

    mmioWrite16(base, 0x0204, page | 0x8000);
    mmioWrite8(base, 0x0550, bckp_bcn_ctrl);
    mmioWrite8(base, 0x0422, bckp_txq);
    mmioWrite8(base, 0x0101, bckp_cr1);

    return bcn_ok;
}

bool downloadFirmware(IOVirtualAddress base,
                      IOBufferMemoryDescriptor *bcnqDesc, IODMACommand *bcnqDmaCmd,
                      addr64_t bcnqPhysAddr,
                      uint32_t &fwReadyStatus) {
    if (rtw8822c_fw_len <= 0x40) return false;

    uint32_t dmem_addr = *reinterpret_cast<const uint32_t *>(&rtw8822c_fw[0x20]);
    uint32_t dmem_size = *reinterpret_cast<const uint32_t *>(&rtw8822c_fw[0x24]);
    uint32_t imem_size = *reinterpret_cast<const uint32_t *>(&rtw8822c_fw[0x30]);
    uint32_t emem_size = *reinterpret_cast<const uint32_t *>(&rtw8822c_fw[0x34]);
    uint32_t emem_addr = *reinterpret_cast<const uint32_t *>(&rtw8822c_fw[0x38]);
    uint32_t imem_addr = *reinterpret_cast<const uint32_t *>(&rtw8822c_fw[0x3C]);

    uint8_t mem_usage = rtw8822c_fw[0x18];
    if (!(mem_usage & 0x10)) emem_size = 0;

    const uint64_t bytes = 64ULL + dmem_size + imem_size + emem_size +
                           8ULL * ((dmem_size != 0) + (imem_size != 0) + (emem_size != 0));
    if (!dmem_size || !imem_size || bytes != rtw8822c_fw_len) return false;
    if (!macPreSystemCfg(base)) return false;
    if (!macInitSystemCfg(base)) return false;

    IODelay(10000);

    // wlan_cpu_enable(false)
    mmioWrite8(base, 0x0003, mmioRead8(base, 0x0003) & ~(1 << 2));
    mmioWrite8(base, 0x001D, mmioRead8(base, 0x001D) & ~(1 << 0));

    // download_firmware_reg_backup
    uint8_t bckp_txdma_pq_map = mmioRead8(base, 0x010D);
    mmioWrite8(base, 0x010D, 0xC0);

    uint8_t bckp_cr = mmioRead8(base, 0x0100);
    mmioWrite8(base, 0x0100, 0x05);

    uint32_t bckp_h2cq_csr = mmioRead32(base, 0x1330);
    mmioWrite32(base, 0x1330, (1U << 31));

    uint16_t bckp_fifopage_info_1 = mmioRead16(base, 0x0230);
    uint32_t bckp_rqpn_ctrl_2 = mmioRead32(base, 0x022C);

    mmioWrite16(base, 0x0230, 0x200);
    mmioWrite32(base, 0x022C, bckp_rqpn_ctrl_2 | (1U << 31));

    // download_firmware_reset_platform
    mmioWrite8(base, 0x1082, mmioRead8(base, 0x1082) & ~0x01);
    mmioWrite8(base, 0x0009, mmioRead8(base, 0x0009) & ~0x40);

    mmioWrite8(base, 0x1082, mmioRead8(base, 0x1082) | 0x01);
    mmioWrite8(base, 0x0009, mmioRead8(base, 0x0009) | 0x40);

    // Firmware Download Enable
    uint16_t fw_ctrl_backup = mmioRead16(base, 0x0080) & 0x3800;
    mmioWrite16(base, 0x0080, fw_ctrl_backup | 0x01);

    // Un-gate PCIe TRXDMA channels
    mmioWrite32(base, 0x0300, mmioRead32(base, 0x0300) | 0x00108000);
    mmioWrite8(base, 0x0303, mmioRead8(base, 0x0303) | 0xF7);

    uint16_t rsvd_boundary = 1938;
    mmioWrite16(base, 0x0204, rsvd_boundary);
    mmioWrite16(base, 0x0424, rsvd_boundary);
    mmioWrite16(base, 0x0206, rsvd_boundary);
    mmioWrite16(base, 0x0456, rsvd_boundary);

    mmioWrite32(base, 0x0308, static_cast<uint32_t>(bcnqPhysAddr & 0xFFFFFFFF));
    mmioWrite32(base, 0x039C, 0xFFFFFFFF);
    OSSynchronizeIO();

    uint32_t mem_sizes[3] = {dmem_size, imem_size, emem_size};
    uint32_t mem_addrs[3] = {dmem_addr, imem_addr, emem_addr};
    uint32_t cur_offset = 64;

    for (int sec = 0; sec < 3; sec++) {
        uint32_t section_size = mem_sizes[sec];
        if (section_size == 0) continue;

        uint32_t target_addr = mem_addrs[sec] & ~0x80000000U;
        section_size += 8;

        // Clear DDMA Checksum status
        uint32_t ddmaval = mmioRead32(base, 0x1208);
        ddmaval |= (1U << 25);
        mmioWrite32(base, 0x1208, ddmaval);
        IODelay(500);

        for (uint32_t mem_offset = 0; mem_offset < section_size; ) {
            uint32_t chunk_size = section_size - mem_offset;
            if (chunk_size > 4096) chunk_size = 4096;

            bool first = (mem_offset == 0);

            if (!first) {
                bool ddma_ok = false;
                for (int i = 0; i < 1000; i++) {
                    if (!(mmioRead32(base, 0x1208) & (1U << 31))) {
                        ddma_ok = true;
                        break;
                    }
                    IODelay(100);
                }
                if (!ddma_ok) return false;
            }

            if (!sendFirmwarePacket(base, bcnqDesc, bcnqDmaCmd, bcnqPhysAddr, 0, &rtw8822c_fw[cur_offset], chunk_size)) {
                return false;
            }

            mmioWrite32(base, 0x1200, 0x18780000U + 48U);
            mmioWrite32(base, 0x1204, target_addr + mem_offset);

            uint32_t ctrl = (1U << 31) | (1U << 29);
            ctrl |= (chunk_size & 0x3FFFFU);
            if (!first) ctrl |= (1U << 24);

            mmioWrite32(base, 0x1208, ctrl);

            bool chunk_ok = false;
            for (int i = 0; i < 500; i++) {
                if (!(mmioRead32(base, 0x1208) & (1U << 31))) {
                    chunk_ok = true;
                    break;
                }
                IODelay(20);
            }
            if (!chunk_ok) return false;

            mem_offset += chunk_size;
            cur_offset += chunk_size;
        }

        uint32_t chksum_val = mmioRead32(base, 0x1208);
        if (chksum_val & (1 << 27)) return false;

        uint8_t fw_ctrl8 = mmioRead8(base, 0x0080);
        if (target_addr < 0x00200000) {
            fw_ctrl8 |= (1 << 3) | (1 << 4);
        } else {
            fw_ctrl8 |= (1 << 5) | (1 << 6);
        }
        mmioWrite8(base, 0x0080, fw_ctrl8);
    }

    mmioWrite32(base, 0x0210, (1U << 2));

    mmioWrite32(base, 0x022C, bckp_rqpn_ctrl_2);
    mmioWrite16(base, 0x0230, bckp_fifopage_info_1);
    mmioWrite32(base, 0x1330, bckp_h2cq_csr);
    mmioWrite8(base, 0x0100, bckp_cr);
    mmioWrite8(base, 0x010D, bckp_txdma_pq_map);

    uint16_t fw_ctrl = mmioRead16(base, 0x0080);
    if ((fw_ctrl & 0x0050) != 0x0050) return false;

    fw_ctrl = (fw_ctrl | (1 << 14)) & ~0x01;
    mmioWrite16(base, 0x0080, fw_ctrl);

    mmioWrite8(base, 0x001D, mmioRead8(base, 0x001D) | 0x01);
    mmioWrite8(base, 0x0003, mmioRead8(base, 0x0003) | 0x04);

    // Bound a failed wake. The rtw88 check uses 1000 * 10 us. Allow
    // additional headroom without spinning for the old 20-second budget.
    int fw_rdy_timeout = 1000;
    uint32_t fw_ready = (1 << 15) | (1 << 14) | (1 << 3) | (1 << 5) | (1 << 4) | (1 << 6);
    uint32_t fw_ready_mask = 0xFFFF & ~((1 << 12) | (1 << 13));

    while (fw_rdy_timeout > 0) {
        fwReadyStatus = mmioRead32(base, 0x0080);
        if ((fwReadyStatus & fw_ready_mask) == fw_ready) {
            return true;
        }
        if (fwReadyStatus == UINT32_MAX) return false;
        IODelay(100);
        fw_rdy_timeout--;
    }

    return false;
}

bool initMacHardware(IOVirtualAddress base, const uint8_t *macAddress, uint32_t &h2cqFree) {
    if (!base || !macAddress) return false;

    // 1. TXDMA queue mapping
    uint16_t pq_map = 0;
    pq_map |= (3 & 0x03) << 14; // HIQ (HIGH)
    pq_map |= (0 & 0x03) << 12; // MGQ (EXTRA)
    pq_map |= (1 & 0x03) << 10; // BKQ (LOW)
    pq_map |= (1 & 0x03) << 8;  // BEQ (LOW)
    pq_map |= (2 & 0x03) << 6;  // VIQ (NORMAL)
    pq_map |= (2 & 0x03) << 4;  // VOQ (NORMAL)
    mmioWrite16(base, 0x010C, pq_map); // REG_TXDMA_PQ_MAP

    mmioWrite8(base, 0x0100, 0x00); // REG_CR = 0
    mmioWrite8(base, 0x0100, 0xFF); // REG_CR = MAC_TRX_ENABLE (0xFF)

    mmioWrite32(base, 0x1330, 0x80000000); // REG_H2CQ_CSR = BIT_H2CQ_FULL

    // 2. Priority Queue configuration
    mmioWrite16(base, 0x0230, 64); // REG_FIFOPAGE_INFO_1 (hq)
    mmioWrite16(base, 0x0234, 64); // REG_FIFOPAGE_INFO_2 (lq)
    mmioWrite16(base, 0x0238, 64); // REG_FIFOPAGE_INFO_3 (nq)
    mmioWrite16(base, 0x023C, 64); // REG_FIFOPAGE_INFO_4 (exq)
    mmioWrite16(base, 0x0240, 1681); // REG_FIFOPAGE_INFO_5 (pubq_num)

    mmioWrite32(base, 0x022C, mmioRead32(base, 0x022C) | 0x80000000); // REG_RQPN_CTRL_2 |= BIT_LD_RQPN

    uint16_t rsvd_boundary = 1938;
    mmioWrite16(base, 0x0204, rsvd_boundary); // REG_FIFOPAGE_CTRL_2

    mmioWrite8(base, 0x0422, mmioRead8(base, 0x0422) | 0x10); // REG_FWHW_TXQ_CTRL + 2

    mmioWrite16(base, 0x0424, rsvd_boundary); // REG_BCNQ_BDNY_V1
    mmioWrite16(base, 0x0206, rsvd_boundary); // REG_FIFOPAGE_CTRL_2 + 2
    mmioWrite16(base, 0x0456, rsvd_boundary); // REG_BCNQ1_BDNY_V1

    mmioWrite32(base, 0x011C, 24319); // REG_RXFF_BNDY

    // 3. LLT initialization
    mmioWrite8(base, 0x0208, mmioRead8(base, 0x0208) | 0x01); // REG_AUTO_LLT_V1 |= BIT_AUTO_INIT_LLT_V1 (BIT 0)
    int llt_timeout = 1000;
    while (llt_timeout > 0) {
        if (!(mmioRead8(base, 0x0208) & 0x01)) {
            break;
        }
        IODelay(10);
        llt_timeout--;
    }
    if (llt_timeout <= 0) {
        return false;
    }
    mmioWrite8(base, 0x0103, 0); // Clear REG_CR + 3

    // 4. H2C Queue initialization
    uint32_t h2cq_addr = 1986 * 128;
    uint32_t h2cq_size = 1024;
    mmioWrite32(base, 0x0244, (mmioRead32(base, 0x0244) & 0xFFFC0000) | h2cq_addr); // REG_H2C_HEAD
    mmioWrite32(base, 0x024C, (mmioRead32(base, 0x024C) & 0xFFFC0000) | h2cq_addr); // REG_H2C_READ_ADDR
    mmioWrite32(base, 0x0248, (mmioRead32(base, 0x0248) & 0xFFFC0000) | (h2cq_addr + h2cq_size)); // REG_H2C_TAIL
    mmioWrite8(base, 0x0254, (mmioRead8(base, 0x0254) & 0xFC) | 0x01); // REG_H2C_INFO
    mmioWrite8(base, 0x0254, (mmioRead8(base, 0x0254) & 0xFB) | 0x04); // REG_H2C_INFO
    mmioWrite8(base, 0x020D, (mmioRead8(base, 0x020D) & 0x7F) | 0x80); // REG_TXDMA_OFFSET_CHK + 1

    uint32_t wp = mmioRead32(base, 0x10D4) & 0x3FFFF;
    uint32_t rp = mmioRead32(base, 0x10D0) & 0x3FFFF;
    h2cqFree = wp >= rp ? h2cq_size - (wp - rp) : rp - wp;
    if (h2cq_size != h2cqFree) {
        return false;
    }

    // 5. rtw8822c specific MAC init registers
    // txq control
    uint8_t fwhw_txq_ctrl = mmioRead8(base, 0x0420);
    fwhw_txq_ctrl |= (1 << 7);
    fwhw_txq_ctrl &= ~((1 << 1) | (1 << 2));
    mmioWrite8(base, 0x0420, fwhw_txq_ctrl);
    mmioWrite8(base, 0x0421, 0x1F); // WLAN_TXQ_RPT_EN

    // sifs control
    mmioWrite16(base, 0x0428, 0x100A); // REG_SPEC_SIFS = WLAN_SIFS_DUR_TUNE
    mmioWrite32(base, 0x0514, 0x100A0E0A); // REG_SIFS = WLAN_SIFS_CFG
    mmioWrite16(base, 0x063C, 0x0A0A); // REG_RESP_SIFS_CCK
    mmioWrite16(base, 0x063E, 0x0E0E); // REG_RESP_SIFS_OFDM

    // rate fallback control
    mmioWrite32(base, 0x0430, 0x01000000); // REG_DARFRC
    mmioWrite32(base, 0x0434, 0x08070504); // REG_DARFRCH
    mmioWrite32(base, 0x043C, 0x08070504); // REG_RARFRCH
    mmioWrite32(base, 0x0444, 0xFE01F010); // REG_ARFR0
    mmioWrite32(base, 0x0448, 0x40000000); // REG_ARFRH0
    mmioWrite32(base, 0x044C, 0x003FF010); // REG_ARFR1_V1
    mmioWrite32(base, 0x0450, 0x40000000); // REG_ARFRH1_V1
    mmioWrite32(base, 0x049C, 0x0600F010); // REG_ARFR4
    mmioWrite32(base, 0x04A0, 0x400003E0); // REG_ARFRH4
    mmioWrite32(base, 0x04A4, 0x0600F015); // REG_ARFR5
    mmioWrite32(base, 0x04A8, 0x000000E0); // REG_ARFRH5

    // protocol configuration
    mmioWrite8(base, 0x0455, 0x70); // REG_AMPDU_MAX_TIME_V1
    mmioWrite8(base, 0x045E, mmioRead8(base, 0x045E) | 0x04); // REG_TX_HANG_CTRL |= BIT_EN_EOF_V1 (bit 2 = 0x04)
    mmioWrite16(base, 0x04E5, 0x09E0); // REG_PRECNT_CTRL
    mmioWrite32(base, 0x04C8, 0x3F3F08FF); // REG_PROT_MODE_CTRL
    mmioWrite16(base, 0x04CE, 0x0801); // REG_BAR_MODE_CTRL + 2
    mmioWrite8(base, 0x1448, 0x06); // FAST_EDCA_VOVI_SETTING VO
    mmioWrite8(base, 0x144A, 0x06); // FAST_EDCA_VOVI_SETTING VI
    mmioWrite8(base, 0x144C, 0x06); // FAST_EDCA_BEBK_SETTING BE
    mmioWrite8(base, 0x144E, 0x06); // FAST_EDCA_BEBK_SETTING BK

    // close BA parser
    mmioWrite8(base, 0x0426, mmioRead8(base, 0x0426) & ~0x20); // REG_LIFETIME_EN &= ~BIT_BA_PARSER_EN (BIT 5 = 0x20)
    mmioWrite32(base, 0x0440, mmioRead32(base, 0x0440) & ~0x00600000U); // REG_RRSR &= ~BITS_RRSR_RSC

    // EDCA configuration
    mmioWrite32(base, 0x0500, 0x002FA226); // REG_EDCA_VO_PARAM
    mmioWrite32(base, 0x0504, 0x005EA328); // REG_EDCA_VI_PARAM
    mmioWrite32(base, 0x0508, 0x005EA42B); // REG_EDCA_BE_PARAM
    mmioWrite32(base, 0x050C, 0x0000A44F); // REG_EDCA_BK_PARAM
    mmioWrite8(base, 0x0512, 0x1C); // REG_PIFS
    mmioWrite8(base, 0x0521, mmioRead8(base, 0x0521) & ~0x10); // REG_TX_PTCL_CTRL + 1 &= ~(BIT_SIFS_BK_EN >> 8) (0x1000 >> 8 = 0x10)
    mmioWrite8(base, 0x0525, mmioRead8(base, 0x0525) | 0x07); // REG_RD_CTRL + 1

    // MAC clock configuration
    mmioWrite32(base, 0x0024, mmioRead32(base, 0x0024) & ~0x00300000U); // REG_AFE_CTRL1 &= ~BIT_MAC_CLK_SEL (bits 20-21 = 0x00300000)
    mmioWrite8(base, 0x055C, 80); // REG_USTIME_TSF
    mmioWrite8(base, 0x0638, 80); // REG_USTIME_EDCA

    mmioWrite8(base, 0x0577, mmioRead8(base, 0x0577) | 0x0B); // REG_MISC_CTRL |= BIT_EN_FREE_CNT (0x08) | BIT_DIS_SECOND_CCA (0x03) = 0x0B
    mmioWrite8(base, 0x05B4, mmioRead8(base, 0x05B4) & ~0x70); // REG_TIMER0_SRC_SEL &= ~BIT_TSFT_SEL_TIMER0 (bits 4-6 = 0x70)
    mmioWrite16(base, 0x0522, 0x0000); // REG_TXPAUSE
    mmioWrite8(base, 0x051B, 0x09); // REG_SLOT
    mmioWrite32(base, 0x0544, 0x001B0005); // REG_RD_NAV_NXT
    mmioWrite16(base, 0x055E, 0x3030); // REG_RXTSF_OFFSET_CCK

    // Set beacon control
    mmioWrite8(base, 0x0550, mmioRead8(base, 0x0550) | 0x08); // REG_BCN_CTRL |= BIT_EN_BCN_FUNCTION (bit 3 = 0x08)

    // Set send beacon related registers
    mmioWrite32(base, 0x0540, 0x6404); // REG_TBTT_PROHIBIT
    mmioWrite8(base, 0x0558, 0x04); // REG_DRVERLYINT
    mmioWrite8(base, 0x0551, 0x10); // REG_BCN_CTRL_CLINT0
    mmioWrite8(base, 0x0559, 0x02); // REG_BCNDMATIM
    mmioWrite8(base, 0x055D, 0xFF); // REG_BCN_MAX_ERR

    // WMAC configuration
    mmioWrite32(base, 0x0620, 0xFFFFFFFF); // REG_MAR low
    mmioWrite32(base, 0x0624, 0xFFFFFFFF); // REG_MAR high
    mmioWrite8(base, 0x06DE, 0x84); // REG_BBPSF_CTRL + 2
    mmioWrite8(base, 0x0640, 0x21); // REG_ACKTO
    mmioWrite8(base, 0x0639, 0x6A); // REG_ACKTO_CCK
    mmioWrite16(base, 0x0642, 0x40); // REG_EIFS
    mmioWrite8(base, 0x0652, 0xC8); // REG_NAV_CTRL + 2
    mmioWrite8(base, 0x066E, 0x05); // REG_WMAC_TRXPTCL_CTL_H + 2
    mmioWrite16(base, 0x06A0, 0xFFFF); // REG_RXFLTMAP0
    mmioWrite16(base, 0x06A2, 0xFFFF); // REG_RXFLTMAP1
    mmioWrite16(base, 0x06A4, 0xFFFF); // REG_RXFLTMAP2
    mmioWrite32(base, 0x0608, 0xE400220E); // REG_RCR
    mmioWrite8(base, 0x060C, 24); // REG_RX_PKT_LIMIT
    mmioWrite8(base, 0x0606, 0x30); // REG_TCR + 2
    mmioWrite8(base, 0x0605, 0x30); // REG_TCR + 1
    mmioWrite32(base, 0x1664, mmioRead32(base, 0x1664) | 0x0200); // REG_GENERAL_OPTION |= BIT_DUMMY_FCS_READY_MASK_EN (0x0200)
    mmioWrite32(base, 0x07D8, 0xb0810041); // REG_WMAC_OPTION_FUNCTION + 8
    mmioWrite8(base, 0x07D4, 0x98); // REG_WMAC_OPTION_FUNCTION_1

    // init low power
    uint16_t rxpsf_ctrl_2 = mmioRead16(base, 0x1612) & 0xF00F;
    rxpsf_ctrl_2 |= 0x0550;
    mmioWrite16(base, 0x1612, rxpsf_ctrl_2); // REG_RXPSF_CTRL + 2
    mmioWrite16(base, 0x1610, 0x3F87); // REG_RXPSF_CTRL
    mmioWrite32(base, 0x1614, 0xFFFFFFFF); // REG_RXPSF_TYPE_CTRL
    mmioWrite8(base, 0x0462, mmioRead8(base, 0x0462) | 0x40); // REG_SND_PTCL_CTRL |= BIT_DIS_CHK_VHTSIGB_CRC (bit 6 = 0x40)

    // Interrupt migration configuration
    mmioWrite32(base, 0x0304, 0x33330000); // REG_INT_MIG

    // Write real MAC address to REG_MACID_CFG (0x0610)
    for (uint32_t i = 0; i < 6; i++) {
        mmioWrite8(base, 0x0610U + i, macAddress[i]);
    }

    // 6. rtw_drv_info_cfg
    mmioWrite8(base, 0x060F, 4); // REG_RX_DRVINFO_SZ
    uint8_t trxff_bndy_1 = mmioRead8(base, 0x0115);
    trxff_bndy_1 &= 0xF0;
    trxff_bndy_1 |= 0x0F;
    mmioWrite8(base, 0x0115, trxff_bndy_1);
    mmioWrite32(base, 0x0608, mmioRead32(base, 0x0608) | 0x10000000); // REG_RCR |= BIT_APP_PHYSTS
    mmioWrite32(base, 0x07D4, mmioRead32(base, 0x07D4) & ~((1U << 8) | (1U << 9))); // REG_WMAC_OPTION_FUNCTION + 4

    // Security engine initialization & CAM clear
    mmioWrite16(base, 0x0100, mmioRead16(base, 0x0100) | (1U << 9));
    uint16_t sec_cfg = mmioRead16(base, 0x0680);
    sec_cfg |= (1U << 0) | (1U << 1) | (1U << 2) | (1U << 3) | (1U << 6) | (1U << 7);
    mmioWrite16(base, 0x0680, sec_cfg);
    for (uint8_t slot = 0; slot < 32; slot++) {
        mmioWrite32(base, 0x0674, 0);
        mmioWrite32(base, 0x0670, (1U << 31) | (1U << 16) | (static_cast<uint32_t>(slot) << 3));
    }
    OSSynchronizeIO();

    // 7. PCIe interface cfg
    mmioWrite32(base, 0x0304, 0x33330000); // REG_INT_MIG
    mmioWrite32(base, 0x03FC, mmioRead32(base, 0x03FC) | 0x04000000); // BIT_RX_TAG_MODE
    OSSynchronizeIO();

    return true;
}

inline void write32Mask(IOVirtualAddress base, uint32_t offset, uint32_t mask, uint32_t val) {
    uint32_t old = mmioRead32(base, offset);
    int shift = 0;
    if (mask == 0) return;
    while (shift < 32 && !((mask >> shift) & 1)) {
        shift++;
    }
    mmioWrite32(base, offset, (old & ~mask) | ((val << shift) & mask));
}

[[maybe_unused]] inline uint32_t read32Mask(IOVirtualAddress base, uint32_t offset, uint32_t mask) {
    uint32_t val = mmioRead32(base, offset);
    int shift = 0;
    if (mask == 0) return 0;
    while (shift < 32 && !((mask >> shift) & 1)) {
        shift++;
    }
    return (val & mask) >> shift;
}

bool checkLteCoexReady(IOVirtualAddress base) {
    for (int cnt = 0; cnt < 1000; cnt++) {
        if ((mmioRead32(base, 0x1700) & (1U << 29)) != 0) {
            return true;
        }
        IODelay(10);
    }
    return false;
}

uint32_t readLteCoexReg(IOVirtualAddress base, uint16_t offset) {
    if (!checkLteCoexReady(base)) return 0;
    mmioWrite32(base, 0x1700, 0x800F0000 | offset);
    return mmioRead32(base, 0x1708);
}

bool writeLteCoexReg(IOVirtualAddress base, uint16_t offset, uint32_t mask, uint32_t value) {
    if (!checkLteCoexReady(base)) return false;
    uint32_t tmp = readLteCoexReg(base, offset);
    int shift = 0;
    if (mask != 0) {
        while (shift < 32 && !((mask >> shift) & 1)) {
            shift++;
        }
        tmp = (tmp & ~mask) | ((value << shift) & mask);
    }
    mmioWrite32(base, 0x1704, tmp);
    mmioWrite32(base, 0x1700, 0xC00F0000 | offset);
    return true;
}

void initCoexWifiOnly(IOVirtualAddress base) {
    mmioWrite8(base, 0x04C6, static_cast<uint8_t>((mmioRead8(base, 0x04C6) & ~0x30U) | 0x10U));
    mmioWrite16(base, 0x0762, mmioRead16(base, 0x0762) | 0x1000U);
    mmioWrite8(base, 0x0073, mmioRead8(base, 0x0073) | 0x04);
    writeLteCoexReg(base, 0x38, 0x3000, 0x3);
    writeLteCoexReg(base, 0x38, 0x0300, 0x3);
    writeLteCoexReg(base, 0x38, 0xc000, 0x1);
    writeLteCoexReg(base, 0x38, 0x0c00, 0x1);
    mmioWrite16(base, 0x00AA, 0x8003);
}

void writeRfMask(IOVirtualAddress base, uint8_t path, uint32_t addr, uint32_t mask, uint32_t data) {
    if (addr == 0x00) {
        uint32_t sipi_addr = (path == 0) ? 0x1808 : 0x4108;
        uint32_t data_and_addr = (((addr & 0xFF) << 20) | (data & 0xFFFFF)) & 0x0FFFFFFF;
        mmioWrite32(base, sipi_addr, data_and_addr);
        IODelay(13);
    } else {
        uint32_t base_addr = (path == 0) ? 0x3C00 : 0x4C00;
        uint32_t direct_addr = base_addr + ((addr & 0xFF) << 2);
        write32Mask(base, direct_addr, mask & 0xFFFFF, data);
    }
}

void headerFileInit(IOVirtualAddress base, bool pre) {
    mmioWrite32(base, 0x180c, mmioRead32(base, 0x180c) | 0x03 | 0x10000000); // REG_3WIRE
    mmioWrite32(base, 0x410c, mmioRead32(base, 0x410c) | 0x03 | 0x10000000); // REG_3WIRE2
    if (pre) {
        mmioWrite32(base, 0x1c3c, mmioRead32(base, 0x1c3c) & ~0x03U); // REG_ENCCK
    } else {
        mmioWrite32(base, 0x1c3c, mmioRead32(base, 0x1c3c) | 0x03); // REG_ENCCK
    }
}

void configTrxMode(IOVirtualAddress base, uint8_t tx_path, uint8_t rx_path, bool is_tx2_path = false) {
    if ((tx_path | rx_path) & 0x01) {
        write32Mask(base, 0x1800, 0xfffff, 0x33312); // REG_ORITXCODE
    } else {
        write32Mask(base, 0x1800, 0xfffff, 0x11111);
    }

    if ((tx_path | rx_path) & 0x02) {
        write32Mask(base, 0x4100, 0xfffff, 0x33312); // REG_ORITXCODE2
    } else {
        write32Mask(base, 0x4100, 0xfffff, 0x11111);
    }

    if (rx_path == 0x01 || rx_path == 0x02) {
        write32Mask(base, 0x1a2c, 0x00060000, 0); // REG_CCANRX
        write32Mask(base, 0x1a2c, 0x00600000, 0);
    } else if (rx_path == 0x03) {
        write32Mask(base, 0x1a2c, 0x00600000, 1);
        write32Mask(base, 0x1a2c, 0x00060000, 1);
    }

    if (rx_path == 0x01) {
        write32Mask(base, 0x1a04, 0x0f000000, 0); // REG_RXCCKSEL
    } else if (rx_path == 0x02) {
        write32Mask(base, 0x1a04, 0x0f000000, 5);
    } else if (rx_path == 0x03) {
        write32Mask(base, 0x1a04, 0x0f000000, 1);
    }

    if (rx_path == 0x01 || rx_path == 0x02) {
        write32Mask(base, 0x1d30, 0x300, 0); // REG_RXFNCTL
        write32Mask(base, 0x1d30, 0x600000, 0);
        write32Mask(base, 0x0c44, 1 << 17, 0); // REG_AGCSWSH
        write32Mask(base, 0x0c54, 1 << 20, 0); // REG_ANTWTPD
        write32Mask(base, 0x0c38, 1 << 24, 0); // REG_MRCM
    } else if (rx_path == 0x03) {
        write32Mask(base, 0x1d30, 0x300, 1);
        write32Mask(base, 0x1d30, 0x600000, 1);
        write32Mask(base, 0x0c44, 1 << 17, 1);
        write32Mask(base, 0x0c54, 1 << 20, 1);
        write32Mask(base, 0x0c38, 1 << 24, 1);
    }
    write32Mask(base, 0x0824, 0x0f000000, rx_path);
    write32Mask(base, 0x0824, 0x000f0000, rx_path);

    if (tx_path == 0x01) {
        write32Mask(base, 0x1a04, 0xf0000000, 8);
    } else if (tx_path == 0x02) {
        write32Mask(base, 0x1a04, 0xf0000000, 4);
    } else {
        if (is_tx2_path) {
            write32Mask(base, 0x1a04, 0xf0000000, 12);
        } else {
            write32Mask(base, 0x1a04, 0xf0000000, 8); // Match Linux 1SS CCK path A
        }
    }

    if (tx_path == 0x01) {
        write32Mask(base, 0x0820, 0xff, 0x11); // REG_ANTMAP0
        write32Mask(base, 0x1e2c, 0xff, 0);   // REG_TXLGMAP
    } else if (tx_path == 0x02) {
        write32Mask(base, 0x0820, 0xff, 0x12);
        write32Mask(base, 0x1e2c, 0xff, 0);
    } else {
        write32Mask(base, 0x0820, 0xff, 0x31);
        write32Mask(base, 0x1e2c, 0xffff, 0x0400);
    }

    mmioWrite16(base, 0x0002, mmioRead16(base, 0x0002) | 0x01); // REG_SYS_FUNC_EN |= BIT_FEN_BB_RSTB
    mmioWrite16(base, 0x0002, mmioRead16(base, 0x0002) & ~0x01);
    mmioWrite16(base, 0x0002, mmioRead16(base, 0x0002) | 0x01);

    uint32_t igi = mmioRead32(base, 0x1d70) & 0x7f; // REG_RXIGI
    if (igi < 0x1c || igi > 0x50) igi = 0x1c;
    write32Mask(base, 0x1d70, 0x7f, igi - 2);
    write32Mask(base, 0x1d70, 0x7f00, igi - 2);
    write32Mask(base, 0x1d70, 0x7f, igi);
    write32Mask(base, 0x1d70, 0x7f00, igi);
}

void programChannelRf(IOVirtualAddress base, uint32_t rf_reg18_a, uint32_t rf_reg18_b, uint32_t rf_rxbb) {
    write32Mask(base, 0x1c90, 0x100, 0); // REG_RSTB, BIT_RSTB_3WIRE = 0

    writeRfMask(base, 0, 0xee, 0x04, 0x01); // RF_LUTWE2
    writeRfMask(base, 0, 0x33, 0x1f, 0x12); // RF_LUTWA
    writeRfMask(base, 0, 0x3f, 0xfffff, rf_rxbb); // RF_LUTWD0
    writeRfMask(base, 0, 0xee, 0x04, 0x00);

    writeRfMask(base, 1, 0xee, 0x04, 0x01);
    writeRfMask(base, 1, 0x33, 0x1f, 0x12);
    writeRfMask(base, 1, 0x3f, 0xfffff, rf_rxbb);
    writeRfMask(base, 1, 0xee, 0x04, 0x00);

    writeRfMask(base, 0, 0x18, 0xfffff, rf_reg18_a);
    writeRfMask(base, 1, 0x18, 0xfffff, rf_reg18_b);

    write32Mask(base, 0x1c90, 0x100, 1);
    write32Mask(base, 0x1830, 0x20000000, 1); // REG_ANAPAR_A, BIT_ANAPAR_UPDATE
    write32Mask(base, 0x4130, 0x20000000, 1); // REG_ANAPAR_B, BIT_ANAPAR_UPDATE
    IODelay(1000);
}

bool checkPositive(uint32_t cond_w0, uint32_t cond2_w1, uint8_t rfeOption, uint32_t cutVersion) {
    (void)cond2_w1;
    uint32_t cond_rfe = cond_w0 & 0xFF;
    uint32_t cond_intf = (cond_w0 >> 8) & 0x0F;
    uint32_t cond_pkg = (cond_w0 >> 12) & 0x0F;
    uint32_t cond_cut = (cond_w0 >> 24) & 0x0F;

    if (cond_cut && cond_cut != cutVersion)
        return false;

    if (cond_pkg && cond_pkg != 15)
        return false;

    if (cond_intf && cond_intf != 1) // INTF_PCIE is 1
        return false;

    if (cond_rfe != rfeOption)
        return false;

    return true;
}

void loadTable(IOVirtualAddress base, const uint32_t *data, uint32_t size, uint8_t type, uint8_t rf_path,
               uint8_t rfeOption, uint32_t cutVersion) {
    uint32_t entries = size / 2;
    bool is_matched = true;
    bool is_skipped = false;

    uint32_t pos_cond_val = 0;
    uint32_t pos_cond2_val = 0;

    for (uint32_t i = 0; i < entries; i++) {
        uint32_t w0 = data[i * 2];
        uint32_t w1 = data[i * 2 + 1];

        bool pos = (w0 >> 31) & 1;
        bool neg = (w0 >> 30) & 1;
        uint32_t branch = (w0 >> 28) & 3;

        if (pos) {
            switch (branch) {
                case 3: // BRANCH_ENDIF
                    is_matched = true;
                    is_skipped = false;
                    break;
                case 2: // BRANCH_ELSE
                    is_matched = is_skipped ? false : true;
                    break;
                case 0: // BRANCH_IF
                case 1: // BRANCH_ELIF
                default:
                    pos_cond_val = w0;
                    pos_cond2_val = w1;
                    break;
            }
        } else if (neg) {
            if (!is_skipped) {
                if (checkPositive(pos_cond_val, pos_cond2_val, rfeOption, cutVersion)) {
                    is_matched = true;
                    is_skipped = true;
                } else {
                    is_matched = false;
                    is_skipped = false;
                }
            } else {
                is_matched = false;
            }
        } else if (is_matched) {
            if (type == 0) { // MAC
                mmioWrite8(base, w0, static_cast<uint8_t>(w1));
            } else if (type == 1) { // AGC
                mmioWrite32(base, w0, w1);
            } else if (type == 2) { // BB
                if (w0 == 0xfe) IODelay(50000);
                else if (w0 == 0xfd) IODelay(5000);
                else if (w0 == 0xfc) IODelay(1000);
                else if (w0 == 0xfb) IODelay(50);
                else if (w0 == 0xfa) IODelay(5);
                else if (w0 == 0xf9) IODelay(1);
                else mmioWrite32(base, w0, w1);
            } else if (type == 3) { // RF
                if (w0 == 0xffe) IODelay(50000);
                else if (w0 == 0xfe) IODelay(100);
                else {
                    writeRfMask(base, rf_path, w0, 0xFFFFF, w1);
                    IODelay(1);
                }
            }
        }
    }
}

bool initPhyHardware(IOVirtualAddress base, uint8_t rfeOption, uint32_t cutVersion,
                     uint8_t crystalCap, uint8_t thermA, uint8_t thermB,
                     uint8_t paBias2gA, uint8_t paBias2gB, uint8_t paBias5gA, uint8_t paBias5gB) {
    if (!base) return false;

    // 1. Power on BB/RF domains
    mmioWrite8(base, 0x0002, mmioRead8(base, 0x0002) | 0x03); // REG_SYS_FUNC_EN |= GLB_RST | RSTB
    mmioWrite8(base, 0x001F, mmioRead8(base, 0x001F) | 0x07); // REG_RF_CTRL
    mmioWrite32(base, 0x00EC, mmioRead32(base, 0x00EC) | 0x07000000); // REG_WLRF1

    // Disable RFK Power Save
    write32Mask(base, 0x1B00, 0x06, 0); // Select Path A (0)
    write32Mask(base, 0x1B08, 1 << 7, 1); // Disable power save (set BIT_PS_EN)
    write32Mask(base, 0x1B00, 0x06, 1); // Select Path B (1)
    write32Mask(base, 0x1B08, 1 << 7, 1); // Disable power save
    write32Mask(base, 0x1B00, 0x06, 0); // Restore path select to A

    // Pre init
    headerFileInit(base, true);

    // Load MAC, BB, and AGC tables
    loadTable(base, rtw8822c_mac, sizeof(rtw8822c_mac) / sizeof(uint32_t), 0, 0, rfeOption, cutVersion);
    loadTable(base, rtw8822c_bb, sizeof(rtw8822c_bb) / sizeof(uint32_t), 2, 0, rfeOption, cutVersion);
    loadTable(base, rtw8822c_agc, sizeof(rtw8822c_agc) / sizeof(uint32_t), 1, 0, rfeOption, cutVersion);

    // Crystal cap
    write32Mask(base, 0x1040, 0xfffc00,
                static_cast<uint32_t>(crystalCap) | (static_cast<uint32_t>(crystalCap) << 7));

    // Post init
    headerFileInit(base, false);

    // RFK table setup
    write32Mask(base, 0x1e24, 1U << 17, 1);
    write32Mask(base, 0x1cd0, 1U << 28, 1);
    write32Mask(base, 0x1cd0, 1U << 29, 1);
    write32Mask(base, 0x1cd0, 1U << 30, 1);
    write32Mask(base, 0x1cd0, 1U << 31, 0);

    loadTable(base, rtw8822c_array_mp_cal_init,
              sizeof(rtw8822c_array_mp_cal_init) / sizeof(uint32_t),
              2, 0, rfeOption, cutVersion);

    // Load RF path A and B
    loadTable(base, rtw8822c_rf_a, sizeof(rtw8822c_rf_a) / sizeof(uint32_t), 3, 0, rfeOption, cutVersion);
    loadTable(base, rtw8822c_rf_b, sizeof(rtw8822c_rf_b) / sizeof(uint32_t), 3, 1, rfeOption, cutVersion);

    // Config TRX mode
    configTrxMode(base, 0x03, 0x03);

    // Thermal trim
    if (thermA != 0xFF) {
        uint8_t therm_val = (thermA >> 1) & 0x07;
        therm_val |= (thermA & 0x01) << 3;
        writeRfMask(base, 0, 0x43, 0xF0000, therm_val);
    }
    if (thermB != 0xFF) {
        uint8_t therm_val = (thermB >> 1) & 0x07;
        therm_val |= (thermB & 0x01) << 3;
        writeRfMask(base, 1, 0x43, 0xF0000, therm_val);
    }

    // PA Bias trim
    if (paBias2gA != 0xFF) {
        writeRfMask(base, 0, 0x60, 0xF000, paBias2gA & 0x0F);
    }
    if (paBias2gB != 0xFF) {
        writeRfMask(base, 1, 0x60, 0xF000, paBias2gB & 0x0F);
    }
    if (paBias5gA != 0xFF) {
        writeRfMask(base, 0, 0x60, 0xF0000, paBias5gA & 0x0F);
    }
    if (paBias5gB != 0xFF) {
        writeRfMask(base, 1, 0x60, 0xF0000, paBias5gB & 0x0F);
    }

    OSSynchronizeIO();
    return true;
}

uint32_t readRfMask(IOVirtualAddress base, uint8_t path, uint32_t addr, uint32_t mask) {
    uint32_t base_addr = (path == 0) ? 0x3C00 : 0x4C00;
    uint32_t direct_addr = base_addr + ((addr & 0xFF) << 2);
    return read32Mask(base, direct_addr, mask & 0xFFFFF);
}

bool sendH2CPacket(IOVirtualAddress base,
                   IOBufferMemoryDescriptor *h2cqDesc,
                   IODMACommand *h2cqDmaCmd,
                   addr64_t h2cqPhysAddr,
                   IOBufferMemoryDescriptor *h2cPayloadDesc,
                   IODMACommand *h2cPayloadDmaCmd,
                   addr64_t h2cPayloadPhysAddr,
                   uint32_t &h2cqWp,
                   const uint8_t *packet,
                   uint32_t size) {
    if (!base || !h2cqDesc || !h2cqDmaCmd || !h2cPayloadDesc || !h2cPayloadDmaCmd || !packet || size == 0) {
        return false;
    }
    (void)h2cqPhysAddr;

    static constexpr uint32_t H2C_TX_DESC_SIZE = 48;

    uint32_t slot = h2cqWp % 128;
    uint32_t payload_offset = slot * 128;
    if (size > 128U - H2C_TX_DESC_SIZE || h2cqDesc->getLength() < (slot + 1U) * 16 ||
        h2cPayloadDesc->getLength() < payload_offset + H2C_TX_DESC_SIZE + size) return false;

    // 1. Construct 48-byte TX packet descriptor
    uint32_t tx_desc[12];
    memset(tx_desc, 0, sizeof(tx_desc));
    // w0: tx_pkt_size = size
    tx_desc[0] = size & 0xFFFFU;
    // w1: qsel = TX_DESC_QSEL_H2C (19)
    tx_desc[1] = 19U << 8;

    uint8_t *payloadVirt = static_cast<uint8_t *>(h2cPayloadDesc->getBytesNoCopy());
    memcpy(payloadVirt + payload_offset, tx_desc, H2C_TX_DESC_SIZE);
    memcpy(payloadVirt + payload_offset + H2C_TX_DESC_SIZE, packet, size);

    if (h2cPayloadDmaCmd->synchronize(kIODirectionOut) != kIOReturnSuccess) return false;

    // 2. Format a 16-byte PCIe Buffer Descriptor in H2CQ Ring (2x 8-byte descriptors)
    struct __attribute__((packed)) {
        uint16_t buf_size;
        uint16_t psb_len;
        uint32_t dma;
    } bd[2];

    uint16_t psb_len = static_cast<uint16_t>(((H2C_TX_DESC_SIZE + size) - 1) / 128 + 1);

    bd[0].buf_size = static_cast<uint16_t>(H2C_TX_DESC_SIZE);
    bd[0].psb_len  = psb_len;
    bd[0].dma      = static_cast<uint32_t>((h2cPayloadPhysAddr + payload_offset) & 0xFFFFFFFF);

    bd[1].buf_size = static_cast<uint16_t>(size);
    bd[1].psb_len  = 0;
    bd[1].dma      = static_cast<uint32_t>((h2cPayloadPhysAddr + payload_offset + H2C_TX_DESC_SIZE) & 0xFFFFFFFF);

    uint8_t *ringVirt = static_cast<uint8_t *>(h2cqDesc->getBytesNoCopy());
    uint32_t entry_offset = slot * 16;
    memcpy(ringVirt + entry_offset, bd, 16);

    if (h2cqDmaCmd->synchronize(kIODirectionOut) != kIOReturnSuccess) return false;
    OSSynchronizeIO();

    // 3. Write incremented WP to H2CQ index register (0x132C)
    h2cqWp++;
    uint32_t host_idx = h2cqWp & 0xFFF;
    mmioWrite16(base, 0x132C, static_cast<uint16_t>(host_idx));

    // Poll up to 10ms for hardware to fetch packet (hw_idx catches up to host_idx)
    bool dma_ok = false;
    for (int i = 0; i < 1000; i++) {
        uint32_t last_idx_reg = mmioRead32(base, 0x132C);
        uint32_t hw_idx = (last_idx_reg >> 16) & 0xFFF;
        if (hw_idx == host_idx) {
            dma_ok = true;
            break;
        }
        IODelay(10);
    }

    return dma_ok;
}

bool sendGeneralInfo(IOVirtualAddress base,
                    IOBufferMemoryDescriptor *h2cqDesc,
                    IODMACommand *h2cqDmaCmd,
                    addr64_t h2cqPhysAddr,
                    IOBufferMemoryDescriptor *h2cPayloadDesc,
                    IODMACommand *h2cPayloadDmaCmd,
                    addr64_t h2cPayloadPhysAddr,
                    uint32_t &h2cqWp,
                    uint8_t &h2cSeq) {
    alignas(uint32_t) uint8_t h2c_pkt[32];
    memset(h2c_pkt, 0, 32);

    uint32_t *pkt32 = reinterpret_cast<uint32_t *>(h2c_pkt);
    // Word 0: category[6:0]=0x01, cmd_id[15:8]=0xFF, sub_id[31:16]=0x0D
    pkt32[0] = 0x01U | (0xFFU << 8) | (static_cast<uint32_t>(0x0DU) << 16);
    // Word 1: total_len[15:0]=12, seq[31:16]=h2cSeq
    pkt32[1] = 12U | (static_cast<uint32_t>(h2cSeq) << 16);
    // Word 2: GENERAL_INFO_SET_FW_TX_BOUNDARY[23:16]=56 (1994 - 1938)
    pkt32[2] = 56U << 16;
    h2cSeq++;

    return sendH2CPacket(base, h2cqDesc, h2cqDmaCmd, h2cqPhysAddr,
                         h2cPayloadDesc, h2cPayloadDmaCmd, h2cPayloadPhysAddr,
                         h2cqWp, h2c_pkt, 32);
}

bool sendPhyDmInfo(IOVirtualAddress base,
                   IOBufferMemoryDescriptor *h2cqDesc,
                   IODMACommand *h2cqDmaCmd,
                   addr64_t h2cqPhysAddr,
                   IOBufferMemoryDescriptor *h2cPayloadDesc,
                   IODMACommand *h2cPayloadDmaCmd,
                   addr64_t h2cPayloadPhysAddr,
                   uint32_t &h2cqWp,
                   uint8_t &h2cSeq,
                   uint8_t rfeOption,
                   uint32_t cutVersion) {
    alignas(uint32_t) uint8_t h2c_pkt[32];
    memset(h2c_pkt, 0, 32);

    uint32_t *pkt32 = reinterpret_cast<uint32_t *>(h2c_pkt);
    // Word 0: category[6:0]=0x01, cmd_id[15:8]=0xFF, sub_id[31:16]=0x11
    pkt32[0] = 0x01U | (0xFFU << 8) | (static_cast<uint32_t>(0x11U) << 16);
    // Word 1: total_len[15:0]=16, seq[31:16]=h2cSeq
    pkt32[1] = 16U | (static_cast<uint32_t>(h2cSeq) << 16);
    // Word 2: rfe_option[7:0], rf_type[15:8]=2 (2T2R), cut[23:16], tx_path[27:24]=3, rx_path[31:28]=3
    uint32_t firmwareRfType = 2U; // 2T2R
    uint32_t rfPathMask = 0x03;
    pkt32[2] = (rfeOption & 0xFFU) | (firmwareRfType << 8) |
               ((cutVersion & 0xFFU) << 16) |
               (rfPathMask << 24) | (rfPathMask << 28);
    h2cSeq++;

    return sendH2CPacket(base, h2cqDesc, h2cqDmaCmd, h2cqPhysAddr,
                         h2cPayloadDesc, h2cPayloadDmaCmd, h2cPayloadPhysAddr,
                         h2cqWp, h2c_pkt, 32);
}

RtwMgmtTx::Result transmitMgmtFrame(IOVirtualAddress base,
                       IOBufferMemoryDescriptor *mgmtDesc,
                       IODMACommand *mgmtDmaCmd,
                       addr64_t mgmtPhysAddr,
                       IOBufferMemoryDescriptor *mgmtPayloadDesc,
                       IODMACommand *mgmtPayloadDmaCmd,
                       addr64_t mgmtPayloadPhysAddr,
                       RtwMgmtTx &queue,
                       const uint8_t *frame,
                       uint32_t len,
                       bool is5GHz,
                       const RtwMgmtTx::ReportRequest *report = nullptr,
                       RtwMgmtTx::Receipt *receipt = nullptr,
                       const RtwMgmtTx::FramePolicy *policy = nullptr) {
    if (receipt) *receipt = {};
    if (!base || !mgmtDesc || !mgmtDmaCmd || !mgmtPayloadDesc || !mgmtPayloadDmaCmd ||
        !mgmtPhysAddr || mgmtPhysAddr > UINT32_MAX - (128U * 16 - 1))
        return RtwMgmtTx::Result::InvalidBuffer;
    struct SubmissionIO {
        IOVirtualAddress base;
        IODMACommand *payloadDMA, *ringDMA;
        uint32_t readIndices() { return mmioRead32(base, 0x03b0); }
        bool syncPayload() { return payloadDMA->synchronize(kIODirectionOut) == kIOReturnSuccess; }
        bool syncRing() { return ringDMA->synchronize(kIODirectionOut) == kIOReturnSuccess; }
        void publishWrite(uint16_t index) {
            OSSynchronizeIO();
            mmioWrite16(base, 0x03b0, index);
            OSSynchronizeIO();
        }
    } io{base, mgmtPayloadDmaCmd, mgmtDmaCmd};
    RtwMgmtTx::Buffers buffers{
        static_cast<uint8_t *>(mgmtDesc->getBytesNoCopy()), size_t(mgmtDesc->getLength()),
        static_cast<uint8_t *>(mgmtPayloadDesc->getBytesNoCopy()), size_t(mgmtPayloadDesc->getLength()),
        mgmtPayloadPhysAddr};
    return queue.submit(buffers, frame, len, is5GHz, io, report, receipt, policy);
}

bool setChannelHw(IOVirtualAddress base, uint32_t channel, uint32_t flags,
                  uint8_t bandwidth, uint8_t primaryChannelIndex,
                  RtwChannel20Readback *diagnostic = nullptr) {
    if (!bandwidth && !RtwStationPolicy::allows(channel)) return false;
    RtwChannel20 config;
    RtwChannel20Readback readback;
    readback.channel = channel;
    readback.mismatch = 1U << 31;
    if (diagnostic) *diagnostic = readback;
    if (!base || !RtwChannel20::make(channel, flags, bandwidth, primaryChannelIndex, config))
        return false;

    bool is5GHz = channel > 14;

    uint32_t orig_a = readRfMask(base, 0, 0x18, 0xfffff);
    uint32_t orig_b = readRfMask(base, 1, 0x18, 0xfffff);

    if (orig_a == 0xfffff || orig_b == 0xfffff ||
        orig_a == UINT32_MAX || orig_b == UINT32_MAX) {
        readback.mismatch = 1U << 30;
        readback.rf[0] = orig_a; readback.rf[1] = orig_b;
        if (diagnostic) *diagnostic = readback;
        return false;
    }

    for (const auto &field : config.fields)
        write32Mask(base, field.address, field.mask, field.value);

    // 2.4 GHz + 20 MHz BB setup
    if (!is5GHz) {
        write32Mask(base, 0x18ac, 0x0000f000, 0x05); // RXAGC CCK A
        write32Mask(base, 0x41ac, 0x0000f000, 0x05); // RXAGC CCK B

        write32Mask(base, 0x1a20, 0xFFFF0000, 0x5284);
        write32Mask(base, 0x1a24, 0xFFFFFFFF, 0x3e18fec8);
        write32Mask(base, 0x1a28, 0x0000FFFF, 0x0a88);
        write32Mask(base, 0x1a98, 0xFFFF0000, 0xacc4);
        write32Mask(base, 0x1a9c, 0x0000FFFF, 0xc8b2);
        write32Mask(base, 0x1aa0, 0xFFFFFFFF, 0x00faf0de);
        write32Mask(base, 0x1aac, 0xFFFFFFFF, 0x00122344);
        write32Mask(base, 0x1ab0, 0xFFFFFFFF, 0x0fffffff);

    }
    const RtwStationPolicy::Width width{uint8_t(channel),bandwidth,primaryChannelIndex};
    // rtw8822c_set_channel_bb, then rtw_set_channel_mac. Clear stale
    // sideband and width selectors on every return to the primary.
    if (!bandwidth) {
        write32Mask(base,0x0810,0x3ff0,0x19b);
        write32Mask(base,0x09b4,0x700,7);
        write32Mask(base,0x09b4,0x700000,6);
    }
    write32Mask(base,0x1a00,1U<<4,bandwidth == 1 && primaryChannelIndex == 1);
    write32Mask(base,0x09b0,0x0f,5U*bandwidth);
    write32Mask(base,0x09b0,0xc0,0);
    write32Mask(base,0x09b0,0xff00,primaryChannelIndex*17U);
    write32Mask(base,0x1abc,1U<<30,bandwidth == 1);
    write32Mask(base,0x088c,0xf000,bandwidth == 2 ? 6 : 1);
    write32Mask(base,0x0cbc,1U<<21,bandwidth != 0);
    mmioWrite8(base,0x0483,width.dataSC());
    write32Mask(base,0x0668,0x180,bandwidth);
    write32Mask(base,0x0024,0x00300000,0);
    mmioWrite8(base,0x055c,80);
    mmioWrite8(base,0x0638,80);

    // Program synthesizer frequency and latch analog receiver parameters
    programChannelRf(base, config.rfValue(orig_a), config.rfValue(orig_b), 0x18-8*bandwidth);

    // Max-coverage RX IGI (0x1c, matching rtw88 DIG_CVRG_MIN) + rtw8822c_toggle_igi()
    constexpr uint32_t kRtwRxIgi = 0x1c;
    write32Mask(base, 0x1d70, 0x7f, kRtwRxIgi - 2);
    write32Mask(base, 0x1d70, 0x7f00, kRtwRxIgi - 2);
    write32Mask(base, 0x1d70, 0x7f, kRtwRxIgi);
    write32Mask(base, 0x1d70, 0x7f00, kRtwRxIgi);

    OSSynchronizeIO();
    readback.mismatch = 0;
    if (mmioRead8(base,0x0483) != width.dataSC() ||
        (mmioRead32(base,0x0668) & 0x180) != (uint32_t(bandwidth)<<7) ||
        (mmioRead32(base,0x09b0) & 0xffcf) != (primaryChannelIndex*0x1100U + 5U*bandwidth))
        readback.mismatch |= 1U << 16;
    for (unsigned path = 0; path < 2; ++path) {
        readback.rf[path] = readRfMask(base, static_cast<uint8_t>(path), 0x18, 0xfffff);
        if (!config.matchesRF(readback.rf[path])) readback.mismatch |= 1U << path;
    }
    for (size_t i = 0; i < RtwChannel20::FieldCount; ++i) {
        readback.bb[i] = mmioRead32(base, config.fields[i].address);
        if (!RtwChannel20::matches(config.fields[i], readback.bb[i]))
            readback.mismatch |= 1U << (i + 2);
    }
    if (diagnostic) *diagnostic = readback;
    return readback.mismatch == 0;
}

void maskAndAckInterrupts(IOVirtualAddress base, uint32_t *h0, uint32_t *h1, uint32_t *h2, uint32_t *h3) {
    if (!base) return;
    mmioWrite32(base, 0x00B0, 0);
    mmioWrite32(base, 0x00B8, 0);
    mmioWrite32(base, 0x10B8, 0);
    OSSynchronizeIO();
    uint32_t val0 = mmioRead32(base, 0x00B4);
    uint32_t val1 = mmioRead32(base, 0x00BC);
    uint32_t val2 = mmioRead32(base, 0x10B4);
    uint32_t val3 = mmioRead32(base, 0x10BC);
    if (val0) mmioWrite32(base, 0x00B4, val0);
    if (val1) mmioWrite32(base, 0x00BC, val1);
    if (val2) mmioWrite32(base, 0x10B4, val2);
    if (val3) mmioWrite32(base, 0x10BC, val3);
    OSSynchronizeIO();
    if (h0) *h0 = val0;
    if (h1) *h1 = val1;
    if (h2) *h2 = val2;
    if (h3) *h3 = val3;
}

} // namespace

bool RTL8822CSkywalk::init(OSDictionary *dictionary) {
    if (!rtwTargetMatchesBoot()) return false;
    _nativeInitEntered = true;
    if (!nativeControllerInit(this, dictionary)) return false;
    _rxLock = IOLockAlloc();
    if (!_rxLock) return false;
    _txLock = IOLockAlloc();
    _rxScanCacheLock = IOLockAlloc();
    _rxScanStorage = new RtwRxScanStorage;
    _joinStorage = new RtwJoinStorage;
    _rxDataBatch = new RtwRxDataBatch;
    if (!_txLock || !_rxScanCacheLock || !_rxScanStorage || !_joinStorage || !_rxDataBatch) return false;
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Scan.Cache.CacheContended", false);
    setProperty("RTL8822C.Debug.Scan.Cache.ResultCount", static_cast<uint64_t>(0), 32);
    setProperty("RTL8822C.Debug.Rx.Service.EntryOpen", false);
    setProperty("RTL8822C.Debug.Rx.Service.LockContended", false);
    setProperty("RTL8822C.Debug.Rx.Ring.InvalidIndex", static_cast<uint64_t>(0), 64);
    setProperty("RTL8822C.Debug.Rx.Ring.SyncFailures", static_cast<uint64_t>(0), 64);
#endif
    return true;
}

static inline bool isValidKernelPointer(const void *p) {
    uintptr_t addr = reinterpret_cast<uintptr_t>(p);
    return (addr >= 0xffffff8000000000ULL && addr <= 0xffffffffffffff00ULL);
}

static const void *nativePointerAt(const void *base, size_t offset) {
    if (!isValidKernelPointer(base)) return nullptr;
    const void *value = *reinterpret_cast<const void *const *>(
        reinterpret_cast<const uint8_t *>(base) + offset);
    return isValidKernelPointer(value) ? value : nullptr;
}

static OSObject *nativeObjectAt(const void *base, size_t offset, const char *className) {
    const auto *object = static_cast<const OSObject *>(nativePointerAt(base, offset));
    return object ? static_cast<OSObject *>(object->metaCast(className)) : nullptr;
}

struct WCLScanRoute24G720 {
    OSObject *glue = nullptr;
    OSObject *wclGlue = nullptr;
    OSObject *controller = nullptr;
    OSObject *scanManager = nullptr;
};

static bool resolveWCLScanRoute(RTL8822CSkywalkInterface *iface,
                                IO80211WorkQueue *queue, WCLScanRoute24G720 &route) {
    if (!iface || !queue) return false;
    const void *ifIvars = nativePointerAt(iface, 0x110);
    if (nativeObjectAt(ifIvars, 0x38, "IO80211WorkQueue") != queue) return false;

    route.glue = nativeObjectAt(ifIvars, 0xd8, "IO80211Glue");
    if (!route.glue) return false;
    const void *glueIvars = nativePointerAt(route.glue, 0x18);
    if (nativeObjectAt(glueIvars, 0x38, "IO80211WorkQueue") != queue) return false;
    route.wclGlue = nativeObjectAt(glueIvars, 0x18, "WCLGlue");
    if (!route.wclGlue) return false;

    const void *commonIvars = nativePointerAt(route.glue, 0x10);
    if (nativeObjectAt(commonIvars, 0x10, "WCLGlue") != route.wclGlue) return false;

    const void *wclGlueIvars = nativePointerAt(route.wclGlue, 0x18);
    // +0x10 is the IO80211Glue backlink; initWcl stores WCL at +0x0.
    route.controller = nativeObjectAt(wclGlueIvars, 0x0, "WCLController");
    if (!route.controller) return false;
    const void *wclIvars = nativePointerAt(route.controller, 0x10);
    route.scanManager = nativeObjectAt(wclIvars, 0x28, "WCLScanManager");
    return route.scanManager != nullptr;
}

static bool validateWCLScanResultRoute(const WCLScanRoute24G720 &route) {
    const void *managerIvars = nativePointerAt(route.scanManager, 0x20);
    OSObject *cache = nativeObjectAt(managerIvars, 0x68, "WCLScanCacheStore");
    const void *cacheIvars = nativePointerAt(cache, 0x18);
    if (nativeObjectAt(cacheIvars, 0x10, "WCLController") != route.controller) return false;

    const void *wclIvars = nativePointerAt(route.controller, 0x10);
    OSObject *config = nativeObjectAt(wclIvars, 0x60, "WCLDeviceConfiguration");
    if (!nativePointerAt(config, 0x10)) return false;

    const void *baseCacheIvars = nativePointerAt(cache, 0x10);
    OSObject *queue = nativeObjectAt(baseCacheIvars, 0x0, "IO80211Queue");
    return nativePointerAt(queue, 0x10) &&
           nativeObjectAt(baseCacheIvars, 0x10, "CCLogStream");
}

void RTL8822CSkywalk::free(void) {
    if (!_nativeInitEntered) {
        // Only C++ construction ran. OSObject balances metaclass accounting and
        // invokes the concrete destructor without entering an unqualified WLAN ABI.
        OSObject::free();
        return;
    }
    stopFrontend();
    if (_pmCall) {
        // Each queued PM invocation holds the controller until its callback exits.
        thread_call_free(_pmCall);
        _pmCall = nullptr;
    }
    for (UInt32 index = 0; index < kWMMQueueCount; ++index) {
        if (_mySkywalkRxQueues[index]) {
            reinterpret_cast<OSObject *>(_mySkywalkRxQueues[index])->release();
            _mySkywalkRxQueues[index] = nullptr;
        }
        if (_mySkywalkTxQueues[index]) {
            reinterpret_cast<OSObject *>(_mySkywalkTxQueues[index])->release();
            _mySkywalkTxQueues[index] = nullptr;
        }
    }
    if (_txCompletionQueue) {
        reinterpret_cast<OSObject *>(_txCompletionQueue)->release();
        _txCompletionQueue = nullptr;
    }
    if (_mySkywalkPool) {
        reinterpret_cast<OSObject *>(_mySkywalkPool)->release();
        _mySkywalkPool = nullptr;
    }
    if (_myPostOffice) {
        if (ivars && ivars->postOffice == _myPostOffice) ivars->postOffice = nullptr;
        OSSafeReleaseNULL(_myPostOffice);
    }
    if (_myWorkLoop) {
        _myWorkLoop->release();
        _myWorkLoop = nullptr;
    }
    OSSafeReleaseNULL(_myCommandGate);
    if (_myWorkQueue) {
        _myWorkQueue->release();
        _myWorkQueue = nullptr;
    }
    if (_rxLock) {
        IOLockFree(_rxLock);
        _rxLock = nullptr;
    }
    if (_txLock) {
        IOLockFree(_txLock);
        _txLock = nullptr;
    }
    if (_rxScanCacheLock) {
        IOLockFree(_rxScanCacheLock);
        _rxScanCacheLock = nullptr;
    }
    delete _rxScanStorage;
    _rxScanStorage = nullptr;
    _wpa.clear();
    delete _joinStorage;
    _joinStorage = nullptr;
    delete _rxDataBatch;
    _rxDataBatch = nullptr;
    nativeControllerFree(this);
}

IOReturn RTL8822CSkywalk::getHardwareAddress(IOEthernetAddress *address) {
#if RTW_SKYWALK_DEBUG
    if (_provider) {
        _provider->setProperty("RTL8822C.Debug.Controller.GetHardwareAddressCalled", true);
    }
#endif
    if (!address) {
        return kIOReturnBadArgument;
    }
    RtwRxTryLock guard(_rxLock);
    if (!guard.acquired()) return kIOReturnBusy;
    if (!_stationMacCoherent) return kIOReturnNotReady;
    if (!_hasStationAddress) return kIOReturnNotReady;
    bcopy(_macAddress, address->bytes, ETHER_ADDR_LEN);
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalk::requestStationMacAddress(
    RTL8822CSkywalkInterface *iface, const ether_addr &address) {
    if (!RtwStationMac::valid(address.octet)) return kIOReturnBadArgument;
    if (!_myWorkQueue || !iface) return kIOReturnNotReady;
    ether_addr owned = address;
    // No RX mutex held while entering the native serial queue.
    IOReturn result = IO80211WorkQueue_runAction(_myWorkQueue,
        &RTL8822CSkywalk::stationMacActionOnWorkQueue,
        this, iface, &owned, nullptr, nullptr);
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Station.Mac.RequestStatus", static_cast<uint32_t>(result), 32);
#endif
    return result;
}

IOReturn RTL8822CSkywalk::stationMacActionOnWorkQueue(
    OSObject *owner, void *iface, void *address, void *, void *) {
    auto *driver = OSDynamicCast(RTL8822CSkywalk, owner);
    if (!driver || !address || iface != driver->_mySkywalkIf) return kIOReturnBadArgument;
    return driver->handleStationMacAddress(driver->_mySkywalkIf,
                                        *static_cast<const ether_addr *>(address));
}

IOReturn RTL8822CSkywalk::handleStationMacAddress(
    RTL8822CSkywalkInterface *iface, const ether_addr &address) {
    RtwRxTryLock guard(_rxLock);
    if (!guard.acquired()) return kIOReturnBusy;
    if (isInactive() || !_rxEntryOpen || !_stationMacCoherent || !_pciDevice || !_mmioBase ||
        !iface || !iface->getBSDInterface()) return kIOReturnNotReady;
    if (_scanCompletion.phase() != RtwScanCompletion::Phase::Idle ||
        __atomic_load_n(&_joinOwnsRadio, __ATOMIC_ACQUIRE)) return kIOReturnBusy;

    // Require the old address to have left both device submission paths.
    IOLockLock(_txLock);
    const bool beqHealthy = !_txCompletionFault && _dataTx.observe(mmioRead32(_mmioBase, 0x03a8));
    const bool beqBusy = _dataTx.pending() != 0;
    IOLockUnlock(_txLock);
    if (!beqHealthy) return kIOReturnIOError;
    if (beqBusy) return kIOReturnBusy;
    // Register fields are 12 bits; reject out-of-range values instead of wrapping.
    const uint32_t indices = mmioRead32(_mmioBase, 0x03b0);
    if (!_mgmtTx.observe(indices)) return kIOReturnIOError;
    if (_mgmtTx.pending()) return kIOReturnBusy;

    struct AddressIO {
        IOVirtualAddress base;
        RTL8822CSkywalkInterface *iface;
        IOReturn nativeResult = kIOReturnSuccess;
        void read(uint8_t *out) {
            for (unsigned i = 0; i < 6; ++i) out[i] = mmioRead8(base, 0x0610 + i);
        }
        void write(const uint8_t *value) {
            for (unsigned i = 0; i < 6; ++i) mmioWrite8(base, 0x0610 + i, value[i]);
            OSSynchronizeIO();
        }
        bool publish(const uint8_t *value) {
            ether_addr mac;
            memcpy(mac.octet, value, 6);
            const IOReturn result = iface->setLinkLayerAddress(&mac);
            if (result != kIOReturnSuccess) nativeResult = result;
            return result == kIOReturnSuccess;
        }
    } io{_mmioBase, iface};
    const auto result = RtwStationMac::change(_macAddress, address.octet, io);
    if (result == RtwStationMac::Result::Committed) {
        ether_addr committed = address;
        iface->setHardwareAddress(&committed); // Local mirror only, no native recursion.
    } else if (result == RtwStationMac::Result::PriorMismatch ||
               result == RtwStationMac::Result::RollbackFailure) {
        // No further probes/RX access after losing the address invariant.
        // Resource release still follows normal stop/free, not this callback.
        _rxEntryOpen = false;
        _stationMacCoherent = false;
    }
#if RTW_SKYWALK_DEBUG
    uint8_t readback[6]; io.read(readback);
    ether_addr requested = address;
    setProperty("RTL8822C.Debug.Station.Mac.TransactionStatus", static_cast<uint32_t>(result), 32);
    setProperty("RTL8822C.Debug.Station.Mac.Requested", requested.octet, 6);
    setProperty("RTL8822C.Debug.Station.Mac.Readback", readback, 6);
    setProperty("RTL8822C.Debug.Station.Mac.Current", _macAddress, 6);
    setProperty("RTL8822C.Debug.Station.Mac.LinkLayerReturn", static_cast<uint32_t>(io.nativeResult), 32);
#endif
    if (result == RtwStationMac::Result::Committed) return kIOReturnSuccess;
    if (result == RtwStationMac::Result::InvalidAddress) return kIOReturnBadArgument;
    if (result == RtwStationMac::Result::LinkLayerFailure) return io.nativeResult;
    return kIOReturnIOError;
}

IOReturn RTL8822CSkywalk::enable(IONetworkInterface *) {
#if RTW_SKYWALK_DEBUG
    if (_provider) _provider->setProperty("RTL8822C.Debug.Controller.EnableCalled", true);
#endif
    return kIOReturnUnsupported;
}

IOReturn RTL8822CSkywalk::disable(IONetworkInterface *) {
#if RTW_SKYWALK_DEBUG
    if (_provider) _provider->setProperty("RTL8822C.Debug.Controller.DisableCalled", true);
#endif
    return kIOReturnUnsupported;
}

IOReturn RTL8822CSkywalk::getMaxPacketSize(UInt32 *maxSize) const {
    if (!maxSize) return kIOReturnBadArgument;
    *maxSize = 1500;
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalk::getMinPacketSize(UInt32 *minSize) const {
    if (!minSize) return kIOReturnBadArgument;
    *minSize = 14;
    return kIOReturnSuccess;
}

void RTL8822CSkywalk::getPacketBufferConstraints(IOPacketBufferConstraints *constraints) const {
    if (!constraints) return;
    constraints->alignStart = kIOPacketBufferAlign1;
    constraints->alignLength = kIOPacketBufferAlign1;
}

IOService *RTL8822CSkywalk::probe(IOService *provider, SInt32 *score) {
    (void)score;
    if (!rtwTargetMatchesBoot()) return nullptr;
    IOPCIDevice *pci = OSDynamicCast(IOPCIDevice, provider);
    if (!pci) return nullptr;
    UInt32 vendor = 0, device = 0;
    if (!RtwReadPublishedPCIValue(pci->getProperty("vendor-id"), &vendor) ||
        !RtwReadPublishedPCIValue(pci->getProperty("device-id"), &device) ||
        vendor != 0x10EC || device != 0xC822) {
        return nullptr;
    }
#if RTW_SKYWALK_DEBUG
    pci->setProperty("RTL8822C.Debug.Startup.DriverVersion", RTW_KEXT_VERSION);
    pci->setProperty("RTL8822C.Debug.Startup.ProbeCalled", true);
    pci->setProperty("RTL8822C.Debug.Pci.Stage", "native-pci-probe");
    pci->setProperty("RTL8822C.Debug.Pci.Result", "not-attempted");
    pci->setProperty("RTL8822C.Debug.Pci.Attempt", static_cast<uint64_t>(0), 32);
#endif
    return this;
}

bool RTL8822CSkywalk::start(IOService *provider) {
    if (!provider || _provider || __atomic_load_n(&_stopping, __ATOMIC_ACQUIRE)) return false;
    _provider = provider;
    const bool ready = startFrontend(provider);
#if RTW_SKYWALK_DEBUG
    provider->setProperty("RTL8822C.Debug.Startup.FrontendReady", ready);
    if (!ready && !provider->getProperty("RTL8822C.Debug.Startup.Failure"))
        provider->setProperty("RTL8822C.Debug.Startup.Failure", "frontend-initialization");
#endif
    if (ready) return true;
    stopFrontend();
    return false;
}

bool RTL8822CSkywalk::startFrontend(IOService *provider) {
    if (provider) {
#if RTW_SKYWALK_DEBUG
        provider->removeProperty("RTL8822C.Debug.Startup.Failure");
        provider->setProperty("RTL8822C.Debug.Startup.StartCalled", true);
        provider->setProperty("RTL8822C.Debug.Pci.Attempt", 1U, 32);
        provider->setProperty("RTL8822C.Debug.Pci.Stage", "hardware-start");
#endif

        // Pre-start: Discover PCI hardware, execute power-on sequence, read EFUSE MAC address
        if (!discoverAndMapPCIMMIO()) {
#if RTW_SKYWALK_DEBUG
            provider->setProperty("RTL8822C.Debug.Pci.Result", "hardware-prerequisite-failed");
            provider->setProperty("RTL8822C.Debug.Startup.Failure", "hardware-prerequisite-failed");
#endif
            return false;
        }

        // Initial inspection is complete; publish coherent resources before callbacks.
        __atomic_store_n(&_radioPowerOn, 1U, __ATOMIC_RELEASE);
        IOLockLock(_rxLock);
        _rxEntryOpen = _mmioBase && _rxRingDesc && _rxRingDma && _rxBuffers.ready();
#if RTW_SKYWALK_DEBUG
        provider->setProperty("RTL8822C.Debug.Pci.Result", "hardware-initialized");
        setProperty("RTL8822C.Debug.Rx.Service.EntryOpen", _rxEntryOpen);
#endif
        IOLockUnlock(_rxLock);

        if (!createWorkQueue()) {
#if RTW_SKYWALK_DEBUG
            if (provider) provider->setProperty("RTL8822C.Debug.Startup.Failure", "createWorkQueue failed");
#endif
            return false;
        }
        _pmCall = thread_call_allocate_with_options(pmCallout, this, THREAD_CALL_PRIORITY_KERNEL,
                                                    THREAD_CALL_OPTIONS_ONCE);
        if (!_pmCall) return false;
        if (!CreatePostOffice()) {
#if RTW_SKYWALK_DEBUG
            if (provider) provider->setProperty("RTL8822C.Debug.Startup.Failure", "CreatePostOffice failed");
#endif
            return false;
        }
        if (!getFaultReporterFromDriver()) {
#if RTW_SKYWALK_DEBUG
            if (provider) provider->setProperty("RTL8822C.Debug.Startup.Failure", "getFaultReporterFromDriver failed");
#endif
            return false;
        }
    }

    if (!IONetworkController::start(provider)) {
        return false;
    }
    _networkControllerStarted = true;

    // Native getSupportedMediaArray consumes the controller's retained dictionary.
    // This is the automatic WLAN medium, not an associated or active link.
    static_assert(kIOMediumIEEE80211Auto == 0x80, "24G720 BSD Wi-Fi media type");
    OSDictionary *media = OSDictionary::withCapacity(1);
    IONetworkMedium *automatic = IONetworkMedium::medium(kIOMediumIEEE80211Auto, 0);
    bool mediaPublished = media && automatic &&
        IONetworkMedium::addMedium(media, automatic) && publishMediumDictionary(media);
    OSSafeReleaseNULL(automatic);
    OSSafeReleaseNULL(media);
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Interface.Media.MediaPublished", mediaPublished);
#endif
    if (!mediaPublished) {
        return false;
    }

    if (!initializeScanCompletion()) {
        return false;
    }


    bool initialized = false;
    bool nativeInitialized = false;
    bool registrationInfoInitialized = false;
    IOReturn registrationResult = kIOReturnError;
    bool queueAllocated = false;
    UInt32 rxQueueCount = 0;
    UInt32 txQueueCount = 0;

    RTL8822CSkywalkInterface *candidate = OSTypeAlloc(RTL8822CSkywalkInterface);
#if RTW_SKYWALK_DEBUG
    if (provider) provider->setProperty("RTL8822C.Debug.Startup.CandidateAllocated", candidate != nullptr);
#endif
    if (!candidate) {
        return false;
    }

    initialized = candidate->init();
#if RTW_SKYWALK_DEBUG
    if (provider) provider->setProperty("RTL8822C.Debug.Startup.CandidateInited", initialized);
#endif
    if (!initialized) {
        candidate->release();
        return false;
    }

    ether_addr mac;
    memcpy(mac.octet, _macAddress, 6);
    candidate->setHardwareAddress(&mac);

    nativeInitialized = IO80211SkywalkInterface_init(candidate, this, &mac);

#if RTW_SKYWALK_DEBUG
    if (provider) provider->setProperty("RTL8822C.Debug.Startup.NativeInit", nativeInitialized);
#endif

    if (!nativeInitialized) {
        candidate->release();
        return false;
    }

    IO80211SkywalkInterface_setInterfaceRole(candidate, 1);
    bool controllerAttached = this->attachInterface(candidate, this);
#if RTW_SKYWALK_DEBUG
    if (provider) provider->setProperty("RTL8822C.Debug.Queues.ControllerAttachResult", controllerAttached);
#endif

    if (!controllerAttached) {
        candidate->release();
        return false;
    }

    bool registryAttached = candidate->attach(this);
#if RTW_SKYWALK_DEBUG
    if (provider) provider->setProperty("RTL8822C.Debug.Startup.RegistryAttached", registryAttached);
#endif
    if (!registryAttached) {
        candidate->release();
        return false;
    }

    _mySkywalkIf = candidate;
    candidate = nullptr;

    IOSkywalkEthernetInterface::RegistrationInfo registrationInfo;
    bzero(&registrationInfo, sizeof(registrationInfo));
    registrationInfoInitialized = _mySkywalkIf->initRegistrationInfo(&registrationInfo, 1, sizeof(registrationInfo));
#if RTW_SKYWALK_DEBUG
    if (provider) provider->setProperty("RTL8822C.Debug.Startup.RegistrationInfoInited", registrationInfoInitialized);
#endif

    if (registrationInfoInitialized) {
        // initRegistrationInfo uses its base-table fallback (Ethernet 0x20).
        // Set the audited field on our owned input before native registration.
        registrationInfo.initialMedia = kIOMediumIEEE80211Auto;
#if RTW_SKYWALK_DEBUG
        setProperty("RTL8822C.Debug.Interface.Media.InitialMedia", registrationInfo.initialMedia, 32);
#endif
        if (_mySkywalkIf->getHardwareAddress(&mac) != kIOReturnSuccess) return false;
        memcpy(registrationInfo.stationAddress, mac.octet, sizeof(registrationInfo.stationAddress));
        const RtwPoolOptions24G720 poolOptions = {256, 2048, 2048, 1, 1, 3, 0};
        _mySkywalkPool = IOSkywalkPacketBufferPool_withName("RTL8822CSkywalkPool", _mySkywalkIf, 1, &poolOptions);
#if RTW_SKYWALK_DEBUG
        if (provider) provider->setProperty("RTL8822C.Debug.Queues.PoolAllocated", _mySkywalkPool != nullptr);
#endif

        if (_mySkywalkPool) {
            static const uint32_t txWMMIdentifiers[kWMMQueueCount] = {
                0x00100080, 0x00000000, 0x00380100, 0x00400180
            };

            for (UInt32 index = 0; index < kWMMQueueCount; ++index) {
                _mySkywalkRxQueues[index] = IOSkywalkRxCompletionQueue_withPool(
                    _mySkywalkPool,
                    256,
                    0,
                    _mySkywalkIf,
                    RtwRxCompleteUnsupported,
                    this,
                    0
                );
                if (_mySkywalkRxQueues[index]) {
                    ++rxQueueCount;
                }
            }

            for (UInt32 index = 0; index < kWMMQueueCount; ++index) {
                _mySkywalkTxQueues[index] = IOSkywalkTxSubmissionQueue_withPool(
                    _mySkywalkPool,
                    256,
                    0,
                    _mySkywalkIf,
                    RtwTxAction1,
                    RtwTxSubmit,
                    this,
                    0,
                    txWMMIdentifiers[index]
                );
                if (_mySkywalkTxQueues[index]) {
                    ++txQueueCount;
                }
            }

            // Driver-side completion, shared by the four source queues. Keep the
            // registered native Nexus topology (four RX and four TX) intact.
            _txCompletionQueue = IOSkywalkTxCompletionQueue_withPool(
                _mySkywalkPool, 256, 0, _mySkywalkIf, RtwTxCompletePull, this, 0);
            queueAllocated = _txCompletionQueue && (rxQueueCount == kWMMQueueCount) &&
                             (txQueueCount == kWMMQueueCount);
#if RTW_SKYWALK_DEBUG
            if (provider) provider->setProperty("RTL8822C.Debug.Queues.QueueAllocated", queueAllocated);
            if (provider) {
                provider->setProperty("RTL8822C.Debug.Queues.RxQueueCount", rxQueueCount, 32);
                provider->setProperty("RTL8822C.Debug.Queues.TxQueueCount", txQueueCount, 32);
            }
#endif
            if (queueAllocated) {
                IOSkywalkPacketQueue *queues[kWMMQueueCount * 2] = {};
                for (UInt32 index = 0; index < kWMMQueueCount; ++index) {
                    queues[index] = reinterpret_cast<IOSkywalkPacketQueue *>(_mySkywalkRxQueues[index]);
                    queues[kWMMQueueCount + index] = reinterpret_cast<IOSkywalkPacketQueue *>(_mySkywalkTxQueues[index]);
                }

                registrationResult = _mySkywalkIf->registerEthernetInterface(
                    &registrationInfo,
                    queues,
                    kWMMQueueCount * 2,
                    reinterpret_cast<IOSkywalkPacketBufferPool *>(_mySkywalkPool),
                    reinterpret_cast<IOSkywalkPacketBufferPool *>(_mySkywalkPool),
                    0
                );

#if RTW_SKYWALK_DEBUG
                if (provider) {
                    provider->setProperty("RTL8822C.Debug.Queues.RegisterEthernetResult", registrationResult == kIOReturnSuccess);
                    provider->setProperty("RTL8822C.Debug.Queues.RegisterEthernetReturnCode", static_cast<uint64_t>(registrationResult), 32);
                }

#endif
                if (registrationResult == kIOReturnSuccess && !attachSkywalkQueuesToWorkLoop()) {
                    registrationResult = kIOReturnNoResources;
                }

                if (registrationResult == kIOReturnSuccess) {
#if RTW_SKYWALK_DEBUG
                    if (provider) provider->setProperty("RTL8822C.Debug.Startup.SuperStartCalled", true);
#endif

                    if (!_mySkywalkIf->start(this)) {
#if RTW_SKYWALK_DEBUG
                        if (provider) provider->setProperty("RTL8822C.Debug.Startup.Failure", "child_start_failed");
#endif
                        return false;
                    }
                    _childStarted = true;
#if RTW_SKYWALK_DEBUG
                    if (provider) provider->setProperty("RTL8822C.Debug.Startup.SuperStartCompleted", true);
#endif


                }
            }
        }
    }

    bool started = (registrationResult == kIOReturnSuccess);
#if RTW_SKYWALK_DEBUG
    provider->setProperty("RTL8822C.Debug.Startup.RegistrationSucceeded", started);
    provider->setProperty("RTL8822C.Debug.Startup.PostOfficeAvailable", _myPostOffice != nullptr);
#endif
    if (!started) {
        return false;
    }

    // The network base has already initialized and joined the PM tree.
    if (registerWithPolicyMaker(this) != kIOReturnSuccess) return false;
    // IO80211WorkQueue::getThread() is null on 24H32. Use the ordinary
    // Skywalk loop for the PCI event, and a separate WLAN timer for the drain.
    // Finish attaching everything before arming either hardware consumer.
    for (int index = 0, type = 0; index < 32 &&
         _pciDevice->getInterruptType(index, &type) == kIOReturnSuccess; ++index) {
        if (!(type & kIOInterruptTypePCIMessaged)) continue;
        auto *source = IOInterruptEventSource::interruptEventSource(this, radioInterrupt, _pciDevice, index);
        if (!source) continue;
        _irqTimer = IOTimerEventSource::timerEventSource(this, rxTimerAction);
        if (_irqTimer && _myWorkQueue->addEventSource(_irqTimer) == kIOReturnSuccess) {
            if (_skywalkWorkLoop->addEventSource(source) == kIOReturnSuccess) {
                _msi = source;
                break;
            }
            _myWorkQueue->removeEventSource(_irqTimer);
        }
        OSSafeReleaseNULL(_irqTimer);
        source->release();
    }
    if (!ivars) return false;
    if (!ivars->controllerMonitor)
        ivars->controllerMonitor = IO80211ControllerMonitor::withControllerAndProvider(this, provider);
    if (!ivars->controllerMonitor) return false;
    _rxSchedule.start();
    if (_rxTimer->setTimeoutMS(RtwRxSchedule::PollMS) != kIOReturnSuccess) return false;
#if RTW_SKYWALK_DEBUG
    provider->setProperty("RTL8822C.Debug.Rx.Schedule.TimerStarted", true);
#endif
    const auto enableStatus = _mySkywalkIf->setInterfaceEnable(true);
#if RTW_SKYWALK_DEBUG
    provider->setProperty("RTL8822C.Debug.Interface.EnableStatus", static_cast<uint32_t>(enableStatus), 32);
#endif
    if (enableStatus != kIOReturnSuccess) return false;
    enableRadioInterrupts();
    __atomic_store_n(&_frontendReady, 1U, __ATOMIC_RELEASE);
    _mySkywalkIf->registerService();
#if RTW_SKYWALK_DEBUG
    provider->setProperty("RTL8822C.Debug.Startup.RegisterServiceCalled", true);
#endif
    _mySkywalkIf->postMessage(APPLE80211_M_DRIVER_AVAILABLE, nullptr, 0, false);
    struct DriverAvailability {
        uint32_t prefix[2], available;
        uint8_t reserved[0xf8 - 12];
    } event = {};
    static_assert(offsetof(DriverAvailability, available) == 8 && sizeof(event) == 0xf8,
                  "controller monitor availability event");
    event.available = 1;
    ivars->controllerMonitor->setDriverAvailable(&event, sizeof(event));
    if (_pmRequest.pending()) schedulePM();
    return true;
}

// PCI and prepared DMA mappings have the same lifetime. Each radio start
// resets the rings and reloads firmware without reserving physical pages.
bool RTL8822CSkywalk::discoverAndMapPCIMMIO() {
    auto *device = OSDynamicCast(IOPCIDevice, _provider);
    if (!device || !device->open(this)) return false;
    _pciDevice = device;
    if (device->configRead32(kIOPCIConfigVendorID) != 0xc82210ecU) return false;
    _mmioMap = device->mapDeviceMemoryWithRegister(kIOPCIConfigBaseAddress2);
    if (!_mmioMap || _mmioMap->getLength() < 0x10000 || !_mmioMap->getVirtualAddress()) return false;
    _mmioBase = _mmioMap->getVirtualAddress();
    _dmaMapper = IOMapper::copyMapperForDevice(device);
#if RTW_SKYWALK_DEBUG
    _provider->setProperty("RTL8822C.Debug.Hardware.Stage", "reserve-dma");
#endif
    return reserveStationDMA() && startHardware();
}

bool RTL8822CSkywalk::allocateDMA(size_t bytes, IOBufferMemoryDescriptor *&descriptor,
                                     IODMACommand *&command, uint32_t &address) {
    // The hardware consumes one 32-bit I/O segment per arena. The command must
    // supply the whole segment even when the PCI device has a DMA mapper.
    descriptor = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
        kernel_task, kIODirectionInOut | kIOMemoryPhysicallyContiguous | kIOMapCopybackCache,
        bytes, 0xffffffffULL);
    if (!descriptor || !descriptor->getBytesNoCopy()) return false;
    command = IODMACommand::withSpecification(kIODMACommandOutputHost32, 32, 0,
        IODMACommand::kMapped, 0, 0, _dmaMapper);
    return rtwPrepareDmaMapping(descriptor, command, &address);
}

bool RTL8822CSkywalk::reserveStationDMA() {
    // Reserve the two largest remaining contiguous payloads first. A failed
    // start unwinds every partially owned pair through releaseHardware().
    return allocateDMA(RtwDataTxRing::Count * RtwDataTxRing::SlotBytes, _beqPayloadDesc, _beqPayloadDma, _beqPayloadPhys) &&
           allocateDMA(RtwMgmtTx::Count * RtwMgmtTx::SlotBytes, _mgmtPayloadDesc, _mgmtPayloadDma, _mgmtPayloadPhys) &&
           _rxBuffers.reserve([this](size_t bytes, IOBufferMemoryDescriptor *&memory, IODMACommand *&dma, uint32_t &addr) {
               return allocateDMA(bytes, memory, dma, addr);
           }) &&
           allocateDMA(16384, _h2cPayload, _h2cPayloadDma, _h2cPayloadIOAddr) &&
           allocateDMA(8192, _bcnDesc, _bcnDma, _bcnIOAddr) &&
           allocateDMA(2048, _h2cDesc, _h2cDma, _h2cIOAddr) &&
           allocateDMA(RtwRxRing::Slots * 8, _rxRingDesc, _rxRingDma, _rxRingPhys) &&
           allocateDMA(RtwMgmtTx::Count * RtwMgmtTx::DescriptorBytes, _mgmtDesc, _mgmtDma, _mgmtPhys) &&
           allocateDMA(RtwDataTxRing::Count * RtwDataTxRing::DescriptorBytes, _beqDesc, _beqDma, _beqPhys);
}

bool RTL8822CSkywalk::resetStationDMA() {
    // Both host producers are closed and PCI bus mastering is still disabled.
    // Discard the previous firmware's descriptor ownership before any doorbell.
    auto reset = [](IOBufferMemoryDescriptor *memory, IODMACommand *dma, uint32_t &address) {
        if (!rtwDmaSegment(memory, dma, &address)) return false;
        void *bytes = memory->getBytesNoCopy();
        if (!bytes) return false;
        memset(bytes, 0, memory->getLength());
        return true;
    };
    if (!reset(_bcnDesc, _bcnDma, _bcnIOAddr) || !reset(_h2cDesc, _h2cDma, _h2cIOAddr) ||
        !reset(_h2cPayload, _h2cPayloadDma, _h2cPayloadIOAddr) ||
        !reset(_mgmtDesc, _mgmtDma, _mgmtPhys) || !reset(_mgmtPayloadDesc, _mgmtPayloadDma, _mgmtPayloadPhys) ||
        !reset(_beqDesc, _beqDma, _beqPhys) || !reset(_beqPayloadDesc, _beqPayloadDma, _beqPayloadPhys) ||
        !rtwDmaSegment(_rxRingDesc, _rxRingDma, &_rxRingPhys) ||
        !_rxBuffers.restart(static_cast<uint8_t *>(_rxRingDesc->getBytesNoCopy()), _rxRingDesc->getLength()))
        return false;
    return _rxRingDma->synchronize(kIODirectionOut) == kIOReturnSuccess &&
           _mgmtDma->synchronize(kIODirectionOut) == kIOReturnSuccess &&
           _beqDma->synchronize(kIODirectionOut) == kIOReturnSuccess &&
           _h2cDma->synchronize(kIODirectionOut) == kIOReturnSuccess;
}

bool RTL8822CSkywalk::startHardware() {
#if RTW_SKYWALK_DEBUG
    _provider->setProperty("RTL8822C.Debug.Hardware.Stage", "pci-power");
#endif
    if (!_pciDevice || !_mmioBase || _memoryEnabled ||
        _pciDevice->configRead32(kIOPCIConfigVendorID) != 0xc82210ecU) return false;
    const auto base = _mmioBase;
    _pciDevice->setBusMasterEnable(false);
    _pciDevice->setMemoryEnable(true);
    _memoryEnabled = true;
    const uint16_t command = _pciDevice->configRead16(kIOPCIConfigCommand);
    if ((command & (kIOPCICommandMemorySpace | kIOPCICommandBusMaster)) != kIOPCICommandMemorySpace)
        return false;
    const uint32_t version = mmioRead32(base, 0x00f0);
    if (!RtwStationPolicy::qualifiedSilicon(version)) return false;
    const uint8_t cut = (version >> 12) & 15U;
    if (!parsePowerSeq(base, trans_carddis_to_cardemu_8822c)) return false;
    _cardEmulation = true;
    if (!parsePowerSeq(base, trans_cardemu_to_act_8822c)) return false;
    _cardActive = true;
    maskAndAckInterrupts(base, nullptr, nullptr, nullptr, nullptr);
    EfuseData efuse = {};
    if (!readEfuse(base, efuse) || efuse.rfeOption != 1 || !RtwStationMac::valid(efuse.macAddr)) return false;
    _powerTable = efuse.power;
    _txPower = {};
    // Keep the station address already published to BSD across hardware resets.
    if (!_hasStationAddress) {
        _boardCountry = RtwStationPolicy::fallbackCountry(RTW_STATION_REGION,efuse.country);
        memcpy(_macAddress, efuse.macAddr, sizeof(_macAddress));
        _hasStationAddress = true;
    }
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Country.Fallback",_boardCountry,32);
    setProperty("RTL8822C.Debug.Country.FallbackSource", RTW_STATION_REGION ? "build" :
        RtwStationPolicy::knownCountry(efuse.country) ? "efuse" : "default");
    setProperty("RTL8822C.Debug.Country.Applied",localCountry(),32);
    _provider->setProperty("RTL8822C.Debug.Hardware.Stage", "reset-dma");
#endif
    if (!resetStationDMA()) return false;
#if RTW_SKYWALK_DEBUG
    _provider->setProperty("RTL8822C.Debug.Hardware.Stage", "firmware");
#endif
    _pciDevice->setBusMasterEnable(true);
    const uint16_t activeCommand = _pciDevice->configRead16(kIOPCIConfigCommand);
    if (activeCommand == UINT16_MAX || !(activeCommand & kIOPCICommandBusMaster)) return false;
    uint32_t firmwareStatus = 0;
    if (!downloadFirmware(base, _bcnDesc, _bcnDma, _bcnIOAddr, firmwareStatus)) return false;
#if RTW_SKYWALK_DEBUG
    _provider->setProperty("RTL8822C.Debug.Hardware.Stage", "mac-phy");
#endif
    uint32_t freePages = 0;
    if (!initMacHardware(base, _macAddress, freePages)) return false;
    initCoexWifiOnly(base);
    if (!initPhyHardware(base, efuse.rfeOption, cut, efuse.crystalCap, efuse.thermA, efuse.thermB,
                         efuse.paBias2gA, efuse.paBias2gB, efuse.paBias5gA, efuse.paBias5gB)) return false;
    mmioWrite32(base, 0x1320, _h2cIOAddr);
    mmioWrite16(base, 0x1328, 128);
    mmioWrite32(base, 0x1330, mmioRead32(base, 0x1330) | (1U << 16) | (1U << 8));
    uint32_t wp = 0;
    uint8_t sequence = 0;
    if (!sendGeneralInfo(base, _h2cDesc, _h2cDma, _h2cIOAddr, _h2cPayload, _h2cPayloadDma,
                         _h2cPayloadIOAddr, wp, sequence) ||
        !sendPhyDmInfo(base, _h2cDesc, _h2cDma, _h2cIOAddr, _h2cPayload, _h2cPayloadDma,
                       _h2cPayloadIOAddr, wp, sequence, efuse.rfeOption, cut) ||
        !setChannelHw(base, 1, 0, 0, 0)) return false;
#if RTW_SKYWALK_DEBUG
    _provider->setProperty("RTL8822C.Debug.Hardware.Stage", "rings");
#endif
    mmioWrite32(base, 0x0338, _rxRingPhys);
    mmioWrite16(base, 0x0382, RtwRxRing::Slots);
    mmioWrite16(base, 0x03b4, 0);
    mmioWrite32(base, 0x0310, _mgmtPhys);
    mmioWrite16(base, 0x0380, RtwMgmtTx::Count);
    mmioWrite16(base, 0x03b0, 0);
    mmioWrite32(base, 0x0328, _beqPhys);
    mmioWrite16(base, 0x0388, RtwDataTxRing::Count);
    mmioWrite16(base, 0x03a8, 0);
    mmioWrite32(base, 0x0608, 0xf400220f);
    for (unsigned i = 0; i < sizeof(_macAddress); ++i) mmioWrite8(base, 0x0610+i, _macAddress[i]);
    mmioWrite8(base, 0x0100, 0xff);
    OSSynchronizeIO();
    for (unsigned i = 0; i < sizeof(_macAddress); ++i)
        if (mmioRead8(base, 0x0610+i) != _macAddress[i]) return false;
    if ((mmioRead32(base, 0x03a8) & 0x0fff0fffU) || (mmioRead32(base, 0x03b0) & 0x0fff0fffU)) return false;
    IOLockLock(_rxLock);
    _stationMacCoherent = true;
    IOLockUnlock(_rxLock);
    _h2cMailboxIdx = 0;
    __atomic_store_n(&_currentTunedChannel, uint8_t(1), __ATOMIC_RELEASE);
    _rxProgress = {};
    _mgmtTx = {};
    IOLockLock(_txLock);
#if RTW_SKYWALK_DEBUG
    _priorReclaimed += _dataTx.reclaimedCount();
    _txCompletionError = 0;
#endif
    _dataTx = {};
    ++_txEpoch;
    _txCompletionFault = false;
    _txWaitingQueues = 0;
    IOLockUnlock(_txLock);
    _linkedRxFilter = _wmmApplied = false;
#if RTW_SKYWALK_DEBUG
    _rxLastPollMS = 0;
    _rxNextTag = 0;
    _provider->setProperty("RTL8822C.Debug.Hardware.ChipVersion", version, 32);
    _provider->setProperty("RTL8822C.Debug.Hardware.RfeOption", static_cast<uint32_t>(efuse.rfeOption), 32);
    _provider->setProperty("RTL8822C.Debug.Hardware.Epoch", ++_hardwareEpoch, 32);
    _provider->setProperty("RTL8822C.Debug.Hardware.Stage", "ready");
#endif
    // Keep device IRQs masked until the WLAN queue and RX buffers are ready.
    maskAndAckInterrupts(base, nullptr, nullptr, nullptr, nullptr);
    return true;
}

void RTL8822CSkywalk::stop(IOService *provider) {
    if (!_provider || provider != _provider) return;
#if RTW_SKYWALK_DEBUG
    if (provider) provider->setProperty("RTL8822C.Debug.Startup.StopCalled", true);
#endif
    stopFrontend();
}

void RTL8822CSkywalk::stopFrontend() {
    // Matching can release a candidate before native init creates its registry
    // state. Only a start attempt owns frontend, PCI and queue teardown.
    if (!_provider || __atomic_exchange_n(&_stopping, 1U, __ATOMIC_ACQ_REL)) return;
    __atomic_store_n(&_frontendReady, 0U, __ATOMIC_RELEASE);
    if (_myWorkQueue && _pmCall) {
        if (_myWorkQueue->inGate()) stopRadioAction(this, nullptr, nullptr, nullptr, nullptr);
        else IO80211WorkQueue_runAction(_myWorkQueue, stopRadioAction, this, nullptr, nullptr, nullptr, nullptr);
    }
    // Remove the producer on its own loop before releasing the WLAN timer.
    if (_msi) {
        _msi->disable();
        _skywalkWorkLoop->removeEventSource(_msi);
        OSSafeReleaseNULL(_msi);
    }
    if (_irqTimer) {
        _irqTimer->cancelTimeout();
        _myWorkQueue->removeEventSource(_irqTimer);
        OSSafeReleaseNULL(_irqTimer);
    }
    stopRx();
    stopScanCompletion();
    // A failed start can already own PCI resources, even before the first peer.
    if (_nativeLinkUp || _nativePeerActive) teardownNativeLinkAndPeer(0);
    detachSkywalkQueuesFromWorkLoop();
    releaseHardware();
    __atomic_store_n(&_stopQuiesced, 1U, __ATOMIC_RELEASE);
    if (_pmCall && _pmRequest.pending()) schedulePM();

    if (_mySkywalkIf) {
        if (_childStarted) {
            _mySkywalkIf->stop(this);
            _childStarted = false;
        }
        _mySkywalkIf->detach(this);
        OSSafeReleaseNULL(_mySkywalkIf);
    }
    releaseFaultReporter();
    if (_networkControllerStarted) {
        IONetworkController::stop(_provider);
        _networkControllerStarted = false;
    }
    // The base stop calls PMstop. A deferred call holds its own reference.
    _pmRegistered = false;
    if (ivars && ivars->provider == _provider) ivars->provider = nullptr;
    _provider = nullptr;
}

void RTL8822CSkywalk::powerDownHardware() {
    if (!_memoryEnabled) return;
    if (_cardActive) {
        maskAndAckInterrupts(_mmioBase, nullptr, nullptr, nullptr, nullptr);
        mmioWrite8(_mmioBase, 0x0522, 0xff); // Pause device TX before stopping the MAC.
        OSSynchronizeIO();
    }
    _pciDevice->setBusMasterEnable(false);
    const bool emulated = !_cardActive || parsePowerSeq(_mmioBase, trans_act_to_cardemu_8822c);
    _cleanPowerDown = emulated && (!_cardEmulation || parsePowerSeq(_mmioBase, trans_cardemu_to_carddis_8822c));
    _pciDevice->setMemoryEnable(false);
    _memoryEnabled = _cardActive = _cardEmulation = false;
    _rxBuffers.stop();
#if RTW_SKYWALK_DEBUG
    _provider->setProperty("RTL8822C.Debug.Power.CleanPowerDown", _cleanPowerDown);
#endif
}

void RTL8822CSkywalk::releaseHardware() {
    powerDownHardware();
    rtwReleaseDmaMapping(_bcnDesc, _bcnDma);
    rtwReleaseDmaMapping(_h2cDesc, _h2cDma);
    rtwReleaseDmaMapping(_h2cPayload, _h2cPayloadDma);
    rtwReleaseDmaMapping(_rxRingDesc, _rxRingDma);
    _rxBuffers.release();
    rtwReleaseDmaMapping(_mgmtDesc, _mgmtDma);
    rtwReleaseDmaMapping(_mgmtPayloadDesc, _mgmtPayloadDma);
    rtwReleaseDmaMapping(_beqDesc, _beqDma);
    rtwReleaseDmaMapping(_beqPayloadDesc, _beqPayloadDma);
    _mmioBase = 0;
    OSSafeReleaseNULL(_mmioMap);
    OSSafeReleaseNULL(_dmaMapper);
    if (_pciDevice) {
        _pciDevice->close(this);
        _pciDevice = nullptr;
    }
}

bool RTL8822CSkywalk::attachInterface(OSObject *iface, IOService *provider) {
    // Route to the real IO80211Controller::attachInterface in IO80211Family.
    // Our ABI header declared this as pure virtual with a stub returning false,
    // so we must explicitly call the real symbol via extern asm().
#if RTW_SKYWALK_DEBUG
    if (_provider) _provider->setProperty("RTL8822C.Debug.Startup.AttachInterfaceCalled", true);
#endif
    bool result = IO80211Controller_attachInterface(this, iface, provider);
#if RTW_SKYWALK_DEBUG
    if (_provider) _provider->setProperty("RTL8822C.Debug.Startup.AttachInterfaceStatus", result);
#endif
    return result;
}


void RTL8822CSkywalk::releaseFaultReporter() {
    if (ivars && ivars->faultReporter == _myFaultReporter) ivars->faultReporter = nullptr;
    OSSafeReleaseNULL(_myFaultReporter);
    rtwCloseFaultPipe(_faultDataPipe);
}

IO80211FaultReporter *RTL8822CSkywalk::getFaultReporterFromDriver() {
    if (!ivars || !_provider) return nullptr;
    if (!_myFaultReporter) {
        if (!_myPostOffice || !createWorkLoop()) return nullptr;
        _myFaultReporter = rtwCreateFaultReporter(_provider, _myWorkLoop, _faultDataPipe);
        if (!_myFaultReporter) return nullptr;
        ivars->faultReporter = _myFaultReporter;
        ivars->postOffice = _myPostOffice;
        ivars->provider = _provider;
    }
    return _myFaultReporter;
}

IOCommandGate *RTL8822CSkywalk::getIO80211CommandGate() const {
    if (!__atomic_load_n(&_myCommandGate, __ATOMIC_ACQUIRE)) {
        auto *queue = getWorkQueue();
        if (!queue) return nullptr;
        auto *created = IO80211CommandGate::allocWithParams(const_cast<RTL8822CSkywalk *>(this), queue);
        IO80211CommandGate *empty = nullptr;
        if (created && !__atomic_compare_exchange_n(&_myCommandGate, &empty, created, false,
                                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) created->release();
    }
    return __atomic_load_n(&_myCommandGate, __ATOMIC_ACQUIRE);
}

bool RTL8822CSkywalk::createWorkLoop(void) {
    if (!_myWorkLoop) {
        _myWorkLoop = IOWorkLoop::workLoop();
    }
    return _myWorkLoop != nullptr;
}

IOWorkLoop *RTL8822CSkywalk::getWorkLoop() const {
    return _myWorkLoop
        ? _myWorkLoop
        : super::getWorkLoop();
}

void RTL8822CSkywalk::getLogPipes(CCPipe **textPipe, CCPipe **faultPipe,
                                     CCPipe **dataPipe) {
    CCPipe *pipe = ivars ? ivars->coreCaptureLogPipe : nullptr;
    if (textPipe) *textPipe = pipe;
    if (faultPipe) *faultPipe = nullptr;
    if (dataPipe) *dataPipe = nullptr;
#if RTW_SKYWALK_DEBUG
    if (_provider) _provider->setProperty("RTL8822C.Debug.CoreCapture.PipeAvailable", pipe != nullptr);
#endif
}

CCLogStream *RTL8822CSkywalk::getLogger() const {
    auto *logger = _mySkywalkIf
        ? static_cast<CCLogStream *>(_mySkywalkIf->getLogger())
        : nullptr;
#if RTW_SKYWALK_DEBUG
    if (_provider) _provider->setProperty("RTL8822C.Debug.CoreCapture.LoggerAvailable", logger != nullptr);
    if (_provider) _provider->setProperty("RTL8822C.Debug.CoreCapture.LoggerSource", "PrimarySkywalkInterface");
#endif
    return logger;
}

IO80211WorkQueue *RTL8822CSkywalk::getWorkQueue() const {
    return _myWorkQueue;
}

IO80211IORecursiveLock *RTL8822CSkywalk::allocIO80211RecursiveLock() {
#if RTW_SKYWALK_DEBUG
    if (_provider) _provider->setProperty("RTL8822C.Debug.Startup.RecursiveLockRequested", true);
#endif
    if (_myWorkQueue) {
        return IO80211IORecursiveLock_allocWithParams(_myWorkQueue);
    }
    return nullptr;
}

bool RTL8822CSkywalk::createWorkQueue() {
#if RTW_SKYWALK_DEBUG
    if (_provider) _provider->setProperty("RTL8822C.Debug.Startup.WorkQueueRequested", true);
#endif
    if (_myWorkQueue) return true;
    // IO80211WorkQueue::workQueue() creates the IOWorkLoop-backed queue.
    // getWorkQueue() returns this, and allocIO80211RecursiveLock (called by
    // PeerManager::initWithInterface via controller->vtable+0xC68) uses it
    // to create IO80211IORecursiveLock stored at PeerManager->ivars+0x78.
    _myWorkQueue = IO80211WorkQueue_workQueue();
#if RTW_SKYWALK_DEBUG
    if (_provider) _provider->setProperty("RTL8822C.Debug.Startup.WorkQueueAllocated", _myWorkQueue != nullptr);
#endif
    return _myWorkQueue != nullptr;
}


IO80211PostOffice *RTL8822CSkywalk::getPostOffice() {
    return _myPostOffice;
}

IO80211PostOffice *RTL8822CSkywalk::CreatePostOffice() {
#if RTW_SKYWALK_DEBUG
    if (_provider) _provider->setProperty("RTL8822C.Debug.Startup.PostOfficeRequested", true);
#endif
    if (!_myPostOffice) {
        if (_myWorkQueue) {
            _myPostOffice = IO80211PostOffice::allocWithParams(_myWorkQueue);
        }
    }
    return _myPostOffice;
}

IO80211SkywalkInterface* RTL8822CSkywalk::getPrimarySkywalkInterface(void) {
    return _mySkywalkIf;
}

IOReturn RTL8822CSkywalk::getDRIVER_VERSION(IO80211SkywalkInterface *iface, apple80211_version_data *data) {
    (void)iface;
    if (!data) return kIOReturnBadArgument;
    bzero(data, sizeof(*data));
    data->version = 1;
    static_assert(sizeof(RTW_KEXT_VERSION) <= sizeof(data->string), "version field capacity");
    data->string_len = sizeof(RTW_KEXT_VERSION) - 1;
    memcpy(data->string, RTW_KEXT_VERSION, sizeof(RTW_KEXT_VERSION));
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalk::getHARDWARE_VERSION(IO80211SkywalkInterface *iface, apple80211_version_data *data) {
    (void)iface;
    if (!data) return kIOReturnBadArgument;
    if (!_hasStationAddress) return kIOReturnNotReady;
    bzero(data, sizeof(*data));
    data->version = 1;
    static_assert(sizeof("RTL8822CE cut D") <= sizeof(data->string), "version field capacity");
    data->string_len = sizeof("RTL8822CE cut D") - 1;
    memcpy(data->string, "RTL8822CE cut D", sizeof("RTL8822CE cut D"));
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalk::getCARD_CAPABILITIES(IO80211SkywalkInterface *iface, apple80211_capability_data *data) {
    (void)iface;
    static_assert(offsetof(apple80211_capability_data, capabilities) == 4,
                  "24G720 capability payload offset mismatch");
    static_assert(sizeof(data->capabilities) > 5, "Scan wait capability byte missing");
    if (!data) return kIOReturnBadArgument;
    bzero(data, sizeof(*data));
    data->version = 1;
    data->capabilities[0] |= 1U << 3; // AES-CCM
    data->capabilities[1] |= (1U << 6) | (1U << 1); // WPA2, short slot
    data->capabilities[2] |= (1U << 1) | (1U << 2) | (1U << 3); // WME, SGI40, SGI20
    // 24G720 Apple80211Scan tests returned byte 5, bit 0x40 before waiting.
    data->capabilities[5] |= 0x40;
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Interface.Capabilities.Byte5", data->capabilities[5], 32);
    setProperty("RTL8822C.Debug.Interface.Capabilities.Bytes", data->capabilities, sizeof(data->capabilities));
#endif
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalk::getPOWER(IO80211SkywalkInterface *iface, apple80211_power_data *data) {
    (void)iface;
    if (!data) return kIOReturnBadArgument;
    bzero(data, sizeof(*data));
    data->version = 1;
    data->num_radios = 1;
    data->power_state[0] = __atomic_load_n(&_radioPowerOn, __ATOMIC_ACQUIRE) ? 1 : 0;
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalk::setPOWER(IO80211SkywalkInterface *iface, apple80211_power_data *data) {
    (void)iface;
    if (!data || data->num_radios != 1 || data->power_state[0] > 1) return kIOReturnBadArgument;
    if (isInactive() || !_myWorkQueue || !__atomic_load_n(&_frontendReady, __ATOMIC_ACQUIRE)) return kIOReturnNotReady;
    bool enable = (data->power_state[0] != 0);
    if (_myWorkQueue->inGate()) {
        return handlePowerChange(enable);
    }
    return IO80211WorkQueue_runAction(
        _myWorkQueue, &RTL8822CSkywalk::powerActionOnWorkQueue,
        this, &enable, nullptr, nullptr, nullptr);
}

IOReturn RTL8822CSkywalk::powerActionOnWorkQueue(
    OSObject *owner, void *enableArg, void *, void *, void *) {
    auto *driver = OSDynamicCast(RTL8822CSkywalk, owner);
    if (!driver || !enableArg) return kIOReturnBadArgument;
    return driver->handlePowerChange(*static_cast<const bool *>(enableArg));
}

IOReturn RTL8822CSkywalk::registerWithPolicyMaker(IOService *policyMaker) {
    if (!policyMaker || policyMaker != this || !_pmCall) return kIOReturnNotReady;
    if (_pmRegistered) return kIOReturnSuccess;
    static IOPMPowerState states[] = {
        {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
        {1, kIOPMDeviceUsable | kIOPMInitialDeviceState, kIOPMPowerOn, kIOPMPowerOn, 0, 0, 0, 0, 0, 0, 0, 0}
    };
    IOReturn result = policyMaker->registerPowerDriver(this, states, 2);
    if (result == kIOReturnSuccess) _pmRegistered = true;
    return result;
}

IOReturn RTL8822CSkywalk::setPowerState(unsigned long ordinal, IOService *device) {
    if (device != this || ordinal > 1 || !_pmCall || __atomic_load_n(&_stopQuiesced, __ATOMIC_ACQUIRE))
        return IOPMAckImplied;
    // Defer the WLAN operation and its acknowledgement to the thread call.
    // IOPM holds off the next transition until it receives the ack.
    _pmRequest.post(ordinal != 0);
    schedulePM();
    return 30000000; // microseconds allowed for firmware cold initialization
}

void RTL8822CSkywalk::schedulePM() {
    retain();
    if (thread_call_enter(_pmCall)) release(); // Coalesced with a pending invocation.
}

void RTL8822CSkywalk::pmCallout(thread_call_param_t owner, thread_call_param_t) {
    auto *driver = static_cast<RTL8822CSkywalk *>(owner);
    const bool ready = __atomic_load_n(&driver->_frontendReady, __ATOMIC_ACQUIRE);
    const bool stopped = __atomic_load_n(&driver->_stopQuiesced, __ATOMIC_ACQUIRE);
    const auto request = driver->_pmRequest.take(ready, stopped);
    if (request != RtwStationPolicy::PendingPower::None) {
        bool up = request == RtwStationPolicy::PendingPower::Up;
        // Keep ownership of this acknowledgement in the deferred call, even
        // on a failed gate entry. Never enter IOPM from the WLAN gate.
        const auto status = stopped ? kIOReturnAborted : IO80211WorkQueue_runAction(
            driver->_myWorkQueue, applySystemPower, driver, &up, nullptr, nullptr, nullptr);
#if RTW_SKYWALK_DEBUG
        driver->setProperty("RTL8822C.Debug.Power.RequestedState", static_cast<uint32_t>(up), 32);
        driver->setProperty("RTL8822C.Debug.Power.TransitionStatus", static_cast<uint32_t>(status), 32);
        driver->setProperty(up ? "RTL8822C.Debug.Power.UpCount" : "RTL8822C.Debug.Power.DownCount", up ? ++driver->_pmUpCount : ++driver->_pmDownCount, 32);
        driver->setProperty(up ? "RTL8822C.Debug.Power.UpStatus" : "RTL8822C.Debug.Power.DownStatus", static_cast<uint32_t>(status), 32);
#else
        (void)status;
#endif
        const auto ack = driver->acknowledgeSetPowerState();
#if RTW_SKYWALK_DEBUG
        driver->setProperty("RTL8822C.Debug.Power.AckCount", ++driver->_pmAckCount, 32);
        driver->setProperty("RTL8822C.Debug.Power.AckStatus", static_cast<uint32_t>(ack), 32);
#else
        (void)ack;
#endif
    }
    driver->release();
}

IOReturn RTL8822CSkywalk::applySystemPower(OSObject *owner, void *up, void *, void *, void *) {
    auto *driver = static_cast<RTL8822CSkywalk *>(owner);
    if (__atomic_load_n(&driver->_stopQuiesced, __ATOMIC_ACQUIRE)) return kIOReturnAborted;
    driver->_power.awake = *static_cast<const bool *>(up);
    return driver->reconcilePower();
}

IOReturn RTL8822CSkywalk::stopRadioAction(OSObject *owner, void *, void *, void *, void *) {
    auto *driver = OSDynamicCast(RTL8822CSkywalk, owner);
    if (!driver) return kIOReturnBadArgument;
    driver->quiesceRadio();
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalk::handlePowerChange(bool enable) {
    if (_changingPower || isInactive() || __atomic_load_n(&_stopping, __ATOMIC_ACQUIRE)) return kIOReturnNotReady;
    _power.requested = enable;
    const auto status = reconcilePower();
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Radio.Requests", ++_radioRequests, 32);
    setProperty("RTL8822C.Debug.Radio.Requested", enable);
    setProperty("RTL8822C.Debug.Radio.Status", static_cast<uint32_t>(status), 32);
#endif
    return status;
}

void RTL8822CSkywalk::quiesceRadio() {
    // Called on the same gated queue as scan, management RX and power. Close
    // admission before native notifications, which may synchronously reenter.
    if (!__atomic_exchange_n(&_radioPowerOn, 0U, __ATOMIC_ACQ_REL)) return;
    _scanVisits = {};
    restoreScanHome();
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Rx.Service.EntryOpen", false);
    setProperty("RTL8822C.Debug.Interrupts.MsiDelivering", false);
    setProperty("RTL8822C.Debug.Data.Active", false);
#endif
    __atomic_store_n(&_dataPathActive, 0U, __ATOMIC_RELEASE);
    IOLockLock(_rxLock);
    _rxEntryOpen = false;
    IOLockUnlock(_rxLock);
    _rxSchedule.stop();
    if (_msi) {
        maskAndAckInterrupts(_mmioBase, nullptr, nullptr, nullptr, nullptr);
        _msi->disable();
    }
    if (_irqTimer) _irqTimer->cancelTimeout();
    __atomic_store_n(&_irqPending, 0U, __ATOMIC_RELEASE);
    if (_rxTimer) _rxTimer->cancelTimeout();
    if (_scanDoneTimer) _scanDoneTimer->cancelTimeout();
    bool scanPending = _scanCompletion.phase() == RtwScanCompletion::Phase::Armed ||
                       _scanCompletion.phase() == RtwScanCompletion::Phase::Failed;
    _connectedScanActive = false;
    _passiveScan.cancel();
    _scanCompletion.stop();
    __atomic_store_n(&_scanOwnsRadio, 0U, __ATOMIC_RELEASE);
    __atomic_store_n(&_joinOwnsRadio, 0U, __ATOMIC_RELEASE);
    bool hadLink = _nativeLinkUp || _nativePeerActive;
    uint8_t lastBssid[6];
    memcpy(lastBssid, _nativePeerBssid, sizeof(lastBssid));
    const bool abortJoin = _joinStorage && _joinStorage->transaction.active() && !hadLink;
    if (_joinStorage) _joinStorage->stop();
    if (hadLink || _wpa.active() || _linkedRxFilter) teardownNativeLinkAndPeer(0);
    else setSkywalkQueuesEnabled(false);
    // Wait only for the DMA copy. The completion queue and packet pool live
    // until free(), and late host completions cannot poison the next epoch.
    IOLockLock(_txLock);
    _txWaitingQueues = 0;
    IOLockUnlock(_txLock);
    if (!__atomic_load_n(&_stopping, __ATOMIC_ACQUIRE) && _childStarted) {
        WCLScanRoute24G720 route;
        if ((hadLink || abortJoin) && resolveWCLScanRoute(_mySkywalkIf, _myWorkQueue, route)) {
            RtwJoinLinkStatus24H32 down;
            CommonGlueMessage24G720 msg = {};
            if (hadLink && down.build(lastBssid, false, 0x09)) {
                msg.code = kWCLDriverLinkStatusInd24H32;
                msg.input = &down;
                msg.inputLength = sizeof(down);
                CommonGlue_sendMessage(route.glue, msg);
            } else if (abortJoin) {
                msg.code = kWCLDriverJoinAbort24G720;
                CommonGlue_sendMessage(route.glue, msg);
            }
        }
        if (scanPending) {
            int status = kIOReturnAborted;
            if (completeWCLScanTransaction(status) == kIOReturnSuccess)
                _mySkywalkIf->postMessage(APPLE80211_M_SCAN_DONE, &status, sizeof(status), false);
        }
    }
    powerDownHardware();
}

IOReturn RTL8822CSkywalk::reconcilePower() {
    const bool want = _power.wantsRadio(__atomic_load_n(&_stopping, __ATOMIC_ACQUIRE));
    if (want == radioReady()) return want || _cleanPowerDown ? kIOReturnSuccess : kIOReturnIOError;
    if (_changingPower) return kIOReturnBusy;
    _changingPower = true;
    struct FinishTransition {
        bool &busy;
        ~FinishTransition() { busy = false; }
    } finish{_changingPower};
    if (!want) {
        quiesceRadio();
    } else {
        if (!_cleanPowerDown || !_rxTimer || !_scanDoneTimer || !_joinStorage || !_joinStorage->stopped)
            return kIOReturnNotReady;
        if (!startHardware() || !_joinStorage->restartAfterFirmwareLoad()) {
            powerDownHardware();
            return kIOReturnIOError;
        }
        IOLockLock(_rxScanCacheLock);
        _rxScanStorage->cache.invalidate();
        IOLockUnlock(_rxScanCacheLock);
        _scanCompletion.restart();
        _rxDataBatch->count = 0;
        _rxSchedule.start();
        IOLockLock(_rxLock);
        _rxEntryOpen = true;
        IOLockUnlock(_rxLock);
#if RTW_SKYWALK_DEBUG
        setProperty("RTL8822C.Debug.Rx.Service.EntryOpen", true);
#endif
        __atomic_store_n(&_radioPowerOn, 1U, __ATOMIC_RELEASE);
        enableRadioInterrupts();
        if (_rxTimer->setTimeoutMS(RtwRxSchedule::PollMS) != kIOReturnSuccess) {
            quiesceRadio();
            return kIOReturnIOError;
        }
    }
    if (_childStarted && !__atomic_load_n(&_stopping, __ATOMIC_ACQUIRE))
        _mySkywalkIf->postMessage(APPLE80211_M_POWER_CHANGED, nullptr, 0, false);
    return _cleanPowerDown ? kIOReturnSuccess : kIOReturnIOError;
}

static constexpr uint32_t kEdcaRegister[] = {0x0508, 0x050c, 0x0504, 0x0500}; // BE/BK/VI/VO

IOReturn RTL8822CSkywalk::getCOUNTRY_CODE(IO80211SkywalkInterface *iface, apple80211_country_code_data *data) {
    (void)iface;
    if (!data) return kIOReturnBadArgument;
    bzero(data, sizeof(*data));
    const uint32_t country = __atomic_load_n(&_countryCode, __ATOMIC_ACQUIRE);
    const uint16_t current = country ? static_cast<uint16_t>(country) : _boardCountry;
    data->version = 1;
    data->cc[0] = current ? current & 0xffU : '0';
    data->cc[1] = current ? current >> 8 : '0';
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalk::setCOUNTRY_CODE(IO80211SkywalkInterface *iface, apple80211_country_code_data *data) {
    (void)iface;
    if (!data) return kIOReturnBadArgument;
    using namespace RtwStationPolicy;
    const uint16_t request = normalize(data->cc[0],data->cc[1]);
    // A null request releases the override. Explicit worldwide operation
    // remains restrictive even when the board has a country programmed.
    const auto value = request ? request : _boardCountry;
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Country.Requested",request,32);
#endif
    if (!profile(value)) return kIOReturnUnsupported;
    bool changed = false;
    {
        RtwRxTryLock guard(_rxLock);
        if (!guard.acquired()) return kIOReturnBusy;
        changed = value != localCountry();
        if (changed && _joinStorage && _joinStorage->transaction.ownsRadio()) {
            // Keep the current link only if the entire operating block and
            // power profile are valid. WCL may issue SET without a leave.
            if (!_joinStorage->transaction.connected() || !_linkedRxFilter || !_mmioBase || _scanAway ||
                !_mgmtTx.observe(mmioRead32(_mmioBase,0x03b0)) ||
                _mgmtTx.pending()) return kIOReturnBusy;
            RtwRxTryLock tx(_txLock);
            if (!tx.acquired() || _txCompletionFault || !_dataTx.observe(mmioRead32(_mmioBase,0x03a8)) ||
                _dataTx.pending() || _dataTx.staged()) return kIOReturnBusy;
            if (!_dataWidth.allowed(_dataChannel,value)) {
                __atomic_store_n(&_dataPathActive,0U,__ATOMIC_RELEASE);
                uint64_t ns = 0;
                absolutetime_to_nanoseconds(mach_absolute_time(),&ns);
                _joinStorage->transaction.revokeChannel(ns/1000000);
            } else if (!prepareTxPower(_dataChannel,_dataWidth,value)) {
                if (!prepareTxPower(_dataChannel,_dataWidth)) {
                    _txCompletionFault = true;
                    _joinStorage->transaction.invalidateTransmitProfile();
                    __atomic_store_n(&_dataPathActive,0U,__ATOMIC_RELEASE);
                    uint64_t ns = 0;
                    absolutetime_to_nanoseconds(mach_absolute_time(),&ns);
                    _joinStorage->transaction.revokeChannel(ns/1000000);
                }
                return kIOReturnIOError;
            } else if (_wmmApplied) {
                for (unsigned i=0; i<4; ++i)
                    mmioWrite32(_mmioBase,kEdcaRegister[i],RtwWmmParameters::regional(
                        _peerEdca[i],i,etsiWmm(_dataChannel,value)));
                OSSynchronizeIO();
            }
        }
        __atomic_store_n(&_countryCode,uint32_t(request),__ATOMIC_RELEASE);
    }
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Country.System",request,32);
    setProperty("RTL8822C.Debug.Country.Applied",value,32);
#endif
    // Defer the reentrant WCL reload until the country setter returns.
    if (changed) __atomic_store_n(&_countryNotice,1U,__ATOMIC_RELEASE);
    return kIOReturnSuccess;
}

void RTL8822CSkywalk::deliverCountryNotice() {
    if (!_childStarted || !_mySkywalkIf || !_myWorkQueue || !_myWorkQueue->inGate() ||
        !__atomic_load_n(&_countryNotice,__ATOMIC_ACQUIRE)) return;
    WCLScanRoute24G720 route;
    if (!resolveWCLScanRoute(_mySkywalkIf,_myWorkQueue,route)) return;
    if (!__atomic_exchange_n(&_countryNotice,0U,__ATOMIC_ACQ_REL)) return;
    CommonGlueMessage24G720 event = {};
    event.code = kWCLDriverCountryChanged;
    const auto result = CommonGlue_sendMessage(route.glue,event);
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Country.ReloadHandled",result == kIOReturnSuccess && event.handled == 1);
#else
    (void)result;
#endif
    // IO80211InfraInterface refreshes its privacy-filtered property here.
    if (_childStarted && _mySkywalkIf && !__atomic_load_n(&_stopping,__ATOMIC_ACQUIRE))
        _mySkywalkIf->postMessage(APPLE80211_M_COUNTRY_CODE_CHANGED,nullptr,0,true);
}

uint32_t RTL8822CSkywalk::getDiscoveredBSSCount() const {
    RtwRxTryLock guard(_rxScanCacheLock);
    return guard.acquired() && _rxScanStorage ? static_cast<uint32_t>(_rxScanStorage->cache.count()) : 0;
}

IOReturn RTL8822CSkywalk::getAssociatedRssi(int32_t &dbm) const {
    if (!_myWorkQueue || !_myWorkQueue->inGate() || !_nativePeerActive ||
        !__atomic_load_n(&_dataPathActive, __ATOMIC_ACQUIRE)) return kIOReturnNotReady;
    uint64_t now = 0, nowNS = 0;
    clock_get_uptime(&now);
    absolutetime_to_nanoseconds(now, &nowNS);
    RtwRxTryLock guard(_rxScanCacheLock);
    if (!guard.acquired()) return kIOReturnBusy;
    return _rxScanStorage && _rxScanStorage->cache.copyMeasuredRssi(_nativePeerBssid, nowNS / 1000000, dbm)
        ? kIOReturnSuccess : kIOReturnNotReady;
}

void RTL8822CSkywalk::captureRxScanResult(const uint8_t *slot, uint32_t index, bool initial,
                                           const RtwRxCCKCalibration &calibration) {
    if (!_rxScanStorage) return;
    auto &inspection = _rxScanStorage->inspection;
    auto &candidate = _rxScanStorage->candidate;
    RtwRxScanStatus status = prepareRtwRxScanResult24G720(slot, 12288, candidate, inspection,
                                                        calibration);
    // Ordinary data/C2H traffic is not a rejected scan-result sample.
    if (!inspection.managementFrame) return;
    uint64_t now = 0, nowNs = 0;
    clock_get_uptime(&now);
    absolutetime_to_nanoseconds(now, &nowNs);
    bool firstStatus = false;
    {
        RtwRxTryLock guard(_rxScanCacheLock);
        if (!guard.acquired()) {
#if RTW_SKYWALK_DEBUG
            setProperty("RTL8822C.Debug.Scan.Cache.CacheContended", true);
#endif
            return;
        }
        auto &cache = _rxScanStorage->cache;
#if RTW_SKYWALK_DEBUG
        cache.recordStatus(status);
        firstStatus = cache.stats().status[static_cast<size_t>(status)] == 1;
#endif
        if (status == RtwRxScanStatus::Accepted && RtwStationPolicy::visible(candidate.metadata.channel,localCountry()))
            cache.insert(candidate, nowNs / 1000000, inspection.signal);
    }
    if (status == RtwRxScanStatus::Accepted && _joinStorage &&
        _joinStorage->transaction.waitingForBeacon()) {
        auto &s = *_joinStorage;
        const auto &old = s.transaction.plan();
        if (candidate.metadata.channel == old.channel && !memcmp(candidate.metadata.bssid, old.bssid, 6) &&
            RtwJoinPolicy::prepare(s.refreshRequest, 0, candidate, s.plan) == RtwJoinResult::Ready &&
            RtwJoinPolicy::constrain(s.plan,_powerTable,localCountry(),candidate.ies,candidate.metadata.ie_len) &&
            s.plan.apLimit == old.apLimit &&
            s.plan.apRsnLength == old.apRsnLength &&
            !memcmp(candidate.ies + s.plan.apRsnOffset, s.candidate.ies + old.apRsnOffset, old.apRsnLength) &&
            s.transaction.confirmBeacon(s.plan)) {
            s.candidate = candidate;
#if RTW_SKYWALK_DEBUG
            setProperty("RTL8822C.Debug.Join.Admission.BeaconConfirmed", true);
#endif
        }
    }
#if RTW_SKYWALK_DEBUG
    // One representative per validation outcome, no per-packet OSData allocation.
    if (firstStatus) {
        char key[64];
        if (inspection.frameCopied) {
            snprintf(key, sizeof(key), "RTL8822C.Debug.Scan.Cache.Validation%u.Frame", static_cast<unsigned>(status));
            setProperty(key, inspection.frame, inspection.frameBytes);
        }
        snprintf(key, sizeof(key), "RTL8822C.Debug.Scan.Cache.Validation%u.Tag", static_cast<unsigned>(status));
        setProperty(key, inspection.tag, 32);
        snprintf(key, sizeof(key), "RTL8822C.Debug.Scan.Cache.Validation%u.Vendor", static_cast<unsigned>(status));
        setProperty(key, inspection.vendor, 32);
        setProperty("RTL8822C.Debug.Scan.Cache.LastSampleSlot", index, 32);
        setProperty("RTL8822C.Debug.Scan.Cache.LastSampleOrigin", initial ? "initial-rx" : "live-rx");
    }
#endif
    (void)firstStatus;
    (void)index;
    (void)initial;
}

bool RTL8822CSkywalk::initializeScanCompletion() {
    if (!_myWorkQueue) return false;
    // Default IOTimerEventSource takes its owning loop's gate on the timer
    // thread. Both callbacks enter WCL. Owning them on the WLAN queue avoids
    // holding the IONetworkController gate across that entry .
    _rxTimer = IOTimerEventSource::timerEventSource(this, &RTL8822CSkywalk::rxTimerAction);
    if (!_rxTimer) return false;
    if (_myWorkQueue->addEventSource(_rxTimer) != kIOReturnSuccess) {
        OSSafeReleaseNULL(_rxTimer);
        return false;
    }
    _scanDoneTimer = IOTimerEventSource::timerEventSource(
        this, &RTL8822CSkywalk::scanDoneTimerAction);
    if (!_scanDoneTimer) {
        stopRx();
        return false;
    }
    IOReturn result = _myWorkQueue->addEventSource(_scanDoneTimer);
    if (result != kIOReturnSuccess) {
        OSSafeReleaseNULL(_scanDoneTimer);
        stopRx();
        return false;
    }
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Scan.Completion.CompletionTimerReady", true);
    // Direct cache method calls and raw native configuration writes remain disabled.
    setProperty("RTL8822C.Debug.Scan.Completion.NativeCacheWritesEnabled", false);
    setProperty("RTL8822C.Debug.Scan.Completion.NativeConfigWritesEnabled", false);
    setProperty("RTL8822C.Debug.Scan.Ingress.NativeResultIngressEnabled", true);
    setProperty("RTL8822C.Debug.Scan.Cache.ResultSource", "bounded-rx-cache");
#endif
    return true;
}

void RTL8822CSkywalk::stopScanCompletion() {
    if (!_scanDoneTimer) return;
    if (_myWorkQueue) {
        runScanAction(ScanAction::Stop);
    } else {
        _passiveScan.cancel();
        __atomic_store_n(&_scanOwnsRadio, 0, __ATOMIC_RELEASE);
        _scanCompletion.stop();
    }
    _scanDoneTimer->cancelTimeout();
    _myWorkQueue->removeEventSource(_scanDoneTimer);
    OSSafeReleaseNULL(_scanDoneTimer);
}

IOReturn RTL8822CSkywalk::requestWCLScan(bool abort, const void *request) {
    return runScanAction(abort ? ScanAction::Abort : ScanAction::Start, request);
}

IOReturn RTL8822CSkywalk::requestWCLJoin(bool abort, const void *request) {
    if (!_myWorkQueue) return kIOReturnNotReady;
    return IO80211WorkQueue_runAction(
        _myWorkQueue, &RTL8822CSkywalk::joinActionOnWorkQueue,
        this, &abort, const_cast<void *>(request), nullptr, nullptr);
}

IOReturn RTL8822CSkywalk::copyAssociatedBss(const RTL8822CSkywalkInterface *iface, void *output) {
    if (!output) return kIOReturnBadArgument;
    if (!_myWorkQueue || !_myWorkQueue->inGate()) return kIOReturnNotReady;

    RtwRxTryLock guard(_rxLock);
    if (!guard.acquired()) return kIOReturnBusy;
    if (!_rxEntryOpen || isInactive() || !iface || iface != _mySkywalkIf ||
        !_joinStorage || _joinStorage->stopped || _joinStorage->deliveryFault)
        return kIOReturnNotReady;

    const auto &join = *_joinStorage;
    return join.transaction.copyAssociatedBss(join.candidate, output, sizeof(join.candidate))
        ? kIOReturnSuccess : kIOReturnNotReady;
}

IOReturn RTL8822CSkywalk::copyExtendedBssInfo(const RTL8822CSkywalkInterface *iface, void *output) {
    if (!output) return kIOReturnBadArgument;
    if (!_myWorkQueue || !_myWorkQueue->inGate()) return kIOReturnNotReady;

    RtwRxTryLock guard(_rxLock);
    if (!guard.acquired()) return kIOReturnBusy;
    if (!_rxEntryOpen || isInactive() || !iface || iface != _mySkywalkIf ||
        !_joinStorage || _joinStorage->stopped || _joinStorage->deliveryFault)
        return kIOReturnNotReady;

    return _joinStorage->transaction.copyExtendedBssInfo(output, RtwOpenJoin::ExtendedBssBytes)
        ? kIOReturnSuccess : kIOReturnNotReady;
}

IOReturn RTL8822CSkywalk::copyTrafficCounters(const RTL8822CSkywalkInterface *iface, void *output) {
    if (!output) return kIOReturnBadArgument;
    if (!_myWorkQueue || !_myWorkQueue->inGate()) return kIOReturnNotReady;

    RtwRxTryLock guard(_rxLock);
    if (!guard.acquired()) return kIOReturnBusy;
    if (!_rxEntryOpen || isInactive() || !iface || iface != _mySkywalkIf ||
        !_joinStorage || _joinStorage->stopped || _joinStorage->deliveryFault ||
        !_joinStorage->transaction.bssQueryActive())
        return kIOReturnNotReady;

    uint64_t nowNS = 0;
    absolutetime_to_nanoseconds(mach_continuous_time(), &nowNS);
    IOLockLock(_txLock);
    const uint64_t tx = _dataTxPackets, realtime = _realtimeTxPackets;
    IOLockUnlock(_txLock);
    return RtwOpenJoin::fillTrafficCounters(nowNS, output, RtwOpenJoin::TrafficCountersBytes,
                                            realtime, _realtimeRxPackets, tx, _dataRxPackets)
        ? kIOReturnSuccess : kIOReturnNotReady;
}

bool RTL8822CSkywalk::sendH2CMailboxCommand(uint32_t w0, uint32_t w1) {
    if (!_mmioBase) return false;
    const uint8_t box = _h2cMailboxIdx & 3U;
    static constexpr uint32_t kBoxRegs[4] = {0x01D0, 0x01D4, 0x01D8, 0x01DC};
    static constexpr uint32_t kBoxExtRegs[4] = {0x01F0, 0x01F4, 0x01F8, 0x01FC};

    bool boxFree = false;
    for (int i = 0; i < 1000; ++i) {
        const uint8_t state = mmioRead8(_mmioBase, 0x01CC);
        if (state != 0xFFU && !((state >> box) & 1U)) {
            boxFree = true;
            break;
        }
        IODelay(10);
    }
    if (!boxFree) return false;

    mmioWrite32(_mmioBase, kBoxExtRegs[box], w1);
    mmioWrite32(_mmioBase, kBoxRegs[box], w0);
    OSSynchronizeIO();
    _h2cMailboxIdx = static_cast<uint8_t>((box + 1U) & 3U);
    return true;
}

bool RTL8822CSkywalk::attachSkywalkQueuesToWorkLoop() {
    if (_skywalkQueuesAttached) return true;
    if (!_skywalkWorkLoop) {
        _skywalkWorkLoop = IOWorkLoop::workLoop();
    }
    if (!_skywalkWorkLoop) {
#if RTW_SKYWALK_DEBUG
        setProperty("RTL8822C.Debug.Queues.SkywalkQueuesAttached", false);
#endif
        return false;
    }

    auto attachOne = [this](void *rawQueue) -> bool {
        auto *es = OSDynamicCast(IOEventSource, reinterpret_cast<OSObject *>(rawQueue));
        if (!es || _skywalkWorkLoop->addEventSource(es) != kIOReturnSuccess) return false;
        es->disable();
        return true;
    };

    if (!attachOne(_txCompletionQueue)) {
        OSSafeReleaseNULL(_skywalkWorkLoop);
        return false;
    }
    for (UInt32 i = 0; i < kWMMQueueCount; ++i) {
        if (!attachOne(_mySkywalkRxQueues[i]) || !attachOne(_mySkywalkTxQueues[i])) {
            for (UInt32 j = 0; j <= i; ++j) {
                void *pair[] = {_mySkywalkRxQueues[j], _mySkywalkTxQueues[j]};
                for (auto *raw : pair) {
                    auto *es = OSDynamicCast(IOEventSource, reinterpret_cast<OSObject *>(raw));
                    if (es && es->getWorkLoop() == _skywalkWorkLoop) _skywalkWorkLoop->removeEventSource(es);
                }
            }
            _skywalkWorkLoop->removeEventSource(OSDynamicCast(IOEventSource, reinterpret_cast<OSObject *>(_txCompletionQueue)));
            OSSafeReleaseNULL(_skywalkWorkLoop);
#if RTW_SKYWALK_DEBUG
            setProperty("RTL8822C.Debug.Queues.SkywalkQueuesAttached", false);
#endif
            return false;
        }
    }

    _skywalkQueuesAttached = true;
    // Keep the completion sink available through link-down and submission drain.
    OSDynamicCast(IOEventSource, reinterpret_cast<OSObject *>(_txCompletionQueue))->enable();
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Queues.SkywalkQueuesAttached", true);
    setProperty("RTL8822C.Debug.Queues.SkywalkQueuesEnabled", false);
#endif
    return true;
}

void RTL8822CSkywalk::setSkywalkQueuesEnabled(bool enable) {
    if (!_skywalkQueuesAttached || !_skywalkWorkLoop) return;
    if (enable) {
        for (UInt32 i = 0; i < kWMMQueueCount; ++i) {
            if (auto *rx = OSDynamicCast(IOEventSource, reinterpret_cast<OSObject *>(_mySkywalkRxQueues[i])))
                rx->enable();
        }
        for (UInt32 i = 0; i < kWMMQueueCount; ++i) {
            if (auto *tx = OSDynamicCast(IOEventSource, reinterpret_cast<OSObject *>(_mySkywalkTxQueues[i])))
                tx->enable();
        }
    } else {
        for (UInt32 i = 0; i < kWMMQueueCount; ++i) {
            if (auto *tx = OSDynamicCast(IOEventSource, reinterpret_cast<OSObject *>(_mySkywalkTxQueues[i])))
                tx->disable();
        }
        for (UInt32 i = 0; i < kWMMQueueCount; ++i) {
            if (auto *rx = OSDynamicCast(IOEventSource, reinterpret_cast<OSObject *>(_mySkywalkRxQueues[i])))
                rx->disable();
        }
    }
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Queues.SkywalkQueuesEnabled", enable);
#endif
}

void RTL8822CSkywalk::detachSkywalkQueuesFromWorkLoop() {
    setSkywalkQueuesEnabled(false);
    if (_skywalkWorkLoop && _skywalkQueuesAttached) {
        for (UInt32 i = 0; i < kWMMQueueCount; ++i) {
            if (auto *rx = OSDynamicCast(IOEventSource, reinterpret_cast<OSObject *>(_mySkywalkRxQueues[i])))
                _skywalkWorkLoop->removeEventSource(rx);
            if (auto *tx = OSDynamicCast(IOEventSource, reinterpret_cast<OSObject *>(_mySkywalkTxQueues[i])))
                _skywalkWorkLoop->removeEventSource(tx);
        }
    }
    if (_skywalkWorkLoop && _skywalkQueuesAttached) {
        auto *completion = OSDynamicCast(IOEventSource, reinterpret_cast<OSObject *>(_txCompletionQueue));
        completion->disable();
        _skywalkWorkLoop->removeEventSource(completion);
    }
    _skywalkQueuesAttached = false;
    OSSafeReleaseNULL(_skywalkWorkLoop);
}

bool RTL8822CSkywalk::SecurityIO::nonce(uint8_t *out) { return random_buf(out,32) == 0; }

bool RTL8822CSkywalk::SecurityIO::erase(uint8_t slot) { return eraseCam(driver->_mmioBase, slot); }

bool RTL8822CSkywalk::SecurityIO::install(uint8_t slot, const uint8_t *key) {
    if (slot > 4 || !key || !driver->radioReady()) return false;
    const bool group = slot < 4;
    const auto base = driver->_mmioBase;
    const uint32_t word = slot * 8U;
    const auto *mac = driver->_dataBssid;
    if (!writeCamWord(base, word, 0)) return false;
    for (int i = 7; i >= 0; --i) {
        uint32_t value = 0;
        if (i == 0) {
            value = (1U << 15) | (4U << 2) | (group ? (0xffff0040U | slot) :
                    (uint32_t(RtwJoinRequest::u16(mac)) << 16));
        } else if (i == 1) value = group ? UINT32_MAX : RtwJoinRequest::u32(mac + 2);
        else if (i <= 5) value = RtwJoinRequest::u32(key + (i - 2) * 4);
        if (!writeCamWord(base, word + static_cast<unsigned>(i), value)) return false;
    }
    return true;
}

// EAPOL is generated internally and bypasses the closed ordinary packet port.
// Serialize the shared PN and BEQ doorbell with ordinary submissions.
bool RTL8822CSkywalk::SecurityIO::send(const uint8_t *eapol, size_t length, bool protect) {
    if (!driver->radioReady() || length > 356 || !driver->_linkedRxFilter) return false;
    auto &d = *driver;
    uint8_t eth[14+356], wifi[26+8+8+356];
    memcpy(eth, d._dataBssid, 6);
    memcpy(eth+6, d._macAddress, 6);
    eth[12] = 0x88; eth[13] = 0x8e;
    memcpy(eth+14, eapol, length);
    IOLockLock(d._txLock);
    DataTxIO io{d._mmioBase, d._beqPayloadDma, d._beqDma};
    const RtwDataTxRing::Buffers bufs{
        static_cast<uint8_t *>(d._beqDesc->getBytesNoCopy()), size_t(d._beqDesc->getLength()),
        static_cast<uint8_t *>(d._beqPayloadDesc->getBytesNoCopy()), size_t(d._beqPayloadDesc->getLength()),
        d._beqPayloadPhys};
    size_t bytes = 0;
    const uint16_t sequence = d._dataTxSeq.next(false);
    const bool sent = !d._scanAway && d._protectedTx && !d._txCompletionFault &&
        RtwDataFrame::encapsulate8023ToOpen80211(eth, length+14, d._dataBssid, d._macAddress,
                                                 sequence, wifi, sizeof(wifi), bytes) &&
        (!protect || (d._wpa.authorized() && RtwDataFrame::protect(wifi,bytes,sizeof(wifi),d._txPn))) &&
        d._dataTx.submit(bufs,wifi,bytes,d._dataChannel > 14,sequence,io,d._dataRateId,4) ==
            RtwDataTxRing::Result::Submitted;
    if (sent) d._dataTxSeq.commit(false,1);
    IOLockUnlock(d._txLock);
    RtwWpaCrypto::secureZero(eth,sizeof(eth));
    RtwWpaCrypto::secureZero(wifi,sizeof(wifi));
    return sent;
}

void RTL8822CSkywalk::recordSecurity() {
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Security.State", static_cast<uint32_t>(_wpa.state()), 32);
    setProperty("RTL8822C.Debug.Security.MicFailures", _wpa.micFailures, 32);
    setProperty("RTL8822C.Debug.Security.ReplayDrops", _wpa.replays, 32);
    setProperty("RTL8822C.Debug.Security.GroupUpdates", _wpa.groupUpdates, 32);
#endif
}

bool RTL8822CSkywalk::activateHardwareAssociation(
    const uint8_t bssid[6], uint16_t aid, uint8_t channel,
    bool ht, uint8_t mcs0, uint8_t mcs1, bool shortGI, uint8_t ampduParams, RtwStationPolicy::Width width, uint32_t vhtMask,
    const RtwWmmParameters &wmm) {
    if (!bssid || !_rxLock || !_txLock || !radioReady() || !RtwStationPolicy::allows(channel) ||
        !_joinStorage || (_joinStorage->transaction.plan().security == RtwJoinPlan::Security::WPA2PSK) != _wpa.active())
        return false;
    const bool band5 = channel > 13;
    uint32_t raW0 = 0, raW1 = 0, mediaW0 = 0, mediaW1 = 0;
    uint8_t rateId = 0;
    const uint8_t initialRate = RtwH2CMailboxPayloads::operationalRate(band5,ht,mcs0,mcs1,shortGI,
        vhtMask,width.bw,raW0,raW1,rateId);
    RtwH2CMailboxPayloads::buildMediaStatus(0, true, mediaW0, mediaW1);
    const bool useHt = ht && (mcs0 != 0);

    bool hwReady = false, raSent = false, mediaSent = false, beqReady = false;
    IOLockLock(_rxLock);
    if (_rxEntryOpen && _mmioBase && !_linkedRxFilter) {
        if (!width.allowed(channel,localCountry()) ||
            (width.bw && !setChannelHw(_mmioBase,width.center,band5,width.bw,width.index)) ||
            !prepareTxPower(channel,width)) {
            _joinStorage->transaction.invalidateTransmitProfile();
            IOLockUnlock(_rxLock);
            return false;
        }
        _scanRcr = mmioRead32(_mmioBase, 0x0608);
        if (_scanRcr == UINT32_MAX) {
            IOLockUnlock(_rxLock);
            return false;
        }
        for (uint32_t i = 0; i < 6; ++i) {
            mmioWrite8(_mmioBase, 0x0618U + i, bssid[i]);
        }
        write32Mask(_mmioBase, 0x06A8, 0x7FFU, static_cast<uint32_t>(aid & 0x7FFU));
        write32Mask(_mmioBase, 0x0100, 0x30000U, 2U); // RTW_NET_MGD_LINKED
        OSSynchronizeIO();

        raSent = sendH2CMailboxCommand(raW0, raW1);
        mediaSent = raSent && sendH2CMailboxCommand(mediaW0, mediaW1);
        hwReady = raSent && mediaSent;
        if (hwReady) {
            // Use the reference station/data BSSID filter, retaining the scan
            // beacon policy so other BSSs on the home channel remain visible.
            mmioWrite32(_mmioBase, 0x0608, (_scanRcr & ~1U) | 0x4eU);
            _linkedRxFilter = true;
            _rxDataBatch->blockAckEligible = useHt;
            if (useHt && wmm.slotUS) {
                _previousSlotUS = mmioRead8(_mmioBase, 0x051b);
                mmioWrite8(_mmioBase, 0x051b, wmm.slotUS);
                for (size_t i = 0; i < 4; ++i) {
                    _previousEdca[i] = mmioRead32(_mmioBase, kEdcaRegister[i]);
                    _peerEdca[i] = wmm.ac[i];
                    mmioWrite32(_mmioBase, kEdcaRegister[i], RtwWmmParameters::regional(wmm.ac[i],
                                unsigned(i),RtwStationPolicy::etsiWmm(channel,localCountry())));
                }
                _wmmApplied = true;
            }
            OSSynchronizeIO();
        }
    }
    IOLockUnlock(_rxLock);

    if (hwReady) {
        IOLockLock(_txLock);
        beqReady = (_mmioBase && _beqDesc && _beqDma && _beqPayloadDesc &&
                    _beqPayloadDma && _beqPhys && _beqPayloadPhys &&
                    !_txCompletionFault && !_dataTx.faulted() && _dataTx.observe(mmioRead32(_mmioBase, 0x03A8)));
        if (beqReady) {
            memcpy(_dataBssid, bssid, 6);
            _dataChannel = channel;
            _dataWidth = width;
            __atomic_store_n(&_reportedRate,0U,__ATOMIC_RELEASE);
            _dataTxSeq = {};
            _txPn = 0;
            _protectedTx = _wpa.active();
            _dataHtNegotiated = useHt;
            _dataRateId = rateId;
            _dataInitialRate = initialRate;
            _txBlockAck.reset(ampduParams);
            if (!_protectedTx) __atomic_store_n(&_dataPathActive, 1U, __ATOMIC_RELEASE);
        }
        IOLockUnlock(_txLock);
        if (beqReady && !_wpa.active()) setSkywalkQueuesEnabled(true);
    }

#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Data.RaSent", raSent);
    setProperty("RTL8822C.Debug.Data.MediaUpSent", mediaSent);
    setProperty("RTL8822C.Debug.Data.HardwareAssociationReady", hwReady && beqReady);
    setProperty("RTL8822C.Debug.RateControl.VhtNegotiated", vhtMask != 0);
    setProperty("RTL8822C.Debug.RateControl.WidthMHz",20U << width.bw,32);
    setProperty("RTL8822C.Debug.RateControl.Center",width.center,32);
    setProperty("RTL8822C.Debug.RateControl.PrimaryIndex",width.index,32);
    setProperty("RTL8822C.Debug.RateControl.ShortGI",shortGI);
    setProperty("RTL8822C.Debug.RateControl.HtNegotiated", useHt);
    setProperty("RTL8822C.Debug.RateControl.RateId", static_cast<uint32_t>(rateId), 32);
    setProperty("RTL8822C.Debug.RateControl.RaMask", raW1, 32);
    setProperty("RTL8822C.Debug.Link.WmmApplied", _wmmApplied);
#endif
    return hwReady && beqReady;
}

// The caller holds the RX resource mutex that owns the management ring.
bool RTL8822CSkywalk::submitBlockAckAction(const uint8_t (&frame)[RtwBlockAck::ActionBytes]) {
    if (_scanAway) return false;
    return transmitMgmtFrame(_mmioBase, _mgmtDesc, _mgmtDma, _mgmtPhys,
        _mgmtPayloadDesc, _mgmtPayloadDma, _mgmtPayloadPhys, _mgmtTx,
        frame, sizeof(frame), _dataChannel > 14) == RtwMgmtTx::Result::Submitted;
}

void RTL8822CSkywalk::serviceBlockAckRequest(uint64_t nowMS) {
    if (!_txLock || !IOLockTryLock(_txLock)) return;
    if (__atomic_load_n(&_dataPathActive, __ATOMIC_ACQUIRE) && _dataHtNegotiated &&
        !_txCompletionFault && _txBlockAck.due(nowMS)) {
        // Sample the next QoS sequence while holding the same lock as the BEQ producer.
        _txBlockAck.beginAttempt(nowMS);
        uint8_t frame[RtwBlockAck::ActionBytes];
        RtwBlockAck::buildRequest(frame, _dataBssid, _macAddress, _txBlockAck.token, _dataTxSeq.next(true));
        _txBlockAck.pending = submitBlockAckAction(frame);
#if RTW_SKYWALK_DEBUG
        if (_txBlockAck.pending) ++_baRequests;
#endif
    }
    IOLockUnlock(_txLock);
}

void RTL8822CSkywalk::deactivateHardwareAssociation() {
    __atomic_store_n(&_dataPathActive, 0U, __ATOMIC_RELEASE);
    cancelConnectedScan();
    setSkywalkQueuesEnabled(false);
    if (_txLock) {
        IOLockLock(_txLock);
        _txWaitingQueues = 0;
        memset(_dataBssid, 0, sizeof(_dataBssid));
        _dataChannel = 0;
        _dataWidth = {};
        __atomic_store_n(&_reportedRate,0U,__ATOMIC_RELEASE);
        _dataHtNegotiated = false;
        _protectedTx = false;
        _txPn = 0;
        _dataRateId = 6;
        _dataInitialRate = 0x04;
        _txBlockAck.reset();
        if (_cardActive && _mmioBase && _beqDesc && _beqDma) {
            _dataTx.observe(mmioRead32(_mmioBase, 0x03A8));
        }
        IOLockUnlock(_txLock);
    }
    if (_rxLock) {
        IOLockLock(_rxLock);
        if (_rxDataBatch) {
            _rxDataBatch->blockAckEligible = false;
            _rxDataBatch->reorder.close();
        }
        if (_wpa.active()) {
            if (_cardActive && _mmioBase && !clearStationKeys(_mmioBase)) {
                if (_joinStorage) _joinStorage->deliveryFault = true;
            }
#if RTW_SKYWALK_DEBUG
            setProperty("RTL8822C.Debug.Security.LastState", static_cast<uint32_t>(_wpa.state()), 32);
            setProperty("RTL8822C.Debug.Security.LastM2Sent", _wpa.m2Sent, 32);
            setProperty("RTL8822C.Debug.Security.LastMicFailures", _wpa.micFailures, 32);
#endif
            _wpa.clear();
            recordSecurity();
        }
        if (_cardActive && _mmioBase) {
            uint32_t mediaW0 = 0, mediaW1 = 0;
            if (_linkedRxFilter) {
                mmioWrite32(_mmioBase, 0x0608, _scanRcr);
                _linkedRxFilter = false;
            }
            if (_wmmApplied) {
                for (size_t i = 0; i < 4; ++i) mmioWrite32(_mmioBase, kEdcaRegister[i], _previousEdca[i]);
                mmioWrite8(_mmioBase, 0x051b, _previousSlotUS);
                _wmmApplied = false;
            }
            RtwH2CMailboxPayloads::buildMediaStatus(0, false, mediaW0, mediaW1);
            sendH2CMailboxCommand(mediaW0, mediaW1);
            write32Mask(_mmioBase, 0x0100, 0x30000U, 0U);
            write32Mask(_mmioBase, 0x06A8, 0x7FFU, 0U);
            for (uint32_t i = 0; i < 6; ++i) {
                mmioWrite8(_mmioBase, 0x0618U + i, 0);
            }
            OSSynchronizeIO();
        }
        IOLockUnlock(_rxLock);
    }
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Join.Handoff.DataReady", false);
#endif
}

uint32_t RTL8822CSkywalk::txQueueBit(const IOSkywalkTxSubmissionQueue *queue) const {
    for (uint32_t i = 0; i < kWMMQueueCount; ++i)
        if (_mySkywalkTxQueues[i] == queue) return 1U << i;
    return 0;
}

bool RTL8822CSkywalk::serviceTxBackpressure() {
    if (!__atomic_load_n(&_dataPathActive, __ATOMIC_ACQUIRE)) return true;
    if (!_txLock) return false;
    uint32_t wake = 0;
    if (!IOLockTryLock(_txLock)) return true; // The next RX tick retries after the producer leaves.
    if (!_scanAway && (_txWaitingQueues || _dataTx.pending()) && !_txCompletionFault && _mmioBase && _beqDesc &&
        _dataTx.observe(mmioRead32(_mmioBase, 0x03A8)) && _dataTx.available()) {
        wake = _txWaitingQueues;
        _txWaitingQueues = 0;
    }
    uint64_t nowNS = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &nowNS);
    const bool healthy = !_txCompletionFault && _dataTx.checkProgress(nowNS / 1000000);
    if (!healthy) wake = 0;
    IOLockUnlock(_txLock);
    for (uint32_t i = 0; wake && i < kWMMQueueCount; ++i) {
        if (!(wake & (1U << i))) continue;
        // 24H32 option 1 schedules checkForWork on the queue's own loop.
        if (IOSkywalkTxSubmissionQueue_requestDequeue(_mySkywalkTxQueues[i], nullptr, 1) != kIOReturnSuccess) {
            IOLockLock(_txLock);
            _txWaitingQueues |= 1U << i;
            IOLockUnlock(_txLock);
        }
#if RTW_SKYWALK_DEBUG
        else ++_txQueueRestarts;
#endif
    }
    return healthy;
}

uint32_t RTL8822CSkywalk::handleSkywalkTxSpace(IOSkywalkTxSubmissionQueue *queue, uint32_t *availableBytes) {
    if (availableBytes) *availableBytes = 0;
    if (!__atomic_load_n(&_dataPathActive, __ATOMIC_ACQUIRE) || !_txLock) {
        return 0;
    }
    IOLockLock(_txLock);
    uint32_t avail = 0;
    if (__atomic_load_n(&_dataPathActive, __ATOMIC_RELAXED) && !_txCompletionFault && _mmioBase && _beqDesc) {
        if (_dataTx.observe(mmioRead32(_mmioBase, 0x03A8))) {
            const auto bit = txQueueBit(queue);
            if (bit && !_scanAway) avail = _dataTx.batchSpace();
            if (!avail) _txWaitingQueues |= bit;
        }
    }
    IOLockUnlock(_txLock);
    if (availableBytes) *availableBytes = avail * RtwDataFrame::MaxEthernetBytes;
    return avail;
}

uint32_t RTL8822CSkywalk::handleSkywalkTxSubmit(IOSkywalkTxSubmissionQueue *queue, const IOSkywalkPacket **packets, uint32_t count) {
    if (!packets || !count || !_mySkywalkPool || !_txCompletionQueue || !_txLock ||
        !__atomic_load_n(&_dataPathActive, __ATOMIC_ACQUIRE)) {
        return 0;
    }

    // Skywalk registers the queues in BK, BE, VI, VO order. WME queries use
    // ACI order BE, BK, VI, VO. Each slot records its source until HW reclaim.
    uint32_t index = 0;
    while (index < kWMMQueueCount && _mySkywalkTxQueues[index] != queue) ++index;
    if (index == kWMMQueueCount) return 0;
    const uint8_t ac = RtwDataTxRing::sourceAC(index);
    const uint32_t limit = count < RtwDataTxRing::BatchLimit ? count : RtwDataTxRing::BatchLimit;
    uint16_t staged = 0;
    uint32_t accepted = 0, discarded = 0;
    uint64_t bytes = 0;
    [[maybe_unused]] uint64_t discardedBytes = 0;
    uint32_t epoch;
    IOLockLock(_txLock);
    epoch = _txEpoch;
    if (_scanAway) {
        _txWaitingQueues |= 1U << index;
        IOLockUnlock(_txLock);
        return 0;
    }
    if (__atomic_load_n(&_dataPathActive, __ATOMIC_RELAXED) && !_txCompletionFault &&
        _mmioBase && _beqDesc && _beqDma && _beqPayloadDesc && _beqPayloadDma &&
        _dataTx.observe(mmioRead32(_mmioBase, 0x03a8))) {
        DataTxIO io{_mmioBase, _beqPayloadDma, _beqDma};

        const RtwDataTxRing::Buffers bufs{
            static_cast<uint8_t *>(_beqDesc->getBytesNoCopy()),
            static_cast<size_t>(_beqDesc->getLength()),
            static_cast<uint8_t *>(_beqPayloadDesc->getBytesNoCopy()),
            static_cast<size_t>(_beqPayloadDesc->getLength()),
            _beqPayloadPhys};

        uint8_t aggregateSubframes = 0;
        if (_txBlockAck.window > 1) {
            uint64_t nowNS = 0;
            absolutetime_to_nanoseconds(mach_absolute_time(), &nowNS);
            aggregateSubframes = _txBlockAck.subframes(nowNS / 1000000);
        }
        uint8_t wifi[RtwDataFrame::MaxWifiBytes];
        while (accepted < limit && packets[accepted]) {
            if (!_dataTx.available()) {
                _txWaitingQueues |= 1U << index;
                ++_dataTxFull;
                break;
            }
            const IOSkywalkPacket *pkt = packets[accepted];
            const auto *storage = static_cast<const uint8_t *>(IOSkywalkPacket_getDataVirtualAddress(pkt));
            const uint32_t length = IOSkywalkPacket_getDataLength(pkt);
            const uint16_t offset = IOSkywalkPacket_getDataOffset(pkt);
            const uint16_t sn = _dataTxSeq.next(_dataHtNegotiated,staged);
            size_t wifiLength = 0;
            if (!storage || length > RtwDataFrame::MaxEthernetBytes || offset + length > 2048U ||
                !RtwDataFrame::encapsulate8023ToOpen80211(storage + offset, length, _dataBssid, _macAddress,
                                                          sn, wifi, sizeof(wifi), wifiLength, _dataHtNegotiated) ||
                (_protectedTx && !RtwDataFrame::protect(wifi, wifiLength, sizeof(wifi), _txPn))) {
                ++discarded;
                discardedBytes += length;
            } else {
                if (_dataTx.stage(bufs, wifi, wifiLength, _dataChannel > 14, sn, _dataRateId,
                                  _dataInitialRate, ac, aggregateSubframes,
                                  _txBlockAck.density, _dataWidth.bw) != RtwDataTxRing::Result::Submitted) break;
                staged = _dataTx.staged();
                bytes += length;
            }
            ++accepted;
        }
        if (staged && _dataTx.publish(io) != RtwDataTxRing::Result::Submitted) {
            // No doorbell or host completion occurred. Close admission until restart.
            accepted = staged = discarded = 0;
            bytes = discardedBytes = 0;
            _txCompletionFault = true;
#if RTW_SKYWALK_DEBUG
            _txCompletionError = static_cast<uint32_t>(kIOReturnIOError);
#endif
        }
#if RTW_SKYWALK_DEBUG
        if (aggregateSubframes) _txAmpduEligible += staged;
#endif
        _dataTxSeq.commit(_dataHtNegotiated,staged);
        __atomic_add_fetch(&_dataTxPackets, staged, __ATOMIC_RELAXED);
        __atomic_add_fetch(&_dataTxBytes, bytes, __ATOMIC_RELAXED);
        __atomic_add_fetch(&_dataTxDrops, discarded, __ATOMIC_RELAXED);
        if (ac >= 2) __atomic_add_fetch(&_realtimeTxPackets, staged, __ATOMIC_RELAXED);
    }
    IOLockUnlock(_txLock);

    // BEQ owns a private copy. The host buffers can be returned now, regardless
    // of radio ACK. The completion queue credits each source's packets AND bytes.
    if (accepted) {
        IOReturn rc = IOSkywalkTxCompletionQueue_enqueuePackets(_txCompletionQueue, packets, accepted, 0);
        if (rc != kIOReturnSuccess) {
            // The audited array overload rejects before consuming any element.
            // Already published frames must never be retried by the stack.
            IOLockLock(_txLock);
            if (epoch == _txEpoch) _txCompletionFault = true;
#if RTW_SKYWALK_DEBUG
            if (epoch == _txEpoch) _txCompletionError = static_cast<uint32_t>(rc);
#endif
            IOLockUnlock(_txLock);
            for (uint32_t j = 0; j < accepted; ++j) {
                IOSkywalkPacketBufferPool_deallocatePacket(_mySkywalkPool, const_cast<IOSkywalkPacket *>(packets[j]));
            }
        }
#if RTW_SKYWALK_DEBUG
        else {
            __atomic_add_fetch(&_txCompletedPackets, accepted, __ATOMIC_RELAXED);
            __atomic_add_fetch(&_txCompletedBytes, bytes + discardedBytes, __ATOMIC_RELAXED);
        }
#endif
    }
    return accepted;
}

void RTL8822CSkywalk::deliverSkywalkRxBatch(size_t frameCount) {
    if (!frameCount || !_rxDataBatch || !_mySkywalkPool || !_mySkywalkRxQueues[0] ||
        !__atomic_load_n(&_dataPathActive, __ATOMIC_ACQUIRE)) {
        return;
    }
    const size_t limit = frameCount < RtwRxDataBatch::MaxFrames ? frameCount : RtwRxDataBatch::MaxFrames;
    const IOSkywalkPacket *rxPkts[RtwRxDataBatch::MaxFrames] = {};
    uint32_t ready = 0;

    for (size_t i = 0; i < limit; ++i) {
        const auto &frame = _rxDataBatch->frames[i];
        if (frame.length < RtwDataFrame::EthernetHeaderBytes ||
            frame.length > RtwDataFrame::MaxEthernetBytes) {
            continue;
        }
        IOSkywalkPacket *pkt = nullptr;
        if (IOSkywalkPacketBufferPool_allocatePacket(_mySkywalkPool, &pkt, 0) != kIOReturnSuccess || !pkt) {
            ++_dataRxDropAlloc;
            continue;
        }
        // Pool allocation returns a buflet-backed handle without attaching
        // IOSkywalkPacketBuffer objects until prepareWithQueue runs (direction 2 = RX, queue = nullptr).
        if (IOSkywalkPacket_prepareWithQueue(pkt, nullptr, 2, 0) != kIOReturnSuccess) {
            IOSkywalkPacketBufferPool_deallocatePacket(_mySkywalkPool, pkt);
            ++_dataRxDropAlloc;
            continue;
        }
        void *dst = IOSkywalkPacket_getDataVirtualAddress(pkt);
        if (!dst) {
            IOSkywalkPacketBufferPool_deallocatePacket(_mySkywalkPool, pkt);
            ++_dataRxDropAlloc;
            continue;
        }
        memcpy(dst, frame.bytes, frame.length);
        if (IOSkywalkPacket_setDataOffsetAndLength(pkt, 0, frame.length) != kIOReturnSuccess ||
            IOSkywalkNetworkPacket_setLinkHeaderLength(pkt, RtwDataFrame::EthernetHeaderBytes) != kIOReturnSuccess) {
            IOSkywalkPacketBufferPool_deallocatePacket(_mySkywalkPool, pkt);
            ++_dataRxDropAlloc;
            continue;
        }
        rxPkts[ready++] = pkt;
    }

    if (ready > 0) {
        const IOReturn enq = IOSkywalkRxCompletionQueue_enqueuePackets(
            _mySkywalkRxQueues[0], rxPkts, ready, 0);
        if (enq == kIOReturnSuccess) {
            _dataRxDelivered += ready;
        } else {
            _lastRxEnqueueError = static_cast<uint32_t>(enq);
            _dataRxDropEnqueue += ready;
            for (uint32_t j = 0; j < ready; ++j) {
                IOSkywalkPacketBufferPool_deallocatePacket(
                    _mySkywalkPool, const_cast<IOSkywalkPacket *>(rxPkts[j]));
            }
        }
    }
}

void RTL8822CSkywalk::recordDataPathState() {
#if RTW_SKYWALK_DEBUG
    const bool active = __atomic_load_n(&_dataPathActive, __ATOMIC_ACQUIRE) != 0;
    if (_wpa.active()) recordSecurity();
    setProperty("RTL8822C.Debug.Data.Active", active);
    setProperty("RTL8822C.Debug.Data.TxPackets", __atomic_load_n(&_dataTxPackets, __ATOMIC_RELAXED), 64);
    setProperty("RTL8822C.Debug.Data.TxBytes", __atomic_load_n(&_dataTxBytes, __ATOMIC_RELAXED), 64);
    setProperty("RTL8822C.Debug.Data.TxDrops", __atomic_load_n(&_dataTxDrops, __ATOMIC_RELAXED), 64);
    setProperty("RTL8822C.Debug.Data.TxFull", __atomic_load_n(&_dataTxFull, __ATOMIC_RELAXED), 64);
    setProperty("RTL8822C.Debug.Data.RxPackets", _dataRxPackets, 64);
    setProperty("RTL8822C.Debug.Data.RxDelivered", _dataRxDelivered, 64);
    setProperty("RTL8822C.Debug.Data.RxBytes", _dataRxBytes, 64);
    setProperty("RTL8822C.Debug.Data.RxDropAlloc", _dataRxDropAlloc, 64);
    setProperty("RTL8822C.Debug.Data.RxDropEnqueue", _dataRxDropEnqueue, 64);
    setProperty("RTL8822C.Debug.Data.RxBatchDrops", _dataRxBatchDrops, 64);
    setProperty("RTL8822C.Debug.Data.TxCompletedPackets", __atomic_load_n(&_txCompletedPackets, __ATOMIC_RELAXED), 64);
    setProperty("RTL8822C.Debug.Data.TxCompletedBytes", __atomic_load_n(&_txCompletedBytes, __ATOMIC_RELAXED), 64);
    setProperty("RTL8822C.Debug.Data.TxQueueRestarts", _txQueueRestarts, 64);
    setProperty("RTL8822C.Debug.Data.RxLegacyFrames", _dataRxLegacyFrames, 64);
    setProperty("RTL8822C.Debug.Data.RxVhtFrames",_dataRxVhtFrames,64);
    RtwTxRate rate;
    setProperty("RTL8822C.Debug.RateControl.ReportMbps",txRate(rate) ? rate.mbps : 0U,32);
    setProperty("RTL8822C.Debug.Data.RxHtFrames", _dataRxHtFrames, 64);
    setProperty("RTL8822C.Debug.BlockAck.RxEstablished", _rxDataBatch && _rxDataBatch->reorder.active());
    setProperty("RTL8822C.Debug.BlockAck.RxAccepted", _rxBaAccepted, 32);
    setProperty("RTL8822C.Debug.BlockAck.RxAgreementFrames", _rxBlockAckFrames, 64);
    setProperty("RTL8822C.Debug.Queues.LastRxEnqueueError", _lastRxEnqueueError, 32);
    if (_txLock && IOLockTryLock(_txLock)) {
        // Snapshot one firmware epoch atomically, and publish outside the TX lock.
        uint64_t issued[4], reclaimed[4];
        uint32_t pending[4];
        for (uint8_t ac = 0; ac < 4; ++ac) {
            issued[ac] = _dataTx.issued(ac);
            reclaimed[ac] = _dataTx.reclaimed(ac);
            pending[ac] = _dataTx.pending(ac);
        }
        const auto total = _dataTx.reclaimedCount();
        const auto faulted = _dataTx.faulted();
        const auto completionError = _txCompletionError;
        const auto baRequests = _baRequests, baResponses = _baResponses;
        const auto txAmpduEligible = _txAmpduEligible;
        uint64_t nowNS = 0;
        absolutetime_to_nanoseconds(mach_absolute_time(), &nowNS);
        const auto baSubframes = _txBlockAck.subframes(nowNS / 1000000);
        IOLockUnlock(_txLock);
        setProperty("RTL8822C.Debug.BlockAck.TxMaxSubframes", baSubframes, 32);
        setProperty("RTL8822C.Debug.BlockAck.TxRequests", baRequests, 32);
        setProperty("RTL8822C.Debug.BlockAck.TxResponses", baResponses, 32);
        setProperty("RTL8822C.Debug.BlockAck.TxAmpduEligible", txAmpduEligible, 64);
        setProperty("RTL8822C.Debug.Data.TxEpoch.IssuedByAC", issued, sizeof(issued));
        setProperty("RTL8822C.Debug.Data.TxEpoch.ReclaimedByAC", reclaimed, sizeof(reclaimed));
        setProperty("RTL8822C.Debug.Data.TxEpoch.PendingByAC", pending, sizeof(pending));
        setProperty("RTL8822C.Debug.Data.TxReclaimed", _priorReclaimed + total, 64);
        setProperty("RTL8822C.Debug.Data.TxFaulted", faulted);
        setProperty("RTL8822C.Debug.Data.TxCompletionError", completionError, 32);
    }
#endif
}

SInt64 RTL8822CSkywalk::getDataTxPending(uint8_t ac) {
    if (!__atomic_load_n(&_dataPathActive, __ATOMIC_ACQUIRE) || !_txLock) {
        return 0;
    }
    IOLockLock(_txLock);
    SInt64 pending = 0;
    if (__atomic_load_n(&_dataPathActive, __ATOMIC_RELAXED) && _mmioBase && _beqDesc) {
        if (_dataTx.observe(mmioRead32(_mmioBase, 0x03A8))) {
            pending = static_cast<SInt64>(_dataTx.pending(ac));
        }
    }
    IOLockUnlock(_txLock);
    return pending;
}

SInt64 RTL8822CSkywalk::getDataTxSpace(uint8_t ac) {
    if (ac >= RtwDataTxRing::AccessCategories) return 0;
    // All four source queues may claim any currently free BEQ slot. This is
    // instantaneous capacity for this caller, not four independent buffers.
    if (!__atomic_load_n(&_dataPathActive, __ATOMIC_ACQUIRE) || !_txLock) {
        return 0;
    }
    IOLockLock(_txLock);
    SInt64 space = 0;
    if (__atomic_load_n(&_dataPathActive, __ATOMIC_RELAXED) && !_txCompletionFault && _mmioBase && _beqDesc) {
        if (_dataTx.observe(mmioRead32(_mmioBase, 0x03A8))) {
            if (!_scanAway) space = static_cast<SInt64>(_dataTx.available());
        }
    }
    IOLockUnlock(_txLock);
    return space;
}

void RTL8822CSkywalk::teardownNativeLinkAndPeer(uint32_t reason) {
    deactivateHardwareAssociation();
    if (!_mySkywalkIf || (!_nativeLinkUp && !_nativePeerActive)) return;
    if (_nativeLinkUp) {
        _nativeLinkUp = false;
        _mySkywalkIf->setLinkState(static_cast<IO80211LinkState>(1), reason, false, 0);
    }
    if (_nativePeerActive) {
        _nativePeerActive = false;
        if (void *peerMgr = IO80211SkywalkInterface_getPeerManager(_mySkywalkIf)) {
            IO80211PeerManager_removePeer(peerMgr, _nativePeerBssid);
            IO80211PeerManager_removeAllPeers(peerMgr);
        }
    }
    _mySkywalkIf->setCurrentApAddress(nullptr);
    memset(_nativePeerBssid, 0, sizeof(_nativePeerBssid));
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Link.Connected", false);
    setProperty("RTL8822C.Debug.Join.Handoff.LinkObserved", false);
    setProperty("RTL8822C.Debug.Join.Handoff.PeerReady", false);
    setProperty("RTL8822C.Debug.Join.Transaction.NativeDataReady", false);
#endif
}

IOReturn RTL8822CSkywalk::handleLinkStateUpdate(RTL8822CSkywalkInterface *iface, const void *data) {
    bool up = false;
    if (!rtwDecodeLinkUp(data, 16, up)) return kIOReturnBadArgument;
    if (!_myWorkQueue || !_myWorkQueue->inGate()) return kIOReturnNotReady;
    if (!iface || iface != _mySkywalkIf || isInactive()) return kIOReturnNotReady;

    if (!up) {
        if (!_nativePeerActive && !_nativeLinkUp && !_linkedRxFilter) return kIOReturnSuccess;
        const uint32_t reason = RtwJoinRequest::u32(static_cast<const uint8_t *>(data) + 12);
        {
            RtwRxTryLock guard(_rxLock);
            if (!guard.acquired()) return kIOReturnBusy;
            if (_joinStorage && !_joinStorage->stopped &&
                (_joinStorage->transaction.connected() || _joinStorage->transaction.securing())) {
                uint64_t now = 0, nowNS = 0;
                clock_get_uptime(&now);
                absolutetime_to_nanoseconds(now, &nowNS);
                if (_joinStorage->transaction.securing()) _joinStorage->transaction.abort(nowNS / 1000000);
                else _joinStorage->transaction.disconnect(nowNS / 1000000);
                __atomic_store_n(&_joinOwnsRadio, 1U, __ATOMIC_RELEASE); // departure owns the radio
                recordJoinTransaction();
            }
        }
        teardownNativeLinkAndPeer(reason);
        return kIOReturnSuccess;
    }

    ether_addr ap = {};
    {
        RtwRxTryLock guard(_rxLock);
        if (!guard.acquired()) return kIOReturnBusy;
        if (!_rxEntryOpen || !_joinStorage || _joinStorage->stopped || _joinStorage->deliveryFault ||
            !_joinStorage->transaction.bssQueryActive() ||
            memcmp(data, _joinStorage->transaction.plan().bssid, sizeof(ap.octet)) != 0)
            return kIOReturnNotReady;
        memcpy(ap.octet, data, sizeof(ap.octet));
    }

    if (_nativePeerActive && memcmp(_nativePeerBssid, ap.octet, sizeof(ap.octet)) != 0) {
        teardownNativeLinkAndPeer(0);
    }
    if (!_nativePeerActive) {
        void *peerMgr = IO80211SkywalkInterface_getPeerManager(_mySkywalkIf);
        void *peer = peerMgr ? IO80211PeerManager_addPeer(peerMgr, ap.octet) : nullptr;
        if (!peer) {
#if RTW_SKYWALK_DEBUG
            setProperty("RTL8822C.Debug.Link.PeerAdded", false);
#endif
            return kIOReturnNoResources;
        }
        _nativePeerActive = true;
        memcpy(_nativePeerBssid, ap.octet, sizeof(_nativePeerBssid));
    }

    _mySkywalkIf->setCurrentApAddress(&ap);
    const bool linkOk = _mySkywalkIf->setLinkState(static_cast<IO80211LinkState>(2), 0, false, 0);
    if (!linkOk) {
        teardownNativeLinkAndPeer(0);
        return kIOReturnError;
    }
    _nativeLinkUp = true;
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Link.PeerAdded", true);
    setProperty("RTL8822C.Debug.Link.StateUp", true);
    setProperty("RTL8822C.Debug.Link.AssocState", static_cast<uint32_t>(_mySkywalkIf->getAssocState()), 32);
#endif
    return kIOReturnSuccess;
}

IOReturn RTL8822CSkywalk::requestWCLLeaveNetwork(RTL8822CSkywalkInterface *iface, const void *data) {
    (void)data;
    if (!_myWorkQueue || !_myWorkQueue->inGate()) return kIOReturnNotReady;
    if (!iface || iface != _mySkywalkIf || isInactive()) return kIOReturnNotReady;

    {
        RtwRxTryLock guard(_rxLock);
        if (!guard.acquired()) return kIOReturnBusy;
        if (!_joinStorage || _joinStorage->stopped) return kIOReturnNotReady;
        uint64_t now = 0, nowNS = 0;
        clock_get_uptime(&now);
        absolutetime_to_nanoseconds(now, &nowNS);
        auto &tx = _joinStorage->transaction;
        if (tx.connected()) tx.disconnect(nowNS / 1000000);
        else if (tx.active()) tx.abort(nowNS / 1000000);
        __atomic_store_n(&_joinOwnsRadio, tx.ownsRadio() ? 1U : 0U, __ATOMIC_RELEASE);
        recordJoinTransaction();
    }
    teardownNativeLinkAndPeer(0);
    return kIOReturnSuccess;
}

uint32_t RTL8822CSkywalk::channelFlags(uint8_t ch) const {
    RtwRxTryLock guard(_txLock);
    if (!guard.acquired() || ch != _dataChannel || !_dataWidth.bw) return rtwChannelFlags20(ch);
    return (ch > 14 ? 0x10U : 8U) | (_dataWidth.bw == 2 ? 0x400U :
        (4U | (_dataWidth.index == 2 ? 0x200U : 0U)));
}

uint8_t RTL8822CSkywalk::getActiveChannel() const {
    const uint8_t ch = __atomic_load_n(&_currentTunedChannel, __ATOMIC_ACQUIRE);
    return radioReady() ? ch : 0;
}

bool RTL8822CSkywalk::isStationConnected() const {
    return _nativeLinkUp && _nativePeerActive;
}

IOReturn RTL8822CSkywalk::joinActionOnWorkQueue(
    OSObject *owner, void *abort, void *request, void *, void *) {
    auto *driver = OSDynamicCast(RTL8822CSkywalk, owner);
    if (!driver || !abort) return kIOReturnBadArgument;
    const bool cancelling = *static_cast<bool *>(abort);
    const IOReturn result = driver->handleJoinRequest(cancelling, request);
#if RTW_SKYWALK_DEBUG
    if (!cancelling) {
        const auto attempt = ++driver->_joinRequests;
        driver->setProperty("RTL8822C.Debug.Join.Request.Attempt", attempt, 64);
        driver->setProperty("RTL8822C.Debug.Join.Request.Status", static_cast<uint32_t>(result), 32);
        if (result != kIOReturnSuccess) {
            driver->setProperty("RTL8822C.Debug.Join.Request.LastRejectedAttempt", attempt, 64);
            driver->setProperty("RTL8822C.Debug.Join.Request.LastRejectStatus", static_cast<uint32_t>(result), 32);
            // An automatic fallback join overwrites Admission. Retain only
            // scalar metadata, never key bytes or the network identity.
            if (result == kIOReturnUnsupported) {
                driver->setProperty("RTL8822C.Debug.Join.Unsupported.Attempt", attempt, 64);
                const char *const fields[] = {"Status", "AuthLower", "AuthUpper", "AuthContext", "ExtraAuth",
                                              "Candidates", "KeyCipher", "KeyLength", "RSNLength", "RSNXELength",
                                              "CountryAccepted", "PowerValid", "SelectedChannel", "LocalCountry", "ChannelAllowed"};
                for (const auto field : fields) {
                    char src[80], dst[80];
                    snprintf(src, sizeof(src), "RTL8822C.Debug.Join.Admission.%s", field);
                    snprintf(dst, sizeof(dst), "RTL8822C.Debug.Join.Unsupported.%s", field);
                    if (auto *value = driver->copyProperty(src)) {
                        driver->setProperty(dst, value);
                        value->release();
                    } else driver->removeProperty(dst);
                }
            }
        }
    }
#endif
    return result;
}

IOReturn RTL8822CSkywalk::prepareFirmwareEpoch(bool forScan) {
    if (_changingPower || !_joinStorage || _joinStorage->stopped || !radioReady()) return kIOReturnNotReady;
    IOLockLock(_txLock);
    const bool txFault = _txCompletionFault || _dataTx.faulted();
    IOLockUnlock(_txLock);
    const auto &transaction = _joinStorage->transaction;
    const bool fault = txFault || !_stationMacCoherent || _mgmtTx.faulted() || _joinStorage->deliveryFault || transaction.radioFault();
    if (!fault && transaction.reports().available() >= RtwOpenJoin::MaxSubmissions) return kIOReturnSuccess;
    // Neither a background scan nor low token space should tear down a healthy
    // connection. Wait for outstanding management and scan owners to exit.
    if (transaction.active() && !transaction.radioFault() && !_joinStorage->deliveryFault)
        return forScan && !fault && transaction.connected() ? kIOReturnSuccess : kIOReturnBusy;
    if (_scanCompletion.phase() == RtwScanCompletion::Phase::Armed) return kIOReturnBusy;
    _changingPower = true;
    quiesceRadio();
    _changingPower = false;
    const auto status = reconcilePower();
    if (status != kIOReturnSuccess || !radioReady()) return status != kIOReturnSuccess ? status : kIOReturnNotReady;
    // After resetting the six-bit token namespace the old BSS is stale.
    return forScan ? kIOReturnSuccess : kIOReturnNotReady;
}

IOReturn RTL8822CSkywalk::handleJoinRequest(bool abort, const void *input) {
    if (_connectedScanActive) cancelConnectedScan();
    if (!radioReady() || _changingPower || isInactive() ||
        !__atomic_load_n(&_frontendReady, __ATOMIC_ACQUIRE)) return kIOReturnNotReady;
    if (!abort) {
        if (!input) return kIOReturnBadArgument;
        const auto status = prepareFirmwareEpoch(false);
        if (status != kIOReturnSuccess) return status;
    }
    if (!_joinStorage || _joinStorage->stopped || isInactive()) return kIOReturnNotReady;
    auto &s = *_joinStorage;
    uint64_t now = 0, nowNS = 0;
    clock_get_uptime(&now);
    absolutetime_to_nanoseconds(now, &nowNS);
    if (abort) {
        {
            RtwRxTryLock guard(_rxLock);
            if (!guard.acquired()) return kIOReturnBusy;
            if (!_rxEntryOpen || !_rxTimer) return kIOReturnNotReady;
            s.transaction.abort(nowNS / 1000000);
            __atomic_store_n(&_joinOwnsRadio, s.transaction.ownsRadio() ? 1U : 0U, __ATOMIC_RELEASE);
            recordJoinTransaction();
        }
        teardownNativeLinkAndPeer(0);
        // Timer sends 0xd6 only after this setter returns to the native FSM.
        return kIOReturnSuccess;
    }
    if (!__atomic_load_n(&_radioPowerOn, __ATOMIC_ACQUIRE)) return kIOReturnNotReady;
    if (!_mySkywalkIf || !_rxScanStorage ||
        _scanCompletion.phase() == RtwScanCompletion::Phase::Stopped) return kIOReturnNotReady;
    if (s.deliveryFault) return kIOReturnNotReady;
    RtwJoinResult result = RtwJoinRequest::decode(input, RtwJoinRequest::WireBytes, s.request);
#if RTW_SKYWALK_DEBUG
    removeProperty("RTL8822C.Debug.Join.Admission.SelectedBSSID");
    removeProperty("RTL8822C.Debug.Join.Admission.SelectedChannel");
    removeProperty("RTL8822C.Debug.Join.Admission.SelectedCandidate");
    removeProperty("RTL8822C.Debug.Join.Admission.RateCount");
    removeProperty("RTL8822C.Debug.Join.Admission.Status");
    removeProperty("RTL8822C.Debug.Join.Admission.LocalCountry");
    removeProperty("RTL8822C.Debug.Join.Admission.ChannelAllowed");
    removeProperty("RTL8822C.Debug.Join.Admission.CountryAccepted");
    removeProperty("RTL8822C.Debug.Join.Admission.PowerValid");
    removeProperty("RTL8822C.Debug.Radio.TxPowerMatched");
    removeProperty("RTL8822C.Debug.Radio.TxPowerRefA");
    removeProperty("RTL8822C.Debug.Radio.TxPowerRefB");
    setProperty("RTL8822C.Debug.Join.Admission.DecodeStatus", static_cast<uint32_t>(result), 32);
    setProperty("RTL8822C.Debug.Join.Admission.AuthLower", s.request.authLower, 32);
    setProperty("RTL8822C.Debug.Join.Admission.AuthUpper", s.request.authUpper, 32);
    setProperty("RTL8822C.Debug.Join.Admission.AuthContext", s.request.authContext, 32);
    setProperty("RTL8822C.Debug.Join.Admission.ExtraAuth", s.request.extraAuth, 32);
    setProperty("RTL8822C.Debug.Join.Admission.Candidates", s.request.count, 32);
    setProperty("RTL8822C.Debug.Join.Admission.KeyCipher", s.request.keyCipher, 32);
    setProperty("RTL8822C.Debug.Join.Admission.KeyLength", s.request.keyLength, 32);
    setProperty("RTL8822C.Debug.Join.Admission.RSNLength", s.request.rsnLength, 32);
    setProperty("RTL8822C.Debug.Join.Admission.RSNXELength", s.request.rsnxeLength, 32);
    setProperty("RTL8822C.Debug.Join.Admission.State", "rejected-before-tx");
#endif
    if (result != RtwJoinResult::Ready) return kIOReturnBadArgument;
    // The native request owns candidate progression. Never report a different
    // selected BSSID or silently choose a later native candidate locally.
    if (s.request.count != 1) return kIOReturnUnsupported;
    bool found = false, needsBeacon = false;
    {
        RtwRxTryLock guard(_rxScanCacheLock);
        if (!guard.acquired()) return kIOReturnBusy;
        found = _rxScanStorage->cache.copyCandidate(s.request.candidates[0].bssid, nowNS / 1000000,
                                                    s.pendingCandidate, &needsBeacon);
    }
    result = found ? RtwJoinPolicy::prepare(s.request, 0, s.pendingCandidate, s.plan) : RtwJoinResult::NoFreshCandidate;
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Join.Admission.Status", static_cast<uint32_t>(result), 32);
    setProperty("RTL8822C.Debug.Join.Admission.NeedsBeacon", needsBeacon);
    setProperty("RTL8822C.Debug.Join.Admission.BeaconConfirmed", false);
    if (result == RtwJoinResult::Ready) {
        setProperty("RTL8822C.Debug.Join.Admission.SelectedBSSID", s.plan.bssid, sizeof(s.plan.bssid));
        setProperty("RTL8822C.Debug.Join.Admission.SelectedChannel", s.plan.channel, 32);
        setProperty("RTL8822C.Debug.Join.Admission.SelectedCandidate", s.plan.candidateIndex, 32);
        setProperty("RTL8822C.Debug.Join.Admission.RateCount", s.plan.rateCount, 32);
    }

#endif
    if (result == RtwJoinResult::NoFreshCandidate) return kIOReturnNotReady;
    if (result == RtwJoinResult::InvalidRequest || result == RtwJoinResult::Identity)
        return kIOReturnBadArgument;
    if (result != RtwJoinResult::Ready || !RtwStationPolicy::allows(s.plan.channel))
        return kIOReturnUnsupported;
    const bool secure = s.plan.security == RtwJoinPlan::Security::WPA2PSK;
    const uint16_t region = localCountry();
    uint8_t limit = 0;
    const bool admitted = RtwStationPolicy::admitsBSS(s.pendingCandidate.ies, s.pendingCandidate.metadata.ie_len,
                                                      s.plan.channel, region, &limit);
    RtwTxPower profile;
    const bool havePower = admitted && RtwTxPower::make(_powerTable, s.plan.channel, region, profile, {}, limit);
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Join.Admission.LocalCountry", region, 32);
    setProperty("RTL8822C.Debug.Join.Admission.ChannelAllowed", RtwStationPolicy::ceiling(s.plan.channel,0,region) != 0);
    setProperty("RTL8822C.Debug.Join.Admission.CountryAccepted", admitted);
    if (admitted) setProperty("RTL8822C.Debug.Join.Admission.PowerValid", havePower);
#endif
    if (!admitted || !havePower) return kIOReturnUnsupported;
    WCLScanRoute24G720 route;
    if (!resolveWCLScanRoute(_mySkywalkIf, _myWorkQueue, route)) return kIOReturnNotReady;
    const bool hadLink = _nativePeerActive || _nativeLinkUp;
    {
        RtwRxTryLock guard(_rxLock);
        if (!guard.acquired()) return kIOReturnBusy;
        if (!_rxEntryOpen || !_rxTimer || !_mmioBase || !_stationMacCoherent || _mgmtTx.faulted() ||
            !_mgmtDesc || !_mgmtDma || !_mgmtPayloadDesc || !_mgmtPayloadDma ||
            s.transaction.radioFault()) return kIOReturnNotReady;
        // Recheck under the same lock as the native country setter.
        if (!RtwJoinPolicy::constrain(s.plan,_powerTable,localCountry(),s.pendingCandidate.ies,
            s.pendingCandidate.metadata.ie_len)) return kIOReturnUnsupported;
        if (s.transaction.reports().available() < RtwOpenJoin::MaxSubmissions) return kIOReturnNoResources;
        if (!s.transaction.begin(s.plan, _macAddress, _currentTunedChannel, nowNS / 1000000, true, needsBeacon))
            return s.transaction.active() ? kIOReturnBusy : kIOReturnUnsupported;
        if (needsBeacon) s.refreshRequest = s.request;
        s.candidate = s.pendingCandidate;
        __atomic_store_n(&_joinOwnsRadio, 1U, __ATOMIC_RELEASE);
        recordJoinTransaction();
    }
    const auto generation = s.transaction.generation();
    if (hadLink || _linkedRxFilter || _wpa.active()) teardownNativeLinkAndPeer(0);
    if (s.stopped || s.transaction.generation() != generation ||
        s.transaction.stage() != RtwOpenJoin::Stage::Drain) return kIOReturnAborted;
    if (s.deliveryFault) {
        s.transaction.abort(nowNS / 1000000);
        return kIOReturnIOError;
    }
    _wpa.clear();
    if (secure && !_wpa.begin(input, RtwJoinRequest::WireBytes, s.transaction.plan(), s.candidate, generation)) {
        s.transaction.abort(nowNS / 1000000);
        return kIOReturnBadArgument;
    }
    recordSecurity();
    if (_connectedScanActive || __atomic_load_n(&_scanOwnsRadio, __ATOMIC_ACQUIRE) ||
        _scanCompletion.phase() == RtwScanCompletion::Phase::Armed ||
        _scanCompletion.phase() == RtwScanCompletion::Phase::Failed) {
        _connectedScanActive = false;
        _passiveScan.cancel();
        __atomic_store_n(&_scanOwnsRadio, 0, __ATOMIC_RELEASE);
        if (_scanDoneTimer &&
            (_scanCompletion.phase() == RtwScanCompletion::Phase::Armed ||
             _scanCompletion.phase() == RtwScanCompletion::Phase::Failed)) {
            armScanDoneTimer(1, kIOReturnAborted, true);
        }
    }
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Join.Admission.State", secure ? "wpa2-management-accepted" : "open-management-accepted");
#endif
    return kIOReturnSuccess; // Accepted async management operation, never link success.
}

void RTL8822CSkywalk::recordJoinTransaction() {
#if RTW_SKYWALK_DEBUG
    if (!_joinStorage) return;
    const auto &t = _joinStorage->transaction;
    const auto &reports = t.reports();
    const uint64_t lastState = t.lastRecord() == RtwMgmtTransaction::None ? 0 :
        static_cast<uint64_t>(reports.record(t.lastRecord()).state);
    const uint64_t diagnosticKey = static_cast<uint64_t>(t.stage()) | (uint64_t(t.txCount()) << 4) |
        (lastState << 8) | (uint64_t(t.authObserved()) << 12) | (uint64_t(t.assocObserved()) << 13) |
        (reports.stats().matched << 16) | (uint64_t(t.radioFault()) << 32);
    if (_joinDebugGeneration == t.generation() && _joinDebugKey == diagnosticKey) return;
    if (_joinDebugGeneration != t.generation()) {
        removeProperty("RTL8822C.Debug.Join.BssQuery.BssQueryGeneration");
        removeProperty("RTL8822C.Debug.Join.BssQuery.BssQueryReturn");
        removeProperty("RTL8822C.Debug.Join.BssQuery.BssQueryMatched");
        setProperty("RTL8822C.Debug.Join.Handoff.HandoffGeneration", t.generation(), 64);
        setProperty("RTL8822C.Debug.Join.Handoff.HandoffEvent", static_cast<uint64_t>(0), 32);
        setProperty("RTL8822C.Debug.Join.Handoff.HandoffReturn", static_cast<uint32_t>(kIOReturnNotReady), 32);
        setProperty("RTL8822C.Debug.Join.Handoff.HandoffHandled", false);
        setProperty("RTL8822C.Debug.Join.Handoff.PeerReady", false);
        setProperty("RTL8822C.Debug.Join.Handoff.DataReady", false);
        setProperty("RTL8822C.Debug.Join.Handoff.LinkObserved", false);
        setProperty("RTL8822C.Debug.Join.Handoff.FallbackReason", "pending");
        removeProperty("RTL8822C.Debug.Join.Handoff.HandoffInput");
    }
    _joinDebugGeneration = t.generation();
    _joinDebugKey = diagnosticKey;
    const char *stages[] = {"idle", "drain", "exchange", "native-handoff", "rollback",
                            "departure", "completion-ready", "connected", "link-lost", "securing"};
    static_assert(sizeof(stages) / sizeof(*stages) == static_cast<unsigned>(RtwOpenJoin::Stage::Securing) + 1,
                  "every join stage must have a diagnostic label");
    const char *outcomes[] = {"pending", "data-unavailable", "auth-rejected", "assoc-rejected",
                             "peer-left", "timeout", "transport", "cancelled", "radio-failure"};
    setProperty("RTL8822C.Debug.Join.Transaction.Generation", t.generation(), 64);
    setProperty("RTL8822C.Debug.Join.Transaction.State", stages[static_cast<unsigned>(t.stage())]);
    setProperty("RTL8822C.Debug.Join.Transaction.Outcome", outcomes[static_cast<unsigned>(t.outcome())]);
    setProperty("RTL8822C.Debug.Join.Transaction.AirPhase", static_cast<uint32_t>(t.airPhase()), 32);
    setProperty("RTL8822C.Debug.Join.Transaction.StartedMS", t.startedMS(), 64);
    setProperty("RTL8822C.Debug.Join.Transaction.RadioFault", t.radioFault());
    setProperty("RTL8822C.Debug.Join.Transaction.NativeDataReady", t.connected() && __atomic_load_n(&_dataPathActive, __ATOMIC_ACQUIRE));
    setProperty("RTL8822C.Debug.Join.Handoff.HandoffActive", t.handoffActive());
    setProperty("RTL8822C.Debug.Join.Handoff.HandoffTaken", t.handoffTaken());
    setProperty("RTL8822C.Debug.Join.Handoff.HandoffAID", t.aid(), 32);
    setProperty("RTL8822C.Debug.Join.Transaction.TargetChannel", t.plan().channel, 32);
    setProperty("RTL8822C.Debug.Join.Transaction.ManagementRateCode", t.rate(), 32);
    setProperty("RTL8822C.Debug.Join.Transaction.AuthObserved", t.authObserved());
    setProperty("RTL8822C.Debug.Join.Transaction.AssocObserved", t.assocObserved());
    setProperty("RTL8822C.Debug.Join.Transaction.AuthStatus", t.authStatus(), 32);
    setProperty("RTL8822C.Debug.Join.Transaction.AssocStatus", t.assocStatus(), 32);
    setProperty("RTL8822C.Debug.Join.Transaction.AID", t.aid(), 32);
    setProperty("RTL8822C.Debug.Join.Transaction.TXCount", t.txCount(), 32);
    setProperty("RTL8822C.Debug.Join.Transaction.ReportTokensAvailable", static_cast<uint64_t>(reports.available()), 32);
    auto publishBytes = [this](const char *key, const void *bytes, size_t length) {
        if (!length) { removeProperty(key); return; }
        OSData *data = OSData::withBytes(bytes, static_cast<unsigned>(length));
        if (data) { setProperty(key, data); data->release(); }
    };
    publishBytes("RTL8822C.Debug.Join.Transaction.TargetBSSID", t.plan().bssid, 6);
    publishBytes("RTL8822C.Debug.Join.Transaction.TargetSSID", t.plan().ssid, t.plan().ssidLength);
    publishBytes("RTL8822C.Debug.Join.Transaction.RXCounts", t.rxCounts(), 6 * sizeof(uint64_t));
    publishBytes("RTL8822C.Debug.Join.Transaction.ReportCounts", &reports.stats(), sizeof(reports.stats()));
    const auto &lastC2H = reports.lastC2H();
    const auto &rejectedC2H = reports.lastRejected();
    publishBytes("RTL8822C.Debug.Join.Transaction.LastC2H", lastC2H.raw, lastC2H.bytes);
    publishBytes("RTL8822C.Debug.Join.Transaction.LastRejectedC2H", rejectedC2H.raw, rejectedC2H.bytes);
    const uint32_t c2hEnvelope[] = {
        static_cast<uint32_t>(lastC2H.kind), lastC2H.descriptor0, lastC2H.descriptor2,
        lastC2H.offset, lastC2H.length, lastC2H.format, lastC2H.sequence, lastC2H.status,
        static_cast<uint32_t>(rejectedC2H.kind), rejectedC2H.descriptor0, rejectedC2H.descriptor2,
        rejectedC2H.offset, rejectedC2H.length, rejectedC2H.format, rejectedC2H.sequence, rejectedC2H.status};
    publishBytes("RTL8822C.Debug.Join.Transaction.C2HEnvelope", c2hEnvelope, sizeof(c2hEnvelope));
    publishBytes("RTL8822C.Debug.Join.Transaction.AuthRX", t.authRX(), t.authRXBytes());
    publishBytes("RTL8822C.Debug.Join.Transaction.AssocRX", t.assocRX(), t.assocRXBytes());
    const size_t used = reports.used() - t.firstRecord();
    for (size_t i = 0; i < RtwOpenJoin::MaxSubmissions; ++i) {
        char key[64];
        snprintf(key, sizeof(key), "RTL8822C.Debug.Join.Transaction.Tx%u.State", static_cast<unsigned>(i));
        if (i < used) {
            const auto &r = reports.record(t.firstRecord() + i);
            char value[384];
            snprintf(value, sizeof(value), "gen=%llu state=%u sequence=%02x serial=%llu slot=%u "
                "submitted_ms=%llu report_ms=%llu result=%u reclaimed=%u format=%u status=%02x",
                r.generation, static_cast<unsigned>(r.state), r.receipt.sequence, r.receipt.serial,
                r.receipt.slot, r.submittedMS, r.reportMS, static_cast<unsigned>(r.submission),
                r.reclaimed, r.report.format, r.report.status);
            setProperty(key, value);
            snprintf(key, sizeof(key), "RTL8822C.Debug.Join.Transaction.Tx%u.Descriptor", static_cast<unsigned>(i));
            publishBytes(key, r.receipt.descriptor, sizeof(r.receipt.descriptor));
            snprintf(key, sizeof(key), "RTL8822C.Debug.Join.Transaction.Tx%u.Frame", static_cast<unsigned>(i));
            publishBytes(key, t.txFrame(i), t.txFrameBytes(i));
            snprintf(key, sizeof(key), "RTL8822C.Debug.Join.Transaction.Tx%u.Report", static_cast<unsigned>(i));
            publishBytes(key, r.report.raw, r.report.bytes);
        } else {
            removeProperty(key);
            snprintf(key, sizeof(key), "RTL8822C.Debug.Join.Transaction.Tx%u.Descriptor", static_cast<unsigned>(i)); removeProperty(key);
            snprintf(key, sizeof(key), "RTL8822C.Debug.Join.Transaction.Tx%u.Frame", static_cast<unsigned>(i)); removeProperty(key);
            snprintf(key, sizeof(key), "RTL8822C.Debug.Join.Transaction.Tx%u.Report", static_cast<unsigned>(i)); removeProperty(key);
        }
    }
    recordManagementTxState();
#endif
}

#if RTW_SKYWALK_DEBUG
void RTL8822CSkywalk::recordAssociatedBssQuery(uint64_t generation) {
    if (!_mySkywalkIf || !_joinStorage) return;
    struct QueryScratch {
        RtwRxScanResult24G720 output;
        uint8_t expectedExt[RtwOpenJoin::ExtendedBssBytes];
        uint8_t extOut[RtwOpenJoin::ExtendedBssBytes];
        uint8_t trafficOut[RtwOpenJoin::TrafficCountersBytes];
    };
    auto *scratch = new QueryScratch;
    bool hasExpectedExt = false;
    {
        // The lock must be released before each route: the getters take it.
        RtwRxTryLock guard(_rxLock);
        if (!guard.acquired() || !_rxEntryOpen || _joinStorage->stopped ||
            !_joinStorage->transaction.handoffActive() ||
            _joinStorage->transaction.generation() != generation) {
            delete scratch;
            return;
        }
        if (scratch)
            hasExpectedExt = _joinStorage->transaction.copyExtendedBssInfo(
                scratch->expectedExt, sizeof(scratch->expectedExt));
    }

    IOReturn result = kIOReturnNoMemory;
    bool matched = false;
    IOReturn extResult = kIOReturnNoMemory;
    bool extMatched = false;
    IOReturn trafficResult = kIOReturnNoMemory;
    bool trafficMatched = false;

    if (scratch) {
        auto *output = &scratch->output;
        memset(output, 0xa5, sizeof(*output));
        // The internal GET uses the 0x840-byte beacon output audited on 24H32.
        result = apple80211RouteInternal(0xc02869c9, 0x1b1, _mySkywalkIf, output);
        {
            RtwRxTryLock guard(_rxLock);
            matched = result == kIOReturnSuccess && guard.acquired() && _joinStorage &&
                      !_joinStorage->stopped && _joinStorage->transaction.generation() == generation &&
                      memcmp(output, &_joinStorage->candidate, sizeof(*output)) == 0;
        }

        memset(scratch->extOut, 0xa5, sizeof(scratch->extOut));
        extResult = apple80211RouteInternal(0xc02869c9, 0x1cc, _mySkywalkIf, scratch->extOut);
        extMatched = extResult == kIOReturnSuccess && hasExpectedExt &&
                     memcmp(scratch->extOut, scratch->expectedExt, sizeof(scratch->extOut)) == 0;

        memset(scratch->trafficOut, 0xa5, sizeof(scratch->trafficOut));
        uint64_t beforeNS = 0;
        absolutetime_to_nanoseconds(mach_continuous_time(), &beforeNS);
        trafficResult = apple80211RouteInternal(0xc02869c9, 0x1b2, _mySkywalkIf, scratch->trafficOut);
        if (trafficResult == kIOReturnSuccess) {
            const auto *wire = scratch->trafficOut;
            const auto value = [wire](size_t offset) { return OSReadLittleInt64(wire, offset); };
            trafficMatched = value(0) <= value(16) && value(8) <= value(24) &&
                             !value(32) && !value(40) && value(48) >= beforeNS;
        }
        delete scratch;
    }

    setProperty("RTL8822C.Debug.Join.BssQuery.BssQueryReturn", static_cast<uint32_t>(result), 32);
    setProperty("RTL8822C.Debug.Join.BssQuery.BssQueryMatched", matched);
    setProperty("RTL8822C.Debug.Join.BssQuery.BssQueryGeneration", generation, 64);
    setProperty("RTL8822C.Debug.Join.LastResult.LastBssQueryReturn", static_cast<uint32_t>(result), 32);
    setProperty("RTL8822C.Debug.Join.LastResult.LastBssQueryMatched", matched);
    setProperty("RTL8822C.Debug.Join.LastResult.LastBssQueryGeneration", generation, 64);

    setProperty("RTL8822C.Debug.Join.LastResult.LastExtBssQueryReturn", static_cast<uint32_t>(extResult), 32);
    setProperty("RTL8822C.Debug.Join.LastResult.LastExtBssQueryMatched", extMatched);
    setProperty("RTL8822C.Debug.Join.LastResult.LastExtBssQueryGeneration", generation, 64);

    setProperty("RTL8822C.Debug.Join.LastResult.LastTrafficQueryReturn", static_cast<uint32_t>(trafficResult), 32);
    setProperty("RTL8822C.Debug.Join.LastResult.LastTrafficQueryMatched", trafficMatched);
    setProperty("RTL8822C.Debug.Join.LastResult.LastTrafficQueryGeneration", generation, 64);
}
#endif

// Called under _rxLock after RF/IGI readback, before even the first Auth.
// Verify both bands via the vendor report mux. The TXAGC aperture
// itself is write-only. Passive scans never need to change TX power.
bool RTL8822CSkywalk::prepareTxPower(uint8_t channel, RtwStationPolicy::Width width, uint16_t region) {
    struct PowerIO {
        IOVirtualAddress base;
        uint32_t read(uint32_t reg) { return mmioRead32(base,reg); }
        void masked(uint32_t reg, uint32_t mask, uint32_t value) { write32Mask(base,reg,mask,value); }
        void write(uint32_t reg, uint32_t value) { mmioWrite32(base,reg,value); }
        void sync() { OSSynchronizeIO(); }
    } io{_mmioBase};
    RtwTxPower observed = {};
    const bool matched = _txPower.apply(io, _powerTable, channel, region ? region : localCountry(), observed,width,
                                        _joinStorage->transaction.plan().apLimit);
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Radio.TxPowerMatched", matched);
    setProperty("RTL8822C.Debug.Radio.TxPowerRefA", observed.ref[0], 32);
    setProperty("RTL8822C.Debug.Radio.TxPowerRefB", observed.ref[1], 32);
#endif
    return matched;
}

void RTL8822CSkywalk::advanceJoinTransaction(IOReturn rxResult) {
    if (!_joinStorage || _joinStorage->stopped || rxResult == kIOReturnBusy) return;
    if (_scanAway) {
        if (rxResult == kIOReturnSuccess && _joinStorage->transaction.connected()) return;
        cancelConnectedScan();
    }
    RtwOpenJoin::Completion completion;
    RtwOpenJoin::Handoff handoff;
    uint8_t handoffChannel = 0;
    uint8_t lostBssid[6] = {};
    uint16_t lostReason = 0;
    bool deliver = false, deliverHandoff = false, deliverLinkLost = false, setupSecurity = false;
    {
        RtwRxTryLock guard(_rxLock);
        if (!guard.acquired() || !_rxEntryOpen) return;
        uint64_t now = 0, nowNS = 0;
        clock_get_uptime(&now);
        absolutetime_to_nanoseconds(now, &nowNS);
        struct JoinIO {
            RTL8822CSkywalk *driver;
            uint64_t reclaimed() { return driver->_mgmtTx.reclaimedCount(); }
            uint16_t pending() {
                // Reclaim the last data/EAPOL descriptors before changing
                // bands. The normal BEQ service stops with the packet port.
                if (driver->_mgmtTx.pending()) return driver->_mgmtTx.pending();
                IOLockLock(driver->_txLock);
                const bool healthy = driver->_dataTx.observe(mmioRead32(driver->_mmioBase, 0x03a8));
                const uint16_t pending = healthy ? driver->_dataTx.pending() : 1;
                IOLockUnlock(driver->_txLock);
                return pending;
            }
            bool tune(uint8_t channel) {
                RtwChannel20Readback readback;
                bool result = setChannelHw(driver->_mmioBase, channel, channel > 13 ? 1 : 0, 0, 0, &readback);
                // Only the outbound join tune can produce transmissions. A
                // rollback can return to any previously scanned RX channel.
                if (result && driver->_joinStorage->transaction.stage() == RtwOpenJoin::Stage::Drain)
                    result = driver->prepareTxPower(channel);
#if RTW_SKYWALK_DEBUG
                driver->setProperty("RTL8822C.Debug.Join.Transaction.TuneReadback", &readback, sizeof(readback));
                driver->setProperty("RTL8822C.Debug.Join.Transaction.TuneChannel", channel, 32);
                driver->setProperty("RTL8822C.Debug.Join.Transaction.TuneAccepted", result);
#endif
                if (result) __atomic_store_n(&driver->_currentTunedChannel, channel, __ATOMIC_RELEASE);
                return result;
            }
            RtwMgmtTx::Result submit(const uint8_t *frame, size_t bytes, bool band5,
                                    const RtwMgmtTx::ReportRequest &report, RtwMgmtTx::Receipt &receipt,
                                    const RtwMgmtTx::FramePolicy &policy) {
                return transmitMgmtFrame(driver->_mmioBase, driver->_mgmtDesc, driver->_mgmtDma, driver->_mgmtPhys,
                    driver->_mgmtPayloadDesc, driver->_mgmtPayloadDma, driver->_mgmtPayloadPhys,
                    driver->_mgmtTx, frame, static_cast<uint32_t>(bytes), band5, &report, &receipt, &policy);
            }
        } io{this};
        auto &transaction = _joinStorage->transaction;
        const bool securityFault = transaction.connected() && _wpa.state() == RtwWpaStation::State::Failed;
        transaction.step(io, nowNS / 1000000, rxResult == kIOReturnSuccess && !_mgmtTx.faulted() && !securityFault);
        if (transaction.securing() && transaction.handoffTaken() &&
            (_wpa.authorized() || _wpa.state() == RtwWpaStation::State::Failed))
            transaction.finishSecurity(_wpa.generation(), _wpa.authorized(), nowNS / 1000000);
        setupSecurity = transaction.takeSecuritySetup(handoff);
        if (transaction.active()) recordJoinTransaction();
        deliverLinkLost = transaction.takeLinkLost(lostBssid, lostReason);
        deliverHandoff = transaction.takeHandoff(handoff);
        if (deliverHandoff || setupSecurity) handoffChannel = transaction.plan().channel;
        deliver = transaction.takeCompletion(completion);
        __atomic_store_n(&_joinOwnsRadio, transaction.ownsRadio() ? 1U : 0U, __ATOMIC_RELEASE);
    }

    if (setupSecurity) {
        auto &tx = _joinStorage->transaction;
        const bool ready = _wpa.generation() == handoff.generation && _wpa.active() &&
            prepareSecurity(_mmioBase) && activateHardwareAssociation(handoff.bssid, handoff.aid,
                handoffChannel, handoff.htNegotiated, handoff.htMcs0, handoff.htMcs1, handoff.shortGI,
                handoff.htAmpduParams, handoff.width, handoff.vhtMask, handoff.wmm);
        if (ready) {
            SecurityIO io{this};
            _wpa.start(io, tx.plan(), _macAddress);
            uint64_t ns = 0;
            absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
            tx.noteKeyProgress(_wpa.generation(), _wpa.waitingForKeyProof(), ns / 1000000);
            recordSecurity();
        } else {
            uint64_t nowNS = 0;
            absolutetime_to_nanoseconds(mach_absolute_time(), &nowNS);
            tx.finishSecurity(handoff.generation, false, nowNS / 1000000);
            teardownNativeLinkAndPeer(0);
        }
        return;
    }

    // Clear session secrets even if departure has to wait for a DMA report.
    if (_wpa.active() && !deliverLinkLost &&
        (_joinStorage->transaction.stage() == RtwOpenJoin::Stage::Rollback ||
         _joinStorage->transaction.stage() == RtwOpenJoin::Stage::Departure ||
         (deliver && _wpa.generation() == completion.generation)))
        teardownNativeLinkAndPeer(0);
    if (deliverLinkLost) {
        teardownNativeLinkAndPeer(lostReason);
        RtwJoinLinkStatus24H32 downPayload;
        downPayload.build(lostBssid, false, 0x09);
        WCLScanRoute24G720 route;
        CommonGlueMessage24G720 downMsg = {};
        downMsg.code = kWCLDriverLinkStatusInd24H32;
        downMsg.input = &downPayload;
        downMsg.inputLength = sizeof(downPayload);
        if (resolveWCLScanRoute(_mySkywalkIf, _myWorkQueue, route))
            CommonGlue_sendMessage(route.glue, downMsg);
#if RTW_SKYWALK_DEBUG
        setProperty("RTL8822C.Debug.Link.LostReason", lostReason, 32);
#endif
    }

    if (deliverHandoff) {
        // The successful auth/assoc event is a native FSM input, not a local
        // link assertion.  Keep its bytes on this stack only for the
        // synchronous CommonGlue call and retain no native pointer.
        RtwJoinAuthAssoc24G720 payload;
        const bool encoded = payload.build(handoff.bssid);
        WCLScanRoute24G720 route;
        CommonGlueMessage24G720 message = {};
        message.code = kWCLDriverAuthAssocComplete24G720;
        message.input = &payload;
        message.inputLength = sizeof(payload);
        IOReturn result = kIOReturnNotReady;
        auto handoffCurrent = [this, &handoff]() {
            return radioReady() && _joinStorage && !_joinStorage->stopped &&
                   _joinStorage->transaction.generation() == handoff.generation &&
                   _joinStorage->transaction.stage() == RtwOpenJoin::Stage::NativeHandoff;
        };
        if (!handoffCurrent()) return;
        const bool haveRoute = encoded && resolveWCLScanRoute(_mySkywalkIf, _myWorkQueue, route);
        if (haveRoute) result = CommonGlue_sendMessage(route.glue, message);
        const bool associationReady = result == kIOReturnSuccess && message.handled == 1;
        if (!handoffCurrent()) return;
#if RTW_SKYWALK_DEBUG
        setProperty("RTL8822C.Debug.Join.Handoff.HandoffGeneration", handoff.generation, 64);
        setProperty("RTL8822C.Debug.Join.Handoff.HandoffEvent", message.code, 32);
        setProperty("RTL8822C.Debug.Join.Handoff.HandoffReturn", static_cast<uint32_t>(result), 32);
        setProperty("RTL8822C.Debug.Join.Handoff.HandoffHandled", message.handled == 1);
        setProperty("RTL8822C.Debug.Join.Handoff.PeerReady", false);
        setProperty("RTL8822C.Debug.Join.Handoff.DataReady", false);
        setProperty("RTL8822C.Debug.Join.Handoff.LinkObserved", false);
        if (encoded) setProperty("RTL8822C.Debug.Join.Handoff.HandoffInput", payload.bytes, sizeof(payload.bytes));
        setProperty("RTL8822C.Debug.Join.LastResult.LastAssocSuccessCount", ++_joinAssocSuccessCount, 32);
        setProperty("RTL8822C.Debug.Join.LastResult.LastHandoffGeneration", handoff.generation, 64);
        setProperty("RTL8822C.Debug.Join.LastResult.LastHandoffReturn", static_cast<uint32_t>(result), 32);
        setProperty("RTL8822C.Debug.Join.LastResult.LastHandoffHandled", message.handled == 1);
        setProperty("RTL8822C.Debug.Join.LastResult.LastHandoffAID", handoff.aid, 32);
        if (result == kIOReturnSuccess && message.handled == 1)
            recordAssociatedBssQuery(handoff.generation);
#endif
        if (!associationReady)
            _joinStorage->deliveryFault = true;

        bool gate1Connected = false, dataReady = false;
        IOReturn linkRet = kIOReturnNotReady;
        IOReturn connectRet = kIOReturnNotReady;
        bool linkHandled = false, connectHandled = false;
        if (associationReady) {
            RtwJoinLinkStatus24H32 linkPayload;
            if (linkPayload.build(handoff.bssid, true, 0xff)) {
                CommonGlueMessage24G720 linkMsg = {};
                linkMsg.code = kWCLDriverLinkStatusInd24H32;
                linkMsg.input = &linkPayload;
                linkMsg.inputLength = sizeof(linkPayload);
                linkRet = CommonGlue_sendMessage(route.glue, linkMsg);
                if (!handoffCurrent()) return;
                linkHandled = linkMsg.handled == 1;
            }
            const bool linkUpOk = (linkRet == kIOReturnSuccess && linkHandled &&
                                   _nativeLinkUp && _nativePeerActive);
            if (linkUpOk && _joinStorage->transaction.plan().security == RtwJoinPlan::Security::WPA2PSK) {
                dataReady = _wpa.authorized() && _wpa.generation() == handoff.generation && _linkedRxFilter;
                if (dataReady) {
                    __atomic_store_n(&_dataPathActive, 1U, __ATOMIC_RELEASE);
                    setSkywalkQueuesEnabled(true);
                    if (!handoffCurrent()) return;
                }
            } else if (linkUpOk) {
                dataReady = activateHardwareAssociation(handoff.bssid, handoff.aid, handoffChannel,
                    handoff.htNegotiated, handoff.htMcs0, handoff.htMcs1, handoff.shortGI,
                    handoff.htAmpduParams, handoff.width, handoff.vhtMask, handoff.wmm);
            }
            if (dataReady) {
                RtwJoinSuccess24H32 okPayload;
                if (okPayload.build(handoff.bssid)) {
                    CommonGlueMessage24G720 okMsg = {};
                    okMsg.code = kWCLDriverConnectComplete24G720;
                    okMsg.input = &okPayload;
                    okMsg.inputLength = sizeof(okPayload);
                    connectRet = CommonGlue_sendMessage(route.glue, okMsg);
                    if (!handoffCurrent()) return;
                    connectHandled = okMsg.handled == 1;
                }
            }
            gate1Connected = linkUpOk && dataReady && connectRet == kIOReturnSuccess && connectHandled &&
                _nativeLinkUp && _nativePeerActive && __atomic_load_n(&_dataPathActive, __ATOMIC_ACQUIRE);
            if (!gate1Connected) {
                teardownNativeLinkAndPeer(0);
                if (linkRet == kIOReturnSuccess && linkHandled) {
                    RtwJoinLinkStatus24H32 resetPayload;
                    resetPayload.build(handoff.bssid, false, 0x09);
                    CommonGlueMessage24G720 resetMsg = {};
                    resetMsg.code = kWCLDriverLinkStatusInd24H32;
                    resetMsg.input = &resetPayload;
                    resetMsg.inputLength = sizeof(resetPayload);
                    CommonGlue_sendMessage(route.glue, resetMsg);
                }
            }
        }
#if RTW_SKYWALK_DEBUG
        setProperty("RTL8822C.Debug.Link.LinkIndReturn", static_cast<uint32_t>(linkRet), 32);
        setProperty("RTL8822C.Debug.Link.LinkIndHandled", linkHandled);
        setProperty("RTL8822C.Debug.Link.ConnectSuccessReturn", static_cast<uint32_t>(connectRet), 32);
        setProperty("RTL8822C.Debug.Link.ConnectSuccessHandled", connectHandled);
        setProperty("RTL8822C.Debug.Link.Connected", gate1Connected);
        setProperty("RTL8822C.Debug.Join.Handoff.PeerReady", _nativePeerActive);
        setProperty("RTL8822C.Debug.Join.Handoff.LinkObserved", _nativeLinkUp);
        setProperty("RTL8822C.Debug.Join.Handoff.DataReady", gate1Connected && dataReady);
#endif

        bool finished = false;
        {
            // All native callbacks above have returned. Commit while holding the
            // resource lock so contention cannot strand an already opened port.
            IOLockLock(_rxLock);
            if (_rxEntryOpen && _joinStorage && !_joinStorage->stopped) {
                uint64_t now = 0, nowNS = 0;
                clock_get_uptime(&now);
                absolutetime_to_nanoseconds(now, &nowNS);
                finished = _joinStorage->transaction.finishHandoff(
                    handoff.generation, gate1Connected, dataReady, nowNS / 1000000);
                if (finished) {
                    __atomic_store_n(&_joinOwnsRadio,
                        _joinStorage->transaction.ownsRadio() ? 1U : 0U,
                        __ATOMIC_RELEASE);
                    recordJoinTransaction();
                }
            }
            IOLockUnlock(_rxLock);
        }
        if ((!finished || !_joinStorage->transaction.connected()) &&
            _joinStorage->transaction.generation() == handoff.generation && (gate1Connected || _wpa.active()))
            teardownNativeLinkAndPeer(0);
#if RTW_SKYWALK_DEBUG
        setProperty("RTL8822C.Debug.Join.Handoff.FallbackReason",
                    finished ? (gate1Connected ? "none-gate1-connected"
                        : (associationReady
                            ? "gate1-linkup-failed" : "handoff-dispatch-failed"))
                             : "stale-generation");
#endif
    }
    if (!deliver) return;

    // Copy/consume all local state before native dispatch. The native failure
    // path can synchronously send the next candidate back into the setter.
    uint32_t localError = static_cast<uint32_t>(kIOReturnError);
    switch (completion.outcome) {
        case RtwOpenJoin::Outcome::DataUnavailable: localError = static_cast<uint32_t>(kIOReturnUnsupported); break;
        case RtwOpenJoin::Outcome::Timeout: localError = static_cast<uint32_t>(kIOReturnTimeout); break;
        case RtwOpenJoin::Outcome::Cancelled: localError = static_cast<uint32_t>(kIOReturnAborted); break;
        default: break;
    }
    RtwJoinFailure24G720 payload;
    const bool encoded = completion.abort || (completion.keyExchangeFailed ?
        payload.buildKeyFailure(completion.bssid, completion.peerReason) :
        payload.build(completion.bssid, completion.airStatus ? completion.airStatus : 1, localError));
    WCLScanRoute24G720 route;
    CommonGlueMessage24G720 message = {};
    message.code = completion.abort ? kWCLDriverJoinAbort24G720 : kWCLDriverConnectComplete24G720;
    message.input = completion.abort ? nullptr : &payload;
    message.inputLength = completion.abort ? 0 : sizeof(payload);
    IOReturn result = kIOReturnNotReady;
    if (encoded && resolveWCLScanRoute(_mySkywalkIf, _myWorkQueue, route))
        result = CommonGlue_sendMessage(route.glue, message);
    if ((result != kIOReturnSuccess || message.handled != 1) && !_joinStorage->stopped &&
        _joinStorage->transaction.generation() == completion.generation) _joinStorage->deliveryFault = true;
#if RTW_SKYWALK_DEBUG
    if (!completion.abort) {
        setProperty("RTL8822C.Debug.Join.Failure.Generation", completion.generation, 64);
        setProperty("RTL8822C.Debug.Join.Failure.Channel", completion.channel, 32);
        setProperty("RTL8822C.Debug.Join.Failure.Associated", completion.associated);
        setProperty("RTL8822C.Debug.Join.Failure.WaitingForProof", completion.waitingForProof);
        setProperty("RTL8822C.Debug.Join.Failure.Outcome", static_cast<uint32_t>(completion.outcome), 32);
        setProperty("RTL8822C.Debug.Join.Failure.PeerReason", completion.peerReason, 32);
        setProperty("RTL8822C.Debug.Join.Failure.Status", RtwJoinRequest::u16(payload.bytes), 32);
        setProperty("RTL8822C.Debug.Join.Failure.Handled", message.handled == 1 && result == kIOReturnSuccess);
    }
    setProperty("RTL8822C.Debug.Join.Transaction.CompletionGeneration", completion.generation, 64);
    setProperty("RTL8822C.Debug.Join.Transaction.CompletionEvent", message.code, 32);
    setProperty("RTL8822C.Debug.Join.Transaction.CompletionReturn", static_cast<uint32_t>(result), 32);
    setProperty("RTL8822C.Debug.Join.Transaction.CompletionHandled", message.handled == 1);
    setProperty("RTL8822C.Debug.Join.Transaction.CompletionLocalError", RtwJoinRequest::u32(payload.bytes+12), 32);
    setProperty("RTL8822C.Debug.Join.Transaction.CompletionStatus", RtwJoinRequest::u16(payload.bytes), 32);
    setProperty("RTL8822C.Debug.Join.Transaction.CompletionExtended", RtwJoinRequest::u16(payload.bytes+2), 32);
    setProperty("RTL8822C.Debug.Join.Transaction.PeerReason", completion.peerReason, 32);
    setProperty("RTL8822C.Debug.Join.Transaction.DeliveryFault", _joinStorage->deliveryFault);
    setProperty("RTL8822C.Debug.Join.Transaction.CompletionReentered", _joinStorage->transaction.generation() != completion.generation);
    if (!completion.abort) setProperty("RTL8822C.Debug.Join.Transaction.CompletionInput", payload.bytes, sizeof(payload.bytes));
#endif
}

IOReturn RTL8822CSkywalk::runScanAction(ScanAction action, const void *request) {
    if (!_myWorkQueue) return kIOReturnNotReady;
    IOReturn result = IO80211WorkQueue_runAction(
        _myWorkQueue, &RTL8822CSkywalk::scanActionOnWorkQueue,
        this, &action, const_cast<void *>(request), nullptr, nullptr);
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Scan.Completion.QueueActionReturn", static_cast<uint32_t>(result), 32);
#endif
    return result;
}

IOReturn RTL8822CSkywalk::scanActionOnWorkQueue(
    OSObject *owner, void *arg, void *request, void *, void *) {
    auto *driver = OSDynamicCast(RTL8822CSkywalk, owner);
    if (!driver || !arg) return kIOReturnBadArgument;
    IOReturn result = driver->handleScanAction(*static_cast<ScanAction *>(arg), request);
    driver->recordScanCompletionState();
    return result;
}

void RTL8822CSkywalk::recordScanCompletionState() {
#if RTW_SKYWALK_DEBUG
    const char *phase = "unknown";
    switch (_scanCompletion.phase()) {
        case RtwScanCompletion::Phase::Idle: phase = "idle"; break;
        case RtwScanCompletion::Phase::Armed: phase = "armed"; break;
        case RtwScanCompletion::Phase::Failed: phase = "delivery-failed"; break;
        case RtwScanCompletion::Phase::Stopped: phase = "stopped"; break;
    }
    setProperty("RTL8822C.Debug.Scan.Completion.CompletionState", phase);
    setProperty("RTL8822C.Debug.Scan.Completion.Generation", _scanCompletion.generation(), 64);
#endif
}

IOReturn RTL8822CSkywalk::handleScanAction(ScanAction action, const void *request) {
    if (action == ScanAction::Stop) {
        restoreScanHome();
        _rxSchedule.stop();
        if (_joinStorage) {
            IOLockLock(_rxLock);
            _joinStorage->stop();
            _joinStorage->request = {};
            _joinStorage->plan = {};
            IOLockUnlock(_rxLock);
        }
        _connectedScanActive = false;
        _passiveScan.cancel();
        __atomic_store_n(&_scanOwnsRadio, 0, __ATOMIC_RELEASE);
        _scanCompletion.stop();
        return kIOReturnSuccess;
    }
    if (!radioReady() || !_scanDoneTimer || !_mySkywalkIf || isInactive() ||
        !__atomic_load_n(&_frontendReady, __ATOMIC_ACQUIRE) ||
        _scanCompletion.phase() == RtwScanCompletion::Phase::Stopped) {
        return kIOReturnNotReady;
    }

    if (action == ScanAction::Abort) {
        restoreScanHome();
        _connectedScanActive = false;
        _passiveScan.cancel();
        __atomic_store_n(&_scanOwnsRadio, 0, __ATOMIC_RELEASE);
        // The native FSM must return from the abort setter before consuming done.
        return armScanDoneTimer(1, kIOReturnAborted, true);
    }

    if (action == ScanAction::Start) {
        if (!__atomic_load_n(&_radioPowerOn, __ATOMIC_ACQUIRE)) return kIOReturnNotReady;
        if (!request) return kIOReturnBadArgument;
        const auto epochStatus = prepareFirmwareEpoch(true);
        if (epochStatus != kIOReturnSuccess) return epochStatus;
        const bool joinBusy = __atomic_load_n(&_joinOwnsRadio, __ATOMIC_ACQUIRE) != 0;
        const bool connectedCached = joinBusy && isStationConnected();
        if (joinBusy && !connectedCached) return kIOReturnBusy;
        if (_scanCompletion.phase() != RtwScanCompletion::Phase::Idle) {
            return kIOReturnBusy;
        }
        WCLScanRoute24G720 route;
        bool valid = resolveWCLScanRoute(_mySkywalkIf, _myWorkQueue, route);
#if RTW_SKYWALK_DEBUG
        setProperty("RTL8822C.Debug.Scan.Completion.WCLRouteValid", valid);
#endif
        if (!valid) return kIOReturnNotReady;

        RtwPassiveScan::Plan plan;
        bool decoded = RtwPassiveScan::decode(request, RtwPassiveScan::WirePrefixBytes, plan);
#if RTW_SKYWALK_DEBUG
        setProperty("RTL8822C.Debug.Scan.Cache.RequestDecoded", decoded);
        if (request) {
            OSData *wire = OSData::withBytes(request, RtwPassiveScan::WirePrefixBytes);
            if (wire) { setProperty("RTL8822C.Debug.Scan.Cache.RequestPrefix", wire); wire->release(); }
        }
        setProperty("RTL8822C.Debug.Scan.Cache.ResultCount", static_cast<uint64_t>(0), 32);
        removeProperty("RTL8822C.Debug.Scan.Cache.NativeInputs");
#endif
        if (!decoded)
            return kIOReturnBadArgument;

        plan.restrictToStationChannels(localCountry());
        if (!plan.count) return kIOReturnUnsupported;

        if (connectedCached) {
            if (!_joinStorage || !_joinStorage->transaction.connected() || !_linkedRxFilter ||
                !__atomic_load_n(&_dataPathActive, __ATOMIC_ACQUIRE)) return kIOReturnBusy;
            uint64_t ns = 0;
            absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
            _scanStartedMS = ns / 1000000;
            _connectedScanActive = true;
            _connectedScanPlan = plan;
            plan.connectedVisits(_dataChannel, __atomic_load_n(&_awayLimitMS, __ATOMIC_ACQUIRE));
            if (__atomic_load_n(&_realtimeMode, __ATOMIC_ACQUIRE) && plan.dwellMS > 12)
                plan.dwellMS = 12;
            const auto delay = _scanVisits.schedule(plan, _scanStartedMS);
            if (plan.count) _passiveScan.begin(plan);
#if RTW_SKYWALK_DEBUG
            setProperty("RTL8822C.Debug.Scan.Cache.PlannedVisits", plan.count, 32);
            setProperty("RTL8822C.Debug.Scan.Cache.DwellMs", plan.dwellMS, 32);
#endif
            IOReturn result = armScanDoneTimer(delay, kIOReturnSuccess, false);
            if (result != kIOReturnSuccess) {
                _passiveScan.cancel();
                _connectedScanActive = false;
            }
            return result;
        }

        __atomic_store_n(&_scanOwnsRadio, 1, __ATOMIC_RELEASE);
        IOReturn pollResult = pollRxPackets();
        if (pollResult != kIOReturnSuccess) {
            __atomic_store_n(&_scanOwnsRadio, 0, __ATOMIC_RELEASE);
            return pollResult;
        }
        uint64_t now = 0, nowNs = 0;
        clock_get_uptime(&now);
        absolutetime_to_nanoseconds(now, &nowNs);
        _scanStartedMS = nowNs / 1000000;
        _scanFinishedMS = 0;
        _passiveScan.begin(plan);
        IOReturn result = armScanDoneTimer(1, 0, false);
        if (result != kIOReturnSuccess) {
            _passiveScan.cancel();
            __atomic_store_n(&_scanOwnsRadio, 0, __ATOMIC_RELEASE);
        }
#if RTW_SKYWALK_DEBUG
        setProperty("RTL8822C.Debug.Scan.Cache.RequestedChannels", plan.channels, plan.count);
        setProperty("RTL8822C.Debug.Scan.Cache.DwellMs", plan.dwellMS, 32);
        setProperty("RTL8822C.Debug.Scan.Cache.CompletedChannels", static_cast<uint64_t>(0), 32);
#endif
        return result;
    }

    uint64_t now = 0;
    clock_get_uptime(&now);
    if (_passiveScan.active() && _scanCompletion.phase() == RtwScanCompletion::Phase::Armed &&
        now >= _scanCompletion.deadline() && advancePassiveScan(now)) return kIOReturnSuccess;
    RtwScanCompletion::Delivery delivery;
    if (!_scanCompletion.takeDue(now, delivery)) {
        if (_scanCompletion.phase() != RtwScanCompletion::Phase::Armed) {
            return kIOReturnSuccess;
        }
        // A callback from a superseded deadline must not finish the new scan.
        IOReturn result = _scanDoneTimer->wakeAtTime(_scanCompletion.deadline());
#if RTW_SKYWALK_DEBUG
        setProperty("RTL8822C.Debug.Scan.Completion.TimerArmReturn", static_cast<uint32_t>(result), 32);
#endif
        if (result == kIOReturnSuccess) return result;
        // Already in a timer callback, after the request setter returned. An
        // unsuccessful reschedule must finish this accepted request with error.
        finishPassiveScan(result);
        if (!_scanCompletion.takeDue(now, delivery)) return result;
    }

    IOReturn result = completeWCLScanTransaction(delivery.status);
    if (result != kIOReturnSuccess) _scanCompletion.deliveryFailed(delivery);
    bool publish = result == kIOReturnSuccess && _scanCompletion.isCurrent(delivery);
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Scan.Completion.DeliveredGeneration", delivery.generation, 64);
    setProperty("RTL8822C.Debug.Scan.Completion.CompletionAccepted", result == kIOReturnSuccess);
    setProperty("RTL8822C.Debug.Scan.Completion.UserEventPosted", false);
    setProperty("RTL8822C.Debug.Scan.Completion.NewerRequestDispatched", !_scanCompletion.isCurrent(delivery) &&
                _scanCompletion.generation() != delivery.generation);
#endif
    if (publish) {
        uint32_t status = static_cast<uint32_t>(delivery.status);
        // WCL output currently reaches the driver receiver. Keep one IOUC notice.
        _mySkywalkIf->postMessage(APPLE80211_M_SCAN_DONE, &status, sizeof(status), false);
#if RTW_SKYWALK_DEBUG
        setProperty("RTL8822C.Debug.Scan.Completion.UserEventPosted", true);
#endif
    }
    return result;
}

// The WLAN gate owns the visit. Leave the published primary unchanged.
IOReturn RTL8822CSkywalk::visitScanChannel(uint8_t channel) {
    RtwRxTryLock guard(_rxLock);
    if (!guard.acquired()) return kIOReturnBusy;
    if (!_rxEntryOpen || !_mmioBase || !_linkedRxFilter || !_joinStorage ||
        !_joinStorage->transaction.connected() || _scanAway) return kIOReturnNotReady;
    if (!_mgmtTx.observe(mmioRead32(_mmioBase, 0x03b0))) return kIOReturnIOError;
    if (_mgmtTx.pending() || !IOLockTryLock(_txLock)) return kIOReturnBusy;
    IOReturn result = kIOReturnBusy;
    if (_txCompletionFault || !_dataTx.observe(mmioRead32(_mmioBase, 0x03a8))) {
        result = kIOReturnIOError;
    } else if (!_dataTx.pending() && !_dataTx.staged()) {
        _savedTxPause = mmioRead8(_mmioBase, 0x0522);
        if (_savedTxPause == 0) {
            _scanAway = true;
            mmioWrite8(_mmioBase, 0x0522, 0xff);
            OSSynchronizeIO();
            result = mmioRead8(_mmioBase, 0x0522) == 0xff ? kIOReturnSuccess : kIOReturnIOError;
        }
    }
    IOLockUnlock(_txLock);
    if (result != kIOReturnSuccess) return result;
    return setChannelHw(_mmioBase, channel, channel > 14 ? 1 : 0, 0, 0) ?
        kIOReturnSuccess : kIOReturnIOError;
}

bool RTL8822CSkywalk::restoreScanHome() {
    if (!_scanAway) return true;
    IOLockLock(_rxLock);
    const auto home = _dataChannel;
    bool ok = _mmioBase && _linkedRxFilter && RtwStationPolicy::allows(home) &&
        _dataWidth.allowed(home,localCountry()) &&
        setChannelHw(_mmioBase,_dataWidth.center,home > 14,_dataWidth.bw,_dataWidth.index);
    IOLockLock(_txLock);
    if (ok) {
        mmioWrite8(_mmioBase, 0x0522, _savedTxPause);
        OSSynchronizeIO();
        ok = mmioRead8(_mmioBase, 0x0522) == _savedTxPause;
    }
    if (!ok) {
        _txCompletionFault = true; // Require a fresh firmware epoch before reuse.
        __atomic_store_n(&_dataPathActive,0U,__ATOMIC_RELEASE);
        if (_joinStorage) {
            auto &tx = _joinStorage->transaction;
            tx.invalidateTransmitProfile();
            uint64_t ns = 0;
            absolutetime_to_nanoseconds(mach_absolute_time(),&ns);
            tx.revokeChannel(ns/1000000);
        }
    }
    _scanAway = false;
    IOLockUnlock(_txLock);
    IOLockUnlock(_rxLock);
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Scan.Cache.HomeRestored", ok);
#endif
    return ok;
}

void RTL8822CSkywalk::cancelConnectedScan() {
    if (!_connectedScanActive) return;
    restoreScanHome();
    _connectedScanActive = false;
    _passiveScan.cancel();
    if (_scanDoneTimer && _scanCompletion.phase() == RtwScanCompletion::Phase::Armed)
        armScanDoneTimer(1, kIOReturnAborted, true);
}

IOReturn RTL8822CSkywalk::tunePassiveScanChannel(uint8_t channel) {
    RtwRxTryLock guard(_rxLock);
    if (!guard.acquired()) return kIOReturnBusy;
    if (__atomic_load_n(&_joinOwnsRadio, __ATOMIC_ACQUIRE)) return kIOReturnBusy;
    if (!_rxEntryOpen || !_mmioBase) return kIOReturnNotReady;
    RtwChannel20Readback readback;
    bool tuned = setChannelHw(_mmioBase, channel, channel > 13 ? 1 : 0, 0, 0, &readback);
#if RTW_SKYWALK_DEBUG
    char key[64];
    snprintf(key, sizeof(key), "RTL8822C.Debug.Radio.Tuning.Channel%u", channel);
    setProperty(key, &readback, sizeof(readback));
    setProperty("RTL8822C.Debug.Radio.Tuning.LastTuneMismatch", readback.mismatch, 32);
#endif
    if (!tuned) return kIOReturnIOError;
    __atomic_store_n(&_currentTunedChannel, channel, __ATOMIC_RELEASE);
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Scan.Cache.ActiveChannel", channel, 32);
#endif
    return kIOReturnSuccess;
}

// Returns true only while a future callback owns this same scan generation.
bool RTL8822CSkywalk::advancePassiveScan(uint64_t now) {
    uint64_t nowNs = 0;
    absolutetime_to_nanoseconds(now, &nowNs);
    IOReturn result = kIOReturnSuccess;
    uint32_t delayMS = 2;
    if (nowNs / 1000000 - _scanStartedMS >= RtwPassiveScan::MaxDurationMS) {
        result = kIOReturnTimeout;
    } else {
        result = pollRxPackets();
        if (_connectedScanActive && _scanAway) {
            // Never extend an excursion because RX was busy.
            if (!restoreScanHome()) result = kIOReturnIOError;
            else {
                uint64_t ns = 0;
                absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
                _scanVisits.record(_passiveScan.channel(), ns / 1000000);
                if (result == kIOReturnBusy) result = kIOReturnSuccess;
            }
            _passiveScan.received();
            delayMS = RtwPassiveScan::HomeMS;
        } else if (_connectedScanActive && result == kIOReturnSuccess) {
            result = visitScanChannel(_passiveScan.channel());
            if (result == kIOReturnSuccess) {
                _passiveScan.tuned();
                delayMS = _passiveScan.plan().dwellMS;
            } else if (result == kIOReturnBusy) {
                // Skip this visit under load, retaining previous observations.
                _passiveScan.received();
                delayMS = RtwPassiveScan::HomeMS;
                result = kIOReturnSuccess;
            }
        } else if (result == kIOReturnSuccess) {
            if (_passiveScan.dwelling()) _passiveScan.received();
            if (_passiveScan.active()) {
                result = tunePassiveScanChannel(_passiveScan.channel());
                if (result == kIOReturnSuccess) {
                    _passiveScan.tuned();
                    delayMS = _passiveScan.plan().dwellMS;
                }
            }
        }
    }
    // Account for the time spent polling/tuning, including the final poll.
    clock_get_uptime(&now);
    absolutetime_to_nanoseconds(now, &nowNs);
    uint64_t elapsedMS = nowNs / 1000000 - _scanStartedMS;
    if ((result == kIOReturnSuccess || result == kIOReturnBusy) &&
        elapsedMS >= RtwPassiveScan::MaxDurationMS) result = kIOReturnTimeout;
    if (_passiveScan.active() && (result == kIOReturnSuccess || result == kIOReturnBusy)) {
        uint64_t remainingMS = RtwPassiveScan::MaxDurationMS - elapsedMS;
        if (delayMS > remainingMS) delayMS = static_cast<uint32_t>(remainingMS);
        uint64_t deadline = 0;
        clock_interval_to_deadline(delayMS, kMillisecondScale, &deadline);
        if (_scanCompletion.defer(deadline)) {
            IOReturn timerResult = _scanDoneTimer->wakeAtTime(deadline);
            if (timerResult == kIOReturnSuccess) return true;
            result = timerResult;
        } else result = kIOReturnNotReady;
    }
    finishPassiveScan(result);
    return false;
}

void RTL8822CSkywalk::finishPassiveScan(IOReturn status) {
    if (!restoreScanHome()) status = kIOReturnIOError;
    if (status != kIOReturnSuccess) _connectedScanActive = false;
    _passiveScan.cancel();
    __atomic_store_n(&_scanOwnsRadio, 0, __ATOMIC_RELEASE);
    uint64_t now = 0, nowNs = 0;
    clock_get_uptime(&now);
    absolutetime_to_nanoseconds(now, &nowNs);
    _scanFinishedMS = nowNs / 1000000;
    _scanCompletion.finishWithStatus(status);
    // A timer-arm failure still completes the already accepted native request.
    _scanCompletion.defer(0);
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Scan.Cache.CompletedChannels", _passiveScan.completed(), 32);
    setProperty("RTL8822C.Debug.Scan.Cache.DurationMs", _scanFinishedMS - _scanStartedMS, 64);
    setProperty("RTL8822C.Debug.Scan.Cache.HardwareStatus", static_cast<uint32_t>(status), 32);
#endif
}

IOReturn RTL8822CSkywalk::completeWCLScanTransaction(int &status) {
    const bool connectedCachedScan = _connectedScanActive;
    _connectedScanActive = false;
    const RtwPassiveScan::Plan plan = connectedCachedScan ? _connectedScanPlan : _passiveScan.plan();
    WCLScanRoute24G720 route;
    bool valid = resolveWCLScanRoute(_mySkywalkIf, _myWorkQueue, route);
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Scan.Completion.WCLRouteValid", valid);
    setProperty("RTL8822C.Debug.Scan.Completion.MessageHandled", false);
    setProperty("RTL8822C.Debug.Scan.Ingress.ResultGeneration", _scanCompletion.generation(), 64);
    setProperty("RTL8822C.Debug.Scan.Ingress.ResultPrerequisitesReady", false);
    setProperty("RTL8822C.Debug.Scan.Ingress.ResultAttempted", false);
    setProperty("RTL8822C.Debug.Scan.Ingress.ResultMessageHandled", false);
    setProperty("RTL8822C.Debug.Scan.Ingress.ResultDispatchReturn", static_cast<uint32_t>(kIOReturnNotReady), 32);
#endif
    if (!valid) return kIOReturnNotReady;

#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Scan.Completion.IO80211Glue", reinterpret_cast<uint64_t>(route.glue), 64);
    setProperty("RTL8822C.Debug.Scan.Completion.WCLController", reinterpret_cast<uint64_t>(route.controller), 64);
    setProperty("RTL8822C.Debug.Scan.Completion.WCLScanManager", reinterpret_cast<uint64_t>(route.scanManager), 64);
    const auto *cache = static_cast<const OSObject *>(
        WCLController_getScanCacheStore(route.controller));
    setProperty("RTL8822C.Debug.Scan.Completion.ScanCacheTypeMatched",
                isValidKernelPointer(cache) && cache->metaCast("WCLScanCacheStore") != nullptr);
#endif

    if (status == 0) {
        bool ready = validateWCLScanResultRoute(route);
#if RTW_SKYWALK_DEBUG
        setProperty("RTL8822C.Debug.Scan.Ingress.ResultPrerequisitesReady", ready);
#endif
        if (ready && _rxScanStorage) {
            auto &batch = _rxScanStorage->batch;
            batch.count = 0;
#if RTW_SKYWALK_DEBUG
            RtwRxScanCache::Stats stats;
#endif
            bool copied = false;
            {
                RtwRxTryLock guard(_rxScanCacheLock);
                if (guard.acquired()) {
                    uint64_t now = 0, nowNs = 0;
                    clock_get_uptime(&now);
                    absolutetime_to_nanoseconds(now, &nowNs);
                    const uint64_t nowMS = nowNs / 1000000;
                    _rxScanStorage->cache.copyVisible(batch, nowMS);
#if RTW_SKYWALK_DEBUG
                    stats = _rxScanStorage->cache.stats();
#endif
                    copied = true;
                }
            }
            if (!copied) status = kIOReturnNotReady;
#if RTW_SKYWALK_DEBUG
            setProperty("RTL8822C.Debug.Scan.Cache.BatchCopied", copied);
            setProperty("RTL8822C.Debug.Scan.Cache.Inserted", stats.inserted, 64);
            setProperty("RTL8822C.Debug.Scan.Cache.Updated", stats.updated, 64);
            setProperty("RTL8822C.Debug.Scan.Cache.Evicted", stats.evicted, 64);
            setProperty("RTL8822C.Debug.Scan.Cache.ValidationCounts", stats.status, sizeof(stats.status));
            setProperty("RTL8822C.Debug.Scan.Signal.SignalCounts", stats.signal, sizeof(stats.signal));
            OSArray *inputs = OSArray::withCapacity(static_cast<unsigned>(batch.count + 1));
            OSArray *signals = OSArray::withCapacity(static_cast<unsigned>(batch.count + 1));
#endif
            uint32_t delivered = 0;
            for (size_t i = 0; i < batch.count; ++i) {
                auto &entry = batch.entries[i];
                if (!plan.contains(entry.result.metadata.channel) ||
                    !RtwStationPolicy::visible(entry.result.metadata.channel,localCountry())) continue;
                // No cache or RX mutex is held across the audited synchronous input call.
                CommonGlueMessage24G720 resultMessage = {};
                resultMessage.code = kWCLDriverScanResult24G720;
                const uint32_t resultBytes = static_cast<uint32_t>(sizeof(BeaconMetaData)) +
                                             entry.result.metadata.ie_len;
                resultMessage.inputLength = resultBytes;
                resultMessage.input = &entry.result;
#if RTW_SKYWALK_DEBUG
                setProperty("RTL8822C.Debug.Scan.Ingress.ResultAttempted", true);
#endif
                IOReturn ingress = CommonGlue_sendMessage(route.glue, resultMessage);
                if (ingress == kIOReturnSuccess && resultMessage.handled == 1) ++delivered;
                else if (status == 0)
                    status = ingress == kIOReturnSuccess ? kIOReturnNotReady : ingress;
#if RTW_SKYWALK_DEBUG
                setProperty("RTL8822C.Debug.Scan.Ingress.ResultMessageHandled", resultMessage.handled == 1);
                setProperty("RTL8822C.Debug.Scan.Ingress.ResultDispatchReturn", static_cast<uint32_t>(ingress), 32);
                if (inputs) {
                    OSData *input = OSData::withBytes(&entry.result, resultBytes);
                    if (input) { inputs->setObject(input); input->release(); }
                }
                if (signals) {
                    const auto &signal = entry.signal;
                    const auto &meta = entry.result.metadata;
                    char phy[65] = {}, description[320] = {};
                    for (size_t b = 0; b < signal.bytes; ++b)
                        snprintf(phy + b * 2, sizeof(phy) - b * 2, "%02x", signal.phy[b]);
                    snprintf(description, sizeof(description),
                             "%02x:%02x:%02x:%02x:%02x:%02x bss_ch=%u phy_ch=%u rssi=%d "
                             "flags=0x%04x status=%u page=%u cck=%u/%u/%u captured_ms=%llu phy=%s",
                             meta.bssid[0], meta.bssid[1], meta.bssid[2], meta.bssid[3],
                             meta.bssid[4], meta.bssid[5], meta.channel, signal.channel,
                             meta.rssi, meta.flags, static_cast<unsigned>(signal.status),
                             signal.page, signal.calibration.valid, signal.calibration.lower,
                             signal.calibration.upper, entry.capturedMS, phy);
                    OSString *item = OSString::withCString(description);
                    if (item) { signals->setObject(item); item->release(); }
                }
#endif
            }
#if RTW_SKYWALK_DEBUG
            setProperty("RTL8822C.Debug.Scan.Cache.ResultCount", delivered, 32);
            if (inputs && inputs->getCount()) {
                setProperty("RTL8822C.Debug.Scan.Signal.LastNonemptyNativeInputs", inputs);
                setProperty("RTL8822C.Debug.Scan.Signal.LastNonemptyGeneration", _scanCompletion.generation(), 64);
                if (signals) setProperty("RTL8822C.Debug.Scan.Signal.LastNonemptySignalSamples", signals);
            }
            if (signals) signals->release();
            if (inputs) { setProperty("RTL8822C.Debug.Scan.Cache.NativeInputs", inputs); inputs->release(); }
#endif
            (void)delivered;
        } else status = kIOReturnNotReady;
    }

    // Handler acknowledgement does not establish BSS insertion. Always finish the scan.
    CommonGlueMessage24G720 message = {};
    message.code = kWCLDriverScanDone24G720;
    message.inputLength = sizeof(status);
    message.input = &status;
    IOReturn result = CommonGlue_sendMessage(route.glue, message);
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Scan.Completion.InputEvent", message.code, 32);
    setProperty("RTL8822C.Debug.Scan.Completion.CompletionStatus", static_cast<uint32_t>(status), 32);
    setProperty("RTL8822C.Debug.Scan.Completion.MessageHandled", message.handled == 1);
    setProperty("RTL8822C.Debug.Scan.Completion.DispatchReturn", static_cast<uint32_t>(result), 32);
#endif
    if (result != kIOReturnSuccess) return result;
    return message.handled == 1 ? kIOReturnSuccess : kIOReturnNotReady;
}

void RTL8822CSkywalk::scanDoneTimerAction(OSObject *owner, IOTimerEventSource *sender) {
    if (auto *driver = OSDynamicCast(RTL8822CSkywalk, owner)) {
        driver->handleScanDoneTimer(sender);
    }
}

void RTL8822CSkywalk::handleScanDoneTimer(IOTimerEventSource *sender) {
    if (sender == _scanDoneTimer && _myWorkQueue && _myWorkQueue->inGate() && !isInactive())
        handleScanAction(ScanAction::Complete, nullptr);
}

IOReturn RTL8822CSkywalk::armScanDoneTimer(uint32_t delayMs, int status, bool abort) {
    uint64_t deadline = 0;
    clock_interval_to_deadline(delayMs, kMillisecondScale, &deadline);
    if (!_scanCompletion.schedule(deadline, status, abort)) return kIOReturnNotReady;

    // The default timer uses non-waiting reschedule/cancel; no work-loop gate here.
    IOReturn result = _scanDoneTimer->wakeAtTime(deadline);
    if (result != kIOReturnSuccess) {
        _scanDoneTimer->cancelTimeout();
        _scanCompletion.schedulingFailed(abort);
    }
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Scan.Completion.TimerArmReturn", static_cast<uint32_t>(result), 32);
    setProperty("RTL8822C.Debug.Scan.Completion.RequestedStatus", static_cast<uint32_t>(status), 32);
    setProperty("RTL8822C.Debug.Scan.Completion.CompletionAccepted", false);
#endif
    return result;
}

void RTL8822CSkywalk::rxTimerAction(OSObject *owner, IOTimerEventSource *sender) {
    if (RTL8822CSkywalk *driver = OSDynamicCast(RTL8822CSkywalk, owner)) {
        driver->handleRxTimer(sender);
    }
}

// RTL8822C PCI ROK, RDU, BE DMA complete, management DMA complete, RX overflow.
static constexpr uint32_t kRadioEvents = 0x53, kRadioErrors = 0x100;

void RTL8822CSkywalk::enableRadioInterrupts() {
    if (!_msi || !radioReady()) return;
    _msi->enable();
    mmioWrite32(_mmioBase, 0x00b0, kRadioEvents);
    mmioWrite32(_mmioBase, 0x00b8, kRadioErrors);
    OSSynchronizeIO();
}

void RTL8822CSkywalk::radioInterrupt(OSObject *owner, IOInterruptEventSource *, int) {
    auto *driver = static_cast<RTL8822CSkywalk *>(owner);
    // Never touch hardware or enter the WLAN gate from the submission loop.
    // Coalescing must not move the deadline of an already queued drain.
    if (!driver->radioReady() || __atomic_load_n(&driver->_stopping, __ATOMIC_ACQUIRE) ||
        __atomic_exchange_n(&driver->_irqPending, 1U, __ATOMIC_ACQ_REL)) return;
    if (driver->_irqTimer->setTimeoutUS(1) != kIOReturnSuccess)
        __atomic_store_n(&driver->_irqPending, 0U, __ATOMIC_RELEASE);
}

void RTL8822CSkywalk::serviceRadio() {
    if (!radioReady() || __atomic_load_n(&_stopping, __ATOMIC_ACQUIRE)) return;
    const bool txHealthy = serviceTxBackpressure();
    const IOReturn result = pollRxPackets();
    advanceJoinTransaction(txHealthy ? result : kIOReturnIOError);
    if (__atomic_load_n(&_countryNotice,__ATOMIC_ACQUIRE) && radioReady()) deliverCountryNotice();
}

void RTL8822CSkywalk::handleRxTimer(IOTimerEventSource *sender) {
    if (!_myWorkQueue || !_myWorkQueue->inGate() || !sender || isInactive()) return;
    const bool interrupt = sender == _irqTimer;
    if (interrupt) __atomic_store_n(&_irqPending, 0U, __ATOMIC_RELEASE);
    else if (sender != _rxTimer) return;
    if (!radioReady() || !_rxEntryOpen || __atomic_load_n(&_stopping, __ATOMIC_ACQUIRE)) return;
    if (_msi) {
        const uint32_t status = mmioRead32(_mmioBase, 0x00b4), errors = mmioRead32(_mmioBase, 0x00bc);
        if (status == UINT32_MAX || errors == UINT32_MAX) {
            advanceJoinTransaction(kIOReturnIOError);
        } else {
            const auto events = status & kRadioEvents, overflow = errors & kRadioErrors;
            _rxSchedule.observe(interrupt, events || overflow);
            if (events) mmioWrite32(_mmioBase, 0x00b4, events);
            if (overflow) mmioWrite32(_mmioBase, 0x00bc, overflow);
            if (events || overflow) {
                OSSynchronizeIO();
#if RTW_SKYWALK_DEBUG
                _rxOverflowLatched |= overflow;
                if (interrupt) ++_msiServices;
                else ++_msiFallbacks;
#endif
            }
            if (!interrupt || events || overflow) serviceRadio();
        }
    } else serviceRadio();
    // A burst of MSI callbacks cannot postpone the fallback deadline.
    if (!interrupt && radioReady() && _rxEntryOpen) {
        const auto delay = _rxSchedule.intervalMS(isStationConnected());
        if (delay && sender->setTimeoutMS(delay) != kIOReturnSuccess) quiesceRadio();
    }
}

void RTL8822CSkywalk::stopRx() {
    if (_rxLock) {
        IOLockLock(_rxLock);
        _rxEntryOpen = false;
#if RTW_SKYWALK_DEBUG
        setProperty("RTL8822C.Debug.Rx.Service.EntryOpen", false);
#endif
        IOLockUnlock(_rxLock);
    }
    // Entry is closed and the last resource owner has left. Drain without the mutex.
    if (_rxTimer) {
        _rxTimer->cancelTimeout();
        if (_myWorkQueue) _myWorkQueue->removeEventSource(_rxTimer);
        OSSafeReleaseNULL(_rxTimer);
    }
}

void RTL8822CSkywalk::recordManagementTxState() {
#if RTW_SKYWALK_DEBUG
    setProperty("RTL8822C.Debug.Management.Tx.Attempts", _mgmtTx.attempts(), 64);
    setProperty("RTL8822C.Debug.Management.Tx.Submitted", _mgmtTx.submitted(), 64);
    setProperty("RTL8822C.Debug.Management.Tx.DeviceReclaimed", _mgmtTx.reclaimed(), 64);
    setProperty("RTL8822C.Debug.Management.Tx.Pending", _mgmtTx.pending(), 32);
    setProperty("RTL8822C.Debug.Management.Tx.WriteIndex", _mgmtTx.writeIndex(), 32);
    setProperty("RTL8822C.Debug.Management.Tx.ReadIndex", _mgmtTx.readIndex(), 32);
    setProperty("RTL8822C.Debug.Management.Tx.QueueFaulted", _mgmtTx.faulted());
    setProperty("RTL8822C.Debug.Management.Tx.FullRejects", _mgmtTx.failures(RtwMgmtTx::Result::Full), 64);
    setProperty("RTL8822C.Debug.Management.Tx.InvalidIndex", _mgmtTx.failures(RtwMgmtTx::Result::InvalidIndex), 64);
    setProperty("RTL8822C.Debug.Management.Tx.InvalidBuffer", _mgmtTx.failures(RtwMgmtTx::Result::InvalidBuffer), 64);
    setProperty("RTL8822C.Debug.Management.Tx.PayloadSyncFailures", _mgmtTx.failures(RtwMgmtTx::Result::PayloadSyncFailure), 64);
    setProperty("RTL8822C.Debug.Management.Tx.RingSyncFailures", _mgmtTx.failures(RtwMgmtTx::Result::RingSyncFailure), 64);
#endif
}

IOReturn RTL8822CSkywalk::pollRxPackets() {
    if (!_myWorkQueue || !_myWorkQueue->inGate()) return kIOReturnNotReady;
    static constexpr uint32_t kMaxRxPassesPerTimer = 8;
    IOReturn status = kIOReturnSuccess;

    for (uint32_t pass = 0; pass < kMaxRxPassesPerTimer; ++pass) {
        size_t rxBatchCount = 0;
        bool morePending = false;
        {
            RtwRxTryLock guard(_rxLock);
            if (!guard.acquired()) {
                if (pass == 0) {
#if RTW_SKYWALK_DEBUG
                    setProperty("RTL8822C.Debug.Rx.Service.LockContended", true);
#endif
                    return kIOReturnBusy;
                }
                break;
            }
            if (!_rxEntryOpen || !_mmioBase || !_rxRingDesc || !_rxRingDma ||
                !_rxBuffers.ready()) return kIOReturnNotReady;

            // Keep DMA reclamation observable without equating it with a radio ACK.
            // A TX fault closes TX only; ordinary received scanning can still run.
            if (pass == 0 && _mgmtDesc && _mgmtDma) _mgmtTx.observe(mmioRead32(_mmioBase, 0x03b0));

            uint8_t *rxRingVirt = static_cast<uint8_t *>(_rxRingDesc->getBytesNoCopy());
            if (!rxRingVirt || _rxRingDesc->getLength() < RtwRxRing::Slots * 8U) return kIOReturnNotReady;

            auto checkedSync = [this](IODMACommand *dma, IOOptionBits direction) -> IOReturn {
                (void)this; // The diagnostic owner is unused in Release.
                IOReturn syncStat = dma->synchronize(direction);
#if RTW_SKYWALK_DEBUG
                if (syncStat != kIOReturnSuccess) {
                    setProperty("RTL8822C.Debug.Rx.Ring.SyncFailures", ++_rxSyncFailures, 64);
                    setProperty("RTL8822C.Debug.Rx.Ring.LastSyncError", static_cast<uint32_t>(syncStat), 32);
                }
#endif
                return syncStat;
            };
            auto publish = [this, &checkedSync]() -> IOReturn {
                if (!_rxProgress.publicationPending()) return kIOReturnSuccess;
                IOReturn result = checkedSync(_rxRingDma, kIODirectionOut);
                if (result != kIOReturnSuccess) return result;
                OSSynchronizeIO();
                mmioWrite16(_mmioBase, 0x03B4, _rxProgress.index());
                OSSynchronizeIO();
                _rxProgress.published();
                return kIOReturnSuccess;
            };
            // Retry an earlier failed descriptor publication before another inbound
            // synchronization can overwrite the rearmed descriptor copies.
            IOReturn sync = publish();
            if (sync != kIOReturnSuccess) return sync;

            uint32_t tmp = mmioRead32(_mmioBase, 0x03B4);
            uint16_t pending = 0;
            if (!_rxProgress.pendingCount(tmp, pending)) {
#if RTW_SKYWALK_DEBUG
                setProperty("RTL8822C.Debug.Rx.Ring.InvalidIndex", ++_rxInvalidIndex, 64);
                setProperty("RTL8822C.Debug.Rx.Ring.InvalidIndexValue", tmp, 32);
#endif
                return kIOReturnIOError;
            }
            uint64_t now = 0, nowNS = 0;
            clock_get_uptime(&now);
            absolutetime_to_nanoseconds(now, &nowNS);
            const uint64_t nowMS = nowNS / 1000000;
#if RTW_SKYWALK_DEBUG
            if (pass == 0) {
                if (pending > _rxMaxPending) _rxMaxPending = pending;
                uint32_t &phaseMax = __atomic_load_n(&_scanOwnsRadio, __ATOMIC_ACQUIRE) ?
                    _rxMaxPendingScan : _rxMaxPendingIdle;
                if (pending > phaseMax) phaseMax = pending;
                if (_rxLastPollMS && nowMS - _rxLastPollMS > _rxMaxPollGapMS)
                    _rxMaxPollGapMS = nowMS - _rxLastPollMS;
                _rxLastPollMS = nowMS;
                ++_rxPollCalls;
                uint32_t hisr1 = mmioRead32(_mmioBase, 0x00bc);
                if (hisr1 != UINT32_MAX) _rxOverflowLatched |= hisr1 & 0x100; // RXFOVW, not event count.
                // Fixed-size diagnostics, throttled to at most once per second regardless of timer cadence.
                if (_rxPollCalls == 1 || nowMS - _rxLastDiagMS >= 1000U) {
                    _rxLastDiagMS = nowMS;
                    setProperty("RTL8822C.Debug.Rx.Ring.DeviceWriteIndex", static_cast<uint64_t>((tmp >> 16) & 0xfff), 32);
                    setProperty("RTL8822C.Debug.Rx.Ring.HostReadIndex", static_cast<uint64_t>(_rxProgress.index()), 32);
                    setProperty("RTL8822C.Debug.Rx.Ring.TotalFrames", static_cast<uint64_t>(_totalRxPackets), 32);
                    setProperty("RTL8822C.Debug.Rx.Ring.MaxPending", _rxMaxPending, 32);
                    setProperty("RTL8822C.Debug.Rx.Ring.OverflowLatched", _rxOverflowLatched, 32);
                    setProperty("RTL8822C.Debug.Rx.Schedule.PollCalls", _rxPollCalls, 64);
                    setProperty("RTL8822C.Debug.Rx.Schedule.MaxPollGapMs", _rxMaxPollGapMS, 64);
                    setProperty("RTL8822C.Debug.Rx.Schedule.MaxPendingIdle", _rxMaxPendingIdle, 32);
                    setProperty("RTL8822C.Debug.Rx.Schedule.MaxPendingScan", _rxMaxPendingScan, 32);
                    setProperty("RTL8822C.Debug.Rx.Schedule.PollIntervalMs", _rxSchedule.intervalMS(isStationConnected()), 32);
                    setProperty("RTL8822C.Debug.Interrupts.MsiRegistered", _msi != nullptr);
                    setProperty("RTL8822C.Debug.Interrupts.MsiDelivering", _rxSchedule.delivering());
                    setProperty("RTL8822C.Debug.Interrupts.MsiServices", _msiServices, 64);
                    setProperty("RTL8822C.Debug.Interrupts.MsiWatchdogEvents", _msiFallbacks, 64);
                    setProperty("RTL8822C.Debug.Rx.Ring.TagDiscontinuities", _rxTagMismatch, 64);
                    setProperty("RTL8822C.Debug.Rx.Ring.NextTag", _rxNextTag, 32);
                    recordManagementTxState();
                    recordDataPathState();
                }
            }
#endif
            if (pending) {
                sync = checkedSync(_rxRingDma, kIODirectionIn);
                if (sync != kIOReturnSuccess) return sync;
                if (!_rxBuffers.syncWindow(_rxProgress.index(), pending, [&](IODMACommand *dma) {
                        sync = checkedSync(dma, kIODirectionIn);
                        return sync == kIOReturnSuccess;
                    })) return sync == kIOReturnSuccess ? kIOReturnIOError : sync;
            }
            RtwRxCCKCalibration signalCalibration = {};
            bool haveCalibration = false;

            auto *batch = _rxDataBatch;
            bool dataActive = !_scanAway && batch && __atomic_load_n(&_dataPathActive, __ATOMIC_ACQUIRE);
            auto deliver = [this, batch, &dataActive, nowMS](const RtwRxBlockAck::Frame &frame) {
                // PN advancement belongs after BA reordering. Do not pass
                // plaintext, EAPOL, or packets from a previous key epoch up.
                if (_wpa.active()) {
                    auto &tx = _joinStorage->transaction;
                    if (_wpa.generation() != tx.generation() || tx.airPhase() == RtwJoin::Phase::Failed) return;
                    const bool encrypted = frame.security.pn != 0;
                    if (encrypted && !_wpa.accept(frame.security)) return;
                    if (frame.bytes[12] == 0x88 && frame.bytes[13] == 0x8e) {
                        if (memcmp(frame.bytes, _macAddress, 6) || memcmp(frame.bytes+6, tx.plan().bssid, 6)) return;
                        if (tx.stage() == RtwOpenJoin::Stage::Exchange && tx.airPhase() == RtwJoin::Phase::Associated) {
                            _wpa.rememberM1(frame.bytes+14, frame.length-14);
                        } else if ((tx.securing() && tx.handoffTaken()) || tx.connected()) {
                            SecurityIO io{this};
                            _wpa.receive(io, tx.plan(), _macAddress, frame.bytes+14, frame.length-14, encrypted);
                            tx.noteKeyProgress(_wpa.generation(), _wpa.waitingForKeyProof(), nowMS);
                            if (_wpa.state() == RtwWpaStation::State::Failed && tx.connected()) {
                                dataActive = false;
                                __atomic_store_n(&_dataPathActive, 0U, __ATOMIC_RELEASE);
                            }
                            recordSecurity();
                        }
                        return;
                    }
                    if (!encrypted || !dataActive || !tx.connected()) return;
                }
                if (!dataActive) return;
                if (_joinStorage) _joinStorage->transaction.noteApActivity(nowMS);
                if (batch->count == RtwRxDataBatch::MaxFrames) {
                    ++_dataRxBatchDrops;
                    return;
                }
                auto &entry = batch->frames[batch->count++];
                if (&entry == &frame) return;
                entry.length = frame.length;
                memcpy(entry.bytes, frame.bytes, frame.length);
            };
            if (batch) batch->count = 0;
            if (dataActive) batch->reorder.tick(nowMS, deliver);

            while (pending--) {
                uint16_t slot = _rxProgress.index();
                uint8_t *slotBuf = _rxBuffers.bytes(slot);
                if (OSReadLittleInt32(slotBuf, 8) & (1U << 28)) {
#if RTW_SKYWALK_DEBUG
                    uint16_t tag = OSReadLittleInt16(rxRingVirt + slot * 8, 2);
                    if (tag != _rxNextTag) ++_rxTagMismatch;
                    _rxNextTag = static_cast<uint16_t>((tag + 1) % 8192);
#endif
                    // Firmware messages do not contain an 802.11 header or FCS.
                    // Decode/copy while this slot is owned, then rearm exactly once.
                    const auto report = RtwMgmtReport::decode(slotBuf,RtwRxRing::BufferBytes);
                    if (dataActive && report.kind == RtwMgmtReport::Kind::Other) {
                        const auto word = RtwTxRate::report(report.raw,report.bytes,_dataWidth.bw);
                        if (word) __atomic_store_n(&_reportedRate,word,__ATOMIC_RELEASE);
                    }
                    if (_joinStorage) _joinStorage->transaction.report(report,nowMS);
                    RtwRxRing::rearm(rxRingVirt + slot * 8, _rxBuffers.address(slot));
                    _rxProgress.consumed();
                    continue;
                }

                uint32_t rw0 = OSReadLittleInt32(slotBuf, 0);
                uint32_t pktLen = rw0 & 0x3FFF;
                const bool rxError = (rw0 & 0xc000U) != 0; // CRC or ICV
                uint32_t drvInfoSz = ((rw0 >> 16) & 0x0F) * 8;
                uint32_t shift = (rw0 >> 24) & 0x03;
                uint32_t pktOffset = 24 + drvInfoSz + shift;
                const bool inBounds = !rxError && pktOffset + pktLen <= RtwRxRing::BufferBytes && pktLen >= 24;
                const auto *frame = slotBuf + pktOffset;
                const uint16_t frameLen = inBounds ? static_cast<uint16_t>(pktLen - 4) : 0;
                const uint8_t fc0 = inBounds ? frame[0] : 0;
                const bool bar = inBounds && fc0 == 0x84 && frameLen == 20;
                const bool validFrame = inBounds && (bar || frameLen >= 24);
                const uint8_t type = validFrame ? ((fc0 >> 2) & 3U) : 0xff;
                const uint8_t subtype = fc0 >> 4;

                // A Block Ack frame can release a whole window. Keep the DMA slot
                // pending and hand off the current batch before consuming it.
                if (dataActive && validFrame && (type == 2 || bar || fc0 == 0xd0)) {
                    const size_t room = RtwRxDataBatch::MaxFrames - batch->count;
                    const size_t needed = batch->reorder.buffered() + 1U;
                    if (room < needed) {
                        morePending = true;
                        break;
                    }
                }

#if RTW_SKYWALK_DEBUG
                uint16_t tag = OSReadLittleInt16(rxRingVirt + slot * 8, 2);
                if (tag != _rxNextTag) ++_rxTagMismatch;
                _rxNextTag = static_cast<uint16_t>((tag + 1) % 8192);
#endif
                if (validFrame && type == 0 && (subtype == 8 || subtype == 5)) {
                    if (!haveCalibration) {
                        signalCalibration = readRxCCKCalibration(_mmioBase);
                        haveCalibration = true;
                    }
                    captureRxScanResult(slotBuf, slot, false, signalCalibration);
                }
                if (dataActive && batch->blockAckEligible && fc0 == 0xd0 && validFrame) {
                    RtwBlockAck::Action action;
                    if (RtwBlockAck::decode(frame, frameLen, _nativePeerBssid, _macAddress, action)) {
                        if (action.kind == RtwBlockAck::Action::Request) {
                            const bool accept = action.immediate && action.tid == 0;
                            const uint16_t window = action.window && action.window < RtwRxBlockAck::MaxWindow
                                ? action.window : RtwRxBlockAck::MaxWindow;
                            uint8_t response[RtwBlockAck::ActionBytes];
                            RtwBlockAck::buildResponse(response, _nativePeerBssid, _macAddress, action, accept, window);
                            if (submitBlockAckAction(response) && accept) {
                                batch->reorder.start(action, window, nowMS);
#if RTW_SKYWALK_DEBUG
                                ++_rxBaAccepted;
#endif
                            }
                        } else if (action.tid == 0) {
                            if (action.kind == RtwBlockAck::Action::Delete && action.originator) {
                                batch->reorder.flush(deliver);
                            } else {
                                IOLockLock(_txLock);
                                if (action.kind == RtwBlockAck::Action::Delete) _txBlockAck.close();
                                else if (_txBlockAck.response(action, nowMS)) {
#if RTW_SKYWALK_DEBUG
                                    ++_baResponses;
#endif
                                }
                                IOLockUnlock(_txLock);
                            }
                        }
                    }
                }
                if (!_scanAway && _joinStorage && ((validFrame && type == 0) || rxError)) {
                    auto &transaction = _joinStorage->transaction;
                    transaction.receiveSlot(slotBuf, RtwRxRing::BufferBytes, _currentTunedChannel, nowMS);
                    // Link notification waits for the WLAN queue outside the RX
                    // lock. Stop data and BA submissions in this batch now.
                    if (dataActive && transaction.stage() == RtwOpenJoin::Stage::LinkLost) {
                        dataActive = false;
                        __atomic_store_n(&_dataPathActive, 0U, __ATOMIC_RELEASE);
                    }
                }

                if (bar && dataActive && batch->reorder.active()) {
                    uint16_t sequence;
                    if (RtwBlockAck::decodeBar(frame, frameLen, _nativePeerBssid, _macAddress, sequence))
                        batch->reorder.advance(sequence, deliver);
                }

                if (!_scanAway && validFrame && type == 2 && batch && (dataActive || _wpa.active())) {
                    const bool secure = _wpa.active();
                    const bool encrypted = frame[1] & 0x40U;
                    const auto *peer = secure ? _joinStorage->transaction.plan().bssid : _nativePeerBssid;
                    const bool qos = fc0 == 0x88 && frameLen >= 26;
                    const bool reorder = dataActive && (!secure || encrypted) && qos && batch->reorder.active() && !(frame[24] & 0x0fU) &&
                        !memcmp(frame + 4, _macAddress, 6);
                    auto &entry = (reorder || !dataActive) ? batch->scratch : batch->frames[batch->count];
                    size_t ethLen = 0;
                    if (RtwDataFrame::decapsulate80211To8023(
                            frame, frameLen, peer, _macAddress, entry.bytes, sizeof(entry.bytes), ethLen,
                            secure ? &entry.security : nullptr, rw0) == RtwDataFrame::RxReject::Accepted) {
                        if (!secure) entry.security = {};
                        entry.length = static_cast<uint16_t>(ethLen);
                        if (reorder) {
                            batch->reorder.receive(RtwBlockAck::read16(frame + 22) >> 4, entry, nowMS, deliver);
#if RTW_SKYWALK_DEBUG
                            ++_rxBlockAckFrames;
#endif
                        } else {
                            deliver(entry);
                        }
                        ++_dataRxPackets;
                        if ((fc0 & 0x80U) && (frame[24] & 0x0fU) >= 4 && (frame[24] & 0x0fU) <= 7)
                            ++_realtimeRxPackets;
                        _dataRxBytes += ethLen;
#if RTW_SKYWALK_DEBUG
                        const unsigned rate = OSReadLittleInt32(slotBuf, 12) & 0x7fU;
                        if (rate < 0x0c) ++_dataRxLegacyFrames;
                        else if (rate <= 0x2b) ++_dataRxHtFrames;
                        else if (rate <= 0x3f) ++_dataRxVhtFrames;
#endif
                    }
                }
                if (validFrame) ++_totalRxPackets;

                RtwRxRing::rearm(rxRingVirt + slot * 8, _rxBuffers.address(slot));
                _rxProgress.consumed();
            }
            if (pass == 0 && dataActive && batch->blockAckEligible) serviceBlockAckRequest(nowMS);
            rxBatchCount = batch ? batch->count : 0;
            status = publish();
            if (status != kIOReturnSuccess) morePending = false;
        }

        if (rxBatchCount > 0) {
            deliverSkywalkRxBatch(rxBatchCount);
        }
        if (!morePending || status != kIOReturnSuccess) break;
    }
    return status;
}
