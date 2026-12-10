#include "AudioDsp.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* Zeroth-order modified Bessel function I0(x) for Kaiser window generation. */
static double BesselI0(double x) {
    double sum = 1.0;
    double term = 1.0;
    double y = 0.25 * x * x;
    int k;
    for (k = 1; k <= 25; ++k) {
        term *= y / ((double)k * (double)k);
        sum += term;
        if (term < 1e-14 * sum) {
            break;
        }
    }
    return sum;
}

static void BuildKaiserSincTaps(double* dst, int len, double center, double fcNorm, double beta) {
    double denom = BesselI0(beta);
    double sum = 0.0;
    int i;
    double halfSpan = 0.5 * (double)(len - 1);

    for (i = 0; i < len; ++i) {
        double u = (double)i - center;
        double sinc;
        double rel = ((double)i - center) / halfSpan;
        double arg = 1.0 - rel * rel;
        double win = (arg > 0.0) ? (BesselI0(beta * sqrt(arg)) / denom) : 0.0;

        if (fabs(u) < 1e-9) {
            sinc = 2.0 * fcNorm;
        } else {
            double x = 2.0 * M_PI * fcNorm * u;
            sinc = sin(x) / (M_PI * u);
        }
        dst[i] = sinc * win;
        sum += dst[i];
    }

    if (fabs(sum) > 1e-12) {
        for (i = 0; i < len; ++i) {
            dst[i] /= sum;
        }
    }
}

static void InitHighShelfEq(
    double fs,
    double* outB0,
    double* outB1,
    double* outB2,
    double* outA1,
    double* outA2)
{
    /*
     * RBJ Audio EQ Cookbook High-Shelf:
     * fc = 3200 Hz, gain = +5.5 dB, slope S = 0.85,
     * paired with -1.0 dB headroom trim (~0.891x) so bright full-scale peaks stay clean.
     */
    const double fc = 3200.0;
    const double gainDb = 5.5;
    const double trimGain = 0.891250938; /* 10^(-1/20) */
    const double A = pow(10.0, gainDb / 40.0);
    const double w0 = 2.0 * M_PI * fc / fs;
    const double cw0 = cos(w0);
    const double sw0 = sin(w0);
    const double S = 0.85;
    const double alpha = 0.5 * sw0 * sqrt((A + 1.0 / A) * (1.0 / S - 1.0) + 2.0);
    const double twoSqrtAAlpha = 2.0 * sqrt(A) * alpha;

    double b0 = A * ((A + 1.0) + (A - 1.0) * cw0 + twoSqrtAAlpha);
    double b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cw0);
    double b2 = A * ((A + 1.0) + (A - 1.0) * cw0 - twoSqrtAAlpha);
    double a0 = (A + 1.0) - (A - 1.0) * cw0 + twoSqrtAAlpha;
    double a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cw0);
    double a2 = (A + 1.0) - (A - 1.0) * cw0 - twoSqrtAAlpha;

    *outB0 = (b0 / a0) * trimGain;
    *outB1 = (b1 / a0) * trimGain;
    *outB2 = (b2 / a0) * trimGain;
    *outA1 = a1 / a0;
    *outA2 = a2 / a0;
}

static int16_t ClampSample(double v) {
    if (v >= 32767.0) {
        return 32767;
    }
    if (v <= -32768.0) {
        return -32768;
    }
    return (int16_t)((v >= 0.0) ? (v + 0.5) : (v - 0.5));
}

void AudioDspInit(AudioDspState* dsp) {
    if (!dsp) {
        return;
    }
    memset(dsp, 0, sizeof(*dsp));
    /* Cutoff at 14.8 kHz / 48 kHz = 0.30833 -> preserves crisp treble up to ~14.5 kHz while killing >16 kHz alias. */
    BuildKaiserSincTaps(dsp->firPhase0, 49, 24.0, 14800.0 / 48000.0, 7.0);
    BuildKaiserSincTaps(dsp->firPhase1, 48, 23.5, 14800.0 / 48000.0, 7.0);
    InitHighShelfEq(48000.0, &dsp->eqB0, &dsp->eqB1, &dsp->eqB2, &dsp->eqA1, &dsp->eqA2);
    InitHighShelfEq(32000.0, &dsp->eq32B0, &dsp->eq32B1, &dsp->eq32B2, &dsp->eq32A1, &dsp->eq32A2);
    dsp->initialized = 1;
}

void AudioDspResetEqState(AudioDspState* dsp) {
    if (!dsp) {
        return;
    }
    dsp->eqZ1[0] = 0.0;
    dsp->eqZ1[1] = 0.0;
    dsp->eqZ2[0] = 0.0;
    dsp->eqZ2[1] = 0.0;
}

void AudioDspReset(AudioDspState* dsp) {
    if (!dsp) {
        return;
    }
    if (!dsp->initialized) {
        AudioDspInit(dsp);
        return;
    }
    memset(dsp->overlapL, 0, sizeof(dsp->overlapL));
    memset(dsp->overlapR, 0, sizeof(dsp->overlapR));
    memset(dsp->workL, 0, sizeof(dsp->workL));
    memset(dsp->workR, 0, sizeof(dsp->workR));
    AudioDspResetEqState(dsp);
}

