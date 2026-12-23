#ifndef RTW_RX_RING_HPP
#define RTW_RX_RING_HPP
#include <stddef.h>
#include <stdint.h>

// RTL8822C PCI RX ring ownership; caller serializes all methods with the RX lock.
class RtwRxRing {
public:
    static constexpr uint16_t Slots = 512;
    static constexpr uint32_t BufferBytes = 12288;
    uint16_t index() const { return _index; }
    bool publicationPending() const { return _pending; }
    bool pendingCount(uint32_t hardware, uint16_t &count) const {
        if (_pending || hardware == UINT32_MAX) return false;
        uint32_t producer = (hardware >> 16) & 0xfff;
        if (producer >= Slots) return false;
        count = static_cast<uint16_t>((producer + Slots - _index) % Slots);
        return true;
    }
    void consumed() { _index = (_index + 1) % Slots; _pending = true; }
    void published() { _pending = false; }
    static void rearm(uint8_t *descriptor, uint32_t address) {
        descriptor[0] = uint8_t(BufferBytes);
        descriptor[1] = uint8_t(BufferBytes >> 8);
        descriptor[2] = descriptor[3] = 0;
        for (unsigned i=0;i<4;++i) descriptor[4+i]=uint8_t(address >> (i*8));
    }
private:
    uint16_t _index = 0;
    bool _pending = false;
};
#endif
