// dse4_synth.cpp — Klatt (1980) vocal tract + LF glottal pulse synthesizer
// for OpenLoid-Flame DSE4 Android port — step 2/3 fallback when DDB unavailable
// target: aarch64-linux-android33, NDK r26+
#include "dse4_synth.h"
#include <cstring>
#include <cmath>
#include <cstdlib>
#include <android/log.h>

#define LOG_TAG "DSE4_SYNTH"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)

// ── biquad resonator (Klatt formant filter) ───────────────────────────────────
static void bq_coeffs(float fc, float bw, int sr,
                       float& b0, float& b1, float& b2,
                       float& a1, float& a2) {
    // Klatt-style 2-pole resonator
    double C = -exp(-2.0 * M_PI * bw / sr);
    double B =  2.0 * exp(-M_PI * bw / sr) * cos(2.0 * M_PI * fc / sr);
    double A = 1.0 - B - C;
    b0=(float)A; b1=0; b2=0;
    a1=(float)B; a2=(float)(-C);
}

static void bq_anti_coeffs(float fc, float bw, int sr,
                             float& b0, float& b1, float& b2,
                             float& a1, float& a2) {
    // anti-resonator (zero pair for nasal anti-formant)
    double C = -exp(-2.0 * M_PI * bw / sr);
    double B =  2.0 * exp(-M_PI * bw / sr) * cos(2.0 * M_PI * fc / sr);
    double A = 1.0 / (1.0 - B - C);
    b0=(float)A; b1=(float)(-A*B); b2=(float)(-A*C);
    a1=0; a2=0;
}

static inline float bq_tick(float x, float b0, float b1, float b2,
                              float a1, float a2,
                              float& x1, float& x2, float& y1, float& y2) {
    float y = b0*x + b1*x1 + b2*x2 + a1*y1 + a2*y2;
    x2=x1; x1=x; y2=y1; y1=y;
    return y;
}

// ── LF glottal pulse model (Liljencrants-Fant 1985) ─────────────────────────
// phase ∈ [0,1), Oq=open quotient, am=speed asymmetry
// returns glottal flow derivative (source signal)
static float lf_pulse(double phase, float Oq, float am) {
    if (phase < (double)Oq) {
        // open phase: half-sine with asymmetry
        double t = phase / (double)Oq;
        // LF: g(t) = sin(π·t·am)^2 for rising, modified for natural shape
        double rise = M_PI * t;
        return (float)(sin(rise) * (1.0 - 0.5*cos(rise)));
    } else {
        // closed/return phase: exponential return
        double t = (phase - (double)Oq) / (1.0 - (double)Oq);
        return (float)(-(1.0 - t) * exp(-am * t * 6.0));
    }
}

// ── phoneme table ─────────────────────────────────────────────────────────────
// Values: Peterson & Barney (1952), Stevens (1998), Klatt (1980)
// F1-F5 Hz, Bw Hz. F4=3300, F5=3750 fixed (Klatt constants)
// voiced=1.0 fully voiced, aspiration/frication for unvoiced
#define V(f1,b1,f2,b2,f3,b3,asp,fric,oq,dur) \
    {{{f1,b1,1},{f2,b2,1},{f3,b3,1},{3300,250,0.5f},{3750,300,0.3f}},\
     {250,100,0.3f},{250,100,0},{0},1.f,asp,fric,0,0,oq,1.5f,dur}
#define UV(f1,b1,f2,b2,f3,b3,fric,ffc,fbw,dur) \
    {{{f1,b1,0.1f},{f2,b2,0.1f},{f3,b3,0.1f},{3300,250,0.1f},{3750,300,0.1f}},\
     {250,100,0},{250,100,0},{0},0.f,0.1f,fric,ffc,fbw,0.5f,1.5f,dur}
#define SV(f1,b1,f2,b2,f3,b3,v,asp,fric,ffc,fbw,dur) \
    {{{f1,b1,v},{f2,b2,v},{f3,b3,v},{3300,250,0.3f},{3750,300,0.2f}},\
     {250,100,0.2f},{250,100,0},{0},v,asp,fric,ffc,fbw,0.6f,1.5f,dur}

