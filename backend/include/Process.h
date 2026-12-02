// Running other programs: the helpers the fixes use, such as curl and pkexec. Each platform implements these.

#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace gwl {

// Runs a program and optionally captures stdout. Returns its exit code, or -1 on a start/read failure.
int runProgram(const std::vector<std::string>& argv, std::string* output = nullptr);

// The reader returns bytes read, zero at EOF, or -1 on failure.
bool readProcessOutput(std::string& output, const std::function<std::ptrdiff_t(char*, std::size_t)>& read);

// Starts a program and doesn't wait for it.
void runProgramDetached(const std::vector<std::string>& argv);

}  // namespace gwl
