// dse4.cpp — DSE4 Android arm64 port
// Synthesis: waveform concat + formant synthesis from .ddi/.vvd voice data
// Reversed function signatures from DSE4.dll (PE32 i386, Yamaha)
// target: aarch64-linux-android33, NDK r26+
#include "dse4.h"
#include "dse4_ddi.h"
#include "dse4_ddb.h"
#include "dse4_synth.h"

// forward declarations from dse4_ddb.cpp
extern void ddb_interp_frames(const DDBFrame* a, const DDBFrame* b, float t, DDBFrame* out);
#include <cstring>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <memory>
#include <vector>
#include <deque>
#include <mutex>
#include <android/log.h>

#define LOG_TAG "DSE4"
#define LOGI(...)  __android_log_print(ANDROID_LOG_INFO,  LOG_TAG, __VA_ARGS__)
#define LOGE(...)  __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

// ── engine states (reversed from state machine in DSEStart/Stop/StepSynth) ───
enum DSEState {
    DSE_STATE_IDLE    = 0,
    DSE_STATE_READY   = 1,  // DBM loaded
    DSE_STATE_ARMED   = 3,  // DSEStart called
    DSE_STATE_PLAYING = 4,  // phonemes queued, synthesizing
    DSE_STATE_EXPORT  = 5,
};

// ── phoneme queue entry ───────────────────────────────────────────────────────
struct PhonemeEntry {
    char    sym[32];
    float   duration;    // seconds
    int     note;        // MIDI 0-127
    int     vel;         // 0-127
    float   pitchBend;   // semitones
    bool    consumed;
};

// ── per-instance formant synthesizer state ────────────────────────────────────
struct FormantState {
    // oscillator
    double  phase       = 0.0;
    double  phaseInc    = 0.0;
    // envelope
    float   envVal      = 0.0f;
    float   envTarget   = 0.0f;
    int     envSamples  = 0;
    // phoneme transition
    bool    voiced      = false;
    float   noiseAmt    = 0.0f;
    float   pitchHz     = 440.0f;
    // vibrato
    double  vibrPhase   = 0.0;
    float   vibrAmt     = 0.0f;   // semitones
    float   vibrRate    = 5.5f;   // Hz
    // current note
    int     currentNote = 60;
    int     currentVel  = 100;
    // formants (F1 F2 F3 centre freq Hz)
    float   f1 = 800.f, f2 = 1200.f, f3 = 2500.f;
    // IIR biquad state for 3 formant filters
    float   f1x1=0,f1x2=0,f1y1=0,f1y2=0;
    float   f2x1=0,f2x2=0,f2y1=0,f2y2=0;
    float   f3x1=0,f3x2=0,f3y1=0,f3y2=0;
};

// ── DSE instance ─────────────────────────────────────────────────────────────
struct DSEInstance {
    DSEState           state    = DSE_STATE_IDLE;
    int                sampleRate = 44100;
    float              masterTune = 0.f;   // cents
    DSEDynamicSetting  dyn      = {};
    FormantState       fst      = {};
    std::deque<PhonemeEntry> queue;
    std::mutex         mtx;
    DDIVoiceBank*      bank     = nullptr;
    KlattState         klatt    = {};

    // crossfade state
    DDBFrame           prevFrame = {};     // previous phoneme frame (for crossfade)
    DDBFrame           curFrame  = {};     // current phoneme frame
    float              xfadePos  = 1.f;   // 0=full prev, 1=full cur
    float              xfadeStep = 0.f;   // per-sample increment
    bool               hasFrame  = false;
    DDBFrame           interpFrame = {};   // scratch for interpolated frame
};

// ── global state ─────────────────────────────────────────────────────────────
static DSEInstance*  g_inst[DSE_MAX_HANDLES] = {};
static std::mutex    g_globalMtx;
static DDIVoiceBank* g_bank    = nullptr;  // DDI fallback bank
static DDBVoiceBank* g_ddbBank = nullptr;  // full DDB bank (preferred)
static char          g_bankPath[1024]   = {};
static std::mutex    g_bankMtx;

// ── helpers ───────────────────────────────────────────────────────────────────
static inline bool valid(int h) {
    return h >= 0 && h < DSE_MAX_HANDLES && g_inst[h] != nullptr;
}

