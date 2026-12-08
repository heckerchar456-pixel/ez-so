// dse4_ddb.h — VOCALOID .ddb/.ddi parser (confirmed MIKU_V4X_EVEC format)
// PHDC→SNDV→DDB chain, 4 pitch registers, frame selection by f0
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define DDB_BINS        350
#define DDB_MAX_REGS    4       // pitch registers per phoneme (from PHDC header)
#define DDB_FRAME_BYTES 11456   // FRM2 block size

// one additive synthesis frame
typedef struct {
    float freq [DDB_BINS];   // partial frequencies Hz
    float amp  [DDB_BINS];   // linear amplitude (converted from dBFS)
    float phase[DDB_BINS];   // initial phase radians
    int   count;             // non-zero partials
    float f0;                // fundamental Hz
} DDBFrame;

// one phoneme with 4 pitch registers, each containing N frames
typedef struct {
    char      sym[32];                   // standard symbol ("a","i","u"...)
    char      vcSym[32];                 // original Vocaloid symbol ("M","J"...)
    DDBFrame* reg[DDB_MAX_REGS];         // frames per register (may be NULL)
    int       regCount[DDB_MAX_REGS];    // frame count per register
} DDBPhoneme;

// full bank
typedef struct {
    DDBPhoneme* phonemes;
    int         phonemeCount;
    int         phonemeCapacity;
    uint32_t    sampleRate;
    float       globalF0;
} DDBVoiceBank;

// pick best frame for given MIDI note; returns NULL if not found
DDBFrame*   ddb_pick_frame(DDBPhoneme* ph, int midiNote, float targetHzHint);
// interpolate two frames for smooth pitch glide (t=0 → a, t=1 → b)
void        ddb_interp_frames(const DDBFrame* a, const DDBFrame* b, float t, DDBFrame* out);

DDBVoiceBank* ddb_load(const char* ddbPath, const char* ddiPath);
DDBPhoneme*   ddb_find_phoneme(DDBVoiceBank* bank, const char* sym);
void          ddb_free(DDBVoiceBank* bank);

#ifdef __cplusplus
}
#endif