static const struct { const char* sym; const char* lang; KlattTarget t; }
kPhonemeTable[] = {
    // ── JPN/Universal vowels (Peterson-Barney values) ────────────────────────
    {"a",  "*",   V( 800, 80,1200,100,2500,120, 0.05f,0,0.65f, 0.10f)},
    {"i",  "*",   V( 300, 60,2200, 90,3200,120, 0.05f,0,0.70f, 0.08f)},
    {"u",  "*",   V( 350, 70, 800, 80,2500,120, 0.08f,0,0.65f, 0.08f)},
    {"e",  "*",   V( 600, 70,1800, 90,2600,120, 0.05f,0,0.65f, 0.09f)},
    {"o",  "*",   V( 500, 70, 900, 80,2600,120, 0.05f,0,0.65f, 0.09f)},
    // ── ENG vowels ───────────────────────────────────────────────────────────
    {"aa", "ENG", V( 800, 80,1200,100,2500,120, 0.05f,0,0.65f, 0.12f)},
    {"ae", "ENG", V( 700, 80,1700, 90,2600,120, 0.05f,0,0.65f, 0.11f)},
    {"ah", "ENG", V( 700, 80,1200,100,2500,120, 0.06f,0,0.65f, 0.09f)},
    {"ao", "ENG", V( 580, 80, 900, 80,2600,120, 0.05f,0,0.65f, 0.11f)},
    {"eh", "ENG", V( 600, 70,1800, 90,2600,120, 0.05f,0,0.65f, 0.09f)},
    {"er", "ENG", V( 490, 70,1350,100,1700,110, 0.08f,0,0.65f, 0.11f)},
    {"ih", "ENG", V( 400, 70,1900, 90,2550,120, 0.06f,0,0.65f, 0.08f)},
    {"iy", "ENG", V( 310, 60,2200, 90,2850,120, 0.05f,0,0.70f, 0.10f)},
    {"uh", "ENG", V( 520, 80,1000, 90,2500,120, 0.07f,0,0.65f, 0.08f)},
    {"uw", "ENG", V( 350, 70, 800, 80,2500,120, 0.08f,0,0.65f, 0.10f)},
    // ── JPN consonants ───────────────────────────────────────────────────────
    // nasals
    {"n",  "*",   {{{250,100,0.8f},{1000,150,0.3f},{2200,200,0.2f},{3300,250,0.1f},{3750,300,0.1f}},
                   {250,80,1.0f},{250,80,1.0f},{1},
                   0.9f,0.05f,0.0f,0,0,0.6f,1.5f,0.07f}},
    {"N",  "*",   {{{250,100,0.8f},{1000,150,0.3f},{2200,200,0.2f},{3300,250,0.1f},{3750,300,0.1f}},
                   {250,80,1.0f},{250,80,1.0f},{1},
                   0.9f,0.05f,0.0f,0,0,0.6f,1.5f,0.08f}},
    {"m",  "*",   {{{250,100,0.8f},{1000,150,0.3f},{2200,200,0.2f},{3300,250,0.1f},{3750,300,0.1f}},
                   {250,80,1.0f},{250,80,1.0f},{1},
                   0.9f,0.05f,0.0f,0,0,0.6f,1.5f,0.07f}},
    {"ng", "*",   {{{250,100,0.8f},{2200,200,0.2f},{2500,200,0.2f},{3300,250,0.1f},{3750,300,0.1f}},
                   {250,80,1.0f},{250,80,1.0f},{1},
                   0.9f,0.05f,0.0f,0,0,0.6f,1.5f,0.07f}},
    // approximants / liquids
    {"r",  "*",   V( 450,100,1200,100,1700,120, 0.10f,0,0.65f, 0.06f)},
    {"l",  "*",   V( 400, 90,1000,100,2600,120, 0.08f,0,0.65f, 0.06f)},
    {"w",  "*",   V( 350, 80, 850, 90,2200,120, 0.10f,0,0.65f, 0.05f)},
    {"y",  "*",   V( 300, 70,2100, 90,3200,120, 0.08f,0,0.68f, 0.05f)},
    // voiced fricatives / affricates
    {"z",  "*",   SV(300, 80,2000,100,2500,150, 0.5f,0.1f,0.7f,5500,900,0.07f)},
    {"v",  "*",   SV(250, 80,1100,100,2200,150, 0.6f,0.1f,0.6f,6500,1000,0.07f)},
    {"j",  "*",   SV(300, 80,2000,100,2500,150, 0.5f,0.1f,0.6f,3500,800,0.06f)},
    {"dh", "ENG", SV(250, 80,1700,100,2500,150, 0.5f,0.1f,0.6f,4500,700,0.06f)},
    {"zh", "*",   SV(300, 80,2000,100,2500,150, 0.5f,0.1f,0.6f,4500,900,0.07f)},
    // voiced stops (brief aspiration at onset)
    {"b",  "*",   SV(200, 80, 700,100,2500,150, 0.8f,0.1f,0.4f,200,100,0.04f)},
    {"d",  "*",   SV(200, 80, 700,100,2500,150, 0.8f,0.1f,0.4f,200,100,0.04f)},
    {"g",  "*",   SV(200, 80, 700,100,2500,150, 0.8f,0.1f,0.4f,200,100,0.04f)},
    // unvoiced fricatives
    {"s",  "*",   UV(1800,200,2500,300,4800,400, 0.95f,5500,900,  0.07f)},
    {"sh", "*",   UV(1800,200,2500,300,3800,400, 0.95f,3500,700,  0.07f)},
    {"f",  "*",   UV(1400,200,2000,300,3200,400, 0.90f,6500,1000, 0.07f)},
    {"h",  "*",   UV( 800,200,1200,200,2500,300, 0.70f,2000,800,  0.05f)},
    {"th", "ENG", UV(1400,200,2000,300,3200,400, 0.90f,4500,700,  0.07f)},
    {"x",  "*",   UV(1800,200,2500,300,3800,400, 0.90f,3500,700,  0.07f)},
    // unvoiced stops
    {"p",  "*",   UV( 800,200,1200,200,2500,300, 0.80f, 800,400,  0.03f)},
    {"t",  "*",   UV(1000,200,1800,200,2600,300, 0.80f,4000,500,  0.03f)},
    {"k",  "*",   UV( 800,200,1200,200,2500,300, 0.80f,2000,500,  0.03f)},
    // affricates
    {"ch", "*",   UV(1800,200,2500,300,3800,400, 0.90f,3500,700,  0.05f)},
    {"ts", "*",   UV(1800,200,2500,300,4800,400, 0.90f,5000,900,  0.05f)},
    // silence
    {"sil","*",   {{{0,80,0},{0,80,0},{0,80,0},{0,80,0},{0,80,0}},{0,0,0},{0,0,0},{0},0,0,0,0,0,0.5f,1.5f,0.05f}},
    {"pau","*",   {{{0,80,0},{0,80,0},{0,80,0},{0,80,0},{0,80,0}},{0,0,0},{0,0,0},{0},0,0,0,0,0,0.5f,1.5f,0.05f}},
    {"cl", "*",   {{{0,80,0},{0,80,0},{0,80,0},{0,80,0},{0,80,0}},{0,0,0},{0,0,0},{0},0,0,0,0,0,0.5f,1.5f,0.02f}},
    {"br", "*",   UV( 500,200, 800,200,1500,300, 0.30f,1500,600,  0.08f)},
};
static const int kTableCount = (int)(sizeof(kPhonemeTable)/sizeof(kPhonemeTable[0]));

