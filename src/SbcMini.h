#ifndef DS4BRIDGE_SBC_MINI_H
#define DS4BRIDGE_SBC_MINI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SBC_MINI_SAMPLE_RATE       32000
#define SBC_MINI_CHANNELS          2
#define SBC_MINI_SUBBANDS          8
#define SBC_MINI_BLOCKS            16
#define SBC_MINI_BITPOOL           50
#define SBC_MINI_SAMPLES_PER_FRAME (SBC_MINI_SUBBANDS * SBC_MINI_BLOCKS) /* 128 */
#define SBC_MINI_HISTORY_LEN       80
#define SBC_MINI_FRAME_SIZE        113

typedef struct SbcMiniEncoder {
    double history[SBC_MINI_CHANNELS][SBC_MINI_HISTORY_LEN];
    double subbandSamples[SBC_MINI_CHANNELS][SBC_MINI_SAMPLES_PER_FRAME];
    double analysisMatrix[SBC_MINI_SUBBANDS][SBC_MINI_HISTORY_LEN];
    int scaleFactors[SBC_MINI_CHANNELS][SBC_MINI_SUBBANDS];
    int allocatedBits[SBC_MINI_CHANNELS][SBC_MINI_SUBBANDS];
    uint8_t joined[SBC_MINI_SUBBANDS];
    int initialized;
} SbcMiniEncoder;

/* Initializes encoder state and 8-subband analysis filter matrix (32 kHz, Joint Stereo, Bitpool 48). */
void SbcMiniInit(SbcMiniEncoder* enc);

/* Resets filter history without recomputing the analysis matrix. */
void SbcMiniReset(SbcMiniEncoder* enc);

/* Encodes 128 stereo PCM16 samples (left, right) into a 109-byte SBC frame. Returns 1 on success. */
int SbcMiniEncodeFrame(
    SbcMiniEncoder* enc,
    const int16_t* leftPcm,
    const int16_t* rightPcm,
    uint8_t* outFrame109,
    size_t outCap);

/* Encodes 128 mono PCM16 samples duplicated to both channels into a 109-byte SBC frame. */
int SbcMiniEncodeMonoFrame(
    SbcMiniEncoder* enc,
    const int16_t* monoPcm,
    uint8_t* outFrame109,
    size_t outCap);

#ifdef __cplusplus
}
#endif

#endif /* DS4BRIDGE_SBC_MINI_H */