static double midiToHz(int note, float tuneCents = 0.f) {
    return 440.0 * std::pow(2.0, ((note - 69) + tuneCents / 100.0) / 12.0);
}

// biquad resonator (bandpass peak) for formant synthesis
static void biquadResonator(float fc, float bw, int sr,
                             float& b0, float& b1, float& b2,
                             float& a1, float& a2) {
    double w0  = 2.0 * M_PI * fc / sr;
    double bwR = 2.0 * M_PI * bw / sr;
    double r   = 1.0 - 3.0 * bwR;
    double k   = (1.0 - 2.0*r*std::cos(w0) + r*r) / (2.0 - 2.0*std::cos(w0));
    b0 = (float)(1.0 - k);
    b1 = (float)(2.0 * (k - r) * std::cos(w0));
    b2 = (float)(r*r - k);
    a1 = (float)(2.0 * r * std::cos(w0));
    a2 = (float)(-r * r);
}

static inline float applyBiquad(float x, float b0, float b1, float b2,
                                  float a1, float a2,
                                  float& x1, float& x2, float& y1, float& y2) {
    float y = b0*x + b1*x1 + b2*x2 + a1*y1 + a2*y2;
    x2=x1; x1=x; y2=y1; y1=y;
    return y;
}

// phoneme → formant frequencies (simplified LPC-style)
// real values come from .ddi voice data; this is the fallback when bank=null
static void phonemeToFormants(const char* sym, float& f1, float& f2, float& f3,
                                bool& voiced, float& noiseAmt) {
    voiced   = true;
    noiseAmt = 0.05f;
    // vowels
    if (!strcmp(sym,"a")||!strcmp(sym,"aa")) { f1=800; f2=1200; f3=2500; return; }
    if (!strcmp(sym,"i")||!strcmp(sym,"iy")) { f1=300; f2=2200; f3=3200; return; }
    if (!strcmp(sym,"u")||!strcmp(sym,"uw")) { f1=350; f2= 800; f3=2500; return; }
    if (!strcmp(sym,"e")||!strcmp(sym,"eh")) { f1=600; f2=1800; f3=2600; return; }
    if (!strcmp(sym,"o")||!strcmp(sym,"ao")) { f1=500; f2= 900; f3=2600; return; }
    // approximants
    if (!strcmp(sym,"w"))  { f1=350; f2= 850; f3=2200; noiseAmt=0.1f; return; }
    if (!strcmp(sym,"y"))  { f1=300; f2=2100; f3=3200; noiseAmt=0.1f; return; }
    if (!strcmp(sym,"r"))  { f1=450; f2=1200; f3=1700; noiseAmt=0.1f; return; }
    if (!strcmp(sym,"l"))  { f1=400; f2=1000; f3=2600; noiseAmt=0.1f; return; }
    // nasals
    if (!strcmp(sym,"m")||!strcmp(sym,"n")||!strcmp(sym,"N")||!strcmp(sym,"ng")) {
        f1=250; f2=1000; f3=2200; noiseAmt=0.15f; return;
    }
    // fricatives (unvoiced)
    if (!strcmp(sym,"s")||!strcmp(sym,"sh")||!strcmp(sym,"f")||
        !strcmp(sym,"h")||!strcmp(sym,"x")) {
        voiced=false; f1=4000; f2=6000; f3=8000; noiseAmt=0.9f; return;
    }
    // voiced fricatives
    if (!strcmp(sym,"z")||!strcmp(sym,"j")||!strcmp(sym,"v")) {
        f1=300; f2=2000; f3=3000; noiseAmt=0.5f; return;
    }
    // plosives — short burst then voiced
    if (!strcmp(sym,"p")||!strcmp(sym,"t")||!strcmp(sym,"k")) {
        voiced=false; f1=1000; f2=2000; f3=3000; noiseAmt=0.95f; return;
    }
    if (!strcmp(sym,"b")||!strcmp(sym,"d")||!strcmp(sym,"g")) {
        f1=250; f2= 700; f3=2500; noiseAmt=0.6f; return;
    }
    // affricates
    if (!strcmp(sym,"ch")||!strcmp(sym,"ts")) {
        voiced=false; f1=2000; f2=4000; f3=6000; noiseAmt=0.85f; return;
    }
    // silence / breath
    if (!strcmp(sym,"sil")||!strcmp(sym,"pau")||!strcmp(sym,"cl")||!strcmp(sym,"br")) {
        voiced=false; noiseAmt=0.0f; f1=100; f2=200; f3=300; return;
    }
    // default fallback — neutral vowel
    f1=500; f2=1500; f3=2500;
}

