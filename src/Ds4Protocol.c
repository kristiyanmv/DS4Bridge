#include "Ds4Protocol.h"

#ifdef _KERNEL_MODE
#include <ntddk.h>
#define DS4_MEMCPY RtlCopyMemory
#define DS4_MEMZERO RtlZeroMemory
#else
#include <string.h>
#define DS4_MEMCPY memcpy
#define DS4_MEMZERO(dst, sz) memset((dst), 0, (sz))
#endif

static uint32_t ReadUInt32LE(const uint8_t* p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void WriteUInt32LE(uint8_t* p, uint32_t value)
{
    p[0] = (uint8_t)(value & 0xFFu);
    p[1] = (uint8_t)((value >> 8) & 0xFFu);
    p[2] = (uint8_t)((value >> 16) & 0xFFu);
    p[3] = (uint8_t)((value >> 24) & 0xFFu);
}

DS4_BOOL Ds4ValidateBtInput0x11Crc(const uint8_t* btReport, size_t btLen)
{
    uint32_t expected;
    uint32_t actual;

    if (btReport == NULL || btLen < DS4_BT_INPUT_REPORT_SIZE) {
        return DS4_FALSE;
    }

    if (btReport[0] != DS4_BT_INPUT_REPORT_ID) {
        return DS4_FALSE;
    }

    expected = ReadUInt32LE(btReport + (DS4_BT_INPUT_REPORT_SIZE - 4));
    actual = Ds4Crc32WithPrefix(DS4_BT_CRC_SEED_INPUT, btReport, DS4_BT_INPUT_REPORT_SIZE - 4);
    return (expected == actual) ? DS4_TRUE : DS4_FALSE;
}

DS4_BOOL Ds4TranslateBtInputToUsb(
    const uint8_t* btReport,
    size_t btLen,
    uint8_t* usbReport,
    size_t usbLen,
    DS4_BOOL validateCrc)
{
    if (btReport == NULL || usbReport == NULL || usbLen < DS4_USB_INPUT_REPORT_SIZE) {
        return DS4_FALSE;
    }

    if (btLen >= DS4_BT_INPUT_REPORT_SIZE && btReport[0] == DS4_BT_INPUT_REPORT_ID) {
        if (validateCrc && !Ds4ValidateBtInput0x11Crc(btReport, btLen)) {
            return DS4_FALSE;
        }

        // Bluetooth 0x11 carries 2 header bytes (0x11, flags) and a padding byte at [2];
        // bytes [3..65] match USB Report 0x01 bytes [1..63] identically.
        usbReport[0] = DS4_USB_INPUT_REPORT_ID;
        DS4_MEMCPY(usbReport + 1, btReport + 3, DS4_USB_INPUT_REPORT_SIZE - 1);
        return DS4_TRUE;
    }

    if (btLen >= 10 && btReport[0] == DS4_USB_INPUT_REPORT_ID) {
        // Basic 10-byte BT 0x01 fallback before controller switches into 0x11 mode.
        DS4_MEMCPY(usbReport, g_Ds4DefaultUsbInputReport, DS4_USB_INPUT_REPORT_SIZE);
        if (btLen >= DS4_USB_INPUT_REPORT_SIZE) {
            DS4_MEMCPY(usbReport, btReport, DS4_USB_INPUT_REPORT_SIZE);
        } else {
            DS4_MEMCPY(usbReport + 1, btReport + 1, 9);
        }
        return DS4_TRUE;
    }

    return DS4_FALSE;
}

DS4_BOOL Ds4TranslateBtCalib0x05ToUsb0x02(
    const uint8_t* btCalib,
    size_t btLen,
    uint8_t* usbCalib,
    size_t usbLen,
    DS4_BOOL validateCrc)
{
    uint32_t expected;
    uint32_t actual;

    if (btCalib == NULL || usbCalib == NULL ||
        btLen < DS4_BT_CALIB_REPORT_SIZE ||
        usbLen < DS4_USB_CALIB_REPORT_SIZE) {
        return DS4_FALSE;
    }

    if (btCalib[0] != DS4_BT_CALIB_REPORT_ID) {
        return DS4_FALSE;
    }

    if (validateCrc) {
        expected = ReadUInt32LE(btCalib + (DS4_BT_CALIB_REPORT_SIZE - 4));
        actual = Ds4Crc32WithPrefix(DS4_BT_CRC_SEED_FEATURE, btCalib, DS4_BT_CALIB_REPORT_SIZE - 4);
        if (expected != actual) {
            return DS4_FALSE;
        }
    }

    DS4_MEMCPY(usbCalib, btCalib, DS4_USB_CALIB_REPORT_SIZE);
    usbCalib[0] = DS4_USB_CALIB_REPORT_ID;

    // BT 0x05 stores [7..18] as: pitch+, yaw+, roll+, pitch-, yaw-, roll-.
    // USB 0x02 stores [7..18] as: pitch+, pitch-, yaw+, yaw-, roll+, roll-.
    usbCalib[7]  = btCalib[7];   usbCalib[8]  = btCalib[8];    // pitch+
    usbCalib[9]  = btCalib[13];  usbCalib[10] = btCalib[14];   // pitch-
    usbCalib[11] = btCalib[9];   usbCalib[12] = btCalib[10];   // yaw+
    usbCalib[13] = btCalib[15];  usbCalib[14] = btCalib[16];   // yaw-
    usbCalib[15] = btCalib[11];  usbCalib[16] = btCalib[12];   // roll+
    usbCalib[17] = btCalib[17];  usbCalib[18] = btCalib[18];   // roll-

    return DS4_TRUE;
}

DS4_BOOL Ds4TranslateUsbOutput0x05ToBt0x11(
    const uint8_t* usbOut,
    size_t usbLen,
    uint8_t* btOut,
    size_t btLen,
    uint8_t pollRate)
{
    uint32_t crc;

    if (usbOut == NULL || btOut == NULL ||
        usbLen < 11 || btLen < DS4_BT_OUTPUT_REPORT_SIZE) {
        return DS4_FALSE;
    }

    if (usbOut[0] != DS4_USB_OUTPUT_REPORT_ID) {
        return DS4_FALSE;
    }

    DS4_MEMZERO(btOut, DS4_BT_OUTPUT_REPORT_SIZE);

    btOut[0] = DS4_BT_OUTPUT_REPORT_ID;
    btOut[1] = (uint8_t)(0xC0u | (pollRate & 0x3Fu));
    btOut[2] = 0x00;

    // USB 0x05 bytes [1..2] (feature mask, 0x04) map to BT 0x11 bytes [3..4].
    btOut[3] = usbOut[1];
    btOut[4] = usbOut[2];
    btOut[5] = usbOut[3];

    // USB 0x05 bytes [4..10] (rumble right/left, R, G, B, flash on/off) map to BT 0x11 bytes [6..12].
    DS4_MEMCPY(btOut + 6, usbOut + 4, 7);

    crc = Ds4Crc32WithPrefix(DS4_BT_CRC_SEED_OUTPUT, btOut, DS4_BT_OUTPUT_REPORT_SIZE - 4);
    WriteUInt32LE(btOut + (DS4_BT_OUTPUT_REPORT_SIZE - 4), crc);
    return DS4_TRUE;
}

void Ds4BuildInitialBtOutput0x11(
    uint8_t* btOut,
    size_t btLen,
    uint8_t red,
    uint8_t green,
    uint8_t blue)
{
    uint8_t usbInit[DS4_USB_OUTPUT_REPORT_SIZE];

    if (btOut == NULL || btLen < DS4_BT_OUTPUT_REPORT_SIZE) {
        return;
    }

    DS4_MEMZERO(usbInit, sizeof(usbInit));
    usbInit[0] = DS4_USB_OUTPUT_REPORT_ID;
    usbInit[1] = 0x07; // enable rumble + lightbar + flash
    usbInit[2] = 0x04;
    usbInit[6] = red;
    usbInit[7] = green;
    usbInit[8] = blue;

    Ds4TranslateUsbOutput0x05ToBt0x11(usbInit, sizeof(usbInit), btOut, btLen, 0x04);
}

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
    uint8_t pollRate)
{
    uint32_t crc;

    if (btOut == NULL || btLen < DS4_BT_OUTPUT_REPORT_SIZE) {
        return DS4_FALSE;
    }

    DS4_MEMZERO(btOut, DS4_BT_OUTPUT_REPORT_SIZE);
    btOut[0] = DS4_BT_OUTPUT_REPORT_ID;
    btOut[1] = (uint8_t)(0xC0u | (pollRate & 0x3Fu));
    btOut[2] = enableAudio ? 0xA0u : 0x00u;
    btOut[3] = updateVolumeLatch ? 0xF7u : 0x07u;
    btOut[4] = 0x04u;
    btOut[6] = rumbleRight;
    btOut[7] = rumbleLeft;
    btOut[8] = red;
    btOut[9] = green;
    btOut[10] = blue;

    if (enableAudio && updateVolumeLatch) {
        uint8_t hp = (headphoneVol > DS4_BT_AUDIO_VOLUME_MAX) ? DS4_BT_AUDIO_VOLUME_MAX : headphoneVol;
        uint8_t spk = (speakerVol > DS4_BT_AUDIO_VOLUME_MAX) ? DS4_BT_AUDIO_VOLUME_MAX : speakerVol;
        btOut[21] = hp;
        btOut[22] = hp;
        btOut[23] = 0x00u;
        btOut[24] = spk;
        btOut[25] = 0x85u; /* DAC audio routing latch */
    }

    crc = Ds4Crc32WithPrefix(DS4_BT_CRC_SEED_OUTPUT, btOut, DS4_BT_OUTPUT_REPORT_SIZE - 4);
    WriteUInt32LE(btOut + (DS4_BT_OUTPUT_REPORT_SIZE - 4), crc);
    return DS4_TRUE;
}