// ── API ───────────────────────────────────────────────────────────────────────
const KlattTarget* klatt_phoneme(const char* sym, const char* lang) {
    // exact lang match first, then wildcard
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < kTableCount; i++) {
            if (strcmp(kPhonemeTable[i].sym, sym)) continue;
            if (pass == 0 && strcmp(kPhonemeTable[i].lang, lang) != 0) continue;
            if (pass == 1 && strcmp(kPhonemeTable[i].lang, "*")  != 0) continue;
            return &kPhonemeTable[i].t;
        }
    }
    // neutral fallback: mid-central vowel (schwa)
    return &kPhonemeTable[0].t;
}

void klatt_init(KlattState* s, int sampleRate) {
    memset(s, 0, sizeof(*s));
    s->sampleRate  = sampleRate;
    s->vibrRate    = 5.5f;
    s->vibrAmt     = 0.0f;
    s->morphAlpha  = 1.0f;
    s->envTgt      = 0.0f;
}

void klatt_set_target(KlattState* s, const KlattTarget* tgt,
                      float pitchHz, int durSamples, float velScale) {
    s->tgt           = *tgt;
    s->phaseInc      = pitchHz / s->sampleRate;
    s->pitchHz       = pitchHz;
    s->morphAlpha    = 0.0f;
    s->envTgt        = velScale * 0.85f;
    s->remainSamples = durSamples;
    s->vibrAmt       = tgt->aspiration * 0.4f;
}