// ── synthesis core — one frame ─────────────────────────────────────────────
static void synthesizeFrame(DSEInstance* inst, float* buf, int nSamples) {
    std::unique_lock<std::mutex> lk(inst->mtx);
    FormantState& fs  = inst->fst;
    int sr            = inst->sampleRate;
    float tuneCents   = inst->masterTune;

    // consume phoneme queue
    if (!inst->queue.empty()) {
        PhonemeEntry& ph = inst->queue.front();
        if (!ph.consumed) {
            // load phoneme into formant state
            phonemeToFormants(ph.sym,
                              fs.f1, fs.f2, fs.f3,
                              fs.voiced, fs.noiseAmt);

            // DDB bank (preferred — real Miku partial data)
            if (g_ddbBank) {
                DDBPhoneme* dp = ddb_find_phoneme(g_ddbBank, ph.sym);
                if (dp) {
                    DDBFrame* picked = ddb_pick_frame(dp, ph.note, fs.pitchHz);
                    if (picked) {
                        // start crossfade from previous frame
                        if (inst->hasFrame) {
                            inst->prevFrame = inst->curFrame;
                            inst->xfadePos  = 0.f;
                            // 20ms crossfade
                            inst->xfadeStep = 1.f / (inst->sampleRate * 0.020f);
                        }
                        inst->curFrame  = *picked;
                        inst->hasFrame  = true;
                    }
                }
            } else if (g_bank) {
                // DDI fallback
                DDIPhoneme* dph = ddi_find_phoneme(g_bank, ph.sym);
                if (dph) {
                    fs.f1 = dph->f1; fs.f2 = dph->f2; fs.f3 = dph->f3;
                    fs.voiced   = dph->voiced;
                    fs.noiseAmt = dph->noiseRatio;
                }
            }

            fs.currentNote = ph.note;
            fs.currentVel  = ph.vel;
            fs.pitchHz     = (float)midiToHz(ph.note, tuneCents);
            fs.phaseInc    = fs.pitchHz / sr;
            fs.envTarget   = ph.vel / 127.f * 0.8f;
            fs.envSamples  = (int)(ph.duration * sr);
            fs.vibrAmt     = inst->dyn.breathiness * 0.3f;

            ph.consumed = true;
        }

        // count down duration
        fs.envSamples -= nSamples;
        if (fs.envSamples <= 0 && inst->queue.size() > 1) {
            inst->queue.pop_front();
        }
    }
    lk.unlock();

    // additive synthesis from DDB FRM2 partial data (if available)
    // fallback: formant biquad
    bool useAdditive = (g_ddbBank != nullptr && inst->hasFrame);

    // formant biquad setup (Klatt fallback)
    float b1_0=0,b1_1=0,b1_2=0,a1_1=0,a1_2=0;
    float b2_0=0,b2_1=0,b2_2=0,a2_1=0,a2_2=0;
    float b3_0=0,b3_1=0,b3_2=0,a3_1=0,a3_2=0;
    if (!useAdditive) {
        biquadResonator(fs.f1, 80.f,  sr, b1_0,b1_1,b1_2,a1_1,a1_2);
        biquadResonator(fs.f2, 120.f, sr, b2_0,b2_1,b2_2,a2_1,a2_2);
        biquadResonator(fs.f3, 200.f, sr, b3_0,b3_1,b3_2,a3_1,a3_2);
    }

    for (int i = 0; i < nSamples; i++) {
        float diff = fs.envTarget - fs.envVal;
        fs.envVal += diff * 0.005f;

        // vibrato LFO
        fs.vibrPhase += fs.vibrRate / sr;
        if (fs.vibrPhase > 1.0) fs.vibrPhase -= 1.0;
        double vibrMult = std::pow(2.0, fs.vibrAmt *
                          std::sin(2.0*M_PI*fs.vibrPhase) / 12.0);

        float sample = 0.f;

        if (useAdditive && inst->hasFrame) {
            // crossfade between prev and cur frame
            const DDBFrame* frm = &inst->curFrame;
            if (inst->xfadePos < 1.f && inst->prevFrame.count > 0) {
                ddb_interp_frames(&inst->prevFrame, &inst->curFrame,
                                  inst->xfadePos, &inst->interpFrame);
                frm = &inst->interpFrame;
                inst->xfadePos += inst->xfadeStep;
                if (inst->xfadePos > 1.f) inst->xfadePos = 1.f;
            }

            // additive synthesis with real Miku partial data
            float totalAmp = 0.f;
            double ratio = frm->f0 > 0.f ? (double)fs.pitchHz / frm->f0 : 1.0;

            for (int p = 0; p < frm->count; p++) {
                double freq = frm->freq[p] * ratio * vibrMult;
                if (freq >= sr * 0.5) break;

                // harmonic phase from fundamental oscillator
                double harmN     = frm->f0 > 0.f ? frm->freq[p] / frm->f0 : (p+1.0);
                double harmPhase = fs.phase * harmN
                                 + (double)frm->phase[p] / (2.0 * M_PI);
                harmPhase -= (long long)harmPhase;

                float amp  = frm->amp[p];
                sample    += (float)std::sin(2.0 * M_PI * harmPhase) * amp;
                totalAmp  += amp;
            }
            if (totalAmp > 1e-6f) sample /= totalAmp;

            fs.phase += fs.pitchHz * vibrMult / sr;
            if (fs.phase >= 1.0) fs.phase -= 1.0;

        } else {
            // Klatt vocal tract fallback (step 2/3)
            // set target from phoneme queue if new phoneme
            if (!inst->queue.empty()) {
                PhonemeEntry& ph = inst->queue.front();
                const KlattTarget* kt = klatt_phoneme(ph.sym, inst->fst.voiced ? "JPN" : "ENG");
                if (kt) {
                    int durSamples = (int)(ph.duration * sr);
                    float vel = ph.vel / 127.f;
                    klatt_set_target(&inst->klatt, kt, fs.pitchHz, durSamples, vel);
                }
            }
            // process one sample via Klatt
            float klattOut = 0.f;
            klatt_process(&inst->klatt, &klattOut, 1);
            sample = klattOut;
        }

        float dyn = inst->dyn.dynamics > 0.f ? inst->dyn.dynamics : 1.f;
        buf[i] = sample * fs.envVal * dyn;
    }
}

