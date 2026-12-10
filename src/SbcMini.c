#include "SbcMini.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* Bluetooth A2DP Specification SBC Appendix B, 8-subband prototype filter window. */
static const double kSbcProto8[SBC_MINI_HISTORY_LEN] = {
     0.00000000E+00,  1.56575398E-04,  3.43256425E-04,  5.54620202E-04,
     8.23919506E-04,  1.13992507E-03,  1.47640169E-03,  1.78371725E-03,
     2.01182542E-03,  2.10371989E-03,  1.99454554E-03,  1.61656283E-03,
     9.02154502E-04, -1.78805361E-04, -1.64973098E-03, -3.49717454E-03,
     5.65949473E-03,  8.02941163E-03,  1.04584443E-02,  1.27472335E-02,
     1.46525263E-02,  1.59045603E-02,  1.62208471E-02,  1.53184106E-02,
     1.29371806E-02,  8.85757540E-03,  2.92408442E-03, -4.91578024E-03,
    -1.46404076E-02, -2.61098752E-02, -3.90751381E-02, -5.31873032E-02,
     6.79989431E-02,  8.29847578E-02,  9.75753918E-02,  1.11196689E-01,
     1.23264548E-01,  1.33264415E-01,  1.40753505E-01,  1.45389847E-01,
     1.46955068E-01,  1.45389847E-01,  1.40753505E-01,  1.33264415E-01,
     1.23264548E-01,  1.11196689E-01,  9.75753918E-02,  8.29847578E-02,
    -6.79989431E-02, -5.31873032E-02, -3.90751381E-02, -2.61098752E-02,
    -1.46404076E-02, -4.91578024E-03,  2.92408442E-03,  8.85757540E-03,
     1.29371806E-02,  1.53184106E-02,  1.62208471E-02,  1.59045603E-02,
     1.46525263E-02,  1.27472335E-02,  1.04584443E-02,  8.02941163E-03,
    -5.65949473E-03, -3.49717454E-03, -1.64973098E-03, -1.78805361E-04,
     9.02154502E-04,  1.61656283E-03,  1.99454554E-03,  2.10371989E-03,
     2.01182542E-03,  1.78371725E-03,  1.47640169E-03,  1.13992507E-03,
     8.23919506E-04,  5.54620202E-04,  3.43256425E-04,  1.56575398E-04
};

static int ComputeScaleFactor(double maxMag) {
    int factor = 0;
    while (factor < 15 && (double)(1u << (factor + 1)) <= maxMag) {
        ++factor;
    }
    return factor;
}

static void PutBitsMsb(uint8_t* buf, size_t bufLen, size_t* bitPos, uint32_t value, int count) {
    int i;
    for (i = count - 1; i >= 0; --i) {
        size_t pos = *bitPos;
        size_t byteIdx = pos >> 3;
        int bitIdx = 7 - (int)(pos & 7u);
        if (byteIdx >= bufLen) {
            return;
        }
        if ((value >> i) & 1u) {
            buf[byteIdx] |= (uint8_t)(1u << bitIdx);
        }
        *bitPos = pos + 1u;
    }
}

static uint8_t SbcCrc8Update(uint8_t crc, uint8_t value) {
    int shift;
    for (shift = 7; shift >= 0; --shift) {
        uint8_t highBit = (uint8_t)(((value >> shift) & 1u) ^ (crc >> 7));
        crc = (uint8_t)(crc << 1);
        if (highBit) {
            crc ^= 0x1Du;
        }
    }
    return crc;
}

static uint8_t SbcCalculateCrc8(const uint8_t* frame) {
    size_t i;
    uint8_t crc = 0x0Fu;
    crc = SbcCrc8Update(crc, frame[1]);
    crc = SbcCrc8Update(crc, frame[2]);
    for (i = 4; i <= 12; ++i) {
        crc = SbcCrc8Update(crc, frame[i]);
    }
    return crc;
}

void SbcMiniInit(SbcMiniEncoder* enc) {
    int band;
    int tap;
    if (!enc) {
        return;
    }
    memset(enc, 0, sizeof(*enc));
    for (band = 0; band < SBC_MINI_SUBBANDS; ++band) {
        for (tap = 0; tap < SBC_MINI_HISTORY_LEN; ++tap) {
            double sign = (((tap / 16) & 1) == 0) ? 1.0 : -1.0;
            double proto = kSbcProto8[tap] * sign;
            enc->analysisMatrix[band][tap] = proto * cos(
                ((double)band + 0.5) * ((double)tap - 4.0) * M_PI / (double)SBC_MINI_SUBBANDS);
        }
    }
    enc->initialized = 1;
}

void SbcMiniReset(SbcMiniEncoder* enc) {
    if (!enc) {
        return;
    }
    if (!enc->initialized) {
        SbcMiniInit(enc);
        return;
    }
    memset(enc->history, 0, sizeof(enc->history));
    memset(enc->subbandSamples, 0, sizeof(enc->subbandSamples));
}

