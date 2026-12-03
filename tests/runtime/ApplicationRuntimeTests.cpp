#include "runtime/ApplicationRuntime.h"

#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

void expect(bool condition, std::string_view message) {
    if (!condition) {
        throw std::runtime_error(std::string(message));
    }
}

void retainsMismatchedApiVersionWithoutMakingApiAvailable() {
    stui::runtime::ApplicationRuntime application;

    application.noteSlaveTatsVersionMismatch(99);

    expect(!application.runtime().apiAvailable(), "expected mismatched API to remain unavailable");
    expect(application.runtime().apiVersion() == 99, "expected diagnostic API version retention");
    expect(&application.service() == &application.service(), "expected one stable service instance");
}

void bindsSlaveTatsApiToOwnedRuntime() {
    stui::runtime::ApplicationRuntime application;
    slavetats::interface::Addresses api{};
    api.current_version = slavetats::interface::Addresses::version;

    application.bindSlaveTats(&api);

    expect(application.runtime().apiAvailable(), "expected bound API availability");
    expect(application.runtime().api() == &api, "expected owned runtime to retain API pointer");
    expect(application.runtime().apiVersion() == 1, "expected interface v1");
}

void bindsSlaveTatsV2ApiWithoutV1Pointer() {
    stui::runtime::ApplicationRuntime application;
    slavetats::interface_v2::Addresses api{};
    api.current_version = slavetats::interface_v2::Addresses::version;

    application.bindSlaveTatsV2(&api);

    expect(application.runtime().apiAvailable(), "expected v2 bound API availability");
    expect(application.runtime().api() == nullptr, "v2 bind must not expose the v1 pointer");
    expect(application.runtime().apiVersion() == 2, "expected interface v2");
}

}  // namespace

int main() {
    try {
        retainsMismatchedApiVersionWithoutMakingApiAvailable();
        std::cout << "PASS retains mismatched API version without making API available\n";
        bindsSlaveTatsApiToOwnedRuntime();
        std::cout << "PASS binds SlaveTats API to owned runtime\n";
        bindsSlaveTatsV2ApiWithoutV1Pointer();
        std::cout << "PASS binds SlaveTats v2 API without v1 pointer\n";
    } catch (const std::exception& error) {
        std::cerr << "FAIL " << error.what() << '\n';
        return 1;
    }
    return 0;
}
