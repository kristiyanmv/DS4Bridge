#include "Uac1Device.h"

#include <math.h>
#include <string.h>

#define USB_REQ_GET_STATUS        0x00u
#define USB_REQ_CLEAR_FEATURE     0x01u
#define USB_REQ_SET_FEATURE       0x03u
#define USB_REQ_SET_ADDRESS       0x05u
#define USB_REQ_GET_DESCRIPTOR    0x06u
#define USB_REQ_GET_CONFIGURATION 0x08u
#define USB_REQ_SET_CONFIGURATION 0x09u
#define USB_REQ_GET_INTERFACE     0x0Au
#define USB_REQ_SET_INTERFACE     0x0Bu
#define USB_REQ_SYNCH_FRAME       0x0Cu

#define UAC_SET_CUR               0x01u
#define UAC_GET_CUR               0x81u
#define UAC_GET_MIN               0x82u
#define UAC_GET_MAX               0x83u
#define UAC_GET_RES               0x84u

#define USB_DESC_DEVICE           0x01u
#define USB_DESC_CONFIGURATION    0x02u
#define USB_DESC_STRING           0x03u
#define USB_DESC_INTERFACE        0x04u
#define USB_DESC_ENDPOINT         0x05u
#define UAC_DESC_CS_INTERFACE     0x24u
#define UAC_DESC_CS_ENDPOINT      0x25u

#define USBIP_STATUS_OK           0
#define USBIP_STATUS_PIPE         (-32)

static void BuildUtf16StringDesc(uint8_t* dst, size_t dstCap, const char* ascii) {
    size_t len = 0;
    size_t i;
    if (!dst || dstCap < 2) {
        return;
    }
    if (ascii) {
        while (ascii[len] != '\0' && (2u + (len + 1u) * 2u) <= dstCap && len < 126u) {
            ++len;
        }
    }
    dst[0] = (uint8_t)(2u + len * 2u);
    dst[1] = USB_DESC_STRING;
    for (i = 0; i < len; ++i) {
        dst[2u + i * 2u] = (uint8_t)ascii[i];
        dst[2u + i * 2u + 1u] = 0x00u;
    }
}

static void UpdateGainQ16(Uac1Device* dev) {
    double db;
    double linear;
    uint32_t q16;
    if (dev->mute || dev->volumeQ8 <= -15360) {
        dev->gainQ16 = 0u;
        return;
    }
    if (dev->volumeQ8 >= 0) {
        dev->gainQ16 = 65536u;
        return;
    }
    db = (double)dev->volumeQ8 / 256.0;
    linear = pow(10.0, db / 20.0);
    q16 = (uint32_t)(linear * 65536.0 + 0.5);
    if (q16 > 65536u) {
        q16 = 65536u;
    }
    dev->gainQ16 = q16;
}

static size_t CopyTruncated(uint8_t* dst, size_t dstCap, const uint8_t* src, size_t srcLen, uint16_t wLength) {
    size_t n = srcLen;
    if ((size_t)wLength < n) {
        n = (size_t)wLength;
    }
    if (dstCap < n) {
        n = dstCap;
    }
    if (n > 0 && dst && src) {
        memcpy(dst, src, n);
    }
    return n;
}

