// dse4_synth.h — Klatt-style vocal tract synthesizer
// Source: LF glottal pulse model + 5-formant cascade + frication
// Reference: Klatt (1980), Liljencrants-Fant (1985)
#pragma once
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

// ── formant descriptor ────────────────────────────────────────────────────────
typedef struct {
    float freq;   // Hz
    float bw;     // bandwidth Hz
    float amp;    // gain 0.0–1.0
} KlattFormant;

// ── phoneme synthesis target ──────────────────────────────────────────────────
typedef struct {
    // vocal tract (5 formants)
    KlattFormant f[5];
    // nasal formant + anti-formant (for nasals)
    KlattFormant fn;     // nasal formant ~250 Hz
    KlattFormant fan;    // anti-formant ~250 Hz
    int          hasNasal;
    // source model
    float        voiced;      // 0.0=unvoiced 1.0=fully voiced
    float        aspiration;  // breathiness 0.0–1.0
    float        frication;   // frication noise 0.0–1.0
    float        fricFreq;    // frication centre Hz
    float        fricBw;      // frication bandwidth Hz
    // LF glottal params
    float        Oq;    // open quotient 0.3–0.9
    float        am;    // asymmetry 0.5–2.0
    float        Qa;    // aspiration Q
    // natural duration
    float        durSec;
} KlattTarget;

// ── synthesizer state (per instance) ─────────────────────────────────────────
#define KLATT_NFORMANTS 5
typedef struct {
    // current targets (interpolated toward)
    KlattTarget  cur;
    KlattTarget  tgt;
    float        morphAlpha;   // 0→1 interpolation

    // formant filter states (biquad cascade x5)
    float        x1[KLATT_NFORMANTS], x2[KLATT_NFORMANTS];
    float        y1[KLATT_NFORMANTS], y2[KLATT_NFORMANTS];
    // nasal filter states
    float        nx1,nx2,ny1,ny2;
    float        anx1,anx2,any1,any2;
    // frication filter
    float        frx1,frx2,fry1,fry2;
    // LF glottal oscillator
    double       phase;        // 0.0–1.0
    double       phaseInc;
    // vibrato
    double       vibrPhase;
    float        vibrAmt;      // semitones
    float        vibrRate;     // Hz
    // envelope
    float        envVal;
    float        envTgt;
    // pitch
    float        pitchHz;
    int          sampleRate;
    // phoneme remaining samples
    int          remainSamples;
} KlattState;

void klatt_init(KlattState* s, int sampleRate);
void klatt_set_target(KlattState* s, const KlattTarget* tgt,
                      float pitchHz, int durationSamples, float velScale);
void klatt_process(KlattState* s, float* buf, int nSamples);

// phoneme → KlattTarget lookup (JPN/ENG/CHS/KOR/ESP)
const KlattTarget* klatt_phoneme(const char* sym, const char* lang);

#ifdef __cplusplus
}
#endif