void klatt_process(KlattState* s, float* buf, int nSamples) {
    int sr = s->sampleRate;

    // precompute biquad coefficients for all 5 formants (interpolated target)
    float b0[5],b1[5],b2[5],a1[5],a2[5];
    for (int fi = 0; fi < KLATT_NFORMANTS; fi++) {
        // interpolate current → target
        float alpha = s->morphAlpha < 1.f ? s->morphAlpha : 1.f;
        float freq = s->cur.f[fi].freq*(1.f-alpha) + s->tgt.f[fi].freq*alpha;
        float bw   = s->cur.f[fi].bw  *(1.f-alpha) + s->tgt.f[fi].bw  *alpha;
        if (freq < 1.f) freq = 1.f;
        if (bw   < 1.f) bw   = 1.f;
        bq_coeffs(freq, bw, sr, b0[fi],b1[fi],b2[fi],a1[fi],a2[fi]);
    }
    // nasal resonator + anti-resonator
    float nb0,nb1,nb2,na1,na2;
    float ab0,ab1,ab2,aa1,aa2;
    float alpha = s->morphAlpha < 1.f ? s->morphAlpha : 1.f;
    float voiced    = s->cur.voiced   *(1.f-alpha) + s->tgt.voiced   *alpha;
    float aspAmt    = s->cur.aspiration*(1.f-alpha) + s->tgt.aspiration*alpha;
    float fricAmt   = s->cur.frication *(1.f-alpha) + s->tgt.frication *alpha;
    float fricFreq  = s->cur.fricFreq  *(1.f-alpha) + s->tgt.fricFreq  *alpha;
    float fricBw    = s->cur.fricBw    *(1.f-alpha) + s->tgt.fricBw    *alpha;
    float Oq        = s->cur.Oq        *(1.f-alpha) + s->tgt.Oq        *alpha;
    float am        = s->cur.am        *(1.f-alpha) + s->tgt.am        *alpha;
    if (fricFreq < 100.f) fricFreq = 100.f;
    if (fricBw   < 50.f)  fricBw   = 50.f;
    if (Oq < 0.2f) Oq = 0.2f;
    if (am < 0.5f) am = 0.5f;

    bool hasNasal = s->tgt.hasNasal != 0;
    if (hasNasal) {
        bq_coeffs(     250, 80, sr, nb0,nb1,nb2,na1,na2);
        bq_anti_coeffs(250, 80, sr, ab0,ab1,ab2,aa1,aa2);
    }
    // frication filter
    float frb0,frb1,frb2,fra1,fra2;
    bq_coeffs(fricFreq, fricBw, sr, frb0,frb1,frb2,fra1,fra2);

    for (int i = 0; i < nSamples; i++) {
        // interpolate morph
        s->morphAlpha += 1.f / (sr * 0.05f);  // 50ms transition
        if (s->morphAlpha > 1.f) {
            s->morphAlpha = 1.f;
            s->cur = s->tgt;
        }

        // envelope
        s->envVal += (s->envTgt - s->envVal) * 0.003f;

        // vibrato LFO
        s->vibrPhase += s->vibrRate / sr;
        if (s->vibrPhase > 1.0) s->vibrPhase -= 1.0;
        double vibrSemi = s->vibrAmt * sin(2.0*M_PI*s->vibrPhase);
        double vibrMult = pow(2.0, vibrSemi / 12.0);

        // ── glottal source ────────────────────────────────────────────────
        float glottal = 0.f;
        if (voiced > 0.01f) {
            glottal = lf_pulse(s->phase, Oq, am) * voiced;
            // aspiration noise mixed with glottal
            if (aspAmt > 0.01f) {
                float asp = ((float)rand()/RAND_MAX)*2.f - 1.f;
                glottal += asp * aspAmt * 0.3f;
            }
        }
        s->phase += s->phaseInc * vibrMult;
        if (s->phase >= 1.0) s->phase -= 1.0;

        // ── frication source ──────────────────────────────────────────────
        float fric = 0.f;
        if (fricAmt > 0.01f) {
            float noise = ((float)rand()/RAND_MAX)*2.f - 1.f;
            fric = bq_tick(noise, frb0,frb1,frb2,fra1,fra2,
                           s->frx1,s->frx2,s->fry1,s->fry2) * fricAmt;
        }

        float src = glottal + fric;

        // ── vocal tract: 5-formant cascade ───────────────────────────────
        float out = src;
        for (int fi = 0; fi < KLATT_NFORMANTS; fi++) {
            if (s->tgt.f[fi].freq < 10.f) continue;
            out = bq_tick(out, b0[fi],b1[fi],b2[fi],a1[fi],a2[fi],
                          s->x1[fi],s->x2[fi],s->y1[fi],s->y2[fi]);
            out *= s->tgt.f[fi].amp > 0 ? s->tgt.f[fi].amp : 1.f;
        }

        // ── nasal coupling ────────────────────────────────────────────────
        if (hasNasal) {
            float nasalOut = bq_tick(src, nb0,nb1,nb2,na1,na2,
                                     s->nx1,s->nx2,s->ny1,s->ny2);
            nasalOut = bq_tick(nasalOut, ab0,ab1,ab2,aa1,aa2,
                                s->anx1,s->anx2,s->any1,s->any2);
            out = out * 0.6f + nasalOut * 0.4f;
        }

        buf[i] = out * s->envVal;
        if (s->remainSamples > 0) s->remainSamples--;
    }
}