size_t AudioDspProcess48kTo32k(
    AudioDspState* dsp,
    const int16_t* inL48,
    const int16_t* inR48,
    size_t inCount48k,
    int16_t* outL32,
    int16_t* outR32,
    AudioDspEqPreset eqPreset)
{
    size_t triplets;
    size_t i;
    size_t k;
    size_t outIdx = 0;

    if (!dsp || !inL48 || !inR48 || !outL32 || !outR32) {
        return 0;
    }
    if (inCount48k == 0 || inCount48k > AUDIO_DSP_IN_CHUNK_SAMPLES || (inCount48k % 3u) != 0u) {
        return 0;
    }
    if (!dsp->initialized) {
        AudioDspInit(dsp);
    }

    memcpy(dsp->workL, dsp->overlapL, AUDIO_DSP_OVERLAP_TAPS * sizeof(double));
    memcpy(dsp->workR, dsp->overlapR, AUDIO_DSP_OVERLAP_TAPS * sizeof(double));

    if (eqPreset == AUDIO_DSP_EQ_INCREASED_HIGHS) {
        const double b0 = dsp->eqB0;
        const double b1 = dsp->eqB1;
        const double b2 = dsp->eqB2;
        const double a1 = dsp->eqA1;
        const double a2 = dsp->eqA2;
        double z1L = dsp->eqZ1[0];
        double z2L = dsp->eqZ2[0];
        double z1R = dsp->eqZ1[1];
        double z2R = dsp->eqZ2[1];

        for (i = 0; i < inCount48k; ++i) {
            double xl = (double)inL48[i];
            double yl = b0 * xl + z1L;
            double xr = (double)inR48[i];
            double yr = b0 * xr + z1R;

            z1L = b1 * xl - a1 * yl + z2L;
            z2L = b2 * xl - a2 * yl;
            z1R = b1 * xr - a1 * yr + z2R;
            z2R = b2 * xr - a2 * yr;

            dsp->workL[AUDIO_DSP_OVERLAP_TAPS + i] = yl;
            dsp->workR[AUDIO_DSP_OVERLAP_TAPS + i] = yr;
        }
        dsp->eqZ1[0] = z1L;
        dsp->eqZ2[0] = z2L;
        dsp->eqZ1[1] = z1R;
        dsp->eqZ2[1] = z2R;
    } else {
        for (i = 0; i < inCount48k; ++i) {
            dsp->workL[AUDIO_DSP_OVERLAP_TAPS + i] = (double)inL48[i];
            dsp->workR[AUDIO_DSP_OVERLAP_TAPS + i] = (double)inR48[i];
        }
    }

    triplets = inCount48k / 3u;
    for (k = 0; k < triplets; ++k) {
        size_t base0 = k * 3u;
        size_t base1 = base0 + 2u;
        double sumL0 = 0.0;
        double sumR0 = 0.0;
        double sumL1 = 0.0;
        double sumR1 = 0.0;
        size_t t;

        for (t = 0; t < 49u; ++t) {
            double c = dsp->firPhase0[t];
            sumL0 += c * dsp->workL[base0 + t];
            sumR0 += c * dsp->workR[base0 + t];
        }
        for (t = 0; t < 48u; ++t) {
            double c = dsp->firPhase1[t];
            sumL1 += c * dsp->workL[base1 + t];
            sumR1 += c * dsp->workR[base1 + t];
        }

        outL32[outIdx] = ClampSample(sumL0);
        outR32[outIdx] = ClampSample(sumR0);
        outL32[outIdx + 1u] = ClampSample(sumL1);
        outR32[outIdx + 1u] = ClampSample(sumR1);
        outIdx += 2u;
    }

    memcpy(dsp->overlapL, dsp->workL + inCount48k, AUDIO_DSP_OVERLAP_TAPS * sizeof(double));
    memcpy(dsp->overlapR, dsp->workR + inCount48k, AUDIO_DSP_OVERLAP_TAPS * sizeof(double));

    return outIdx;
}

void AudioDspProcess32k(
    AudioDspState* dsp,
    const int16_t* inL32,
    const int16_t* inR32,
    size_t count32k,
    int16_t* outL32,
    int16_t* outR32,
    AudioDspEqPreset eqPreset)
{
    size_t i;
    if (!dsp || !inL32 || !inR32 || !outL32 || !outR32 || count32k == 0u) {
        return;
    }
    if (!dsp->initialized) {
        AudioDspInit(dsp);
    }

    if (eqPreset != AUDIO_DSP_EQ_INCREASED_HIGHS) {
        memcpy(outL32, inL32, count32k * sizeof(int16_t));
        memcpy(outR32, inR32, count32k * sizeof(int16_t));
        return;
    }

    {
        const double b0 = dsp->eq32B0;
        const double b1 = dsp->eq32B1;
        const double b2 = dsp->eq32B2;
        const double a1 = dsp->eq32A1;
        const double a2 = dsp->eq32A2;
        double z1L = dsp->eqZ1[0];
        double z2L = dsp->eqZ2[0];
        double z1R = dsp->eqZ1[1];
        double z2R = dsp->eqZ2[1];

        for (i = 0; i < count32k; ++i) {
            double xl = (double)inL32[i];
            double yl = b0 * xl + z1L;
            double xr = (double)inR32[i];
            double yr = b0 * xr + z1R;

            z1L = b1 * xl - a1 * yl + z2L;
            z2L = b2 * xl - a2 * yl;
            z1R = b1 * xr - a1 * yr + z2R;
            z2R = b2 * xr - a2 * yr;

            outL32[i] = ClampSample(yl);
            outR32[i] = ClampSample(yr);
        }
        dsp->eqZ1[0] = z1L;
        dsp->eqZ2[0] = z2L;
        dsp->eqZ1[1] = z1R;
        dsp->eqZ2[1] = z2R;
    }
}