// ── API implementation ────────────────────────────────────────────────────────

extern "C" int DSECreate(int apiVersion, int* handleOut) {
    if (!handleOut) return DSE_ERR_INVALID;
    if (apiVersion != DSE_API_VERSION && apiVersion != 0)
        LOGI("DSECreate: unexpected API version 0x%x", apiVersion);

    std::lock_guard<std::mutex> lk(g_globalMtx);
    for (int i = 0; i < DSE_MAX_HANDLES; i++) {
        if (!g_inst[i]) {
            g_inst[i] = new DSEInstance();
            g_inst[i]->state = DSE_STATE_IDLE;
            klatt_init(&g_inst[i]->klatt, 44100);
            *handleOut = i;
            LOGI("DSECreate: handle=%d", i);
            return DSE_OK;
        }
    }
    LOGE("DSECreate: max handles reached");
    return DSE_ERR_NOMEM;
}

extern "C" int DSEDelete(int handle) {
    if (!valid(handle)) return DSE_ERR_INVALID;
    std::lock_guard<std::mutex> lk(g_globalMtx);
    delete g_inst[handle];
    g_inst[handle] = nullptr;
    LOGI("DSEDelete: handle=%d", handle);
    return DSE_OK;
}

extern "C" int DSEReset(int handle) {
    if (!valid(handle)) return DSE_ERR_INVALID;
    auto* inst = g_inst[handle];
    std::lock_guard<std::mutex> lk(inst->mtx);
    inst->queue.clear();
    inst->fst = FormantState{};
    inst->state = DSE_STATE_READY;
    return DSE_OK;
}

