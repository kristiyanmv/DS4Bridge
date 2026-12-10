#ifndef DS4BRIDGE_UAC1_DEVICE_H
#define DS4BRIDGE_UAC1_DEVICE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UAC1_SAMPLE_RATE           48000u
#define UAC1_SAMPLE_RATE_ALT       32000u
#define UAC1_CHANNELS              2u
#define UAC1_BYTES_PER_SAMPLE      2u
#define UAC1_BYTES_PER_FRAME       (UAC1_CHANNELS * UAC1_BYTES_PER_SAMPLE) /* 4 bytes */
#define UAC1_MAX_PACKET_SIZE       ((UAC1_SAMPLE_RATE * UAC1_BYTES_PER_FRAME) / 1000u) /* 192 bytes/ms */
#define UAC1_CONFIG_DESC_LEN       113u
#define UAC1_RING_CAPACITY_SAMPLES (UAC1_SAMPLE_RATE / 2u) /* 500 ms buffer */

typedef struct Uac1ControlSetup {
    uint8_t requestType;
    uint8_t request;
    uint16_t value;
    uint16_t index;
    uint16_t length;
} Uac1ControlSetup;

typedef struct Uac1Device {
    uint16_t vendorId;
    uint16_t productId;
    uint8_t deviceNumber;
    uint8_t configuration;
    uint8_t altSetting[2];
    uint32_t sampleRate;
    uint8_t mute;
    int16_t volumeQ8;       /* 1/256 dB, range [-15360..0] (-60 dB..0 dB) */
    uint32_t gainQ16;       /* linear volume multiplier in Q16 (0..65536) */

    uint8_t deviceDesc[18];
    uint8_t configDesc[UAC1_CONFIG_DESC_LEN];
    uint8_t strLang[4];
    uint8_t strMfg[64];
    uint8_t strProd[128];
    uint8_t strSerial[64];

    /* Stereo interleaved ring buffer (16-bit signed L, R pairs) */
    int16_t ringSamples[UAC1_RING_CAPACITY_SAMPLES * UAC1_CHANNELS];
    size_t ringReadPos;
    size_t ringWritePos;
    size_t ringCount; /* in stereo sample pairs */
} Uac1Device;

/* Initializes a 48 kHz / 32 kHz dual-rate stereo playback UAC 1.0 virtual USB device. */
void Uac1DeviceInit(
    Uac1Device* dev,
    uint8_t deviceNumber,
    const char* productLabel,
    const char* serialLabel);

/* Resets the PCM playback ring buffer. */
void Uac1DeviceResetRing(Uac1Device* dev);

/* Parses an 8-byte USB SETUP packet. Returns 1 on success. */
int Uac1ParseSetup(const uint8_t* setup8, size_t len, Uac1ControlSetup* outSetup);

/* Handles an EP0 control request. Returns 0 on success, negative errno (e.g. -32) on stall. */
int32_t Uac1HandleControl(
    Uac1Device* dev,
    const Uac1ControlSetup* setup,
    const uint8_t* outData,
    size_t outLen,
    uint8_t* inData,
    size_t inCap,
    size_t* outInLen);

/* Returns 1 when host selected Configuration 1 and Interface 1 Alternate Setting 1. */
int Uac1IsPlaybackActive(const Uac1Device* dev);

/* Writes raw 32 kHz stereo PCM bytes from an Isochronous OUT transfer into the ring buffer. */
size_t Uac1WritePlaybackPcmBytes(Uac1Device* dev, const uint8_t* pcmBytes, size_t byteLen);

/* Reads up to maxSamplePairs stereo sample pairs into left/right buffers; returns pairs read. */
size_t Uac1ReadPlaybackStereo(
    Uac1Device* dev,
    int16_t* leftOut,
    int16_t* rightOut,
    size_t samplePairs);

/* Returns current buffered stereo sample pairs waiting to be sent to Bluetooth. */
size_t Uac1AvailableSamplePairs(const Uac1Device* dev);

/* Drops the oldest sample pairs from the ring buffer (for latency trimming). */
void Uac1DiscardSamplePairs(Uac1Device* dev, size_t samplePairs);

/* Maps Windows Feature Unit mute/volume to DS4 hardware DAC volume (0x00..0x4F). */
uint8_t Uac1GetDs4DacVolume(const Uac1Device* dev);

#ifdef __cplusplus
}
#endif

#endif /* DS4BRIDGE_UAC1_DEVICE_H */
