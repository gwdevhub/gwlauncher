// Linux: running programs with posix_spawn, with nothing on stdin, stdout or stderr.

#include "Process.h"

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <thread>
#include <cerrno>

extern char** environ;

namespace gwl {

namespace {

pid_t spawnQuiet(const std::vector<std::string>& argv, int output = -1) {
    std::vector<char*> args;
    for (const auto& arg : argv) {
        args.push_back(const_cast<char*>(arg.c_str()));
    }
    args.push_back(nullptr);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    if (output >= 0) {
        posix_spawn_file_actions_adddup2(&actions, output, 1);
        posix_spawn_file_actions_addclose(&actions, output);
    } else {
        posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
    }
    posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
    pid_t pid = 0;
    const int status = posix_spawnp(&pid, argv[0].c_str(), &actions, nullptr, args.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    return status == 0 ? pid : -1;
}

}  // namespace

int runProgram(const std::vector<std::string>& argv, std::string* output) {
    int pipes[2] = {-1, -1};
    if (output && pipe2(pipes, O_CLOEXEC) != 0) return -1;
    const pid_t pid = spawnQuiet(argv, pipes[1]);
    if (output) close(pipes[1]);
    if (pid < 0) {
        if (output) close(pipes[0]);
        return -1;
    }
    bool readOk = true;
    if (output) {
        output->clear();
        char buffer[8192];
        for (;;) {
            const auto count = read(pipes[0], buffer, sizeof(buffer));
            if (count > 0) output->append(buffer, static_cast<std::size_t>(count));
            else if (count < 0 && errno == EINTR) continue;
            else {
                readOk = count == 0;
                break;
            }
        }
        close(pipes[0]);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return -1;
    }
    return readOk && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

void runProgramDetached(const std::vector<std::string>& argv) {
    const pid_t pid = spawnQuiet(argv);
    if (pid > 0) {
        std::thread([pid] {
            int status = 0;
            waitpid(pid, &status, 0);
        }).detach();
    }
}

}  // namespace gwl
