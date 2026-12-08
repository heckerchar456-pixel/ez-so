// dse4_ddi.h — VOCALOID .ddi phoneme index parser (best-effort)
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char  sym[32];       // phoneme symbol e.g. "a", "k", "sh"
    float f1, f2, f3;   // formant frequencies Hz
    float noiseRatio;    // 0=voiced 1=unvoiced
    bool  voiced;
    float duration;      // natural duration seconds
} DDIPhoneme;

typedef struct {
    DDIPhoneme* phonemes;
    int         phonemeCount;
    int         sampleRate;
    char        version[32];
    char        language[16];
} DDIVoiceBank;

DDIVoiceBank* ddi_load(const char* path);
DDIPhoneme*   ddi_find_phoneme(DDIVoiceBank* bank, const char* sym);
void          ddi_free(DDIVoiceBank* bank);

#ifdef __cplusplus
}
#endif
