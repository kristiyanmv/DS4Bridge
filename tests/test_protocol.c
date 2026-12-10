#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../src/Crc32.h"
#include "../src/Ds4Descriptors.h"
#include "../src/Ds4Protocol.h"
#include "../src/SbcMini.h"
#include "../src/AudioDsp.h"
#include "../src/Uac1Device.h"

static void WriteLE32(uint8_t* dst, uint32_t v)
{
    dst[0] = (uint8_t)(v & 0xFFu);
    dst[1] = (uint8_t)((v >> 8) & 0xFFu);
    dst[2] = (uint8_t)((v >> 16) & 0xFFu);
    dst[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint32_t ReadLE32(const uint8_t* src)
{
    return (uint32_t)src[0] |
           ((uint32_t)src[1] << 8) |
           ((uint32_t)src[2] << 16) |
           ((uint32_t)src[3] << 24);
}

static void TestDescriptorSize(void)
{
    assert(sizeof(g_Ds4UsbHidReportDescriptor) == 467);
}

static void TestCrc32Seeds(void)
{
    // Verify DS4Windows HamSeed constant (~CRC32(0xFFFFFFFF, {0xA1})) == 2351727372 (0x8C2C200C)
    uint32_t withEmpty = Ds4Crc32WithPrefix(DS4_BT_CRC_SEED_INPUT, NULL, 0);
    assert((~withEmpty) == 2351727372u);
}

static void TestBtInput0x11Translation(void)
{
    uint8_t bt[DS4_BT_INPUT_REPORT_SIZE];
    uint8_t usb[DS4_USB_INPUT_REPORT_SIZE];
    uint32_t crc;

    memset(bt, 0, sizeof(bt));
    bt[0] = 0x11;
    bt[1] = 0xC0;
    bt[2] = 0x00;
    bt[3] = 0x12; // LX
    bt[4] = 0x34; // LY
    bt[5] = 0x56; // RX
    bt[6] = 0x78; // RY
    bt[7] = 0x28; // Cross + neutral hat
    bt[10] = 0xAA; // L2
    bt[11] = 0xBB; // R2
    bt[38] = 0x01; // Touchpad byte

    crc = Ds4Crc32WithPrefix(DS4_BT_CRC_SEED_INPUT, bt, DS4_BT_INPUT_REPORT_SIZE - 4);
    WriteLE32(bt + DS4_BT_INPUT_REPORT_SIZE - 4, crc);

    assert(Ds4ValidateBtInput0x11Crc(bt, sizeof(bt)) == true);
    assert(Ds4TranslateBtInputToUsb(bt, sizeof(bt), usb, sizeof(usb), true) == true);

    assert(usb[0] == 0x01);
    assert(usb[1] == 0x12);
    assert(usb[2] == 0x34);
    assert(usb[3] == 0x56);
    assert(usb[4] == 0x78);
    assert(usb[5] == 0x28);
    assert(usb[8] == 0xAA);
    assert(usb[9] == 0xBB);
    assert(usb[36] == 0x01);

    // Corrupt a byte -> CRC check must reject
    bt[3] ^= 0xFF;
    assert(Ds4ValidateBtInput0x11Crc(bt, sizeof(bt)) == false);
    assert(Ds4TranslateBtInputToUsb(bt, sizeof(bt), usb, sizeof(usb), true) == false);
}

static void TestBtBasic0x01Fallback(void)
{
    uint8_t bt[10] = { 0x01, 0x40, 0x41, 0x42, 0x43, 0x18, 0x00, 0x00, 0xCC, 0xDD };
    uint8_t usb[DS4_USB_INPUT_REPORT_SIZE];

    assert(Ds4TranslateBtInputToUsb(bt, sizeof(bt), usb, sizeof(usb), true) == true);
    assert(usb[0] == 0x01);
    assert(usb[1] == 0x40);
    assert(usb[4] == 0x43);
    assert(usb[5] == 0x18);
    assert(usb[8] == 0xCC);
    assert(usb[9] == 0xDD);
}

static void TestBtCalib0x05ToUsb0x02(void)
{
    uint8_t btCalib[DS4_BT_CALIB_REPORT_SIZE];
    uint8_t usbCalib[DS4_USB_CALIB_REPORT_SIZE];
    uint32_t crc;

    memset(btCalib, 0, sizeof(btCalib));
    btCalib[0] = 0x05;
    // pitch+, yaw+, roll+, pitch-, yaw-, roll-
    btCalib[7] = 0x11;  btCalib[8] = 0x12;   // pitch+
    btCalib[9] = 0x21;  btCalib[10] = 0x22;  // yaw+
    btCalib[11] = 0x31; btCalib[12] = 0x32;  // roll+
    btCalib[13] = 0x41; btCalib[14] = 0x42;  // pitch-
    btCalib[15] = 0x51; btCalib[16] = 0x52;  // yaw-
    btCalib[17] = 0x61; btCalib[18] = 0x62;  // roll-

    crc = Ds4Crc32WithPrefix(DS4_BT_CRC_SEED_FEATURE, btCalib, DS4_BT_CALIB_REPORT_SIZE - 4);
    WriteLE32(btCalib + DS4_BT_CALIB_REPORT_SIZE - 4, crc);

    assert(Ds4TranslateBtCalib0x05ToUsb0x02(btCalib, sizeof(btCalib), usbCalib, sizeof(usbCalib), true) == true);
    assert(usbCalib[0] == 0x02);
    // USB order: pitch+, pitch-, yaw+, yaw-, roll+, roll-
    assert(usbCalib[7] == 0x11 && usbCalib[8] == 0x12);
    assert(usbCalib[9] == 0x41 && usbCalib[10] == 0x42);
    assert(usbCalib[11] == 0x21 && usbCalib[12] == 0x22);
    assert(usbCalib[13] == 0x51 && usbCalib[14] == 0x52);
    assert(usbCalib[15] == 0x31 && usbCalib[16] == 0x32);
    assert(usbCalib[17] == 0x61 && usbCalib[18] == 0x62);
}

static void TestUsbOutput0x05ToBt0x11(void)
{
    uint8_t usbOut[DS4_USB_OUTPUT_REPORT_SIZE];
    uint8_t btOut[DS4_BT_OUTPUT_REPORT_SIZE];
    uint32_t expectedCrc;

    memset(usbOut, 0, sizeof(usbOut));
    usbOut[0] = 0x05;
    usbOut[1] = 0x07;
    usbOut[2] = 0x04;
    usbOut[4] = 0x80; // right rumble
    usbOut[5] = 0xFF; // left rumble
    usbOut[6] = 0x10; // R
    usbOut[7] = 0x20; // G
    usbOut[8] = 0x30; // B
    usbOut[9] = 0x05; // flash on
    usbOut[10] = 0x0A; // flash off

    assert(Ds4TranslateUsbOutput0x05ToBt0x11(usbOut, sizeof(usbOut), btOut, sizeof(btOut), 0x04) == true);
    assert(btOut[0] == 0x11);
    assert(btOut[1] == 0xC4);
    assert(btOut[3] == 0x07);
    assert(btOut[4] == 0x04);
    assert(btOut[6] == 0x80);
    assert(btOut[7] == 0xFF);
    assert(btOut[8] == 0x10);
    assert(btOut[9] == 0x20);
    assert(btOut[10] == 0x30);
    assert(btOut[11] == 0x05);
    assert(btOut[12] == 0x0A);

    expectedCrc = Ds4Crc32WithPrefix(DS4_BT_CRC_SEED_OUTPUT, btOut, DS4_BT_OUTPUT_REPORT_SIZE - 4);
    assert(ReadLE32(btOut + DS4_BT_OUTPUT_REPORT_SIZE - 4) == expectedCrc);
}

static void TestSbcAndBtAudioReports(void)
{
    SbcMiniEncoder enc;
    int16_t pcm[SBC_MINI_SAMPLES_PER_FRAME];
    uint8_t sbcFrames[DS4_BT_AUDIO_FRAMES_PER_REPORT * DS4_BT_AUDIO_SBC_FRAME_SIZE];
    uint8_t ctrl[DS4_BT_OUTPUT_REPORT_SIZE];
    uint8_t stream[DS4_BT_AUDIO_STREAM_REPORT_SIZE];
    uint32_t expectedCrc;
    int f;
    int i;

    SbcMiniInit(&enc);
    for (f = 0; f < DS4_BT_AUDIO_FRAMES_PER_REPORT; ++f) {
        for (i = 0; i < SBC_MINI_SAMPLES_PER_FRAME; ++i) {
            double t = (double)(f * SBC_MINI_SAMPLES_PER_FRAME + i) / (double)SBC_MINI_SAMPLE_RATE;
            pcm[i] = (int16_t)(12000.0 * sin(2.0 * 3.14159265358979323846 * 1000.0 * t));
        }
        assert(SbcMiniEncodeMonoFrame(
            &enc,
            pcm,
            sbcFrames + (f * DS4_BT_AUDIO_SBC_FRAME_SIZE),
            DS4_BT_AUDIO_SBC_FRAME_SIZE) == 1);
        assert(sbcFrames[f * DS4_BT_AUDIO_SBC_FRAME_SIZE + 0] == 0x9Cu);
        assert(sbcFrames[f * DS4_BT_AUDIO_SBC_FRAME_SIZE + 1] == 0x7Fu);
        assert(sbcFrames[f * DS4_BT_AUDIO_SBC_FRAME_SIZE + 2] == SBC_MINI_BITPOOL);
    }

    assert(Ds4BuildBtAudioControl0x11(
        ctrl, sizeof(ctrl), 0xC8, 0xC8, 0xFF, 0xFF, 0xFF, 0x00, 0x60, DS4_TRUE, DS4_TRUE, 0x04) == true);
    assert(ctrl[0] == 0x11);
    assert(ctrl[2] == 0xA0);
    assert(ctrl[3] == 0xF7);
    assert(ctrl[21] == 0x00);
    assert(ctrl[24] == DS4_BT_AUDIO_VOLUME_MAX);
    assert(ctrl[25] == 0x85);
    expectedCrc = Ds4Crc32WithPrefix(DS4_BT_CRC_SEED_OUTPUT, ctrl, DS4_BT_OUTPUT_REPORT_SIZE - 4);
    assert(ReadLE32(ctrl + DS4_BT_OUTPUT_REPORT_SIZE - 4) == expectedCrc);

    assert(Ds4BuildBtAudioStream0x17(
        stream, sizeof(stream), 0x0104u, sbcFrames, sizeof(sbcFrames), DS4_FALSE, 0x04) == true);
    assert(stream[0] == 0x17);
    assert(stream[1] == 0x44);
    assert(stream[2] == 0xA0);
    assert(stream[3] == 0x04);
    assert(stream[4] == 0x01);
    assert(stream[5] == DS4_BT_AUDIO_TARGET_SPEAKER);
    assert(memcmp(stream + 6, sbcFrames, sizeof(sbcFrames)) == 0);
    expectedCrc = Ds4Crc32WithPrefix(DS4_BT_CRC_SEED_OUTPUT, stream, DS4_BT_AUDIO_STREAM_REPORT_SIZE - 4);
    assert(ReadLE32(stream + DS4_BT_AUDIO_STREAM_REPORT_SIZE - 4) == expectedCrc);
}

static void TestUac1DeviceAndRing(void)
{
    Uac1Device dev;
    Uac1ControlSetup setup;
    uint8_t buf[256];
    size_t inLen = 0;
    uint8_t pcmBytes[16];
    int16_t left[4], right[4];

    Uac1DeviceInit(&dev, 1, "DS4Bridge (8430953c501a)", "DS4B-1");
    assert(dev.deviceDesc[0] == 18 && dev.deviceDesc[1] == 1);
    assert(dev.configDesc[0] == 9 && dev.configDesc[2] == UAC1_CONFIG_DESC_LEN);
    assert(Uac1IsPlaybackActive(&dev) == 0);

    /* GET_DESCRIPTOR Config */
    {
        uint8_t raw[8] = { 0x80, 0x06, 0x00, 0x02, 0x00, 0x00, 0xFF, 0x00 };
        assert(Uac1ParseSetup(raw, sizeof(raw), &setup) == 1);
        assert(Uac1HandleControl(&dev, &setup, NULL, 0, buf, sizeof(buf), &inLen) == 0);
        assert(inLen == UAC1_CONFIG_DESC_LEN);
    }

    /* SET_CONFIGURATION 1 */
    {
        uint8_t raw[8] = { 0x00, 0x09, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00 };
        assert(Uac1ParseSetup(raw, sizeof(raw), &setup) == 1);
        assert(Uac1HandleControl(&dev, &setup, NULL, 0, buf, sizeof(buf), &inLen) == 0);
    }

    /* SET_INTERFACE iface=1 alt=1 */
    {
        uint8_t raw[8] = { 0x01, 0x0B, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00 };
        assert(Uac1ParseSetup(raw, sizeof(raw), &setup) == 1);
        assert(Uac1HandleControl(&dev, &setup, NULL, 0, buf, sizeof(buf), &inLen) == 0);
        assert(Uac1IsPlaybackActive(&dev) == 1);
    }

    /* Endpoint SAMPLING_FREQ GET_CUR == 48000, SET_CUR 32000 & 48000 */
    {
        uint8_t raw[8] = { 0xA2, 0x81, 0x00, 0x01, 0x01, 0x00, 0x03, 0x00 };
        uint8_t setRaw[8] = { 0x22, 0x01, 0x00, 0x01, 0x01, 0x00, 0x03, 0x00 };
        uint8_t rate32k[3] = { 0x00u, 0x7Du, 0x00u };
        uint8_t rate48k[3] = { 0x80u, 0xBBu, 0x00u };
        assert(Uac1ParseSetup(raw, sizeof(raw), &setup) == 1);
        assert(Uac1HandleControl(&dev, &setup, NULL, 0, buf, sizeof(buf), &inLen) == 0);
        assert(inLen == 3);
        assert(((uint32_t)buf[0] | ((uint32_t)buf[1] << 8) | ((uint32_t)buf[2] << 16)) == 48000u);

        assert(Uac1ParseSetup(setRaw, sizeof(setRaw), &setup) == 1);
        assert(Uac1HandleControl(&dev, &setup, rate32k, sizeof(rate32k), buf, sizeof(buf), &inLen) == 0);
        assert(dev.sampleRate == 32000u);
        assert(Uac1HandleControl(&dev, &setup, rate48k, sizeof(rate48k), buf, sizeof(buf), &inLen) == 0);
        assert(dev.sampleRate == 48000u);
    }

    memset(pcmBytes, 0, sizeof(pcmBytes));
    pcmBytes[0] = 0x34; pcmBytes[1] = 0x12; /* L = 0x1234 */
    pcmBytes[2] = 0x78; pcmBytes[3] = 0x56; /* R = 0x5678 */
    assert(Uac1WritePlaybackPcmBytes(&dev, pcmBytes, 4) == 4);
    assert(Uac1AvailableSamplePairs(&dev) == 1);
    assert(Uac1ReadPlaybackStereo(&dev, left, right, 4) == 1);
    assert(left[0] == 0x1234 && right[0] == 0x5678 && left[1] == 0);
}

static void TestAudioDspPipeline(void)
{
    AudioDspState dsp;
    int16_t inL[AUDIO_DSP_IN_CHUNK_SAMPLES];
    int16_t inR[AUDIO_DSP_IN_CHUNK_SAMPLES];
    int16_t outL[AUDIO_DSP_OUT_CHUNK_SAMPLES];
    int16_t outR[AUDIO_DSP_OUT_CHUNK_SAMPLES];
    size_t i;
    double rawRms = 0.0;
    double highRms = 0.0;

    AudioDspInit(&dsp);

    /* Measure 10 kHz tone gain: Increased Highs should noticeably lift 10 kHz over Raw. */
    for (i = 0; i < AUDIO_DSP_IN_CHUNK_SAMPLES; ++i) {
        double t = (double)i / 48000.0;
        int16_t s = (int16_t)(8000.0 * sin(2.0 * 3.14159265358979323846 * 10000.0 * t));
        inL[i] = s;
        inR[i] = s;
    }

    assert(AudioDspProcess48kTo32k(
        &dsp, inL, inR, AUDIO_DSP_IN_CHUNK_SAMPLES, outL, outR, AUDIO_DSP_EQ_RAW) == AUDIO_DSP_OUT_CHUNK_SAMPLES);
    for (i = 128; i < AUDIO_DSP_OUT_CHUNK_SAMPLES; ++i) {
        rawRms += (double)outL[i] * (double)outL[i];
    }

    AudioDspReset(&dsp);
    assert(AudioDspProcess48kTo32k(
        &dsp, inL, inR, AUDIO_DSP_IN_CHUNK_SAMPLES, outL, outR, AUDIO_DSP_EQ_INCREASED_HIGHS) == AUDIO_DSP_OUT_CHUNK_SAMPLES);
    for (i = 128; i < AUDIO_DSP_OUT_CHUNK_SAMPLES; ++i) {
        highRms += (double)outL[i] * (double)outL[i];
    }

    assert(rawRms > 1000.0);
    assert(highRms > rawRms * 1.8); /* > +2.5 dB real power boost at 10 kHz */
}

int main(void)
{
    TestDescriptorSize();
    TestCrc32Seeds();
    TestBtInput0x11Translation();
    TestBtBasic0x01Fallback();
    TestBtCalib0x05ToUsb0x02();
    TestUsbOutput0x05ToBt0x11();
    TestSbcAndBtAudioReports();
    TestUac1DeviceAndRing();
    TestAudioDspPipeline();

    printf("All DS4 protocol unit tests passed!\n");
    return 0;
}
