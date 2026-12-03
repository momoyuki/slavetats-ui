#include "runtime/SlaveTatsNgInterface.h"

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
void expect(bool condition, std::string_view message) {
    if (!condition) throw std::runtime_error(std::string(message));
}

void bindAcceptsV1AndV2AndRejectsOthers() {
    slavetats::interface::Addresses v1{};
    v1.current_version = 1;
    auto bound = stui::runtime::bindSlaveTatsInterface(&v1, sizeof(v1));
    expect(bound.kind == stui::runtime::SlaveTatsInterfaceBindKind::v1, "v1 should bind");
    expect(bound.v1 == &v1, "v1 pointer");

    slavetats::interface_v2::Addresses v2{};
    v2.current_version = 2;
    bound = stui::runtime::bindSlaveTatsInterface(&v2, sizeof(v2));
    expect(bound.kind == stui::runtime::SlaveTatsInterfaceBindKind::v2, "v2 should bind");
    expect(bound.v2 == &v2, "v2 pointer");

    std::uint32_t bad = 3;
    bound = stui::runtime::bindSlaveTatsInterface(&bad, sizeof(bad));
    expect(bound.kind == stui::runtime::SlaveTatsInterfaceBindKind::none, "v3 rejected");
    expect(bound.peekedVersion == 3, "peek keeps rejected version");

    bound = stui::runtime::bindSlaveTatsInterface(nullptr, 0);
    expect(bound.kind == stui::runtime::SlaveTatsInterfaceBindKind::none, "null rejected");
    expect(bound.peekedVersion == 0, "null peeks as 0");
}
}  // namespace

int main() {
    try {
        bindAcceptsV1AndV2AndRejectsOthers();
        std::cout << "PASS SlaveTats NG interface bind helper\n";
    } catch (const std::exception& error) {
        std::cerr << "FAIL " << error.what() << '\n';
        return 1;
    }
    return 0;
}
