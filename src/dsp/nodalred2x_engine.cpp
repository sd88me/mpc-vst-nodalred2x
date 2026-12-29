/* NodalRed2x for MPC: gearmulator's Clavia Nord Lead 2x emulation (n2xLib: the 68331 firmware plus two DSP56362) as an mpc-vst-plugins
 * engine (wrapper/engine.h). GPL-3.0.
 *
 * One emulator thread per instance runs n2x::Device through synthLib::Plugin, fills a ring of float stereo, and render() only drains it.
 * Single mode, part A on MIDI channel 1. The instrument holds no sounds of its own (its patch memory is flash the emulator never has), so
 * a sound is 66 parameter bytes this engine keeps: edits go to the firmware as MIDI controllers (most) or a whole single dump (the morph
 * amounts), a sound is loaded as a single dump. Sounds come from a small built-in STARTERS bank and from <data_dir>/banks/ (.syx / .mid
 * files of Nord Lead 2 / 2x single dumps, 99 to a bank). The parameter table is generated (tools/gen_params.py -> nodalred2x_params.h).
 *
 * ROM: <data_dir>/roms/*.bin (512 kB Nord Lead 2x flash dump). None ships. Favourites: <data_dir>/favourites.dat. */
#include "fast_cores.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <filesystem>
#include <strings.h>
#include <exception>
#include <linux/futex.h>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <ctime>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <vector>

extern "C" {
#include "engine.h"
}

#include "synthLib/deviceTypes.h"
#include "synthLib/midiTypes.h"
#include "synthLib/midiToSysex.h"
#include "synthLib/plugin.h"
#include "n2xLib/n2xdevice.h"
#include "n2xLib/n2xstate.h"
#include "n2xLib/n2xmiditypes.h"
#include "n2xLib/n2xtypes.h"

#include "nodalred2x_params.h"
#include "nodalred2x_audio.h"

