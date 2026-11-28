#pragma once

// Tiny line-based Serial console for diagnostics and setting values before the web UI exists.

class Scd41;

namespace console {
void begin(Scd41 &sensor);
// Non-blocking: consumes available Serial bytes, executes a command on newline.
void loop();
}  // namespace console
