#pragma once

#include <cstdint>

extern "C" {
void nodalred2x_render_float(void* inst, float* out, int frames);
bool nodalred2x_begin_bounce(void* inst);
bool nodalred2x_end_bounce(void* inst, bool refillLive);
void nodalred2x_bounce_transport(void* inst, double offset, double ppq, double bpm, bool playing);
void nodalred2x_bounce_midi(void* inst, const uint8_t* data, int size, double offset);
bool nodalred2x_render_bounce(void* inst, float* out, int frames);
#ifdef NR2X_HOST_TRACE
unsigned nodalred2x_underruns(void* inst);
#endif
}