namespace {

constexpr int kRate = 44100, kBlock = 128;
constexpr int kRingFrames = 16384;               // power of two
constexpr int kTargetFill = 1024;                // frames the emulator thread keeps queued (~23 ms)
constexpr int kBoostFill = 2688;                 // ~60 ms, for 400 ms after a sound load (EMULATOR_PORTS.md section 3)
constexpr int kNumBytes = 66;                    // parameter bytes of a single
constexpr int kFavSlots = 64;
constexpr int kMaxBanks = 64;
constexpr size_t kRomSize = 524288;
static_assert(sizeof(std::atomic<uint32_t>) == 4 && std::atomic<uint32_t>::is_always_lock_free,
              "Linux futexes require a lock-free 32-bit word");
static_assert(kTargetFill <= kBoostFill && kBoostFill + kBlock <= kRingFrames,
              "A refill must fit below either watermark");

using Patch = std::array<uint8_t, kNumBytes>;

long long mono_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* CPU ticks of this process's emulator threads (ours "NRemu", gearmulator's "DSP ..." and the 68331's), for the STATS readout */
long emu_thread_ticks(pid_t host_tid) {
    long total = 0;
    DIR *d = opendir("/proc/self/task");
    if (!d) return 0;
    while (struct dirent *e = readdir(d)) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        char path[64], line[512];
        snprintf(path, sizeof path, "/proc/self/task/%s/comm", e->d_name);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        const bool ours = fgets(line, sizeof line, f) && (!strncmp(line, "NRemu", 5) || !strncmp(line, "DSP", 3) || !strncmp(line, "MC68", 4));
        fclose(f);
        if (!ours || atoi(e->d_name) == host_tid) continue;
        snprintf(path, sizeof path, "/proc/self/task/%s/stat", e->d_name);
        f = fopen(path, "r");
        if (!f) continue;
        if (fgets(line, sizeof line, f)) {
            const char *q = strrchr(line, ')');
            unsigned long ut = 0, st = 0;
            if (q && sscanf(q + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu", &ut, &st) == 2) total += (long)(ut + st);
        }
        fclose(f);
    }
    closedir(d);
    return total;
}

/* single parameter -> MIDI controller (n2xmiditypes.h), -1: none (a single dump carries it) */
const int8_t *cc_table() {
    static int8_t t[kNumBytes];
    static bool init = false;
    if (!init) {
        memset(t, -1, sizeof t);
        const struct { int p, cc; } m[] = {
            {n2x::Gain, 7}, {n2x::OctaveShift, 17}, {n2x::ModWheelDest, 18}, {n2x::Unison, 16}, {n2x::VoiceMode, 15}, {n2x::Auto, 65}, {n2x::Portamento, 5},
            {n2x::Lfo1Rate, 19}, {n2x::Lfo1Waveform, 20}, {n2x::Lfo1Dest, 21}, {n2x::Lfo1Level, 22}, {n2x::Lfo2Rate, 23}, {n2x::Lfo2Dest, 24},
            {n2x::ArpRange, 25}, {n2x::ModEnvA, 26}, {n2x::ModEnvD, 27}, {n2x::ModEnvDest, 28}, {n2x::ModEnvLevel, 29}, {n2x::O1Waveform, 30},
            {n2x::O2Waveform, 31}, {n2x::O2Pitch, 78}, {n2x::O2PitchFine, 33}, {n2x::FmDepth, 70}, {n2x::O2Keytrack, 34}, {n2x::PW, 79}, {n2x::Sync, 35},
            {n2x::Mix, 8}, {n2x::AmpEnvA, 73}, {n2x::AmpEnvD, 36}, {n2x::AmpEnvS, 37}, {n2x::AmpEnvR, 72}, {n2x::FilterEnvA, 38}, {n2x::FilterEnvD, 39},
            {n2x::FilterEnvS, 40}, {n2x::FilterEnvR, 41}, {n2x::FilterType, 44}, {n2x::Cutoff, 74}, {n2x::Resonance, 42}, {n2x::FilterEnvAmount, 43},
            {n2x::FilterVelocity, 45}, {n2x::FilterKeytrack, 46}};
        for (auto &e : m) t[e.p] = (int8_t)e.cc;
        init = true;
    }
    return t;
}

enum CmdType : uint8_t { C_MIDI, C_PARAM, C_LOAD, C_PANIC, C_MULTI };
struct Cmd {
    CmdType type = C_MIDI;
    uint8_t m[3] = {0, 0, 0};
    int a = 0, b = 0;
    Patch patch{};
};

struct BounceEvent {
    uint32_t frame;
    Cmd cmd;
};

struct BounceTransport {
    uint32_t frame = 0;
    double ppq = -1.0, bpm = 0.0;
    bool playing = false;
};

struct Bounce {
    std::mutex mutex;
    std::condition_variable changed;
    std::atomic<bool> active{false}, resetNotes{false}, refillLive{false};
    bool prepared = false;
    unsigned generation = 0;
    uint32_t until = 0, blockStart = 0;
    double fraction = 0;
    std::deque<BounceEvent> events;
    std::deque<BounceTransport> transport;
    uint32_t late = 0, dropped = 0, missing = 0;
};

struct Sound { std::string name; Patch p; };
struct Bank { std::string name; std::vector<Sound> sounds; };

struct Inst {
    std::string dir;
    std::unique_ptr<FILE, decltype(&fclose)> log{nullptr, &fclose};
    std::thread th;
    std::atomic<bool> stop{false}, ready{false}, failed{false};

    std::vector<float> ring = std::vector<float>(kRingFrames * 2);     // float: a loud sound may pass full scale (no clipping here)
    std::atomic<uint32_t> wr{0}, rd{0};
    std::atomic<uint32_t> refill_waiting{0};
    std::atomic<uint32_t> underruns{0};
    std::atomic<uint32_t> ring_min{0xffffffffu}, burst_max{0};
    std::atomic<int> emu_cpu{0};
    Bounce bounce;

    void wake_refill() {
        if (refill_waiting.exchange(0, std::memory_order_acq_rel))
            syscall(SYS_futex, &refill_waiting, FUTEX_WAKE_PRIVATE, 1, nullptr, nullptr, 0);
    }

    void wait_for_refill(uint32_t write, uint32_t target) {
        // Arm before checking again. A consumer that already signalled publishes its
        // read position through the exchange; a later signal clears the futex word.
        refill_waiting.exchange(1, std::memory_order_acq_rel);
        const uint32_t fill = write - rd.load(std::memory_order_acquire);
        if (!stop.load(std::memory_order_acquire) && !bounce.active.load(std::memory_order_acquire) && fill >= target)
            syscall(SYS_futex, &refill_waiting, FUTEX_WAIT_PRIVATE, 1, nullptr, nullptr, 0);
        refill_waiting.exchange(0, std::memory_order_acq_rel);
    }

    void xlog(const char *fmt, ...) const {
        FILE *file = log.get();
        if (!file) return;
        va_list ap;
        va_start(ap, fmt);
        vfprintf(file, fmt, ap);
        va_end(ap);
        fputc('\n', file);
        fflush(file);
    }

    std::mutex qm;
    std::vector<Cmd> q;

    std::atomic<uint8_t> raw[kNumBytes];                      // the current sound's parameter bytes, what the UI reads and writes
    std::atomic<int> multi[4];                                // lfo1_sync, lfo2_sync, bend_range, unison_detune
    std::atomic<int> bank{0}, preset{0}, page{0}, gain{70}, bank_page{0};
    std::atomic<int> next_midi_bank{-1};
    std::atomic<uint32_t> load_gen{0}, rev{1};
    std::mutex sm;
    char status[96] = "Starting...";
    char rom_name[96] = "";
    std::vector<Bank> banks;                                  // 0 = STARTERS, then one per 99 sounds of each file in banks/
    std::atomic<double> host_bpm{0.0}, host_ppq{-1.0};
    std::atomic<bool> host_playing{false};

    std::mutex fm;
    int fav_count = 0, fav_current = -1;
    unsigned fav_gen = 0;
    uint32_t fav_stamp = 0;
    char fav_name[kFavSlots][24] = {};
    Patch fav_patch[kFavSlots];
    std::atomic<long long> fav_list_ms{-100000};
    Patch fav_pend{};                 // +FAV: the sound as it was when the naming keyboard opened (under fm)
    bool fav_pend_ok = false;
    uint32_t rng = 0x9e3779b9u;
    std::mutex stm;
    char stats_cache[96] = "";
    int stats_cpu = -1;

    void bump() { rev.fetch_add(1, std::memory_order_relaxed); }
    void set_status(const char *s) {
        { std::lock_guard<std::mutex> l(sm); snprintf(status, sizeof status, "%s", s); }
        bump();
    }
    void push(Cmd &&c, const uint32_t *frame = nullptr) {
        if (frame) { // Timed commands are published with the bounce mutex held.
            if (bounce.events.size() < 4096) bounce.events.push_back({*frame, std::move(c)});
            else ++bounce.dropped;
            return;
        }
        std::lock_guard<std::mutex> lock(qm);
        if (q.size() < 4096) q.push_back(std::move(c));
    }
};

int bank_count(Inst *in) { return (int)in->banks.size(); }
int bank_size(Inst *in, int b) { return b >= 0 && b < bank_count(in) ? (int)in->banks[b].sounds.size() : 0; }

/* ---- parameter conversion */
std::unordered_map<std::string, int> &np_index() {
    static std::unordered_map<std::string, int> m = [] {
        std::unordered_map<std::string, int> r;
        for (int i = 0; i < NR_NUM_PARAMS; i++) r[g_nr_params[i].key] = i;
        return r;
    }();
    return m;
}
int value_to_raw(const nr_param_t &p, int v) {
    switch (p.kind) {
    case 1: return clampi(v, 0, p.hi);
    case 5: return v & 0xff;
    default: return clampi(v + p.off, p.lo, p.hi);
    }
}
int raw_to_value(const nr_param_t &p, int raw) {
    switch (p.kind) {
    case 1: return clampi(raw, 0, p.hi);
    case 5: return (int)(int8_t)raw;
    default: return clampi(raw - p.off, p.lo - p.off, p.hi - p.off);
    }
}
int field_get(const nr_param_t &p, uint8_t byte) { return p.mask ? (byte >> p.shift) & p.mask : byte; }
uint8_t field_set(const nr_param_t &p, uint8_t byte, int raw) {
    if (!p.mask) return (uint8_t)raw;
    return (uint8_t)((byte & ~(p.mask << p.shift)) | ((raw & p.mask) << p.shift));
}

Patch default_patch() {
    n2x::State::SingleDump sd;
    n2x::State::createDefaultSingle(sd, 0, n2x::SingleDumpBankEditBuffer);
    Patch p;
    for (int i = 0; i < kNumBytes; i++) p[i] = (uint8_t)(sd[6 + 2 * i] | (sd[7 + 2 * i] << 4));
    return p;
}
void set_v(Patch &p, const char *key, int v) {      // by VST value
    auto it = np_index().find(key);
    if (it == np_index().end()) return;
    const nr_param_t &q = g_nr_params[it->second];
    p[q.idx] = field_set(q, p[q.idx], value_to_raw(q, v));
}

/* the built-in STARTERS bank: sounds made for this plugin from the parameters, so there is something to play before sound sets are added */
std::vector<Sound> starters() {
    struct S { const char *name; std::vector<std::pair<const char *, int>> v; };
    const std::vector<S> list = {
        {"INIT", {}},
        {"SAW LEAD", {{"O1Waveform", 1}, {"O2Waveform", 1}, {"O2PitchFine", 6}, {"Mix", 0}, {"Cutoff", 85}, {"Resonance", 30}, {"FilterEnvAmount", 40}, {"FilterEnvD", 60},
                      {"FilterEnvS", 60}, {"AmpEnvR", 40}, {"FilterType", 1}, {"VoiceMode", 1}, {"Portamento", 15}}},
        {"PULSE BASS", {{"O1Waveform", 0}, {"O2Waveform", 0}, {"PW", 40}, {"O2Pitch", -12}, {"Cutoff", 40}, {"Resonance", 50}, {"FilterEnvAmount", 80},
                        {"FilterEnvD", 40}, {"FilterEnvS", 0}, {"AmpEnvD", 60}, {"AmpEnvS", 100}, {"VoiceMode", 0}, {"FilterType", 1}}},
        {"SOFT PAD", {{"O1Waveform", 1}, {"O2Waveform", 1}, {"O2PitchFine", 4}, {"AmpEnvA", 70}, {"AmpEnvR", 80}, {"FilterEnvA", 60}, {"FilterEnvS", 80},
                      {"Cutoff", 70}, {"FilterType", 0}, {"Lfo1Rate", 30}, {"Lfo1Dest", 1}, {"Lfo1Level", 20}}},
        {"PLUCK", {{"O1Waveform", 2}, {"O2Waveform", 1}, {"O2Pitch", 12}, {"AmpEnvD", 45}, {"AmpEnvS", 0}, {"FilterEnvD", 35}, {"FilterEnvS", 0}, {"Cutoff", 50},
                   {"FilterEnvAmount", 70}, {"Resonance", 20}}},
        {"SYNC SWEEP", {{"Sync", 1}, {"O1Waveform", 1}, {"O2Waveform", 1}, {"O2Pitch", 7}, {"ModEnvDest", 0}, {"ModEnvLevel", 40}, {"ModEnvD", 70}, {"Cutoff", 100}}},
        {"RING BELL", {{"RingMod", 1}, {"O1Waveform", 3}, {"O2Waveform", 2}, {"O2Pitch", 19}, {"AmpEnvD", 90}, {"AmpEnvS", 0}, {"AmpEnvR", 60}, {"Cutoff", 127}}},
        {"ACID", {{"O1Waveform", 1}, {"FilterType", 1}, {"Cutoff", 30}, {"Resonance", 100}, {"FilterEnvAmount", 90}, {"FilterEnvD", 30}, {"FilterEnvS", 0},
                  {"VoiceMode", 0}, {"Portamento", 20}, {"Distortion", 1}, {"Auto", 1}}},
    };
    std::vector<Sound> out;
    for (const auto &s : list) {
        Sound so;
        so.name = s.name;
        so.p = default_patch();
        for (const auto &kv : s.v) set_v(so.p, kv.first, kv.second);
        out.push_back(so);
    }
    return out;
}

/* ---- sound-set files: Nord Lead 2 / 2x single dumps, F0 33 <dev> 04 <bank> <prog> + 66 parameters as nibble pairs [+ 10 name bytes] F7 */
bool parse_single(const std::vector<uint8_t> &m, Patch &p, std::string &name) {
    if ((m.size() != n2x::g_singleDumpSize && m.size() != n2x::g_singleDumpWithNameSize) || m[0] != 0xf0 || m[1] != 0x33 || m[3] != 0x04 || m.back() != 0xf7) return false;
    if (m[4] == 0 && m[5] > 3) return false;
    if (m[4] > 10 || (m[4] >= 5 && m[4] < 10)) { /* only single banks: edit buffer (0), banks 1-4 (A-D) and the later singles (up to 10) */ }
    for (int i = 0; i < kNumBytes; i++) p[i] = (uint8_t)((m[6 + 2 * i] & 0xf) | ((m[7 + 2 * i] & 0xf) << 4));
    name.clear();
    if (m.size() == n2x::g_singleDumpWithNameSize) {
        for (int i = 0; i < 10; i++) { const uint8_t c = m[6 + 2 * kNumBytes + i]; name += (char)(c >= 32 && c < 127 ? c : ' '); }
        while (!name.empty() && name.back() == ' ') name.pop_back();
    }
    return true;
}

void scan_banks(Inst *in) {
    const std::string dir = in->dir + "/banks";
    namespace fs = std::filesystem;
    std::error_code error;
    std::vector<std::string> files;
    for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, error), end;
         !error && it != end; it.increment(error)) {
        if (it.depth() >= 4) it.disable_recursion_pending();
        std::error_code entry_error;
        if (!it->is_regular_file(entry_error)) continue;
        const std::string ext = it->path().extension().string();
        if (!strcasecmp(ext.c_str(), ".mid") || !strcasecmp(ext.c_str(), ".syx"))
            files.push_back(it->path().lexically_relative(dir).generic_string());
    }
    // Keep existing root-level bank numbers when a user adds subfolders.
    std::sort(files.begin(), files.end(), [](const auto &a, const auto &b) {
        const bool a_nested = a.find('/') != std::string::npos;
        const bool b_nested = b.find('/') != std::string::npos;
        return a_nested != b_nested ? !a_nested : a < b;
    });
    for (const auto &n : files) {
        synthLib::SysexBufferList msgs;
        if (!synthLib::MidiToSysex::extractSysexFromFile(msgs, dir + "/" + n)) { in->xlog("[banks] %s: no sysex", n.c_str()); continue; }
        std::vector<Sound> singles;
        for (auto &m : msgs) {
            Sound s;
            std::string nm;
            if (parse_single(std::vector<uint8_t>(m.begin(), m.end()), s.p, nm)) { s.name = nm; singles.push_back(s); }
        }
        in->xlog("[banks] %s: %zu messages, %zu singles", n.c_str(), msgs.size(), singles.size());
        if (singles.empty()) continue;
        std::string stem = n.substr(0, n.size() - 4);
        /* names: the dumps carry none, so an optional "<file>.txt" beside the bank gives one per line, sound 1 first
         * (tools/names_from_pdf.py writes them from Clavia's factory program list) */
        if (FILE *nf = fopen((dir + "/" + stem + ".txt").c_str(), "r")) {
            char line[64];
            for (size_t k = 0; k < singles.size() && fgets(line, sizeof line, nf); k++) {
                line[strcspn(line, "\r\n")] = 0;
                if (line[0] && singles[k].name.empty()) singles[k].name.assign(line, strnlen(line, 22));
            }
            fclose(nf);
        }
        for (auto &c : stem) c = (char)toupper((unsigned char)(c == '_' ? ' ' : c));
        if (stem.size() > 15) stem.resize(15);
        const int nb = (int)(singles.size() + NR_PER_BANK - 1) / NR_PER_BANK;
        for (int k = 0; k < nb && (int)in->banks.size() < kMaxBanks; k++) {
            Bank b;
            b.name = nb > 1 ? stem + " " + (char)('A' + k) : stem;
            b.sounds.assign(singles.begin() + k * NR_PER_BANK, singles.begin() + std::min<size_t>(singles.size(), (size_t)(k + 1) * NR_PER_BANK));
            in->banks.push_back(std::move(b));
        }
    }
    in->xlog("[banks] %zu banks", in->banks.size());
}

