#pragma once

#include "Ds4Descriptors.h"
#include "Crc32.h"

#ifdef _KERNEL_MODE
typedef BOOLEAN DS4_BOOL;
#define DS4_TRUE  TRUE
#define DS4_FALSE FALSE
#else
#include <stdbool.h>
typedef bool DS4_BOOL;
#define DS4_TRUE  true
#define DS4_FALSE false
#endif

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Validates the 4-byte little-endian CRC-32 trailer of a 78-byte Bluetooth 0x11 input report.
 */
DS4_BOOL Ds4ValidateBtInput0x11Crc(const uint8_t* btReport, size_t btLen);

/**
 * Translates a Bluetooth input report (0x11 extended or 0x01 basic fallback)
 * into a 64-byte USB DualShock 4 input report (Report ID 0x01).
 */
DS4_BOOL Ds4TranslateBtInputToUsb(
    const uint8_t* btReport,
    size_t btLen,
    uint8_t* usbReport,
    size_t usbLen,
    DS4_BOOL validateCrc
);

/**
 * Validates a 41-byte Bluetooth calibration feature report (0x05) and converts it
 * into a 37-byte USB calibration feature report (0x02), reordering gyro calibration pairs.
 */
DS4_BOOL Ds4TranslateBtCalib0x05ToUsb0x02(
    const uint8_t* btCalib,
    size_t btLen,
    uint8_t* usbCalib,
    size_t usbLen,
    DS4_BOOL validateCrc
);

/**
 * Translates a 32-byte USB DualShock 4 output report (0x05: rumble, lightbar, flash)
 * into a 78-byte Bluetooth output report (0x11) with CRC-32 trailer.
 */
DS4_BOOL Ds4TranslateUsbOutput0x05ToBt0x11(
    const uint8_t* usbOut,
    size_t usbLen,
    uint8_t* btOut,
    size_t btLen,
    uint8_t pollRate
);

/**
 * Builds a default 78-byte Bluetooth output report (0x11) to unlock full 0x11 input reporting
 * and set an initial lightbar color.
 */
void Ds4BuildInitialBtOutput0x11(
    uint8_t* btOut,
    size_t btLen,
    uint8_t red,
    uint8_t green,
    uint8_t blue
);

/**
 * Builds a 78-byte Bluetooth 0x11 report that preserves rumble/lightbar while
 * arming or disarming the DS4 audio DAC routing and setting volumes (0..0x4F).
 */
DS4_BOOL Ds4BuildBtAudioControl0x11(
    uint8_t* btOut,
    size_t btLen,
    uint8_t rumbleRight,
    uint8_t rumbleLeft,
    uint8_t red,
    uint8_t green,
    uint8_t blue,
    uint8_t headphoneVol,
    uint8_t speakerVol,
    DS4_BOOL enableAudio,
    DS4_BOOL updateVolumeLatch,
    uint8_t pollRate
);

/**
 * Builds a 462-byte Bluetooth 0x17 audio stream report holding 4 SBC frames (436 bytes).
 */
DS4_BOOL Ds4BuildBtAudioStream0x17(
    uint8_t* btOut,
    size_t btLen,
    uint16_t frameCounter,
    const uint8_t* sbcFrames4x109,
    size_t sbcBytesLen,
    DS4_BOOL headsetMode,
    uint8_t pollRate
);

#ifdef __cplusplus
}
#endif