void Uac1DeviceInit(
    Uac1Device* dev,
    uint8_t deviceNumber,
    const char* productLabel,
    const char* serialLabel)
{
    uint8_t cfg[UAC1_CONFIG_DESC_LEN] = {
        /* Configuration Descriptor (9) */
        9u, USB_DESC_CONFIGURATION,
        (uint8_t)(UAC1_CONFIG_DESC_LEN & 0xFFu), (uint8_t)(UAC1_CONFIG_DESC_LEN >> 8),
        2u,     /* bNumInterfaces: AudioControl (0) + AudioStreaming (1) */
        1u,     /* bConfigurationValue */
        0u,     /* iConfiguration */
        0x80u,  /* bmAttributes: bus powered */
        50u,    /* bMaxPower: 100 mA */

        /* Interface 0, Alt 0: AudioControl (9) */
        9u, USB_DESC_INTERFACE, 0u, 0u, 0u, 0x01u, 0x01u, 0x00u, 0u,

        /* UAC1 Class-Specific AC Header (9): total AC class size = 9 + 12 + 10 + 9 = 40 */
        9u, UAC_DESC_CS_INTERFACE, 0x01u, 0x00u, 0x01u, 40u, 0u, 1u, 1u,

        /* Input Terminal ID=1: USB Streaming (0x0101), 2ch L+R (0x0003) (12) */
        12u, UAC_DESC_CS_INTERFACE, 0x02u, 1u, 0x01u, 0x01u, 0u, 2u, 0x03u, 0x00u, 0u, 0u,

        /* Feature Unit ID=2: Source=1, Mute+Volume on master ch0 (0x03) (10) */
        10u, UAC_DESC_CS_INTERFACE, 0x06u, 2u, 1u, 1u, 0x03u, 0x00u, 0x00u, 0u,

        /* Output Terminal ID=3: Speaker (0x0301), Source=2 (9) */
        9u, UAC_DESC_CS_INTERFACE, 0x03u, 3u, 0x01u, 0x03u, 0u, 2u, 0u,

        /* Interface 1, Alt 0: AudioStreaming zero-bandwidth (9) */
        9u, USB_DESC_INTERFACE, 1u, 0u, 0u, 0x01u, 0x02u, 0x00u, 0u,

        /* Interface 1, Alt 1: AudioStreaming 32 kHz Stereo 16-bit PCM (9) */
        9u, USB_DESC_INTERFACE, 1u, 1u, 1u, 0x01u, 0x02u, 0x00u, 0u,

        /* Class-Specific AS Interface Descriptor (7): TermLink=1, Delay=1, PCM=0x0001 */
        7u, UAC_DESC_CS_INTERFACE, 0x01u, 1u, 1u, 0x01u, 0x00u,

        /* Format Type I Descriptor (14): 2ch, 2 bytes/subframe, 16-bit, 48000 Hz + 32000 Hz */
        14u, UAC_DESC_CS_INTERFACE, 0x02u, 1u, 2u, 2u, 16u, 2u,
        0x80u, 0xBBu, 0x00u, /* 48000 Hz */
        0x00u, 0x7Du, 0x00u, /* 32000 Hz */

        /* Standard Isochronous OUT Endpoint 0x01 (9): Adaptive (0x09), 192 B/ms, bInterval=1 */
        9u, USB_DESC_ENDPOINT, 0x01u, 0x09u,
        (uint8_t)(UAC1_MAX_PACKET_SIZE & 0xFFu), (uint8_t)(UAC1_MAX_PACKET_SIZE >> 8),
        1u, 0u, 0u,

        /* Class-Specific Audio Data Endpoint (7): Sampling Freq Control supported (0x01) */
        7u, UAC_DESC_CS_ENDPOINT, 0x01u, 0x01u, 0u, 0u, 0u
    };

    if (!dev) {
        return;
    }

    memset(dev, 0, sizeof(*dev));
    dev->vendorId = 0x1209u;
    dev->productId = (uint16_t)(0xD550u + (uint16_t)deviceNumber);
    dev->deviceNumber = deviceNumber;
    dev->sampleRate = UAC1_SAMPLE_RATE;
    dev->mute = 0u;
    dev->volumeQ8 = 0;
    UpdateGainQ16(dev);

    /* Device Descriptor (18 bytes) */
    dev->deviceDesc[0] = 18u;
    dev->deviceDesc[1] = USB_DESC_DEVICE;
    dev->deviceDesc[2] = 0x10u; /* USB 1.1 full speed */
    dev->deviceDesc[3] = 0x01u;
    dev->deviceDesc[4] = 0x00u;
    dev->deviceDesc[5] = 0x00u;
    dev->deviceDesc[6] = 0x00u;
    dev->deviceDesc[7] = 64u;   /* bMaxPacketSize0 */
    dev->deviceDesc[8] = (uint8_t)(dev->vendorId & 0xFFu);
    dev->deviceDesc[9] = (uint8_t)(dev->vendorId >> 8);
    dev->deviceDesc[10] = (uint8_t)(dev->productId & 0xFFu);
    dev->deviceDesc[11] = (uint8_t)(dev->productId >> 8);
    dev->deviceDesc[12] = 0x01u;
    dev->deviceDesc[13] = 0x01u;
    dev->deviceDesc[14] = 1u; /* iManufacturer */
    dev->deviceDesc[15] = 2u; /* iProduct */
    dev->deviceDesc[16] = 3u; /* iSerialNumber */
    dev->deviceDesc[17] = 1u; /* bNumConfigurations */

    memcpy(dev->configDesc, cfg, sizeof(cfg));

    dev->strLang[0] = 4u;
    dev->strLang[1] = USB_DESC_STRING;
    dev->strLang[2] = 0x09u;
    dev->strLang[3] = 0x04u;

    BuildUtf16StringDesc(dev->strMfg, sizeof(dev->strMfg), "DS4Bridge");
    BuildUtf16StringDesc(dev->strProd, sizeof(dev->strProd),
        (productLabel && productLabel[0]) ? productLabel : "DS4Bridge Controller Audio");
    BuildUtf16StringDesc(dev->strSerial, sizeof(dev->strSerial),
        (serialLabel && serialLabel[0]) ? serialLabel : "DS4B-AUDIO");
}