/* ---- MIDI building */
synthLib::SMidiEvent cc_event(int cc, int v) {
    // MPC controls edit part A directly, independently of incoming MIDI channel routing.
    synthLib::SMidiEvent event(synthLib::MidiEventSource::Editor, 0xb0, (uint8_t)cc, (uint8_t)(v & 0x7f));
    n2x::State::createPartCC(0, event);
    return event;
}

synthLib::SMidiEvent single_dump_event(const Patch &p) {
    n2x::State::SingleDump sd;
    n2x::State::createDefaultSingle(sd, 0, n2x::SingleDumpBankEditBuffer);          // header for part A, edit buffer
    for (int i = 0; i < kNumBytes; i++) { sd[6 + 2 * i] = p[i] & 0xf; sd[7 + 2 * i] = p[i] >> 4; }
    synthLib::SMidiEvent e(synthLib::MidiEventSource::Host);
    e.sysex.assign(sd.begin(), sd.begin() + n2x::g_singleDumpSize);
    e.sysex.back() = 0xf7;
    return e;
}

synthLib::SMidiEvent multi_dump_event(const Patch &p, const int *mv) {
    n2x::State::SingleDump sd;
    n2x::State::createDefaultSingle(sd, 0, n2x::SingleDumpBankEditBuffer);
    for (int i = 0; i < kNumBytes; i++) { sd[6 + 2 * i] = p[i] & 0xf; sd[7 + 2 * i] = p[i] >> 4; }
    n2x::State::MultiDump md;
    n2x::State::createDefaultMulti(md, n2x::MultiDumpBankEditBuffer);
    n2x::State::copySingleToMulti(md, sd, 0);
    for (int i = 0; i < NR_NUM_MULTI; i++) n2x::State::changeDumpParameter(md, n2x::State::getOffsetInMultiDump((n2x::MultiParam)g_nr_multi[i].mp), (uint8_t)mv[i]);
    synthLib::SysexBuffer sx(md.begin(), md.end());
    sx = n2x::State::validateDump(sx);
    synthLib::SMidiEvent e(synthLib::MidiEventSource::Host);
    e.sysex = sx;
    return e;
}

void tune_thread() {
    pthread_setname_np(pthread_self(), "NRemu");
    // Gen2 big.LITTLE (Live III: A55 0-3, A76 4-7): the fast cores minus MPC's "Audio Processing" core; the device's own threads inherit the mask.
    if (!getenv("NR_NOPIN")) fastcores::pin_this_thread();
    int nice_val = 0;
    if (const char *e = getenv("NR_NICE")) nice_val = atoi(e);
    if (nice_val) setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), nice_val);
}

void apply_loaded(Inst *in, const Patch &p, int bank, int prog) {
    for (int i = 0; i < kNumBytes; i++) in->raw[i].store(p[i]);
    if (bank >= 0) { in->bank = bank; in->preset = prog; }
    in->bump();
}
Patch current_patch(Inst *in) {
    Patch p;
    for (int i = 0; i < kNumBytes; i++) p[i] = in->raw[i].load();
    return p;
}

std::vector<uint8_t> find_rom(const std::string &dir, std::string &name) {
    DIR *d = opendir(dir.c_str());
    if (!d) return {};
    std::vector<uint8_t> out;
    while (struct dirent *e = readdir(d)) {
        const std::string n = e->d_name;
        if (n.size() < 5 || strcasecmp(n.c_str() + n.size() - 4, ".bin")) continue;
        FILE *f = fopen((dir + "/" + n).c_str(), "rb");
        if (!f) continue;
        std::vector<uint8_t> data(kRomSize + 1);
        const size_t got = fread(data.data(), 1, data.size(), f);
        fclose(f);
        if (got != kRomSize) continue;
        data.resize(got);
        out = std::move(data);
        name = n;
        break;
    }
    closedir(d);
    return out;
}

/* the device's threads, each on a core of its own (threads that hand work to each other must not queue behind one another):
 * DSP A, DSP B and the 68331 on the first three fast cores, our own emulator thread beside the lightest of them.
 * Leave scheduling within the inherited worker mask by default. Fixed destinations put every instance's DSPs on the same cores. */
void spread_threads(const Inst& in) {
    const auto fast = fastcores::usable();
    if (!getenv("NR_SPREAD") || getenv("NR_NOSPREAD") || fast.size() < 3) return;
    DIR *d = opendir("/proc/self/task");
    if (!d) return;
    while (struct dirent *e = readdir(d)) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        char path[64], comm[32] = "";
        snprintf(path, sizeof path, "/proc/self/task/%s/comm", e->d_name);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        if (!fgets(comm, sizeof comm, f)) comm[0] = 0;
        fclose(f);
        int core = -1;
        comm[strcspn(comm, "\n")] = 0;
        if (strstr(comm, "DSP A")) core = fast[0];
        else if (strstr(comm, "DSP B")) core = fast[1];
        else if (!strncmp(comm, "MC68", 4)) core = fast[2];
        if (core < 0) continue;
        cpu_set_t set;
        CPU_ZERO(&set);
        CPU_SET(core, &set);
        if (sched_setaffinity((pid_t)atoi(e->d_name), sizeof set, &set) == 0) in.xlog("[emu] %s -> core %d", comm, core);
    }
    closedir(d);
}

