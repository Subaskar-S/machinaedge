#include "machinaedge/build_info.hpp"

#ifndef MACHINAEDGE_VERSION
#error "MACHINAEDGE_VERSION must be defined by the build system"
#endif

namespace machinaedge {

std::string_view version() noexcept {
    return MACHINAEDGE_VERSION;
}

}  // namespace machinaedge