void Uac1DeviceResetRing(Uac1Device* dev) {
    if (!dev) {
        return;
    }
    dev->ringReadPos = 0u;
    dev->ringWritePos = 0u;
    dev->ringCount = 0u;
}

int Uac1ParseSetup(const uint8_t* setup8, size_t len, Uac1ControlSetup* outSetup) {
    if (!setup8 || len < 8u || !outSetup) {
        return 0;
    }
    outSetup->requestType = setup8[0];
    outSetup->request = setup8[1];
    outSetup->value = (uint16_t)setup8[2] | ((uint16_t)setup8[3] << 8);
    outSetup->index = (uint16_t)setup8[4] | ((uint16_t)setup8[5] << 8);
    outSetup->length = (uint16_t)setup8[6] | ((uint16_t)setup8[7] << 8);
    return 1;
}

int32_t Uac1HandleControl(
    Uac1Device* dev,
    const Uac1ControlSetup* setup,
    const uint8_t* outData,
    size_t outLen,
    uint8_t* inData,
    size_t inCap,
    size_t* outInLen)
{
    uint8_t reqClass;
    uint8_t recipient;

    if (!dev || !setup || !outInLen) {
        return USBIP_STATUS_PIPE;
    }
    *outInLen = 0u;
    reqClass = (uint8_t)(setup->requestType & 0x60u);

    if (reqClass == 0x00u) {
        switch (setup->request) {
        case USB_REQ_GET_DESCRIPTOR: {
            uint8_t dtype = (uint8_t)(setup->value >> 8);
            uint8_t dindex = (uint8_t)(setup->value & 0xFFu);
            if (dtype == USB_DESC_DEVICE && dindex == 0u) {
                *outInLen = CopyTruncated(inData, inCap, dev->deviceDesc, sizeof(dev->deviceDesc), setup->length);
                return USBIP_STATUS_OK;
            }
            if (dtype == USB_DESC_CONFIGURATION && dindex == 0u) {
                *outInLen = CopyTruncated(inData, inCap, dev->configDesc, sizeof(dev->configDesc), setup->length);
                return USBIP_STATUS_OK;
            }
            if (dtype == USB_DESC_STRING) {
                const uint8_t* strDesc = NULL;
                if (dindex == 0u) strDesc = dev->strLang;
                else if (dindex == 1u) strDesc = dev->strMfg;
                else if (dindex == 2u) strDesc = dev->strProd;
                else if (dindex == 3u) strDesc = dev->strSerial;
                if (strDesc) {
                    *outInLen = CopyTruncated(inData, inCap, strDesc, strDesc[0], setup->length);
                    return USBIP_STATUS_OK;
                }
            }
            return USBIP_STATUS_PIPE;
        }
        case USB_REQ_SET_ADDRESS:
        case USB_REQ_CLEAR_FEATURE:
        case USB_REQ_SET_FEATURE:
            return USBIP_STATUS_OK;
        case USB_REQ_SET_CONFIGURATION: {
            uint8_t cfgVal = (uint8_t)(setup->value & 0xFFu);
            if (cfgVal > 1u) {
                return USBIP_STATUS_PIPE;
            }
            dev->configuration = cfgVal;
            dev->altSetting[0] = 0u;
            dev->altSetting[1] = 0u;
            Uac1DeviceResetRing(dev);
            return USBIP_STATUS_OK;
        }
        case USB_REQ_GET_CONFIGURATION:
            *outInLen = CopyTruncated(inData, inCap, &dev->configuration, 1u, setup->length);
            return USBIP_STATUS_OK;
        case USB_REQ_SET_INTERFACE: {
            uint8_t iface = (uint8_t)(setup->index & 0xFFu);
            uint8_t alt = (uint8_t)(setup->value & 0xFFu);
            if (dev->configuration != 1u || iface > 1u || alt > 1u || (iface == 0u && alt != 0u)) {
                return USBIP_STATUS_PIPE;
            }
            dev->altSetting[iface] = alt;
            if (iface == 1u && alt == 0u) {
                Uac1DeviceResetRing(dev);
            }
            return USBIP_STATUS_OK;
        }
        case USB_REQ_GET_INTERFACE: {
            uint8_t iface = (uint8_t)(setup->index & 0xFFu);
            if (iface > 1u) {
                return USBIP_STATUS_PIPE;
            }
            *outInLen = CopyTruncated(inData, inCap, &dev->altSetting[iface], 1u, setup->length);
            return USBIP_STATUS_OK;
        }
        case USB_REQ_GET_STATUS:
        case USB_REQ_SYNCH_FRAME: {
            uint8_t zeros[2] = { 0u, 0u };
            *outInLen = CopyTruncated(inData, inCap, zeros, sizeof(zeros), setup->length);
            return USBIP_STATUS_OK;
        }
        default:
            return USBIP_STATUS_PIPE;
        }
    }

    if (reqClass != 0x20u) {
        return USBIP_STATUS_PIPE;
    }

    recipient = (uint8_t)(setup->requestType & 0x1Fu);
    if (recipient == 0x02u && (uint8_t)(setup->value >> 8) == 0x01u && (uint8_t)(setup->index & 0xFFu) == 0x01u) {
        uint8_t rate3[3] = {
            (uint8_t)(dev->sampleRate & 0xFFu),
            (uint8_t)((dev->sampleRate >> 8) & 0xFFu),
            (uint8_t)((dev->sampleRate >> 16) & 0xFFu)
        };
        uint8_t minRate3[3] = {
            (uint8_t)(UAC1_SAMPLE_RATE_ALT & 0xFFu),
            (uint8_t)((UAC1_SAMPLE_RATE_ALT >> 8) & 0xFFu),
            (uint8_t)((UAC1_SAMPLE_RATE_ALT >> 16) & 0xFFu)
        };
        uint8_t maxRate3[3] = {
            (uint8_t)(UAC1_SAMPLE_RATE & 0xFFu),
            (uint8_t)((UAC1_SAMPLE_RATE >> 8) & 0xFFu),
            (uint8_t)((UAC1_SAMPLE_RATE >> 16) & 0xFFu)
        };
        uint8_t res3[3] = { 1u, 0u, 0u };
        switch (setup->request) {
        case UAC_SET_CUR:
            if (outData && outLen >= 3u) {
                uint32_t r = (uint32_t)outData[0] | ((uint32_t)outData[1] << 8) | ((uint32_t)outData[2] << 16);
                if (r != UAC1_SAMPLE_RATE && r != UAC1_SAMPLE_RATE_ALT) {
                    return USBIP_STATUS_PIPE;
                }
                if (dev->sampleRate != r) {
                    dev->sampleRate = r;
                    Uac1DeviceResetRing(dev);
                }
            }
            return USBIP_STATUS_OK;
        case UAC_GET_CUR:
            *outInLen = CopyTruncated(inData, inCap, rate3, sizeof(rate3), setup->length);
            return USBIP_STATUS_OK;
        case UAC_GET_MIN:
            *outInLen = CopyTruncated(inData, inCap, minRate3, sizeof(minRate3), setup->length);
            return USBIP_STATUS_OK;
        case UAC_GET_MAX:
            *outInLen = CopyTruncated(inData, inCap, maxRate3, sizeof(maxRate3), setup->length);
            return USBIP_STATUS_OK;
        case UAC_GET_RES:
            *outInLen = CopyTruncated(inData, inCap, res3, sizeof(res3), setup->length);
            return USBIP_STATUS_OK;
        default:
            return USBIP_STATUS_PIPE;
        }
    }

    if (recipient == 0x01u && (uint8_t)(setup->index & 0xFFu) == 0u && (uint8_t)(setup->index >> 8) == 2u) {
        uint8_t ctrlSel = (uint8_t)(setup->value >> 8);
        if (ctrlSel == 0x01u) {
            if (setup->request == UAC_SET_CUR) {
                if (outData && outLen >= 1u) {
                    dev->mute = (outData[0] != 0u) ? 1u : 0u;
                    UpdateGainQ16(dev);
                }
                return USBIP_STATUS_OK;
            }
            if (setup->request == UAC_GET_CUR) {
                *outInLen = CopyTruncated(inData, inCap, &dev->mute, 1u, setup->length);
                return USBIP_STATUS_OK;
            }
            return USBIP_STATUS_PIPE;
        }
        if (ctrlSel == 0x02u) {
            uint8_t vbuf[2];
            int16_t val = 0;
            if (setup->request == UAC_SET_CUR) {
                if (outData && outLen >= 2u) {
                    dev->volumeQ8 = (int16_t)((uint16_t)outData[0] | ((uint16_t)outData[1] << 8));
                    UpdateGainQ16(dev);
                }
                return USBIP_STATUS_OK;
            }
            if (setup->request == UAC_GET_CUR) val = dev->volumeQ8;
            else if (setup->request == UAC_GET_MIN) val = -15360; /* -60 dB */
            else if (setup->request == UAC_GET_MAX) val = 0;      /* 0 dB */
            else if (setup->request == UAC_GET_RES) val = 256;    /* 1 dB step */
            else return USBIP_STATUS_PIPE;
            vbuf[0] = (uint8_t)((uint16_t)val & 0xFFu);
            vbuf[1] = (uint8_t)((uint16_t)val >> 8);
            *outInLen = CopyTruncated(inData, inCap, vbuf, sizeof(vbuf), setup->length);
            return USBIP_STATUS_OK;
        }
    }

    return USBIP_STATUS_PIPE;
}

