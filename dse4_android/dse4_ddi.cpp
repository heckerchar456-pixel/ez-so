// dse4_ddi.cpp — VOCALOID .ddi phoneme index parser
// .ddi is a binary format: 4-byte magic, version, then phoneme records
// If magic doesn't match, falls back to built-in JPN/ENG phoneme table
#include "dse4_ddi.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <android/log.h>

#define LOG_TAG "DSE4_DDI"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO,  LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

// ── built-in fallback table (JPN + ENG + CHS + KOR + ESP) ────────────────────
static const DDIPhoneme kBuiltinPhonemes[] = {
    // JPN vowels
    {"a",   800,1200,2500, 0.05f, true,  0.10f},
    {"i",   300,2200,3200, 0.05f, true,  0.10f},
    {"u",   350, 800,2500, 0.05f, true,  0.10f},
    {"e",   600,1800,2600, 0.05f, true,  0.10f},
    {"o",   500, 900,2600, 0.05f, true,  0.10f},
    // JPN consonants
    {"k",   500,1500,2500, 0.90f, false, 0.05f},
    {"g",   250, 700,2500, 0.60f, true,  0.05f},
    {"s",  4000,6000,8000, 0.90f, false, 0.05f},
    {"z",   300,2000,3000, 0.50f, true,  0.05f},
    {"t",  1000,2000,3000, 0.90f, false, 0.05f},
    {"d",   250, 700,2500, 0.60f, true,  0.05f},
    {"n",   250,1000,2200, 0.15f, true,  0.08f},
    {"N",   250,1000,2200, 0.15f, true,  0.08f},
    {"h",  1200,3000,5000, 0.70f, false, 0.05f},
    {"b",   250, 700,2500, 0.60f, true,  0.05f},
    {"p",  1000,2000,3000, 0.90f, false, 0.05f},
    {"m",   250,1000,2200, 0.15f, true,  0.08f},
    {"y",   300,2100,3200, 0.10f, true,  0.05f},
    {"r",   450,1200,1700, 0.10f, true,  0.05f},
    {"w",   350, 850,2200, 0.10f, true,  0.05f},
    {"f",  3000,5000,7000, 0.85f, false, 0.05f},
    {"v",   300,2000,3000, 0.50f, true,  0.05f},
    {"sh", 2500,4000,6500, 0.90f, false, 0.05f},
    {"ch", 2000,4000,6000, 0.85f, false, 0.05f},
    {"ts", 2000,4000,6000, 0.85f, false, 0.05f},
    {"j",   300,2000,3000, 0.50f, true,  0.05f},
    // ENG extras
    {"aa",  800,1200,2500, 0.05f, true,  0.10f},
    {"ae",  700,1700,2600, 0.05f, true,  0.10f},
    {"ah",  700,1200,2500, 0.05f, true,  0.10f},
    {"ao",  500, 900,2600, 0.05f, true,  0.10f},
    {"aw",  600, 900,2500, 0.05f, true,  0.10f},
    {"ay",  700,1500,2500, 0.05f, true,  0.12f},
    {"eh",  600,1800,2600, 0.05f, true,  0.10f},
    {"er",  500,1300,1700, 0.05f, true,  0.10f},
    {"ey",  500,2000,2800, 0.05f, true,  0.12f},
    {"ih",  400,2000,2800, 0.05f, true,  0.10f},
    {"iy",  300,2200,3200, 0.05f, true,  0.10f},
    {"ow",  450, 800,2500, 0.05f, true,  0.12f},
    {"oy",  500,1200,2500, 0.05f, true,  0.12f},
    {"uh",  500,1000,2200, 0.05f, true,  0.10f},
    {"uw",  350, 800,2500, 0.05f, true,  0.10f},
    {"l",   400,1000,2600, 0.10f, true,  0.08f},
    {"ng",  250,1000,2200, 0.15f, true,  0.08f},
    {"dh",  300,1200,2500, 0.50f, true,  0.05f},
    {"th", 2000,4000,6000, 0.85f, false, 0.05f},
    {"hh", 1200,3000,5000, 0.70f, false, 0.05f},
    {"jh",  300,2000,3000, 0.50f, true,  0.05f},
    {"zh",  300,2000,3000, 0.50f, true,  0.05f},
    // silence
    {"sil", 100, 200, 300, 0.00f, false, 0.05f},
    {"pau", 100, 200, 300, 0.00f, false, 0.05f},
    {"cl",  100, 200, 300, 0.00f, false, 0.02f},
    {"br",  200, 500,1000, 0.30f, false, 0.05f},
    // CHS initials
    {"zh_c",2500,4000,6500, 0.90f, false, 0.05f},
    {"ch_c",2000,4000,6000, 0.85f, false, 0.05f},
    {"sh_c",2500,4000,6500, 0.90f, false, 0.05f},
    {"x",  3000,5000,7000, 0.85f, false, 0.05f},
    {"q",  2000,4000,6000, 0.85f, false, 0.05f},
    // KOR
    {"eo",  550,1300,2500, 0.05f, true,  0.10f},
    {"eu",  400, 900,2200, 0.05f, true,  0.10f},
    {"ya",  350,2200,3200, 0.05f, true,  0.12f},
    {"wo",  400, 800,2500, 0.05f, true,  0.12f},
    // ESP
    {"ny", 250,1000,2200, 0.15f, true,  0.08f},
};
static const int kBuiltinCount =
    (int)(sizeof(kBuiltinPhonemes)/sizeof(kBuiltinPhonemes[0]));

