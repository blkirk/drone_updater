#pragma once

// MESH_LOG: forward milestone log lines as text to a UMSH channel, through a
// UMSH radio wired to a spare UART. A background task owns the radio, so a
// blocked main task (a DFU in progress) never starves the link, and a missing
// radio never stalls the caller: messages that don't fit the queue are
// dropped and counted.

#include "config.h"

namespace mesh_log {

// Start the radio task when cfg.umsh_enable is set. Call once at boot.
void begin(const config::Config& cfg);

// printf-style text for the channel. Never blocks; a no-op when disabled.
// Thread-safe.
void send(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

}  // namespace mesh_log