static void AnalyzeChannel(SbcMiniEncoder* enc, int ch, const int16_t* pcm) {
    int block;
    double* hist = enc->history[ch];
    double* samples = enc->subbandSamples[ch];

    for (block = 0; block < SBC_MINI_BLOCKS; ++block) {
        int off = block * SBC_MINI_SUBBANDS;
        int s;
        int band;

        memmove(hist + SBC_MINI_SUBBANDS, hist,
            (SBC_MINI_HISTORY_LEN - SBC_MINI_SUBBANDS) * sizeof(double));
        for (s = 0; s < SBC_MINI_SUBBANDS; ++s) {
            hist[SBC_MINI_SUBBANDS - 1 - s] = (double)pcm[off + s];
        }

        for (band = 0; band < SBC_MINI_SUBBANDS; ++band) {
            double acc = 0.0;
            int tap;
            const double* coeffs = enc->analysisMatrix[band];
            for (tap = 0; tap < SBC_MINI_HISTORY_LEN; ++tap) {
                acc += coeffs[tap] * hist[tap];
            }
            samples[off + band] = acc;
        }
    }
}

static void SelectJointStereoBands(SbcMiniEncoder* enc) {
    int band;
    for (band = 0; band < SBC_MINI_SUBBANDS - 1; ++band) {
        double maxL = 0.0;
        double maxR = 0.0;
        double maxSum = 0.0;
        double maxDiff = 0.0;
        int block;

        for (block = 0; block < SBC_MINI_BLOCKS; ++block) {
            int idx = block * SBC_MINI_SUBBANDS + band;
            double l = enc->subbandSamples[0][idx];
            double r = enc->subbandSamples[1][idx];
            double al = fabs(l);
            double ar = fabs(r);
            double as = fabs((l + r) * 0.5);
            double ad = fabs((l - r) * 0.5);
            if (al > maxL) maxL = al;
            if (ar > maxR) maxR = ar;
            if (as > maxSum) maxSum = as;
            if (ad > maxDiff) maxDiff = ad;
        }

        if (ComputeScaleFactor(maxSum) + ComputeScaleFactor(maxDiff) <
            ComputeScaleFactor(maxL) + ComputeScaleFactor(maxR)) {
            enc->joined[band] = 1u;
            for (block = 0; block < SBC_MINI_BLOCKS; ++block) {
                int idx = block * SBC_MINI_SUBBANDS + band;
                double l = enc->subbandSamples[0][idx];
                double r = enc->subbandSamples[1][idx];
                enc->subbandSamples[0][idx] = (l + r) * 0.5;
                enc->subbandSamples[1][idx] = (l - r) * 0.5;
            }
        } else {
            enc->joined[band] = 0u;
        }
    }
    enc->joined[SBC_MINI_SUBBANDS - 1] = 0u;
}

static void CalculateScaleFactors(SbcMiniEncoder* enc) {
    int ch;
    int band;
    for (ch = 0; ch < SBC_MINI_CHANNELS; ++ch) {
        for (band = 0; band < SBC_MINI_SUBBANDS; ++band) {
            double maxMag = 0.0;
            int block;
            for (block = 0; block < SBC_MINI_BLOCKS; ++block) {
                double a = fabs(enc->subbandSamples[ch][block * SBC_MINI_SUBBANDS + band]);
                if (a > maxMag) {
                    maxMag = a;
                }
            }
            enc->scaleFactors[ch][band] = ComputeScaleFactor(maxMag);
        }
    }
}

static void AllocateSnrBits(SbcMiniEncoder* enc) {
    int maxNeed = 0;
    int ch;
    int band;
    int bitCount = 0;
    int sliceCount = 0;
    int bitSlice;

    for (ch = 0; ch < SBC_MINI_CHANNELS; ++ch) {
        for (band = 0; band < SBC_MINI_SUBBANDS; ++band) {
            if (enc->scaleFactors[ch][band] > maxNeed) {
                maxNeed = enc->scaleFactors[ch][band];
            }
            enc->allocatedBits[ch][band] = 0;
        }
    }

    bitSlice = maxNeed + 1;
    do {
        --bitSlice;
        bitCount += sliceCount;
        sliceCount = 0;
        for (ch = 0; ch < SBC_MINI_CHANNELS; ++ch) {
            for (band = 0; band < SBC_MINI_SUBBANDS; ++band) {
                int need = enc->scaleFactors[ch][band];
                if (need > bitSlice + 1 && need < bitSlice + 16) {
                    ++sliceCount;
                } else if (need == bitSlice + 1) {
                    sliceCount += 2;
                }
            }
        }
    } while (bitCount + sliceCount < SBC_MINI_BITPOOL);

    if (bitCount + sliceCount == SBC_MINI_BITPOOL) {
        bitCount += sliceCount;
        --bitSlice;
    }

    for (ch = 0; ch < SBC_MINI_CHANNELS; ++ch) {
        for (band = 0; band < SBC_MINI_SUBBANDS; ++band) {
            int need = enc->scaleFactors[ch][band];
            if (need < bitSlice + 2) {
                enc->allocatedBits[ch][band] = 0;
            } else {
                int b = need - bitSlice;
                enc->allocatedBits[ch][band] = (b > 16) ? 16 : b;
            }
        }
    }

    ch = 0;
    band = 0;
    while (bitCount < SBC_MINI_BITPOOL && band < SBC_MINI_SUBBANDS) {
        int bits = enc->allocatedBits[ch][band];
        if (bits >= 2 && bits < 16) {
            ++enc->allocatedBits[ch][band];
            ++bitCount;
        } else if (enc->scaleFactors[ch][band] == bitSlice + 1 && bitCount + 1 < SBC_MINI_BITPOOL) {
            enc->allocatedBits[ch][band] = 2;
            bitCount += 2;
        }
        if (++ch == SBC_MINI_CHANNELS) {
            ch = 0;
            ++band;
        }
    }

    ch = 0;
    band = 0;
    while (bitCount < SBC_MINI_BITPOOL && band < SBC_MINI_SUBBANDS) {
        if (enc->allocatedBits[ch][band] < 16) {
            ++enc->allocatedBits[ch][band];
            ++bitCount;
        }
        if (++ch == SBC_MINI_CHANNELS) {
            ch = 0;
            ++band;
        }
    }
}