extern "C" int DSEGetVersion(char* buf, int bufSize) {
    if (!buf || bufSize < 1) return DSE_ERR_INVALID;
    snprintf(buf, bufSize, "DSE4-Android-arm64 1.0.0 (OpenLoid-Flame port)");
    return DSE_OK;
}

extern "C" int DSESetDBMPath(const char* dbmPath, int flags) {
    if (!dbmPath || !dbmPath[0]) return DSE_ERR_INVALID;

    std::lock_guard<std::mutex> lk(g_bankMtx);
    strncpy(g_bankPath, dbmPath, sizeof(g_bankPath)-1);

    // try loading .ddi (phoneme index — more parseable than .ddb)
    // replace .ddb extension with .ddi if needed
    char ddiPath[1024];
    strncpy(ddiPath, dbmPath, sizeof(ddiPath)-1);
    char* ext = strrchr(ddiPath, '.');
    if (ext) strcpy(ext, ".ddi");

    // try DDB first (full format with real voice data)
    if (g_ddbBank) { ddb_free(g_ddbBank); g_ddbBank = nullptr; }
    // build .ddi path from .ddb path
    char ddiPath[1024];
    strncpy(ddiPath, dbmPath, sizeof(ddiPath)-1);
    char* ext = strrchr(ddiPath, '.');
    if (ext) strcpy(ext, ".ddi");
    g_ddbBank = ddb_load(dbmPath, ddiPath);
    if (g_ddbBank && g_ddbBank->phonemeCount > 0)
        LOGI("DSESetDBMPath: DDB loaded (%d phonemes)", g_ddbBank->phonemeCount);

    // DDI fallback
    if (g_bank) { ddi_free(g_bank); g_bank = nullptr; }
    g_bank = ddi_load(ddiPath);
    if (g_bank)
        LOGI("DSESetDBMPath: loaded DDI bank from %s (%d phonemes)",
             ddiPath, g_bank->phonemeCount);
    else
        LOGI("DSESetDBMPath: DDI not found at %s, using formant fallback", ddiPath);

    // propagate bank to all existing instances
    for (int i = 0; i < DSE_MAX_HANDLES; i++) {
        if (g_inst[i]) {
            g_inst[i]->bank  = g_bank;
            g_inst[i]->state = DSE_STATE_READY;
        }
    }
    return DSE_OK;
}

extern "C" int DSESetVVoiceTable(int apiVersion, void* table)   { return DSE_OK; }
extern "C" int DSESetVVoiceTableV4(int apiVersion, void* table) { return DSE_OK; }

extern "C" int DSESetStaticSetting(int handle, const DSEStaticSetting* s) {
    if (!valid(handle) || !s) return DSE_ERR_INVALID;
    g_inst[handle]->sampleRate = s->sampleRate > 0 ? s->sampleRate : 44100;
    return DSE_OK;
}

extern "C" int DSESetDynamicSetting(int handle, const DSEDynamicSetting* s) {
    if (!valid(handle) || !s) return DSE_ERR_INVALID;
    g_inst[handle]->dyn = *s;
    return DSE_OK;
}

extern "C" int DSESetMasterTune(int handle, float tuneCents) {
    if (!valid(handle)) return DSE_ERR_INVALID;
    g_inst[handle]->masterTune = tuneCents;
    return DSE_OK;
}

extern "C" int DSESetRealtimeSynthesisSetting(int h, int s)         { if(!valid(h)) return DSE_ERR_INVALID; return DSE_OK; }
extern "C" int DSESetRealtimeSynthesisCounter(int h, int c)         { if(!valid(h)) return DSE_ERR_INVALID; return DSE_OK; }
extern "C" int DSESetRealtimeSynthesisMemoryMode(int h, int m)      { if(!valid(h)) return DSE_ERR_INVALID; return DSE_OK; }
extern "C" int DSESetRealtimeSynthesisPortamentoTiming(int h,float t){ if(!valid(h)) return DSE_ERR_INVALID; return DSE_OK; }
extern "C" int DSESetRealtimeSynthesisQualityMode(int h, int m)     { if(!valid(h)) return DSE_ERR_INVALID; return DSE_OK; }
extern "C" int DSESetRealtimeSynthesisType(int h, int t)            { if(!valid(h)) return DSE_ERR_INVALID; return DSE_OK; }
extern "C" int DSEGetPreSynthTime(int h, int* t)  { if(!valid(h)||!t) return DSE_ERR_INVALID; *t=0; return DSE_OK; }
extern "C" int DSESetPreSynthTime(int h, int t)   { if(!valid(h)) return DSE_ERR_INVALID; return DSE_OK; }