void emu_main(Inst *in) {
    tune_thread();
    std::string rom_name;
    std::vector<uint8_t> rom = find_rom(in->dir + "/roms", rom_name);
    if (rom.empty()) {
        in->set_status("No Nord Lead 2x ROM in nodalred2x/roms/ (512k .bin)");
        in->failed = true;
        return;
    }
    { std::lock_guard<std::mutex> l(in->sm); snprintf(in->rom_name, sizeof in->rom_name, "%s", rom_name.c_str()); }
    in->set_status("Booting the Nord Lead 2x...");
    const auto t0 = std::chrono::steady_clock::now();
    std::unique_ptr<n2x::Device> dev;
    std::unique_ptr<synthLib::Plugin> plugin;
    try {
        synthLib::DeviceCreateParams p;
        p.romData = rom;
        p.romName = rom_name;
        p.hostSamplerate = (float)kRate;
        p.homePath = in->dir;
        dev.reset(new n2x::Device(p));
        if (!dev->isValid()) throw std::runtime_error("not a Nord Lead 2x ROM");
        plugin.reset(new synthLib::Plugin(dev.get(), [](synthLib::Device *d) { return d; }));
        plugin->setMidiClockEnabled(true);
        plugin->setHostSamplerate((float)kRate, 0.0f);
        plugin->setBlockSize(kBlock);
    } catch (const std::exception &e) {
        char b[96];
        snprintf(b, sizeof b, "Nord Lead start failed: %.60s", e.what());
        in->set_status(b);
        in->failed = true;
        in->xlog("[emu] %s", b);
        return;
    }
    in->xlog("[emu] device up in %.1f s", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());

    std::vector<float> zero(512, 0.0f), spare(512 * 12, 0.0f);
    float outl[512], outr[512];
    synthLib::TAudioInputs inputs = {};
    synthLib::TAudioOutputs outputs = {};
    for (auto &i : inputs) i = zero.data();
    for (size_t k = 0; k < outputs.size(); k++) outputs[k] = spare.data() + 512 * k;
    outputs[0] = outl;
    outputs[1] = outr;

    bool dirty[kNumBytes] = {}, dump_dirty = false, multi_dirty = true;
    uint32_t block_no = 0;
    long long boost_until = 0;

    auto send_all = [&] {           // the whole current sound and the performance values
        const Patch p = current_patch(in);
        int mv[4];
        for (int i = 0; i < 4; i++) mv[i] = in->multi[i].load();
        plugin->addMidiEvent(multi_dump_event(p, mv));
        plugin->addMidiEvent(single_dump_event(p));
    };

    auto publish_audio = [&]() {
        const float g = in->gain.load() / 100.0f;
        uint32_t w = in->wr.load(std::memory_order_relaxed);
        for (int i = 0; i < kBlock; i++, w++) {
            in->ring[(w & (kRingFrames - 1)) * 2] = std::max(-8.0f, std::min(8.0f, outl[i] * g));
            in->ring[(w & (kRingFrames - 1)) * 2 + 1] = std::max(-8.0f, std::min(8.0f, outr[i] * g));
        }
        in->wr.store(w, std::memory_order_release);
    };

    auto produce = [&](bool live = true, const std::vector<BounceEvent>* timed = nullptr,
                       const BounceTransport* position = nullptr, bool resetNotes = false) {
        const uint32_t write = in->wr.load(std::memory_order_relaxed);
        std::vector<Cmd> cmds;
        { std::lock_guard<std::mutex> l(in->qm); cmds.swap(in->q); }
        for (auto &c : cmds) if (c.type == C_LOAD) { boost_until = mono_ms() + 400; break; }
        auto command = [&](const Cmd& c, uint32_t offset) {
            switch (c.type) {
            case C_MIDI: {
                synthLib::SMidiEvent msg(synthLib::MidiEventSource::Host, c.m[0], c.m[1], c.m[2]);
                msg.offset = offset;
                plugin->addMidiEvent(msg);
                break;
            }
            case C_PARAM:
                if (c.a >= 0 && c.a < kNumBytes) dirty[c.a] = true;
                break;
            case C_MULTI:
                multi_dirty = true;
                break;
            case C_LOAD: {
                memset(dirty, 0, sizeof dirty);
                dump_dirty = false;
                auto msg = single_dump_event(c.patch);
                msg.offset = offset;
                plugin->addMidiEvent(msg);
                break;
            }
            case C_PANIC:
                for (uint8_t ch = 0; ch < 16; ch++) {
                    plugin->addMidiEvent(synthLib::SMidiEvent(synthLib::MidiEventSource::Host, (uint8_t)(0xb0 | ch), 123, 0));
                    plugin->addMidiEvent(synthLib::SMidiEvent(synthLib::MidiEventSource::Host, (uint8_t)(0xb0 | ch), 120, 0));
                }
                break;
            }
        };
        for (const auto& c : cmds) command(c, 0);
        if (resetNotes) {
            plugin->addMidiEvent(cc_event(64, 0));
            plugin->addMidiEvent(cc_event(123, 0));
            plugin->addMidiEvent(cc_event(120, 0));
        }
        if (timed)
            for (const auto& e : *timed)
                command(e.cmd, std::max(0, static_cast<int32_t>(e.frame - write)));
        if (multi_dirty) {
            multi_dirty = false;
            send_all();
        }
        // parameter writes, coalesced per byte: the latest value goes out; a parameter with no controller sends the whole single
        const int8_t *cct = cc_table();
        int sent = 0;
        for (int i = 0; i < kNumBytes && sent < 8; i++) {
            if (!dirty[i]) continue;
            dirty[i] = false;
            const int v = in->raw[i].load();
            if (i == n2x::Sync) {                          // byte 52: Sync (bit 0) and Ring mod (bit 1) share a controller, Distortion has its own
                plugin->addMidiEvent(cc_event(35, v & 3));
                plugin->addMidiEvent(cc_event(80, (v >> 4) & 1));
                dump_dirty = true;                         // the controller carries only Sync; the dump makes sure Ring mod arrives
            } else if (cct[i] >= 0) plugin->addMidiEvent(cc_event(cct[i], v));
            else dump_dirty = true;
            sent++;
        }
        if (dump_dirty && !std::any_of(dirty, dirty + kNumBytes, [](bool b) { return b; })) {
            dump_dirty = false;
            plugin->addMidiEvent(single_dump_event(current_patch(in)));
        }
        {
            const double bpm = position ? position->bpm : in->host_bpm.load();
            const double ppq = position ? position->ppq : in->host_ppq.load();
            const auto ahead = position ? static_cast<int32_t>(write - position->frame)
                : static_cast<int32_t>(write - in->rd.load(std::memory_order_relaxed));
            const bool sync = bpm > 0.0 && ppq >= 0.0 && in->ready;
            const double my_ppq = sync ? ppq + ahead * bpm / 60.0 / kRate : 0.0;
            const bool playing = position ? position->playing : in->host_playing.load();
            plugin->process(inputs, outputs, kBlock, sync ? (float)bpm : 0.0f,
                live ? static_cast<float>(my_ppq) : my_ppq, sync && playing, sync);
        }
        block_no++;
        std::vector<synthLib::SMidiEvent> midiOut;
        plugin->getMidiOut(midiOut);                         // nothing is read back: the engine holds the sound

        if (live) publish_audio();
    };

    in->set_status("Warming up...");
    send_all();
    spread_threads(*in);
    multi_dirty = false;
    for (int i = 0; i < kTargetFill / kBlock + 2 && !in->stop; i++) produce();
    in->ready = true;
    in->set_status("Ready - ROM loaded");
    in->xlog("[emu] ready after %.1f s", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());

    static const bool bench = getenv("NR_BENCH") != nullptr;
    const long ticksPerSecond = sysconf(_SC_CLK_TCK);
    long last_ticks = emu_thread_ticks(-1);
    auto last_t = std::chrono::steady_clock::now();
    long long rep_ms = mono_ms();
    long slow_us = 0;
    uint32_t rep_drops = in->underruns.load();
    auto& bounce = in->bounce;
    std::vector<BounceEvent> timed;
    BounceTransport position;
    while (!in->stop) {
        if (bounce.active.load(std::memory_order_acquire)) {
            std::unique_lock<std::mutex> lock(bounce.mutex);
            if (!bounce.active) continue;
            const auto generation = bounce.generation;
            if (!bounce.prepared) {
                lock.unlock();
                position = {};
                // Allow the firmware to finish a pending patch and release live notes before the take's clock.
                for (int offset = 0; offset < kRate / 10 && !in->stop && bounce.active; offset += kBlock)
                    produce(false, nullptr, &position, offset == 0);
                lock.lock();
                if (!bounce.active || bounce.generation != generation) continue;
                bounce.prepared = true;
                bounce.changed.notify_all();
            }
            bounce.changed.wait(lock, [&] {
                return in->stop || !bounce.active || bounce.generation != generation ||
                    static_cast<int32_t>(bounce.until - in->wr.load(std::memory_order_relaxed)) > 0;
            });
            if (in->stop || !bounce.active || bounce.generation != generation) continue;
            const uint32_t start = in->wr.load(std::memory_order_relaxed);
            timed.clear();
            while (!bounce.events.empty() && static_cast<int32_t>(bounce.events.front().frame - start) < kBlock) {
                if (static_cast<int32_t>(bounce.events.front().frame - start) < 0) ++bounce.late;
                timed.push_back(std::move(bounce.events.front()));
                bounce.events.pop_front();
            }
            while (!bounce.transport.empty() && static_cast<int32_t>(bounce.transport.front().frame - start) <= 0) {
                position = bounce.transport.front();
                bounce.transport.pop_front();
            }
            lock.unlock();
            produce(false, &timed, &position);
            lock.lock();
            if (bounce.active && bounce.generation == generation) publish_audio();
            bounce.changed.notify_all();
            continue;
        }
        const uint32_t write = in->wr.load(std::memory_order_relaxed);
        const uint32_t fill = write - in->rd.load(std::memory_order_acquire);
        if (bench) in->rd.store(write);
        const uint32_t target = mono_ms() < boost_until ? (uint32_t)kBoostFill : (uint32_t)kTargetFill;
        if (!bench && fill >= target) {
            in->wait_for_refill(write, target);
            continue;
        }
        const auto c0 = std::chrono::steady_clock::now();
        const bool reset = bounce.resetNotes.load(std::memory_order_relaxed) && bounce.resetNotes.exchange(false);
        produce(true, nullptr, nullptr, reset);
        if (bounce.refillLive.load(std::memory_order_relaxed) &&
            in->wr.load(std::memory_order_relaxed) - in->rd.load(std::memory_order_acquire) >= kTargetFill) {
            std::lock_guard<std::mutex> lock(bounce.mutex);
            bounce.refillLive.store(false, std::memory_order_relaxed);
            bounce.changed.notify_all();
        }
        const long us = (long)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - c0).count();
        if (us > slow_us) slow_us = us;
        if (mono_ms() - rep_ms >= 5000) {           // one line per 5 s into journalctl -u acvs when dropouts rise (EMULATOR_PORTS.md section 4)
            const uint32_t d = in->underruns.load();
            const uint32_t rmin = in->ring_min.exchange(0xffffffffu), bmax = in->burst_max.exchange(0);
            if (d != rep_drops || getenv("NR_RINGLOG"))
                fprintf(stderr, "NodalRed2x: dropouts %u (+%u), ring min %u, host burst %u, slowest chunk %ld us, emu cpu %d%%\n",
                        d, d - rep_drops, rmin == 0xffffffffu ? 0 : rmin, bmax, slow_us, in->emu_cpu.load());
            rep_drops = d; slow_us = 0; rep_ms = mono_ms();
        }
        if ((block_no % 690) == 0) {               // ~2 s
            const auto now = std::chrono::steady_clock::now();
            const long tk = emu_thread_ticks(-1);
            const double dt = std::chrono::duration<double>(now - last_t).count();
            if (dt > 0.1 && ticksPerSecond > 0) {
                // Removing a worker also removes its cumulative ticks from the process sum.
                const long elapsedTicks = std::max(0L, tk - last_ticks);
                in->emu_cpu = static_cast<int>(100.0 * elapsedTicks / ticksPerSecond / dt);
            }
            if (bench) in->xlog("[bench] %.2fx real time, emu cpu %d%%", 690.0 * kBlock / kRate / dt, in->emu_cpu.load());
            last_ticks = tk;
            last_t = now;
        }
    }
    in->xlog("[emu] stopping");
    plugin.reset();
    dev.reset();
}

