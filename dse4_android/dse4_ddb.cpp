// dse4_ddb.cpp — VOCALOID .ddb/.ddi full parser
// PHDC slot[i] → SNDV[i×4 + reg] → uint64 DDB offsets → FRM2 frames
// Confirmed from MIKU_V4X_EVEC hexdump analysis
// target: aarch64-linux-android33, NDK r26+
#include "dse4_ddb.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <android/log.h>

#define LOG_TAG "DSE4_DDB"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO,  LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN,  LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

// ── format constants ─────────────────────────────────────────────────────────
#define MAGIC_FRM2  0x324D5246U
#define FRM2_HDR    32
#define FRM2_BINS   350
#define FRM2_BODY   11448
#define FRM2_BLOCK  (FRM2_BODY + 8)
#define OFF_FREQ    (8 + FRM2_HDR)
#define OFF_AMP     (OFF_FREQ  + FRM2_BINS * 4)
#define OFF_PHASE   (OFF_AMP   + FRM2_BINS * 4)

// PHDC: confirmed from hexdump
#define PHDC_HDR    8      // 2×uint32 before slot array
#define PHDC_SLOT   31     // bytes per slot (confirmed: spacing = 31)

// DDI chunk tags
#define TAG_PHDC 0x43444850U
#define TAG_SNDV 0x56444E53U
#define TAG_EMPT 0x54504D45U

// ── helpers ───────────────────────────────────────────────────────────────────
static inline uint32_t ru32(const uint8_t* p){
    return (uint32_t)(p[0]|(p[1]<<8)|(p[2]<<16)|(p[3]<<24));
}
static inline uint64_t ru64(const uint8_t* p){
    return (uint64_t)ru32(p) | ((uint64_t)ru32(p+4)<<32);
}
static inline float rf32(const uint8_t* p){
    uint32_t u=ru32(p); float f; memcpy(&f,&u,4); return f;
}
static inline float db2lin(float db){
    return db < -80.f ? 0.f : powf(10.f, db/20.f);
}
static inline float midi2hz(int note){
    return 440.f * powf(2.f, (note-69)/12.f);
}

// ── Vocaloid symbol → standard symbol ────────────────────────────────────────
static void vc_to_std(const char* src, char* dst, int dstSz) {
    struct { const char* vc; const char* std; } map[] = {
        {"M","u"}, {"J","ny"}, {"4","r"}, {"4'","r"},
        {"N","N"}, {"N'","N"}, {"N\\","N"},
        {"m'","m"}, {"k'","k"}, {"t'","t"}, {"p'","p"},
        {"g'","g"}, {"d'","d"}, {"b'","b"},
        {"p\\","f"}, {"p\\'","f"},
        {"tS","ch"}, {"dZ","j"}, {"dz","z"},
        {"S","sh"}, {"Z","zh"}, {"C","h"}, {"h\\","h"},
        {"Sil","sil"}, {"sil","sil"}, {"Asp","br"},
        {NULL,NULL}
    };
    for (int i=0; map[i].vc; i++) {
        if (!strcmp(src, map[i].vc)) {
            strncpy(dst, map[i].std, dstSz-1); dst[dstSz-1]=0;
            return;
        }
    }
    // strip prosody tag: "a#2" → "a"
    strncpy(dst, src, dstSz-1); dst[dstSz-1]=0;
    char* h = strchr(dst,'#'); if (h) *h=0;
}

// ── FRM2 frame parser ─────────────────────────────────────────────────────────
static bool parse_frm2(FILE* f, uint64_t offset, DDBFrame* out) {
    uint8_t buf[FRM2_BLOCK];
    if (fseeko(f, (off_t)offset, SEEK_SET)) return false;
    if (fread(buf, 1, FRM2_BLOCK, f) < (size_t)(FRM2_HDR+8)) return false;
    if (ru32(buf) != MAGIC_FRM2) return false;

    memset(out, 0, sizeof(*out));
    const uint8_t *fp=buf+OFF_FREQ, *ap=buf+OFF_AMP, *pp=buf+OFF_PHASE;

    for (int i=0; i<FRM2_BINS; i++) {
        float freq = rf32(fp + i*4);
        if (freq < 20.f || freq > 22050.f) break;
        out->freq [i] = freq;
        out->amp  [i] = db2lin(rf32(ap + i*4));
        out->phase[i] = rf32(pp + i*4);
        out->count++;
    }
    out->f0 = out->count > 0 ? out->freq[0] : 0.f;
    return out->count > 0;
}

