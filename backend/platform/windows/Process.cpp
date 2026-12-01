// Windows: running programs with CreateProcess, with no console window.

#include "Process.h"
#include "utils/Strings.h"

#include <windows.h>

namespace gwl {

namespace {

// The command line for argv, with each argument quoted so spaces survive.
std::wstring commandLine(const std::vector<std::string>& argv) {
    std::string line;
    for (const auto& arg : argv) {
        if (!line.empty()) {
            line += ' ';
        }
        line += quoteWindowsArgument(arg);
    }
    return toWide(line);
}

bool start(const std::vector<std::string>& argv, PROCESS_INFORMATION& info, HANDLE output = nullptr) {
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    if (output) {
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdOutput = output;
        startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    }
    std::wstring line = commandLine(argv);
    return CreateProcessW(nullptr, line.data(), nullptr, nullptr, output != nullptr, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &info) != 0;
}

}  // namespace

int runProgram(const std::vector<std::string>& argv, std::string* output) {
    HANDLE readPipe = nullptr, writePipe = nullptr;
    if (output) {
        SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        if (!CreatePipe(&readPipe, &writePipe, &attributes, 0)) return -1;
        if (!SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0)) {
            CloseHandle(readPipe);
            CloseHandle(writePipe);
            return -1;
        }
    }
    PROCESS_INFORMATION info{};
    const bool started = start(argv, info, writePipe);
    if (writePipe) CloseHandle(writePipe);
    if (!started) {
        if (readPipe) CloseHandle(readPipe);
        return -1;
    }
    bool readOk = true;
    if (output) {
        output->clear();
        char buffer[8192];
        DWORD count = 0;
        for (;;) {
            if (!ReadFile(readPipe, buffer, sizeof(buffer), &count, nullptr)) {
                readOk = GetLastError() == ERROR_BROKEN_PIPE;
                break;
            }
            if (!count) break;
            output->append(buffer, count);
        }
        CloseHandle(readPipe);
    }
    WaitForSingleObject(info.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(info.hProcess, &code);
    CloseHandle(info.hThread);
    CloseHandle(info.hProcess);
    return readOk ? static_cast<int>(code) : -1;
}

void runProgramDetached(const std::vector<std::string>& argv) {
    PROCESS_INFORMATION info{};
    if (start(argv, info)) {
        CloseHandle(info.hThread);
        CloseHandle(info.hProcess);
    }
}

}  // namespace gwl