/* ------------------------------------------------------------------ favourites: "NRFAV1\n\0", then 24 name bytes + 66 parameter bytes each */
const char kFavMagic[8] = {'N', 'R', 'F', 'A', 'V', '2', '\n', 0};
// Version 1 records were contiguous. Version 2 keeps the record index and uses an empty name for a vacant slot.
int fav_first_free(const Inst *in) {
    for (int i = 0; i < kFavSlots; ++i) if (!in->fav_name[i][0]) return i;
    return kFavSlots;
}
bool fav_used(const Inst *in, int i) {
    return i >= 0 && i < kFavSlots && in->fav_name[i][0];
}

std::string fav_path(Inst *in) { return in->dir + "/favourites.dat"; }

void fav_load(Inst *in) {
    std::lock_guard<std::mutex> l(in->fm);
    FILE *f = fopen(fav_path(in).c_str(), "rb");
    if (!f) return;
    char magic[8];
    if (fread(magic, 1, sizeof magic, f) == sizeof magic) {
        const bool legacy = magic[5] == '1';
        if (legacy) magic[5] = '2';
        if (!memcmp(magic, kFavMagic, sizeof magic)) {
            for (int i = 0; i < kFavSlots; ++i) {
                char name[24];
                if (fread(name, 1, sizeof name, f) != sizeof name ||
                    fread(in->fav_patch[i].data(), 1, kNumBytes, f) != kNumBytes) break;
                name[23] = 0;
                if (!name[0] && legacy) snprintf(name, sizeof name, "Favourite %d", i + 1);
                if (!name[0]) continue;
                memcpy(in->fav_name[i], name, sizeof name);
                ++in->fav_count;
            }
        }
    }
    fclose(f);
    ++in->fav_gen;
}

bool fav_write(Inst *in) {            // under fm
    const std::string path = fav_path(in), tmp = path + ".tmp";
    FILE *f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(kFavMagic, 1, sizeof kFavMagic, f) == sizeof kFavMagic;
    int end = kFavSlots;
    while (end > 0 && !fav_used(in, end - 1)) --end;
    const unsigned char empty[kNumBytes] = {};
    for (int i = 0; ok && i < end; ++i) {
        const void *data = fav_used(in, i) ? static_cast<const void *>(in->fav_patch[i].data()) : empty;
        ok = fwrite(in->fav_name[i], 1, 24, f) == 24 && fwrite(data, 1, kNumBytes, f) == kNumBytes;
    }
    ok = (fclose(f) == 0) && ok;
    if (!ok || rename(tmp.c_str(), path.c_str()) != 0) return false;
    ++in->fav_gen;
    return true;
}

std::string sound_name(Inst *in, int b, int p);

void fav_store(Inst *in, const Patch &data, const char *name, bool rename_existing) {
    // Caller holds fm. Keep a recalled legacy duplicate in its original slot.
    const auto matches = [&](int i) { return fav_used(in, i) && (in->fav_patch[i] == data); };
    int slot = in->fav_stamp == in->load_gen && matches(in->fav_current) ? in->fav_current : -1;
    for (int i = 0; slot < 0 && i < kFavSlots; ++i) if (matches(i)) slot = i;
    const bool adding = slot < 0;
    if (!adding && !rename_existing) return;
    if (adding) slot = fav_first_free(in);
    if (slot == kFavSlots) return;

    char previous[24];
    memcpy(previous, in->fav_name[slot], sizeof previous);
    memset(in->fav_name[slot], 0, sizeof previous);
    snprintf(in->fav_name[slot], sizeof previous, "%s", name && *name ? name : "Favourite");
    if (adding) in->fav_patch[slot] = data;
    if (!fav_write(in)) {
        memcpy(in->fav_name[slot], previous, sizeof previous);
        return;
    }
    if (adding) ++in->fav_count;
    in->fav_current = slot;
    in->fav_stamp = in->load_gen;
}

void fav_save(Inst *in) {
    const Patch d = current_patch(in);
    std::string nm = sound_name(in, in->bank, in->preset);
    std::lock_guard<std::mutex> l(in->fm);
    fav_store(in, d, nm.c_str(), false);
}

/* +FAV with the naming keyboard: fav_begin keeps the sound as it is now, fav_save_as stores it under the typed name */
void fav_begin(Inst *in) {
    const Patch d = current_patch(in);
    std::lock_guard<std::mutex> l(in->fm);
    in->fav_pend = d;
    in->fav_pend_ok = true;
}

void fav_save_as(Inst *in, const char *name) {
    const Patch current = current_patch(in);
    std::lock_guard<std::mutex> l(in->fm);
    const Patch data = in->fav_pend_ok ? in->fav_pend : current;
    in->fav_pend_ok = false;
    fav_store(in, data, name, true);
}

void fav_delete(Inst *in) {
    std::lock_guard<std::mutex> l(in->fm);
    const int slot = in->fav_current;
    if (!fav_used(in, slot) || in->fav_stamp != in->load_gen) return;
    char previous[24];
    memcpy(previous, in->fav_name[slot], sizeof previous);
    memset(in->fav_name[slot], 0, sizeof previous);
    if (!fav_write(in)) {
        memcpy(in->fav_name[slot], previous, sizeof previous);
        return;
    }
    --in->fav_count;
    in->fav_current = -1;
}