extern "C" int DSEStart(int handle) {
    if (!valid(handle)) return DSE_ERR_INVALID;
    auto* inst = g_inst[handle];
    if (inst->state < DSE_STATE_IDLE) return DSE_ERR_STATE;
    inst->state = DSE_STATE_ARMED;
    LOGI("DSEStart: handle=%d", handle);
    return DSE_OK;
}

extern "C" int DSEStop(int handle) {
    if (!valid(handle)) return DSE_ERR_INVALID;
    g_inst[handle]->state = DSE_STATE_READY;
    LOGI("DSEStop: handle=%d", handle);
    return DSE_OK;
}

extern "C" int DSEPutPhoneticSymbols(int handle, const char* symbol,
                                      float duration, int noteNum, int velocity) {
    if (!valid(handle) || !symbol) return DSE_ERR_INVALID;
    auto* inst = g_inst[handle];
    if (inst->state < DSE_STATE_ARMED) return DSE_ERR_STATE;

    PhonemeEntry e{};
    strncpy(e.sym, symbol, sizeof(e.sym)-1);
    e.duration = duration > 0.f ? duration : 0.1f;
    e.note     = noteNum;
    e.vel      = velocity;
    e.consumed = false;

    std::lock_guard<std::mutex> lk(inst->mtx);
    inst->queue.push_back(e);
    inst->state = DSE_STATE_PLAYING;
    return DSE_OK;
}

extern "C" int DSEDoStepSynthesis(int handle, int numSamples,
                                   float* outputBuffer, int* actualSamples) {
    if (!valid(handle) || !outputBuffer) return DSE_ERR_INVALID;
    auto* inst = g_inst[handle];
    if (inst->state != DSE_STATE_PLAYING) {
        // output silence
        memset(outputBuffer, 0, numSamples * sizeof(float));
        if (actualSamples) *actualSamples = numSamples;
        return DSE_OK;
    }

    int frames = numSamples > 0 ? numSamples : DSE_FRAME_44100;
    synthesizeFrame(inst, outputBuffer, frames);
    if (actualSamples) *actualSamples = frames;
    return DSE_OK;
}

extern "C" int DSETalkPutAllEvents(int handle, const DSEPhoneticEvent* events, int count) {
    if (!valid(handle) || !events || count <= 0) return DSE_ERR_INVALID;
    auto* inst = g_inst[handle];
    std::lock_guard<std::mutex> lk(inst->mtx);
    for (int i = 0; i < count; i++) {
        PhonemeEntry e{};
        strncpy(e.sym, events[i].symbol, sizeof(e.sym)-1);
        e.duration = events[i].duration;
        e.note     = events[i].noteNum;
        e.vel      = events[i].velocity;
        e.pitchBend= events[i].pitchBend;
        inst->queue.push_back(e);
    }
    inst->state = DSE_STATE_PLAYING;
    return DSE_OK;
}

extern "C" int DSETalkDoStepSynthesis(int handle, int numSamples,
                                       float* outputBuffer, int* actualSamples) {
    return DSEDoStepSynthesis(handle, numSamples, outputBuffer, actualSamples);
}

extern "C" int DSEBeginExport(int handle) {
    if (!valid(handle)) return DSE_ERR_INVALID;
    g_inst[handle]->state = DSE_STATE_EXPORT;
    return DSE_OK;
}

extern "C" int DSEEndExport(int handle) {
    if (!valid(handle)) return DSE_ERR_INVALID;
    g_inst[handle]->state = DSE_STATE_READY;
    return DSE_OK;
}

extern "C" int DSEDoExportScore(int handle, void* scoreData) {
    if (!valid(handle)) return DSE_ERR_INVALID;
    return DSE_OK;  // FILL: score export format
}

extern "C" int DllCanUnloadNow(void)                      { return 0; }
extern "C" int DllGetClassObject(void*,void*,void**)      { return -1; }
extern "C" int DllRegisterServer(void)                    { return 0; }
