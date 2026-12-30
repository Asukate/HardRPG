#pragma once
// PC tool only (FH_DRAWLOG=N): draws everything on the CPU as usual, but keeps
// count of what the same calls would cost the Vita's GPU backend: draws and
// covered pixels, textures sent again because the CPU changed them, and GPU
// canvases read back because a call has no GPU path. Prints per-frame
// averages every N frames.
namespace host_draw_log {
void install();
void frame(unsigned frameNo, unsigned every);
void pictures(unsigned frameNo, unsigned every);   // FH_PICLOG=N: what is held, and when it was last drawn
}