void load_patch(Inst *in, const Patch &p, int bank, int prog, const uint32_t *frame = nullptr) {
    apply_loaded(in, p, bank, prog);
    Cmd c;
    c.type = C_LOAD;
    c.patch = p;
    in->push(std::move(c), frame);
    in->load_gen++;
}

void fav_pick(Inst *in, int idx, bool occupiedOnly = false) {
    std::lock_guard<std::mutex> l(in->fm);
    if (idx < 0 || idx >= kFavSlots) return;
    if (occupiedOnly && !fav_used(in, idx)) return;
    if (fav_used(in, idx)) load_patch(in, in->fav_patch[idx], -1, 0);
    in->fav_current = idx;            // an empty slot shows as picked, nothing loads
    in->fav_stamp = in->load_gen;
    in->bump();
}

/* a sound's name for the lists: the file's own (Aura editor name) or its number */
std::string sound_name(Inst *in, int b, int p) {
    if (b < 0 || b >= bank_count(in) || p < 0 || p >= bank_size(in, b)) return "";
    return in->banks[b].sounds[p].name;
}

/* ------------------------------------------------------------------ the engine interface */

void *eng_create(const char *dir) {
    auto instance = std::make_unique<Inst>();
    auto *in = instance.get();
    const char *logPath = getenv("NR_LOG");
    in->log.reset(fopen(logPath ? logPath : "/tmp/nodalred2x.log", "a"));
    in->dir = dir ? dir : "";
    const Patch def = default_patch();
    for (int i = 0; i < kNumBytes; i++) in->raw[i].store(def[i]);
    for (int i = 0; i < NR_NUM_MULTI; i++) in->multi[i].store(g_nr_multi[i].def);
    Bank st;
    st.name = "STARTERS";
    st.sounds = starters();
    in->banks.push_back(std::move(st));
    fav_load(in);
    scan_banks(in);
    in->th = std::thread(emu_main, in);
    return instance.release();
}

void eng_destroy(void *p) {
    Inst *in = (Inst *)p;
    if (!in) return;
    {
        std::lock_guard<std::mutex> lock(in->bounce.mutex);
        in->stop = true;
        in->bounce.changed.notify_all();
    }
    in->wake_refill();
    if (in->th.joinable()) in->th.join();
    delete in;
}

void select_sound(Inst *in, int bank, int prog, const uint32_t *frame = nullptr) {
    if (in->failed) { bank = clampi(bank, 0, kMaxBanks - 1); prog = clampi(prog, 0, 127); }       // no ROM: keep what was asked
    else {
        bank = clampi(bank, 0, bank_count(in) - 1);
        prog = clampi(prog, 0, std::max(0, bank_size(in, bank) - 1));
    }
    in->bank_page = bank / NR_BANK_TILES;
    in->bank = bank;
    in->preset = prog;
    in->page = prog / NR_PATCH_TILES;
    if (bank_size(in, bank) > 0) load_patch(in, in->banks[bank].sounds[prog].p, bank, prog, frame);
    in->bump();
}

void queue_midi(Inst *in, const uint8_t *msg, int len, const uint32_t *frame) {
    if (!in || len < 1 || len > 3 || msg[0] < 0x80 || msg[0] >= 0xf0) return;
    const uint8_t st = msg[0] & 0xf0;
    if (st == 0xc0 && len >= 2) {
        const int pending = in->next_midi_bank.load();
        const int bank = pending >= 0 ? pending : in->bank.load();
        if (msg[1] < bank_size(in, bank)) {
            if (pending >= 0) {
                int expected = pending;
                in->next_midi_bank.compare_exchange_strong(expected, -1);
            }
            select_sound(in, bank, msg[1], frame);
        }
        return;
    }
    if (st == 0xb0 && len >= 3 && (msg[1] == 0 || msg[1] == 32)) {
        if (msg[1] == 0 && msg[2] < bank_count(in)) in->next_midi_bank = msg[2];
        return;
    }
    Cmd c;
    c.type = C_MIDI;
    c.m[0] = st;                                // part A listens on channel 1
    c.m[1] = len > 1 ? msg[1] : 0;
    c.m[2] = len > 2 ? msg[2] : 0;
    in->push(std::move(c), frame);
}

void eng_midi(void *p, const uint8_t *msg, int len) {
    queue_midi(static_cast<Inst*>(p), msg, len, nullptr);
}

int slot_key(const char *key, const char *prefix, int max, bool *on) {
    const size_t n = strlen(prefix);
    if (strncmp(key, prefix, n) != 0) return 0;
    char *end = nullptr;
    const long v = strtol(key + n, &end, 10);
    if (end == key + n || v < 1 || v > max) return 0;
    if (*end == 0) { *on = false; return (int)v; }
    if (strcmp(end, "_on") == 0) { *on = true; return (int)v; }
    return 0;
}

