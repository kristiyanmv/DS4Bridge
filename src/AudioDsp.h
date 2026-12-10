#ifndef DS4BRIDGE_AUDIO_DSP_H
#define DS4BRIDGE_AUDIO_DSP_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AUDIO_DSP_IN_CHUNK_SAMPLES   768u /* 16 ms @ 48 kHz */
#define AUDIO_DSP_OUT_CHUNK_SAMPLES  512u /* 16 ms @ 32 kHz */
#define AUDIO_DSP_OVERLAP_TAPS       48u

typedef enum AudioDspEqPreset {
    AUDIO_DSP_EQ_RAW = 0,
    AUDIO_DSP_EQ_INCREASED_HIGHS = 1
} AudioDspEqPreset;

typedef struct AudioDspState {
    double overlapL[AUDIO_DSP_OVERLAP_TAPS];
    double overlapR[AUDIO_DSP_OVERLAP_TAPS];
    double workL[AUDIO_DSP_OVERLAP_TAPS + AUDIO_DSP_IN_CHUNK_SAMPLES];
    double workR[AUDIO_DSP_OVERLAP_TAPS + AUDIO_DSP_IN_CHUNK_SAMPLES];

    double firPhase0[49];
    double firPhase1[48];

    /* Biquad high-shelf EQ coefficients (fs = 48 kHz and 32 kHz fallback) */
    double eqB0;
    double eqB1;
    double eqB2;
    double eqA1;
    double eqA2;

    double eq32B0;
    double eq32B1;
    double eq32B2;
    double eq32A1;
    double eq32A2;

    /* Per-channel biquad DF2-transposed state */
    double eqZ1[2];
    double eqZ2[2];

    int initialized;
} AudioDspState;

/* Initializes 48 kHz -> 32 kHz Kaiser polyphase FIR and high-shelf EQ filter coefficients. */
void AudioDspInit(AudioDspState* dsp);

/* Resets filter history and EQ delay elements cleanly on stream start or discontinuity. */
void AudioDspReset(AudioDspState* dsp);

/* Clears only EQ biquad state when toggling EQ presets. */
void AudioDspResetEqState(AudioDspState* dsp);

/*
 * Applies selected EQ preset at 48 kHz and downsamples inCount48k (multiple of 3,
 * max AUDIO_DSP_IN_CHUNK_SAMPLES) stereo pairs cleanly to out32k ((inCount48k * 2) / 3).
 * Returns number of 32 kHz output sample pairs written.
 */
size_t AudioDspProcess48kTo32k(
    AudioDspState* dsp,
    const int16_t* inL48,
    const int16_t* inR48,
    size_t inCount48k,
    int16_t* outL32,
    int16_t* outR32,
    AudioDspEqPreset eqPreset);

/* Applies selected EQ preset directly to 32 kHz stereo PCM (pass-through when Raw). */
void AudioDspProcess32k(
    AudioDspState* dsp,
    const int16_t* inL32,
    const int16_t* inR32,
    size_t count32k,
    int16_t* outL32,
    int16_t* outR32,
    AudioDspEqPreset eqPreset);

#ifdef __cplusplus
}
#endif

#endif /* DS4BRIDGE_AUDIO_DSP_H */
