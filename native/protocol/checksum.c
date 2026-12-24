#include "checksum.h"

/* 每项的 check 对应 ASCII 字符串 "123456789"，不含结尾的空字符。 */
const wt_crc_spec wt_crc_catalog[] = {
    {"CRC-16/MODBUS", 16, 0x8005, 0xffff, 0, 1, 1, 1, 0x4b37},
    {"CRC-16/ARC (IBM)", 16, 0x8005, 0, 0, 1, 1, 1, 0xbb3d},
    {"CRC-16/USB", 16, 0x8005, 0xffff, 0xffff, 1, 1, 1, 0xb4c8},
    {"CRC-16/MAXIM-DOW", 16, 0x8005, 0, 0xffff, 1, 1, 1, 0x44c2},
    {"CRC-16/CCITT-FALSE", 16, 0x1021, 0xffff, 0, 0, 0, 0, 0x29b1},
    {"CRC-16/XMODEM", 16, 0x1021, 0, 0, 0, 0, 0, 0x31c3},
    {"CRC-16/KERMIT", 16, 0x1021, 0, 0, 1, 1, 1, 0x2189},
    {"CRC-16/X-25", 16, 0x1021, 0xffff, 0xffff, 1, 1, 1, 0x906e},
    {"CRC-16/DNP", 16, 0x3d65, 0, 0xffff, 1, 1, 1, 0xea82},
    {"CRC-16/T10-DIF", 16, 0x8bb7, 0, 0, 0, 0, 0, 0xd0db},
    {"CRC-16/TELEDISK", 16, 0xa097, 0, 0, 0, 0, 0, 0x0fb3},
    {"CRC-32/ISO-HDLC", 32, 0x04c11db7, 0xffffffff, 0xffffffff, 1, 1, 0, 0xcbf43926},
    {"CRC-32/ISCSI", 32, 0x1edc6f41, 0xffffffff, 0xffffffff, 1, 1, 1, 0xe3069283},
    {"CRC-32/BZIP2", 32, 0x04c11db7, 0xffffffff, 0xffffffff, 0, 0, 0, 0xfc891918},
    {"CRC-32/MPEG-2", 32, 0x04c11db7, 0xffffffff, 0, 0, 0, 0, 0x0376e6e7},
    {"CRC-32/CKSUM", 32, 0x04c11db7, 0, 0xffffffff, 0, 0, 0, 0x765e7680},
    {"CRC-32/JAMCRC", 32, 0x04c11db7, 0xffffffff, 0, 1, 1, 1, 0x340bc6d9},
    {"CRC-8/SMBUS", 8, 0x07, 0, 0, 0, 0, 0, 0xf4},
    {"CRC-8/MAXIM-DOW", 8, 0x31, 0, 0, 1, 1, 0, 0xa1},
    {"CRC-8/AUTOSAR", 8, 0x2f, 0xff, 0xff, 0, 0, 0, 0xdf},
    {"CRC-8/BLUETOOTH", 8, 0xa7, 0, 0, 1, 1, 0, 0x26},
    {"CRC-8/DVB-S2", 8, 0xd5, 0, 0, 0, 0, 0, 0xbc},
    {"CRC-8/SAE-J1850", 8, 0x1d, 0xff, 0xff, 0, 0, 0, 0x4b}};
const size_t wt_crc_count = sizeof(wt_crc_catalog) / sizeof(wt_crc_catalog[0]);

static uint64_t reflect(uint64_t x, unsigned bits) {
    uint64_t y = 0;
    while (bits--) {
        y = (y << 1) | (x & 1);
        x >>= 1;
    }
    return y;
}

uint64_t wt_crc(const void *data, size_t size, const wt_crc_spec *spec) {
    const uint8_t *bytes = (const uint8_t *)data;
    if (!spec || spec->width < 8 || spec->width > 64)
        return 0;
    const uint64_t top = UINT64_C(1) << (spec->width - 1);
    /* 由最高位构造掩码，避免位宽为 64 时左移 64 位。 */
    const uint64_t mask = top | (top - 1);
    uint64_t reg = spec->initial;
    while (size--) {
        const uint8_t byte = *bytes++;
        reg ^= (spec->reflect_in ? reflect(byte, 8) : (uint64_t)byte) << (spec->width - 8);
        for (int i = 0; i < 8; ++i)
            reg = (reg << 1) ^ ((reg & top) ? spec->polynomial : 0);
    }
    if (spec->reflect_out)
        reg = reflect(reg, spec->width);
    return (reg ^ spec->xor_out) & mask;
}

uint16_t wt_modbus_crc(const void *data, size_t size) {
    return (uint16_t)wt_crc(data, size, wt_crc_catalog);
}

uint8_t wt_lrc(const void *data, size_t size) {
    const uint8_t *bytes = (const uint8_t *)data;
    uint8_t result = 0;
    while (size--)
        result -= *bytes++;
    return result;
}
