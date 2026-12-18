#include "xodk.hpp"
#include "hal.hpp"
#include "../kernel.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>
#define OPENSSL_SUPPRESS_DEPRECATED
#include <openssl/sha.h>

namespace xbe::kernel {
// The XODK context is guest-owned, copyable, 116 bytes and possibly unaligned.
// Keep the SHA state inline rather than storing a host allocation in guest RAM.
static_assert(sizeof(SHA_CTX) <= 116);
extern "C" void STD xbox_XcSHAInit(uint8_t* bytes) {
    record_kernel_call(335);
    SHA_CTX state{};
    SHA1_Init(&state);
    std::memcpy(bytes, &state, sizeof(state));
}

extern "C" void STD xbox_XcSHAUpdate(uint8_t* bytes, const uint8_t* data, uint32_t length) {
    record_kernel_call(336);
    SHA_CTX state;
    std::memcpy(&state, bytes, sizeof(state));
    if (length) SHA1_Update(&state, data, length);
    std::memcpy(bytes, &state, sizeof(state));
}

extern "C" void STD xbox_XcSHAFinal(uint8_t* bytes, uint8_t* digest) {
    record_kernel_call(337);
    SHA_CTX state;
    std::memcpy(&state, bytes, sizeof(state));
    SHA1_Final(digest, &state);
}

extern "C" void STD xbox_XcHMAC(const uint8_t* key, uint32_t key_size, const uint8_t* first,
                              uint32_t n, const uint8_t* second, uint32_t m, uint8_t* digest) {
    record_kernel_call(340);
    std::array<uint8_t, 64> pad{};
    if (key_size) std::memcpy(pad.data(), key, std::min<uint32_t>(key_size, pad.size()));
    for (auto& b : pad) b ^= 0x36;
    SHA_CTX hash{};
    uint8_t inner[20];
    SHA1_Init(&hash);
    SHA1_Update(&hash, pad.data(), pad.size());
    if (n) SHA1_Update(&hash, first, n);
    if (m) SHA1_Update(&hash, second, m);
    SHA1_Final(inner, &hash);
    for (auto& b : pad) b ^= 0x36 ^ 0x5c;
    SHA1_Init(&hash);
    SHA1_Update(&hash, pad.data(), pad.size());
    SHA1_Update(&hash, inner, sizeof(inner));
    SHA1_Final(digest, &hash);
}

// No NVNET backend. Report no adapter so XODK can take its offline path.
extern "C" int32_t STD xbox_PhyInitialize(uint8_t, void*) {
    record_kernel_call(253);
    return static_cast<int32_t>(0xc000000e);
}

extern "C" uint32_t STD xbox_PhyGetLinkState(uint8_t) {
    record_kernel_call(252);
    return 0;
}

extern "C" void STD xbox_HalInitiateShutdown() {
    record_kernel_call(360);
    xbox_HalReturnToFirmware(2);
}

// Virtual SMC LED registers and fixed test temperatures. Never touch host SMBus.
static std::mutex smc_lock;
static uint8_t led[2]{};
extern "C" int32_t STD xbox_HalWriteSMBusValue(uint8_t slave, uint8_t reg, uint8_t word, uint32_t value) {
    record_kernel_call(50);
    if (slave != 0x20 || word || (reg != 7 && reg != 8)) return static_cast<int32_t>(0xc00000bb);
    std::lock_guard lock(smc_lock);
    led[reg - 7] = value;
    return 0;
}

extern "C" int32_t STD xbox_HalReadSMBusValue(uint8_t slave, uint8_t reg, uint8_t word, uint32_t* out) {
    record_kernel_call(45);
    if (!out) return static_cast<int32_t>(0xc000000d);
    if (word) return static_cast<int32_t>(0xc00000bb);
    std::lock_guard lock(smc_lock);
    slave &= 0xfe;
    if (slave == 0x20 && (reg == 7 || reg == 8)) *out = led[reg - 7];
    else if ((slave == 0x98 && reg == 1) || (slave == 0x20 && reg == 9)) *out = 48;
    else if ((slave == 0x98 && reg == 0) || (slave == 0x20 && reg == 10)) *out = 40;
    else return static_cast<int32_t>(0xc00000bb);
    return 0;
}
} // namespace xbe::kernel
