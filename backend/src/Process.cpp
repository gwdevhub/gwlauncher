#include "Process.h"

namespace gwl {

bool readProcessOutput(std::string& output, const std::function<std::ptrdiff_t(char*, std::size_t)>& read) {
    output.clear();
    char buffer[8192];
    for (;;) {
        const auto count = read(buffer, sizeof(buffer));
        if (count <= 0) return count == 0;
        output.append(buffer, static_cast<std::size_t>(count));
    }
}

}  // namespace gwl