// ── SNDV parser: returns frame array ─────────────────────────────────────────
// SNDV body: ... "EpR" + 4 bytes + uint32 count + count×uint64 DDB offsets
static DDBFrame* parse_sndv(const uint8_t* body, size_t sz,
                              FILE* ddb, int* outCount, float* outF0) {
    *outCount = 0; *outF0 = 0.f;
    // find EpR
    int ep = -1;
    for (int i=0; i<(int)sz-3; i++) {
        if (body[i]=='E' && body[i+1]=='p' && body[i+2]=='R') { ep=i; break; }
    }
    if (ep < 0) return nullptr;

    int countOff = ep + 7;   // EpR(3) + 4 bytes = 7
    if ((size_t)(countOff+4) > sz) return nullptr;
    uint32_t count = ru32(body + countOff);
    if (count == 0 || count > 65536) return nullptr;

    int offsOff = countOff + 4;
    DDBFrame* frames = (DDBFrame*)calloc(count, sizeof(DDBFrame));
    if (!frames) return nullptr;

    int loaded = 0;
    for (uint32_t fi=0; fi<count; fi++) {
        size_t oo = offsOff + fi*8;
        if (oo+8 > sz) break;
        uint64_t ddbOff = ru64(body + oo);
        if (!ddbOff || ddbOff > 0x200000000ULL) continue;
        if (parse_frm2(ddb, ddbOff, &frames[loaded])) {
            if (loaded==0) *outF0 = frames[0].f0;
            loaded++;
        }
    }
    if (!loaded) { free(frames); return nullptr; }
    *outCount = loaded;
    return frames;
}

// ── PHDC parser ───────────────────────────────────────────────────────────────
typedef struct { char vc[32]; char std[32]; } PhSlot;

static int parse_phdc(const uint8_t* body, size_t sz, PhSlot* slots, int maxSlots) {
    if (sz < (size_t)PHDC_HDR) return 0;
    int regs = (int)ru32(body);         // = 4
    int count= (int)ru32(body+4);       // = 133
    if (count > maxSlots) count = maxSlots;
    for (int i=0; i<count; i++) {
        size_t off = PHDC_HDR + (size_t)i * PHDC_SLOT;
        if (off + PHDC_SLOT > sz) break;
        char raw[32]={};
        for (int c=0; c<31 && off+c<sz; c++) {
            if (!body[off+c]) break;
            raw[c] = (char)body[off+c];
        }
        strncpy(slots[i].vc, raw, 31);
        vc_to_std(raw, slots[i].std, 32);
    }
    return count * regs;   // total SNDV count = phonemes × regs
}

// ── main loader ───────────────────────────────────────────────────────────────
DDBVoiceBank* ddb_load(const char* ddbPath, const char* ddiPath) {
    if (!ddbPath || !ddiPath) return nullptr;

    FILE* ddb = fopen(ddbPath,"rb");
    if (!ddb) { LOGE("Cannot open DDB: %s", ddbPath); return nullptr; }

    FILE* ddiF = fopen(ddiPath,"rb");
    if (!ddiF) { LOGE("Cannot open DDI: %s", ddiPath); fclose(ddb); return nullptr; }
    fseek(ddiF,0,SEEK_END); long ddiSz=ftell(ddiF); rewind(ddiF);
    uint8_t* ddi = (uint8_t*)malloc(ddiSz);
    if (!ddi || fread(ddi,1,ddiSz,ddiF)!=(size_t)ddiSz) {
        free(ddi); fclose(ddiF); fclose(ddb); return nullptr;
    }
    fclose(ddiF);

    // ── step 1: parse PHDC ───────────────────────────────────────────────────
    PhSlot slots[256] = {};
    int phCount = 0;
    int regsPerPh = DDB_MAX_REGS;
    {
        size_t pos=0;
        while (pos+8 <= (size_t)ddiSz) {
            uint32_t tag=ru32(ddi+pos), sz2=ru32(ddi+pos+4);
            if (tag==TAG_PHDC && sz2>PHDC_HDR && pos+8+sz2<=(size_t)ddiSz) {
                regsPerPh = (int)ru32(ddi+pos+8);    // = 4
                phCount   = (int)ru32(ddi+pos+12);   // = 133
                if (phCount > 256) phCount = 256;
                parse_phdc(ddi+pos+8, sz2, slots, phCount);
                LOGI("PHDC: %d phonemes × %d registers", phCount, regsPerPh);
                break;
            }
            pos += 8 + sz2 + (sz2&1);
        }
    }
    if (!phCount) { LOGW("PHDC not found, loading sequentially"); phCount = 133; regsPerPh = 4; }

    // ── step 2: allocate phoneme array ────────────────────────────────────────
    DDBVoiceBank* bank = (DDBVoiceBank*)calloc(1,sizeof(DDBVoiceBank));
    bank->sampleRate    = 44100;
    bank->phonemeCount  = phCount;
    bank->phonemeCapacity = phCount;
    bank->phonemes = (DDBPhoneme*)calloc(phCount, sizeof(DDBPhoneme));
    for (int i=0; i<phCount; i++) {
        strncpy(bank->phonemes[i].vcSym, slots[i].vc, 31);
        strncpy(bank->phonemes[i].sym,   slots[i].std[0] ? slots[i].std : slots[i].vc, 31);
    }

    // ── step 3: iterate SNDVs and assign to phoneme registers ─────────────────
    int sndvIdx = 0;
    size_t pos  = 0;
    while (pos+8 <= (size_t)ddiSz) {
        uint32_t tag=ru32(ddi+pos), sz2=ru32(ddi+pos+4);
        if (tag==TAG_SNDV && sz2>16 && pos+8+sz2<=(size_t)ddiSz) {
            int phIdx  = sndvIdx / regsPerPh;
            int regIdx = sndvIdx % regsPerPh;
            if (phIdx < phCount) {
                DDBPhoneme* ph = &bank->phonemes[phIdx];
                float f0 = 0.f;
                ph->reg[regIdx] = parse_sndv(ddi+pos+8, sz2, ddb,
                                             &ph->regCount[regIdx], &f0);
                if (ph->reg[regIdx] && phIdx==0 && regIdx==0)
                    bank->globalF0 = f0;
                if (ph->reg[regIdx])
                    LOGI("ph[%d]=%s reg[%d]: %d frames f0=%.1f",
                         phIdx, ph->sym, regIdx, ph->regCount[regIdx], f0);
            }
            sndvIdx++;
        }
        pos += 8 + sz2 + (sz2&1);
    }

    free(ddi);
    fclose(ddb);
    LOGI("ddb_load: %d phonemes loaded", bank->phonemeCount);
    return bank;
}

