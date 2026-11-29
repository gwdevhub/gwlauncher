#include "LauncherUpdate.h"

#include "utils/Strings.h"

#ifndef GWL_BUILD
#define GWL_BUILD 0
#endif

namespace gwl {

std::optional<std::uint32_t> revisionOfTag(const std::string& tag) {
    if (tag.empty() || tag[0] != 'r') {
        return std::nullopt;
    }
    const std::string rest = tag.substr(1);
    const std::string number = rest.substr(0, rest.find('.'));
    if (number.size() > 9) {
        return std::nullopt;
    }
    return stringToUint32(number);
}

std::uint32_t currentBuild() {
    return static_cast<std::uint32_t>(GWL_BUILD);
}

}  // namespace gwl