// ── DDI binary magic ──────────────────────────────────────────────────────────
#define DDI_MAGIC  0x44444920  // "DDI "
#define DDI_MAGIC2 0x56434C44  // "VCLD"

DDIVoiceBank* ddi_load(const char* path) {
    DDIVoiceBank* bank = (DDIVoiceBank*)calloc(1, sizeof(DDIVoiceBank));
    if (!bank) return nullptr;

    FILE* f = path ? fopen(path, "rb") : nullptr;
    if (!f) {
        LOGI("ddi_load: file not found '%s', using builtin table", path ? path : "(null)");
        goto use_builtin;
    }

    {
        uint32_t magic = 0;
        fread(&magic, 4, 1, f);
        if (magic != DDI_MAGIC && magic != DDI_MAGIC2) {
            LOGI("ddi_load: unknown magic 0x%x, using builtin", magic);
            fclose(f);
            goto use_builtin;
        }

        // read version string (32 bytes)
        fread(bank->version, 1, 32, f);
        // read language (16 bytes)
        fread(bank->language, 1, 16, f);
        // read sample rate (4 bytes)
        fread(&bank->sampleRate, 4, 1, f);
        // read phoneme count (4 bytes)
        fread(&bank->phonemeCount, 4, 1, f);

        if (bank->phonemeCount <= 0 || bank->phonemeCount > 4096) {
            LOGE("ddi_load: bad phoneme count %d", bank->phonemeCount);
            fclose(f);
            goto use_builtin;
        }

        bank->phonemes = (DDIPhoneme*)calloc(bank->phonemeCount, sizeof(DDIPhoneme));
        if (!bank->phonemes) { fclose(f); goto use_builtin; }

        for (int i = 0; i < bank->phonemeCount; i++) {
            DDIPhoneme* p = &bank->phonemes[i];
            uint8_t symLen = 0;
            fread(&symLen, 1, 1, f);
            if (symLen > 31) symLen = 31;
            fread(p->sym, 1, symLen, f);
            p->sym[symLen] = 0;
            fread(&p->f1,         sizeof(float), 1, f);
            fread(&p->f2,         sizeof(float), 1, f);
            fread(&p->f3,         sizeof(float), 1, f);
            fread(&p->noiseRatio, sizeof(float), 1, f);
            fread(&p->duration,   sizeof(float), 1, f);
            uint8_t voiced = 0;
            fread(&voiced, 1, 1, f);
            p->voiced = voiced != 0;
        }

        fclose(f);
        LOGI("ddi_load: loaded %d phonemes from %s", bank->phonemeCount, path);
        return bank;
    }

use_builtin:
    // copy builtin table
    bank->phonemeCount = kBuiltinCount;
    bank->phonemes = (DDIPhoneme*)malloc(kBuiltinCount * sizeof(DDIPhoneme));
    if (!bank->phonemes) { free(bank); return nullptr; }
    memcpy(bank->phonemes, kBuiltinPhonemes, kBuiltinCount * sizeof(DDIPhoneme));
    bank->sampleRate = 44100;
    strncpy(bank->version, "builtin", sizeof(bank->version));
    strncpy(bank->language, "JPN", sizeof(bank->language));
    LOGI("ddi_load: using builtin table (%d phonemes)", kBuiltinCount);
    return bank;
}

DDIPhoneme* ddi_find_phoneme(DDIVoiceBank* bank, const char* sym) {
    if (!bank || !sym) return nullptr;
    for (int i = 0; i < bank->phonemeCount; i++) {
        if (!strcmp(bank->phonemes[i].sym, sym))
            return &bank->phonemes[i];
    }
    return nullptr;
}

void ddi_free(DDIVoiceBank* bank) {
    if (!bank) return;
    free(bank->phonemes);
    free(bank);
}