int pages(Inst *in) { return std::max(1, (bank_size(in, in->bank) + NR_PATCH_TILES - 1) / NR_PATCH_TILES); }
int hexval(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

void restore_state(Inst *in, const char *s) {
    in->next_midi_bank = -1;
    auto num = [&](const char *k, int def) {
        const char *q = strstr(s, k);
        return q ? atoi(q + strlen(k)) : def;
    };
    in->bank = clampi(num("\"bank\":", 0), 0, bank_count(in) - 1);
    in->preset = clampi(num("\"preset\":", 0), 0, std::max(0, bank_size(in, in->bank) - 1));
    in->page = in->preset / NR_PATCH_TILES;
    in->bank_page = in->bank / NR_BANK_TILES;
    in->gain = clampi(num("\"gain\":", 70), 10, 400);
    for (int i = 0; i < NR_NUM_MULTI; i++) {
        char k[32];
        snprintf(k, sizeof k, "\"%s\":", g_nr_multi[i].key);
        in->multi[i] = clampi(num(k, g_nr_multi[i].def), g_nr_multi[i].lo, g_nr_multi[i].hi);
    }
    const char *h = strstr(s, "\"single\":\"");
    if (h) {
        h += 10;
        Patch pt;
        int n = 0;
        while (n < kNumBytes && hexval(h[0]) >= 0 && hexval(h[1]) >= 0) { pt[n++] = (uint8_t)(hexval(h[0]) * 16 + hexval(h[1])); h += 2; }
        if (n == kNumBytes) {
            load_patch(in, pt, -1, 0);
            Cmd c;
            c.type = C_MULTI;
            in->push(std::move(c));
            return;
        }
    }
    select_sound(in, in->bank, in->preset);
    Cmd c;
    c.type = C_MULTI;
    in->push(std::move(c));
}

void write_byte(Inst *in, int idx, uint8_t v) {
    in->raw[idx].store(v);
    Cmd c;                                      // the emulator thread coalesces: one message per byte, latest value
    c.type = C_PARAM;
    c.a = idx;
    in->push(std::move(c));
}

/* RANDOM: a random sound from every loaded bank (the empty ones have none to pick) */
void random_patch(Inst *in) {
    uint32_t r = in->rng ^ (uint32_t)time(nullptr) * 2654435761u ^ (uint32_t)clock();
    r ^= r << 13; r ^= r >> 17; r ^= r << 5;
    std::vector<int> ok;
    for (int b = 0; b < bank_count(in); b++) if (bank_size(in, b) > 0) ok.push_back(b);
    if (ok.empty()) return;
    const int b = ok[(r >> 8) % ok.size()];
    r ^= r << 13; r ^= r >> 17; r ^= r << 5;
    in->rng = r;
    select_sound(in, b, (int)((r >> 8) % (uint32_t)bank_size(in, b)));
}

void eng_set(void *p, const char *key, const char *val) {
    Inst *in = (Inst *)p;
    if (!in || !key || !val) return;
    bool on = false;
    int n;
    const bool press = atoi(val) != 0;
    if ((n = slot_key(key, "bank_slot_", NR_BANK_TILES, &on)) && !on) {
        const int b = in->bank_page * NR_BANK_TILES + n - 1;
        if (press && b < bank_count(in)) select_sound(in, b, 0);
        return;
    }
    if (!strcmp(key, "bank_page_prev")) { if (press && in->bank_page > 0) { in->bank_page--; in->bump(); } return; }
    if (!strcmp(key, "bank_page_next")) { if (press && (in->bank_page + 1) * NR_BANK_TILES < bank_count(in)) { in->bank_page++; in->bump(); } return; }
    if ((n = slot_key(key, "patch_slot_", NR_PATCH_TILES, &on)) && !on) {
        if (press && in->page * NR_PATCH_TILES + n - 1 < bank_size(in, in->bank)) select_sound(in, in->bank, in->page * NR_PATCH_TILES + n - 1);
        return;
    }
    if (!strcmp(key, "patch_page_prev")) { if (press && in->page > 0) { in->page--; in->bump(); } return; }
    if (!strcmp(key, "patch_page_next")) { if (press && in->page + 1 < pages(in)) { in->page++; in->bump(); } return; }
    if (!strcmp(key, "preset")) { select_sound(in, in->bank, atoi(val)); return; }
    if (!strcmp(key, "bank_index")) { select_sound(in, atoi(val), 0); return; }
    if (!strcmp(key, "preset_next") || !strcmp(key, "preset_prev")) {
        const int np = std::max(1, bank_size(in, in->bank));
        if (press) select_sound(in, in->bank, (in->preset + (!strcmp(key, "preset_next") ? 1 : np - 1)) % np);
        return;
    }
    if (!strcmp(key, "bank_next") || !strcmp(key, "bank_prev")) {
        const int nb = bank_count(in);
        if (press) select_sound(in, (in->bank + (!strcmp(key, "bank_next") ? 1 : nb - 1)) % nb, 0);
        return;
    }
    if (!strcmp(key, "all_notes_off")) { if (press) { Cmd c; c.type = C_PANIC; in->push(std::move(c)); } return; }
    if (!strcmp(key, "init_sound")) { if (press) select_sound(in, 0, 0); return; }
    if (!strcmp(key, "init_patch")) {
        if (press) {
            int favourite = -1;
            {
                std::lock_guard<std::mutex> l(in->fm);
                if (in->fav_stamp == in->load_gen && fav_used(in, in->fav_current))
                    favourite = in->fav_current;
            }
            if (favourite >= 0) fav_pick(in, favourite);
            else select_sound(in, in->bank, in->preset);
        }
        return;
    }
    if (!strcmp(key, "fav_save")) { if (press) { fav_save(in); in->bump(); } return; }
    if (!strcmp(key, "fav_begin")) { if (press) fav_begin(in); return; }
    if (!strcmp(key, "fav_save_as")) { fav_save_as(in, val); in->bump(); return; }
    if (!strcmp(key, "random_patch")) { if (press) random_patch(in); return; }
    if (!strcmp(key, "fav_delete")) { if (press) { fav_delete(in); in->bump(); } return; }
    if (!strcmp(key, "favourite")) { fav_pick(in, atoi(val)); return; }
    if (!strcmp(key, "pad_favourite")) { fav_pick(in, atoi(val), true); return; }
    if (!strcmp(key, "gain")) { in->gain = clampi(atoi(val), 10, 400); return; }
    if (!strcmp(key, "state")) { restore_state(in, val); return; }
    for (int i = 0; i < NR_NUM_MULTI; i++)
        if (!strcmp(key, g_nr_multi[i].key)) {
            in->multi[i] = clampi(atoi(val), g_nr_multi[i].lo, g_nr_multi[i].hi);
            Cmd c;
            c.type = C_MULTI;
            in->push(std::move(c));
            return;
        }
    auto it = np_index().find(key);
    if (it == np_index().end()) return;
    const nr_param_t &q = g_nr_params[it->second];
    write_byte(in, q.idx, field_set(q, in->raw[q.idx].load(), value_to_raw(q, atoi(val))));
}

int put(char *buf, int n, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    const int r = vsnprintf(buf, n, fmt, ap);
    va_end(ap);
    return r < 0 ? 0 : std::min(r, n - 1);
}

int eng_get(void *p, const char *key, char *buf, int n) {
    Inst *in = (Inst *)p;
    if (!in || !key || n < 2) return -1;
    bool on = false;
    int k;
    if ((k = slot_key(key, "bank_slot_", NR_BANK_TILES, &on))) {
        const int b = in->bank_page * NR_BANK_TILES + k - 1;
        if (on) return put(buf, n, "%d", b == in->bank ? 1 : 0);
        return put(buf, n, "%s", b < bank_count(in) ? in->banks[b].name.c_str() : "");
    }
    if (!strcmp(key, "bank_page_text")) return put(buf, n, "%d / %d", in->bank_page + 1, (bank_count(in) + NR_BANK_TILES - 1) / NR_BANK_TILES);
    if ((k = slot_key(key, "patch_slot_", NR_PATCH_TILES, &on))) {
        const int idx = in->page * NR_PATCH_TILES + k - 1;
        if (on) return put(buf, n, "%d", idx == in->preset ? 1 : 0);
        if (idx >= bank_size(in, in->bank)) return put(buf, n, "%s", "");
        std::lock_guard<std::mutex> l(in->sm);
        const std::string nm = sound_name(in, in->bank, idx);
        return put(buf, n, "%02d %s", idx + 1, nm.c_str());
    }
    if (!strcmp(key, "patch_page_text")) return put(buf, n, "PAGE %d / %d", in->page + 1, pages(in));
    if (!strcmp(key, "preset")) return put(buf, n, "%d", in->preset.load());
    if (!strcmp(key, "bank_index")) return put(buf, n, "%d", in->bank.load());
    if (!strcmp(key, "bank_name")) return put(buf, n, "%s", in->bank < bank_count(in) ? in->banks[in->bank].name.c_str() : "-");
    if (!strcmp(key, "preset_name")) {
        std::lock_guard<std::mutex> l(in->sm);
        const std::string nm = sound_name(in, in->bank, in->preset);
        return put(buf, n, "%02d %s", in->preset.load() + 1, nm.c_str());
    }
    if (!strcmp(key, "rom_name")) { std::lock_guard<std::mutex> l(in->sm); return put(buf, n, "%s", in->rom_name[0] ? in->rom_name : "-"); }
    if (!strcmp(key, "loading_status")) { std::lock_guard<std::mutex> l(in->sm); return put(buf, n, "%s", in->status); }
    if (!strcmp(key, "engine_stats")) {
        /* any change of a polled text makes MPC re-list its menus: hold it while the PRESET menu is in use, CPU in steps of 10 */
        std::lock_guard<std::mutex> l(in->stm);
        if (mono_ms() - in->fav_list_ms < 15000 && in->stats_cache[0]) return put(buf, n, "%s", in->stats_cache);
        const int cpu = in->emu_cpu.load();
        if (in->stats_cpu < 0 || abs(cpu - in->stats_cpu) >= 10) in->stats_cpu = cpu / 10 * 10;
        snprintf(in->stats_cache, sizeof in->stats_cache, "DROPOUTS %u   CPU %d%%", in->underruns.load(), in->stats_cpu);
        return put(buf, n, "%s", in->stats_cache);
    }
    if (!strcmp(key, "gain")) return put(buf, n, "%d", in->gain.load());
    if (!strcmp(key, "favourite")) {      // the picked favourite while it is the sound, else the first empty slot
        std::lock_guard<std::mutex> l(in->fm);
        const bool cur = in->fav_current >= 0 && in->fav_stamp == in->load_gen;
        return put(buf, n, "%d", cur ? in->fav_current : std::min(fav_first_free(in), kFavSlots - 1));
    }
    if (!strncmp(key, "favourite:", 10)) {
        in->fav_list_ms = mono_ms();
        std::lock_guard<std::mutex> l(in->fm);
        const int i = atoi(key + 10);
        return put(buf, n, "%s", fav_used(in, i) ? in->fav_name[i] : "-");
    }
    if (!strcmp(key, "bank_count")) return put(buf, n, "%d", bank_count(in));
    if (!strcmp(key, "ready")) return put(buf, n, "%d", in->ready.load() ? 1 : 0);
    if (!strcmp(key, "fav_gen")) { std::lock_guard<std::mutex> l(in->fm); return put(buf, n, "%u", in->fav_gen); }
    if (!strcmp(key, "fav_count")) { std::lock_guard<std::mutex> l(in->fm); return put(buf, n, "%d", in->fav_count); }
    if (!strncmp(key, "fav_name:", 9)) {      // the PRESET menu's names (unlike "favourite:<n>" this does not hold the CPU readout)
        std::lock_guard<std::mutex> l(in->fm);
        const int i = atoi(key + 9);
        return put(buf, n, "%s", fav_used(in, i) ? in->fav_name[i] : "");
    }
    if (!strcmp(key, "sound_name")) {         // the name the naming keyboard starts from: the picked favourite's, else the sound's
        std::string nm;
        {
            std::lock_guard<std::mutex> l(in->fm);
            if (fav_used(in, in->fav_current) && in->fav_stamp == in->load_gen) nm = in->fav_name[in->fav_current];
        }
        if (nm.empty()) { std::lock_guard<std::mutex> l(in->sm); nm = sound_name(in, in->bank, in->preset); }
        return put(buf, n, "%s", nm.c_str());
    }
    if (!strcmp(key, "fav_text")) { std::lock_guard<std::mutex> l(in->fm); return put(buf, n, "FAVOURITES %d / %d", in->fav_count, kFavSlots); }
    if (!strcmp(key, "display_rev")) return put(buf, n, "%u", in->rev.load());
    if (!strcmp(key, "state")) {
        int off = put(buf, n, "{\"state_version\":1,\"bank\":%d,\"preset\":%d,\"gain\":%d", in->bank.load(), in->preset.load(), in->gain.load());
        for (int i = 0; i < NR_NUM_MULTI; i++) off += put(buf + off, n - off, ",\"%s\":%d", g_nr_multi[i].key, in->multi[i].load());
        if (off + kNumBytes * 2 + 16 < n) {
            off += put(buf + off, n - off, ",\"single\":\"");
            static const char hx[] = "0123456789abcdef";
            for (int i = 0; i < kNumBytes; i++) { const uint8_t b = in->raw[i].load(); buf[off++] = hx[b >> 4]; buf[off++] = hx[b & 15]; }
            buf[off] = 0;
            off += put(buf + off, n - off, "\"");
        }
        off += put(buf + off, n - off, "}");
        return off;
    }
    for (int i = 0; i < NR_NUM_MULTI; i++)
        if (!strcmp(key, g_nr_multi[i].key)) return put(buf, n, "%d", in->multi[i].load());
    auto it = np_index().find(key);
    if (it != np_index().end()) {
        const nr_param_t &q = g_nr_params[it->second];
        return put(buf, n, "%d", raw_to_value(q, field_get(q, in->raw[q.idx].load())));
    }
    return -1;
}

/* the ring's frames to `out` (interleaved stereo float), silence for what is missing (an underrun) */
void render_float(Inst *in, float *out, int frames) {
    if (!in || !in->ready.load(std::memory_order_acquire)) { memset(out, 0, (size_t)frames * 2 * sizeof(float)); return; }
    uint32_t r = in->rd.load(std::memory_order_relaxed);
    const uint32_t avail = in->wr.load(std::memory_order_acquire) - r;
    if (avail < in->ring_min.load(std::memory_order_relaxed)) in->ring_min.store(avail, std::memory_order_relaxed);
    if ((uint32_t)frames > in->burst_max.load(std::memory_order_relaxed)) in->burst_max.store((uint32_t)frames, std::memory_order_relaxed);
    const int got = (int)std::min<uint32_t>(avail, (uint32_t)frames);
    for (int i = 0; i < got; i++, r++) {
        out[i * 2] = in->ring[(r & (kRingFrames - 1)) * 2];
        out[i * 2 + 1] = in->ring[(r & (kRingFrames - 1)) * 2 + 1];
    }
    in->rd.store(r, std::memory_order_release);
    if (got > 0) in->wake_refill();
    if (got < frames) {
        memset(out + got * 2, 0, (size_t)(frames - got) * 2 * sizeof(float));
        in->underruns.fetch_add(1, std::memory_order_relaxed);
    }
}

/* the 1.x API's int16 render (clips at full scale); the native front end takes floats (nodalred2x_render_float) */
void eng_render(void *p, int16_t *out, int frames) {
    float f[2 * 512];
    for (int done = 0; done < frames;) {
        const int n = std::min(frames - done, 512);
        render_float((Inst *)p, f, n);
        for (int i = 0; i < 2 * n; i++) out[2 * done + i] = (int16_t)lrintf(std::max(-32768.0f, std::min(32767.0f, f[i] * 32767.0f)));
        done += n;
    }
}

void eng_song_pos(void *p, double ppq, double bpm, int playing, int frames) {
    (void)frames;
    Inst *in = (Inst *)p;
    if (!in) return;
    in->host_ppq = ppq;
    in->host_bpm = bpm;
    in->host_playing = playing != 0;
}

const mpc_engine_t engine = {eng_create, eng_destroy, eng_midi, eng_set, eng_get, eng_render, nullptr, eng_song_pos};

}  // namespace

