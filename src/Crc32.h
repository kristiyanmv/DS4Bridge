#pragma once

#ifdef _KERNEL_MODE
#include <ntddk.h>
typedef UINT32 uint32_t;
typedef UINT8  uint8_t;
#else
#include <stddef.h>
#include <stdint.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

// Bluetooth HID transaction header seeds required by Sony DS4 CRC-32 validation.
#define DS4_BT_CRC_SEED_INPUT    ((uint8_t)0xA1)
#define DS4_BT_CRC_SEED_OUTPUT   ((uint8_t)0xA2)
#define DS4_BT_CRC_SEED_FEATURE  ((uint8_t)0xA3)

/**
 * Computes IEEE 802.3 CRC-32 over an initial prefix byte followed by a payload buffer.
 */
uint32_t Ds4Crc32WithPrefix(uint8_t prefixByte, const uint8_t* data, size_t length);

#ifdef __cplusplus
}
#endif
