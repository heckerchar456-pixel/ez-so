// dse4.h — DSE4 Android arm64 port
// Reversed from DSE4.dll (PE32 i386, Yamaha VOCALOID Development DSE)
// Exported symbols: DSECreate, DSEDelete, DSESetDBMPath, DSEPutPhoneticSymbols,
//                   DSEDoStepSynthesis, DSEStart, DSEStop, DSESetMasterTune, ...
#pragma once
#ifdef __cplusplus
extern "C" {
#endif

// ── return codes (reversed from function guards) ─────────────────────────────
#define DSE_OK                  0
#define DSE_ERR_STATE           (-1)   // 0xFFFFFFFF — wrong engine state
#define DSE_ERR_INVALID         (-2)   // 0xFFFFFFFE — bad handle / null arg
#define DSE_ERR_NOMEM           (-3)
#define DSE_ERR_NOTIMPL         (-4)
#define DSE_MAX_HANDLES         32     // 0x1f max concurrent instances

// ── API version magic (seen in DSECreate / DSESetVVoiceTableV4) ───────────────
#define DSE_API_VERSION         0x13000202

// ── synthesis frame sizes per sample rate ────────────────────────────────────
#define DSE_FRAME_44100         0x100   // 256 samples
#define DSE_FRAME_48000         0x1b9   // 441 samples
#define DSE_FRAME_96000         0x22e   // 558 samples

// ── static setting struct (0x270 stack in DSESetStaticSetting) ───────────────
typedef struct {
    int    sampleRate;          // 44100 / 48000 / 96000
    int    channels;            // 1=mono
    int    bitDepth;            // 16 / 32
    float  tempo;               // BPM
    float  preSynthTime;        // seconds
    int    flags;
    char   _reserved[0x250];
} DSEStaticSetting;

// ── dynamic setting (per-note expression) ────────────────────────────────────
typedef struct {
    float  dynamics;      // 0.0–1.0
    float  breathiness;   // BRE
    float  brightness;    // BRI
    float  clearness;     // CLE
    float  gender;        // GEN
    float  opening;       // OPE
    float  growl;         // GWL
    int    flags;
} DSEDynamicSetting;

// ── phonetic symbol event ─────────────────────────────────────────────────────
typedef struct {
    const char* symbol;   // phoneme string e.g. "a", "k", "sh"
    float       duration; // seconds
    int         noteNum;  // MIDI note 0-127
    int         velocity; // 0-127
    float       pitchBend;// semitones
} DSEPhoneticEvent;

// ── exports (cdecl, same as Win32 DLL) ───────────────────────────────────────

// lifecycle
int DSECreate(int apiVersion, int* handleOut);
int DSEDelete(int handle);
int DSEReset(int handle);
int DSEGetVersion(char* buf, int bufSize);

// voicebank
int DSESetDBMPath(const char* dbmPath, int flags);
int DSESetVVoiceTable(int apiVersion, void* table);
int DSESetVVoiceTableV4(int apiVersion, void* table);

// settings
int DSESetStaticSetting(int handle, const DSEStaticSetting* setting);
int DSESetDynamicSetting(int handle, const DSEDynamicSetting* setting);
int DSESetMasterTune(int handle, float tuneCents);
int DSESetRealtimeSynthesisSetting(int handle, int setting);
int DSESetRealtimeSynthesisCounter(int handle, int counter);
int DSESetRealtimeSynthesisMemoryMode(int handle, int mode);
int DSESetRealtimeSynthesisPortamentoTiming(int handle, float timing);
int DSESetRealtimeSynthesisQualityMode(int handle, int mode);
int DSESetRealtimeSynthesisType(int handle, int type);

// pre-synth
int DSEGetPreSynthTime(int handle, int* timeOut);
int DSESetPreSynthTime(int handle, int time);

// playback
int DSEStart(int handle);
int DSEStop(int handle);
int DSEPutPhoneticSymbols(int handle, const char* symbol,
                           float duration, int noteNum, int velocity);
int DSEDoStepSynthesis(int handle, int numSamples,
                        float* outputBuffer, int* actualSamples);

// talk mode
int DSETalkPutAllEvents(int handle, const DSEPhoneticEvent* events, int count);
int DSETalkDoStepSynthesis(int handle, int numSamples,
                            float* outputBuffer, int* actualSamples);

// export
int DSEBeginExport(int handle);
int DSEEndExport(int handle);
int DSEDoExportScore(int handle, void* scoreData);

// COM stubs (unused on Android, present for ABI compat)
int DllCanUnloadNow(void);
int DllGetClassObject(void* rclsid, void* riid, void** ppv);
int DllRegisterServer(void);

#ifdef __cplusplus
}
#endif