extern "C" const mpc_engine_t *mpc_engine(void) { return &engine; }
extern "C" void nodalred2x_render_float(void *p, float *out, int frames) { render_float((Inst *)p, out, frames); }

extern "C" bool nodalred2x_begin_bounce(void* p) {
    auto* in = static_cast<Inst*>(p);
    if (!in->ready.load(std::memory_order_acquire)) return false;
    auto& bounce = in->bounce;
    std::unique_lock<std::mutex> lock(bounce.mutex);
    const auto generation = ++bounce.generation;
    bounce.prepared = false;
    bounce.late = bounce.dropped = bounce.missing = 0;
    bounce.events.clear();
    bounce.transport.clear();
    bounce.until = in->wr.load(std::memory_order_relaxed);
    bounce.active.store(true, std::memory_order_release);
    in->wake_refill();
    bounce.changed.notify_all();
    const bool ready = bounce.changed.wait_for(lock, std::chrono::seconds(2), [&] {
        return in->stop || !bounce.active || bounce.generation != generation || bounce.prepared;
    }) && bounce.active && bounce.generation == generation && bounce.prepared && !in->stop;
    if (ready) {
        bounce.until = in->wr.load(std::memory_order_acquire);
        in->rd.store(bounce.until, std::memory_order_release);
    }
    return ready;
}

extern "C" bool nodalred2x_end_bounce(void* p, bool refillLive) {
    auto* in = static_cast<Inst*>(p);
    auto& bounce = in->bounce;
    if (!bounce.active.load(std::memory_order_acquire)) return true;
    std::unique_lock<std::mutex> lock(bounce.mutex, std::defer_lock);
    if (refillLive) lock.lock();
    else if (!lock.try_lock()) return false;
    if (!bounce.active) return true;
    bounce.events.clear();
    bounce.transport.clear();
    in->next_midi_bank.store(-1);
    eng_song_pos(in, -1.0, 0.0, 0, 0);
    in->rd.store(in->wr.load(std::memory_order_acquire), std::memory_order_release);
    bounce.resetNotes.store(true, std::memory_order_relaxed);
    bounce.refillLive.store(refillLive, std::memory_order_relaxed);
    bounce.active.store(false, std::memory_order_release);
    bounce.changed.notify_all();
    in->wake_refill();
#ifdef NR2X_HOST_TRACE
    if (refillLive)
        std::fprintf(stderr, "NR2X bounce %p late=%u dropped=%u missing=%u\n",
            p, bounce.late, bounce.dropped, bounce.missing);
#endif
    if (refillLive) {
        bounce.changed.wait_for(lock, std::chrono::milliseconds(100), [&] {
            return !bounce.refillLive || in->stop;
        });
        bounce.refillLive.store(false, std::memory_order_relaxed);
    }
    return true;
}

extern "C" void nodalred2x_bounce_transport(void* p, double offset, double ppq, double bpm, bool playing) {
    auto* in = static_cast<Inst*>(p);
    auto& bounce = in->bounce;
    std::lock_guard<std::mutex> lock(bounce.mutex);
    if (!bounce.active) return;
    const auto whole = static_cast<int32_t>(std::floor(offset));
    // Leave room for the previous production block and source interpolation to have read ahead.
    bounce.blockStart = in->rd.load(std::memory_order_relaxed) + kTargetFill + whole;
    bounce.fraction = offset - whole;
    if (bounce.transport.size() < 4096)
        bounce.transport.push_back({bounce.blockStart, ppq, bpm, playing});
}

extern "C" void nodalred2x_bounce_midi(void* p, const uint8_t* data, int size, double offset) {
    auto* in = static_cast<Inst*>(p);
    auto& bounce = in->bounce;
    std::lock_guard<std::mutex> lock(bounce.mutex);
    if (!bounce.active) return;
    const uint32_t frame = bounce.blockStart + static_cast<uint32_t>(std::llround(bounce.fraction + offset));
    queue_midi(in, data, size, &frame);
}

extern "C" bool nodalred2x_render_bounce(void* p, float* out, int frames) {
    auto* in = static_cast<Inst*>(p);
    auto& bounce = in->bounce;
    std::unique_lock<std::mutex> lock(bounce.mutex);
    const auto generation = bounce.generation;
    bounce.until = in->rd.load(std::memory_order_relaxed) + frames;
    bounce.changed.notify_all();
    const bool ready = bounce.changed.wait_for(lock, std::chrono::seconds(1), [&] {
        return in->stop || !bounce.active || bounce.generation != generation ||
            static_cast<int32_t>(in->wr.load(std::memory_order_acquire) - bounce.until) >= 0;
    }) && bounce.active && bounce.generation == generation && !in->stop;
    if (ready) render_float(in, out, frames);
    else {
        bounce.missing += frames;
        std::fill_n(out, frames * 2, 0.0f);
    }
    return ready;
}
#ifdef NR2X_HOST_TRACE
extern "C" unsigned nodalred2x_underruns(void* p) {
    return static_cast<Inst*>(p)->underruns.load(std::memory_order_relaxed);
}
#endif