int SbcMiniEncodeFrame(
    SbcMiniEncoder* enc,
    const int16_t* leftPcm,
    const int16_t* rightPcm,
    uint8_t* outFrame109,
    size_t outCap)
{
    size_t bitPos = 0;
    int band;
    int ch;
    int block;

    if (!enc || !leftPcm || !rightPcm || !outFrame109 || outCap < SBC_MINI_FRAME_SIZE) {
        return 0;
    }
    if (!enc->initialized) {
        SbcMiniInit(enc);
    }

    AnalyzeChannel(enc, 0, leftPcm);
    AnalyzeChannel(enc, 1, rightPcm);
    SelectJointStereoBands(enc);
    CalculateScaleFactors(enc);
    AllocateSnrBits(enc);

    memset(outFrame109, 0, SBC_MINI_FRAME_SIZE);
    /* 0x7F = 32 kHz (01) | 16 blocks (11) | Joint Stereo (11) | SNR (1) | 8 subbands (1) */
    PutBitsMsb(outFrame109, SBC_MINI_FRAME_SIZE, &bitPos, 0x9Cu, 8);
    PutBitsMsb(outFrame109, SBC_MINI_FRAME_SIZE, &bitPos, 0x7Fu, 8);
    PutBitsMsb(outFrame109, SBC_MINI_FRAME_SIZE, &bitPos, (uint32_t)SBC_MINI_BITPOOL, 8);
    PutBitsMsb(outFrame109, SBC_MINI_FRAME_SIZE, &bitPos, 0u, 8);

    for (band = 0; band < SBC_MINI_SUBBANDS - 1; ++band) {
        PutBitsMsb(outFrame109, SBC_MINI_FRAME_SIZE, &bitPos, enc->joined[band] ? 1u : 0u, 1);
    }
    PutBitsMsb(outFrame109, SBC_MINI_FRAME_SIZE, &bitPos, 0u, 1);

    for (ch = 0; ch < SBC_MINI_CHANNELS; ++ch) {
        for (band = 0; band < SBC_MINI_SUBBANDS; ++band) {
            PutBitsMsb(outFrame109, SBC_MINI_FRAME_SIZE, &bitPos, (uint32_t)enc->scaleFactors[ch][band], 4);
        }
    }

    for (block = 0; block < SBC_MINI_BLOCKS; ++block) {
        for (ch = 0; ch < SBC_MINI_CHANNELS; ++ch) {
            for (band = 0; band < SBC_MINI_SUBBANDS; ++band) {
                int bits = enc->allocatedBits[ch][band];
                uint32_t levels;
                double limit;
                double normalized;
                long q;
                if (bits == 0) {
                    continue;
                }
                levels = (1u << bits) - 1u;
                limit = (double)(1u << (enc->scaleFactors[ch][band] + 1));
                normalized = enc->subbandSamples[ch][block * SBC_MINI_SUBBANDS + band] / limit;
                q = (long)((normalized + 1.0) * (double)levels * 0.5);
                if (q < 0) q = 0;
                if ((uint32_t)q >= levels) q = (long)(levels - 1u);
                PutBitsMsb(outFrame109, SBC_MINI_FRAME_SIZE, &bitPos, (uint32_t)q, bits);
            }
        }
    }

    outFrame109[3] = SbcCalculateCrc8(outFrame109);
    return 1;
}

int SbcMiniEncodeMonoFrame(
    SbcMiniEncoder* enc,
    const int16_t* monoPcm,
    uint8_t* outFrame109,
    size_t outCap)
{
    return SbcMiniEncodeFrame(enc, monoPcm, monoPcm, outFrame109, outCap);
}
