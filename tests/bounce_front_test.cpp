#include "dsp/nodalred2x_audio.h"
#include "mpc_vst2_abi.h"
extern "C" {
#include "engine.h"
AEffect* VSTPluginMain(audioMasterCallback);
void nodalred2x_dbg_bounce_time(AEffect*, int64_t);
}

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {
struct Fake {
    bool active = false;
    int takes = 0, live = 0, bounces = 0, releases = 0;
    double offset = -1;
};
Fake* instances[2];
int created = 0;
VstIntPtr level = 0;
VstTimeInfo transport{};
void* create(const char*) { return instances[created++] = new Fake; }
void destroy(void* p) { delete static_cast<Fake*>(p); }
void midi(void*, const uint8_t*, int) {}
void set(void*, const char*, const char*) {}
int get(void*, const char* key, char* out, int size) {
    if (std::strcmp(key, "ready") != 0 || size < 2) return -1;
    std::strcpy(out, "1");
    return 1;
}
void song(void*, double, double, int, int) {}
const mpc_engine_t fake{create, destroy, midi, set, get, nullptr, nullptr, song};

VstIntPtr host(AEffect*, VstInt32 op, VstInt32, VstIntPtr, void*, float) {
    if (op == audioMasterVersion) return 2400;
    if (op == audioMasterGetTime) return reinterpret_cast<VstIntPtr>(&transport);
    if (op == audioMasterGetCurrentProcessLevel) return level;
    return 0;
}

void dispatch(AEffect* e, VstInt32 op, VstIntPtr value = 0, float opt = 0) {
    e->dispatcher(e, op, 0, value, nullptr, opt);
}

void graph(AEffect* e) {
    dispatch(e, effStopProcess);
    dispatch(e, effSetBlockSize, 128);
    dispatch(e, effStartProcess);
}

void block(AEffect* e, int64_t time, float expected, bool note = false) {
    nodalred2x_dbg_bounce_time(e, time);
    if (note) {
        VstMidiEvent midi{};
        midi.type = kVstMidiType;
        midi.byteSize = sizeof midi;
        midi.deltaFrames = 73;
        midi.midiData[0] = static_cast<char>(0x90);
        midi.midiData[1] = 60;
        midi.midiData[2] = 100;
        VstEvents events{};
        events.numEvents = 1;
        events.events[0] = reinterpret_cast<VstEvent*>(&midi);
        e->dispatcher(e, effProcessEvents, 0, 0, &events, 0);
    }
    float l[128], r[128];
    float* out[] = {l, r};
    e->processReplacing(e, nullptr, out, 128);
    for (int i = 0; i < 128; ++i) assert(l[i] == expected && r[i] == expected);
}
}

extern "C" const mpc_engine_t* mpc_engine() { return &fake; }
extern "C" void nodalred2x_render_float(void* p, float* out, int frames) {
    auto& s = *static_cast<Fake*>(p);
    assert(!s.active);
    ++s.live;
    std::fill_n(out, 2 * frames, .125f);
}
extern "C" bool nodalred2x_begin_bounce(void* p) {
    auto& s = *static_cast<Fake*>(p);
    assert(!s.active);
    ++s.takes;
    return s.active = true;
}
extern "C" bool nodalred2x_end_bounce(void* p, bool) {
    auto& s = *static_cast<Fake*>(p);
    if (s.active) ++s.releases;
    s.active = false;
    return true;
}
extern "C" void nodalred2x_bounce_transport(void* p, double, double, double, bool) {
    assert(static_cast<Fake*>(p)->active);
}
extern "C" void nodalred2x_bounce_midi(void* p, const uint8_t*, int, double offset) {
    auto& s = *static_cast<Fake*>(p);
    assert(s.active);
    s.offset = offset;
}
extern "C" bool nodalred2x_render_bounce(void* p, float* out, int frames) {
    auto& s = *static_cast<Fake*>(p);
    assert(s.active);
    ++s.bounces;
    std::fill_n(out, 2 * frames, .5f);
    return true;
}

int main() {
    AEffect* pair[] = {VSTPluginMain(host), VSTPluginMain(host)};
    for (auto* e : pair) {
        dispatch(e, effSetSampleRate, 0, 48000.f);
        graph(e);
    }
    for (int i = 0; i < 10; ++i) for (auto* e : pair) block(e, i * 2700000, .125f);
    for (auto* e : pair) graph(e);
    for (int i = 0; i < 3; ++i) for (auto* e : pair) block(e, i * 100000, .125f);
    for (auto* e : pair) {
        block(e, 300000, .5f);
        block(e, 100000000, .5f, true);
        dispatch(e, effStopProcess);
    }
    level = 4;
    for (auto* e : pair) {
        graph(e);
        block(e, 200000000, .5f);
        dispatch(e, effStopProcess);
    }
    level = 2;
    for (auto* e : pair) block(e, 300000000, .125f);
    for (auto* s : instances) {
        assert(s->takes == 2 && s->releases == 2 && s->live > 0 && s->bounces > 0);
        assert(std::fabs(s->offset - 73 * 44100. / 48000.) < 1e-8);
    }
    for (auto* e : pair) dispatch(e, effClose);
    std::puts("VST2 bounce mode, MIDI offsets, two instances and live recovery passed");
}