// ── frame selection ───────────────────────────────────────────────────────────
DDBFrame* ddb_pick_frame(DDBPhoneme* ph, int midiNote, float targetHzHint) {
    if (!ph) return nullptr;

    // pick register by note range
    int reg = 0;
    if      (midiNote < 48) reg = 0;
    else if (midiNote < 60) reg = 1;
    else if (midiNote < 72) reg = 2;
    else                    reg = 3;

    // fall back to any available register
    for (int r=0; r<DDB_MAX_REGS; r++) {
        int rr = (reg + r) % DDB_MAX_REGS;
        if (ph->reg[rr] && ph->regCount[rr] > 0) {
            reg = rr; break;
        }
    }

    DDBFrame* frames = ph->reg[reg];
    int       count  = ph->regCount[reg];
    if (!frames || !count) return nullptr;

    // find frame with f0 closest to target
    float targetHz = targetHzHint > 0.f ? targetHzHint
                   : 440.f * powf(2.f, (midiNote-69)/12.f);
    int   best = 0;
    float bestDist = fabsf(frames[0].f0 - targetHz);
    for (int i=1; i<count; i++) {
        float d = fabsf(frames[i].f0 - targetHz);
        if (d < bestDist) { bestDist = d; best = i; }
    }
    return &frames[best];
}

// ── interpolate two frames (for smooth pitch glide) ───────────────────────────
void ddb_interp_frames(const DDBFrame* a, const DDBFrame* b, float t, DDBFrame* out) {
    if (!a || !b || !out) return;
    out->count = a->count < b->count ? a->count : b->count;
    out->f0    = a->f0*(1.f-t) + b->f0*t;
    for (int i=0; i<out->count; i++) {
        out->freq [i] = a->freq [i]*(1.f-t) + b->freq [i]*t;
        out->amp  [i] = a->amp  [i]*(1.f-t) + b->amp  [i]*t;
        out->phase[i] = a->phase[i]*(1.f-t) + b->phase[i]*t;
    }
}

DDBPhoneme* ddb_find_phoneme(DDBVoiceBank* bank, const char* sym) {
    if (!bank || !sym) return nullptr;
    // exact std match
    for (int i=0; i<bank->phonemeCount; i++)
        if (!strcmp(bank->phonemes[i].sym, sym))
            return &bank->phonemes[i];
    // exact vc match
    for (int i=0; i<bank->phonemeCount; i++)
        if (!strcmp(bank->phonemes[i].vcSym, sym))
            return &bank->phonemes[i];
    return nullptr;
}

void ddb_free(DDBVoiceBank* bank) {
    if (!bank) return;
    for (int i=0; i<bank->phonemeCount; i++)
        for (int r=0; r<DDB_MAX_REGS; r++)
            free(bank->phonemes[i].reg[r]);
    free(bank->phonemes);
    free(bank);
}