int Uac1IsPlaybackActive(const Uac1Device* dev) {
    if (!dev) {
        return 0;
    }
    return (dev->configuration == 1u && dev->altSetting[1] == 1u) ? 1 : 0;
}

size_t Uac1WritePlaybackPcmBytes(Uac1Device* dev, const uint8_t* pcmBytes, size_t byteLen) {
    size_t pairs;
    size_t i;
    if (!dev || !pcmBytes || byteLen < UAC1_BYTES_PER_FRAME) {
        return 0u;
    }
    pairs = byteLen / UAC1_BYTES_PER_FRAME;

    for (i = 0u; i < pairs; ++i) {
        const uint8_t* p = pcmBytes + (i * UAC1_BYTES_PER_FRAME);
        int16_t l = (int16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
        int16_t r = (int16_t)((uint16_t)p[2] | ((uint16_t)p[3] << 8));

        /* Keep full 16-bit PCM dynamic range into SBC; attenuation happens in DS4 DAC hardware. */
        if (dev->mute) {
            l = 0;
            r = 0;
        }

        if (dev->ringCount == UAC1_RING_CAPACITY_SAMPLES) {
            /* Drop oldest sample pair on overrun to prevent latency buildup. */
            dev->ringReadPos = (dev->ringReadPos + 1u) % UAC1_RING_CAPACITY_SAMPLES;
            --dev->ringCount;
        }

        dev->ringSamples[dev->ringWritePos * 2u] = l;
        dev->ringSamples[dev->ringWritePos * 2u + 1u] = r;
        dev->ringWritePos = (dev->ringWritePos + 1u) % UAC1_RING_CAPACITY_SAMPLES;
        ++dev->ringCount;
    }
    return pairs * UAC1_BYTES_PER_FRAME;
}

size_t Uac1ReadPlaybackStereo(
    Uac1Device* dev,
    int16_t* leftOut,
    int16_t* rightOut,
    size_t samplePairs)
{
    size_t n;
    size_t i;
    if (!dev || !leftOut || !rightOut || samplePairs == 0u) {
        return 0u;
    }
    n = (dev->ringCount < samplePairs) ? dev->ringCount : samplePairs;
    for (i = 0u; i < n; ++i) {
        leftOut[i] = dev->ringSamples[dev->ringReadPos * 2u];
        rightOut[i] = dev->ringSamples[dev->ringReadPos * 2u + 1u];
        dev->ringReadPos = (dev->ringReadPos + 1u) % UAC1_RING_CAPACITY_SAMPLES;
    }
    dev->ringCount -= n;
    if (n < samplePairs) {
        memset(leftOut + n, 0, (samplePairs - n) * sizeof(int16_t));
        memset(rightOut + n, 0, (samplePairs - n) * sizeof(int16_t));
    }
    return n;
}

size_t Uac1AvailableSamplePairs(const Uac1Device* dev) {
    return dev ? dev->ringCount : 0u;
}

void Uac1DiscardSamplePairs(Uac1Device* dev, size_t samplePairs) {
    size_t n;
    if (!dev || samplePairs == 0u) {
        return;
    }
    n = (dev->ringCount < samplePairs) ? dev->ringCount : samplePairs;
    dev->ringReadPos = (dev->ringReadPos + n) % UAC1_RING_CAPACITY_SAMPLES;
    dev->ringCount -= n;
}

uint8_t Uac1GetDs4DacVolume(const Uac1Device* dev) {
    uint32_t scaled;
    if (!dev || dev->mute || dev->volumeQ8 <= -15360) {
        return 0x00u;
    }
    /* Map -60..0 dB perceptually into DS4 hardware DAC range 0x00..0x4F (79 max). */
    double normDb = ((double)dev->volumeQ8 + 15360.0) / 15360.0;
    if (normDb <= 0.0) {
        return 0x00u;
    }
    if (normDb >= 1.0) {
        return 0x4Fu;
    }
    scaled = (uint32_t)(normDb * 79.0 + 0.5);
    return (scaled > 0x4Fu) ? 0x4Fu : (uint8_t)scaled;
}
