#ifndef WT_CHECKSUM_H
#define WT_CHECKSUM_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 参数使用未反射的多项式，位宽为 8–64。little_endian 仅控制结果字节排列。 */
typedef struct {
    const char *name;
    unsigned width;
    uint64_t polynomial, initial, xor_out;
    int reflect_in, reflect_out, little_endian;
    uint64_t check;
} wt_crc_spec;

extern const wt_crc_spec wt_crc_catalog[];
extern const size_t wt_crc_count;
/* 返回数值，调用方按协议要求排列帧尾字节。size 非零时 data 应指向有效缓冲。 */
uint64_t wt_crc(const void *data, size_t size, const wt_crc_spec *spec);
uint16_t wt_modbus_crc(const void *data, size_t size);
uint8_t wt_lrc(const void *data, size_t size);

#ifdef __cplusplus
}
#endif
#endif
