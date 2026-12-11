/*
 * SPDX-License-Identifier: MIT
 *
 * Minimal process runner: executes a program with an argv vector (never through a shell),
 * optionally feeds stdin, captures stdout+stderr, and enforces a timeout.
 */

#pragma once

#include <string>
#include <vector>

namespace pb {

struct ProcessResult {
    int exit_code{-1};       // -1 when the program could not be started or was killed
    bool timed_out{false};
    std::string output;      // stdout and stderr, interleaved
};

// Runs argv[0] (looked up in PATH) with LC_ALL=C. stdin_data is written to the child's
// stdin and then closed. timeout_ms <= 0 means 30 s. Output beyond max_output bytes is
// dropped (the process still runs to completion).
ProcessResult run_process(const std::vector<std::string>& argv,
                          const std::string& stdin_data = {},
                          int timeout_ms = 30000,
                          size_t max_output = 1024 * 1024);

// True if an executable with this name is on PATH.
bool program_exists(const std::string& name);

} // namespace pb
