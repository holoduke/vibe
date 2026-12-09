#pragma once

namespace vibe::crash {

// Install Windows SEH unhandled-exception filter + a C++ std::set_terminate
// hook. Both dump a symbolic stack trace into the vibe::log file (and stderr)
// before the process dies, so we get a real call stack for crashes that
// otherwise surface as a corrupted std::exception or a silent SEH abort.
//
// Call once, after vibe::log::open(), before any work that might crash.
// Idempotent.
void install();

// VIBE_HANG_DUMP=<s> (a test aid): after <s> seconds a run that is still going logs every thread's stack and ends.
void hang_watchdog();

// A start that failed because the video driver was not back yet (it fell over a moment ago: the
// swapchain cannot be made, on a device that came up while the driver was still restarting) is
// worth doing again from nothing: `want_start_again` notes the reason (setup.cpp), and main calls
// `start_again` on its way out - it waits a few seconds, starts this exe again with the same command
// line and returns true (at most four times in a row, the waits growing; the log goes on in the same file).
void want_start_again(const char* why);
bool start_again();

} // namespace vibe::crash