DS4_BOOL Ds4BuildBtAudioStream0x17(
    uint8_t* btOut,
    size_t btLen,
    uint16_t frameCounter,
    const uint8_t* sbcFrames4x109,
    size_t sbcBytesLen,
    DS4_BOOL headsetMode,
    uint8_t pollRate)
{
    const size_t requiredSbcBytes = DS4_BT_AUDIO_FRAMES_PER_REPORT * DS4_BT_AUDIO_SBC_FRAME_SIZE;
    uint32_t crc;

    if (btOut == NULL || sbcFrames4x109 == NULL ||
        btLen < DS4_BT_AUDIO_STREAM_REPORT_SIZE || sbcBytesLen < requiredSbcBytes) {
        return DS4_FALSE;
    }

    DS4_MEMZERO(btOut, DS4_BT_AUDIO_STREAM_REPORT_SIZE);
    btOut[0] = DS4_BT_AUDIO_STREAM_REPORT_ID;
    btOut[1] = (uint8_t)(0x40u | (pollRate & 0x3Fu));
    btOut[2] = 0xA0u;
    btOut[3] = (uint8_t)(frameCounter & 0xFFu);
    btOut[4] = (uint8_t)((frameCounter >> 8) & 0xFFu);
    btOut[5] = headsetMode ? DS4_BT_AUDIO_TARGET_HEADSET : DS4_BT_AUDIO_TARGET_SPEAKER;

    DS4_MEMCPY(btOut + 6, sbcFrames4x109, requiredSbcBytes);

    crc = Ds4Crc32WithPrefix(DS4_BT_CRC_SEED_OUTPUT, btOut, DS4_BT_AUDIO_STREAM_REPORT_SIZE - 4);
    WriteUInt32LE(btOut + (DS4_BT_AUDIO_STREAM_REPORT_SIZE - 4), crc);
    return DS4_TRUE;
}
