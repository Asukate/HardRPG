#pragma once
#include <cstdint>

// Device tests: what every thread did during a long frame. Off unless
// ux0:/data/runtime_stall_log.flag exists.
namespace vita_stall_log {
void start(int gameThreadId);
bool on();
// Game thread, at the start of each frame.
void frameBegin();
// Game thread, at the end of a frame of `frameUs`: writes one line per thread
// that ran or waited in it to `out` when the frame took 100 ms or more.
void frameEnd(uint64_t frameUs, void (*out)(const char *line));
} // namespace vita_stall_log
