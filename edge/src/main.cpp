#include "machinaedge/build_info.hpp"

#include <cstddef>
#include <iostream>
#include <span>
#include <string_view>

namespace {

constexpr int kExitOk = 0;
constexpr int kExitUsage = 2;

}  // namespace

int main(int argc, char** argv) {
    const std::span<char*> args(argv, static_cast<std::size_t>(argc));

    if (!args.empty()) {
        for (const char* arg : args.subspan(1)) {
            if (std::string_view(arg) == "--version") {
                std::cout << "machinaedge-gateway " << machinaedge::version() << '\n';
                return kExitOk;
            }
        }
    }

    // The gateway runtime is implemented in a later milestone.
    std::cerr << "usage: machinaedge_gateway --version\n";
    return kExitUsage;
}
