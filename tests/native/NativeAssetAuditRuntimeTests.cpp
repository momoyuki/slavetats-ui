#include "native/NativeAssetAuditRuntime.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using stui::native::NativeAssetAuditRuntime;
using stui::native::NativeAssetAuditState;
using stui::repository::TattooCatalog;
using stui::repository::TattooDefinition;
using stui::repository::TattooRepository;

class TempDir {
public:
    TempDir() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        m_path = fs::temp_directory_path() / ("stui-asset-audit-runtime-" + std::to_string(stamp));
        fs::create_directories(m_path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(m_path, ec);
    }
    void touch(const fs::path& rel) const {
        fs::create_directories((m_path / rel).parent_path());
        std::ofstream out(m_path / rel, std::ios::binary);
        out << "DDS ";
    }
    [[nodiscard]] const fs::path& path() const noexcept { return m_path; }

private:
    fs::path m_path;
};

void expect(bool condition, std::string_view message) {
    if (!condition) throw std::runtime_error(std::string(message));
}

void runsAsyncWritesReportAndRejectsDuplicateStart() {
    TempDir dir;
    dir.touch("loose/present.dds");
    const auto reportFile = dir.path() / "out" / "SlaveTatsUI-AssetAudit.txt";

    const auto catalog = std::make_shared<const TattooCatalog>(TattooCatalog{
        .repository = TattooRepository({
            TattooDefinition{
                .sourceId = "pack.json",
                .sourceFile = "pack.json",
                .packName = "Pack",
                .sourceIndex = 0,
                .name = "Present",
                .section = "Marks",
                .texturePath = "present.dds",
                .area = "Body",
            },
            TattooDefinition{
                .sourceId = "pack.json",
                .sourceFile = "pack.json",
                .packName = "Pack",
                .sourceIndex = 1,
                .name = "Missing",
                .section = "Marks",
                .texturePath = "missing.dds",
                .area = "Body",
            },
        }),
        .sourceCount = 1,
    });

    std::promise<void> probeEntered;
    std::promise<void> allowFinish;
    auto probeFuture = probeEntered.get_future();
    auto allowFuture = allowFinish.get_future().share();
    std::atomic_bool callbackCalled{false};
    std::atomic_bool callbackSaved{false};

    NativeAssetAuditRuntime runtime(
        dir.path() / "loose",
        reportFile,
        [&](std::span<const std::string> paths, const std::atomic_bool&) {
            probeEntered.set_value();
            allowFuture.wait();
            return std::vector<bool>(paths.size(), false);
        },
        [&](const stui::repository::TattooAssetAuditReport&, bool saved) {
            callbackSaved.store(saved);
            callbackCalled.store(true);
        });

    expect(runtime.start(catalog), "first start should succeed");
    probeFuture.wait();
    expect(runtime.isRunning(), "audit should report running while probe blocks");
    expect(!runtime.start(catalog), "duplicate start while running must be rejected");
    allowFinish.set_value();

    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (runtime.isRunning() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(5ms);
    }

    const auto snap = runtime.snapshot();
    expect(snap.state == NativeAssetAuditState::completed, "audit should complete");
    expect(snap.reportSaved && fs::is_regular_file(reportFile),
        "completed audit should save report file");
    expect(callbackCalled.load() && callbackSaved.load(),
        "completion callback should fire with saved=true");
    expect(snap.report && snap.report->matchedLooseCount == 1 &&
            snap.report->missingTextures.size() == 1,
        "report should match 1 loose and 1 missing texture");
}

void cancelStopsRunningAuditCleanlyAndAllowsRescan() {
    TempDir dir;
    const auto catalog = std::make_shared<const TattooCatalog>(TattooCatalog{
        .repository = TattooRepository({
            TattooDefinition{
                .sourceId = "pack.json",
                .sourceFile = "pack.json",
                .packName = "Pack",
                .sourceIndex = 0,
                .name = "Missing",
                .section = "Marks",
                .texturePath = "missing.dds",
                .area = "Body",
            },
        }),
        .sourceCount = 1,
    });

    std::promise<void> probeEntered;
    auto probeFuture = probeEntered.get_future();
    std::atomic_int calls{0};

    NativeAssetAuditRuntime runtime(
        dir.path(),
        dir.path() / "report.txt",
        [&](std::span<const std::string> paths, const std::atomic_bool& cancel) {
            if (calls.fetch_add(1) == 0) {
                probeEntered.set_value();
                const auto waitUntil = std::chrono::steady_clock::now() + 5s;
                while (!cancel.load() && std::chrono::steady_clock::now() < waitUntil) {
                    std::this_thread::sleep_for(5ms);
                }
            }
            return std::vector<bool>(paths.size(), false);
        });

    expect(runtime.start(catalog), "initial audit should start");
    probeFuture.wait();
    runtime.cancel();

    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (runtime.isRunning() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(5ms);
    }
    expect(runtime.snapshot().state == NativeAssetAuditState::cancelled,
        "cancelled audit should enter cancelled state");

    expect(runtime.start(catalog), "re-scan after cancel should start cleanly");
    const auto deadline2 = std::chrono::steady_clock::now() + 5s;
    while (runtime.isRunning() && std::chrono::steady_clock::now() < deadline2) {
        std::this_thread::sleep_for(5ms);
    }
    expect(runtime.snapshot().state == NativeAssetAuditState::completed,
        "re-scan should complete");
}

template <class Fn>
void run(std::string_view name, Fn&& fn) {
    try {
        fn();
        std::cout << "PASS " << name << '\n';
    } catch (const std::exception& error) {
        std::cerr << "FAIL " << name << ": " << error.what() << '\n';
        std::exit(1);
    }
}

}  // namespace

int main() {
    run("runs async, writes report, and rejects duplicate start",
        runsAsyncWritesReportAndRejectsDuplicateStart);
    run("cancel stops running audit cleanly and allows re-scan",
        cancelStopsRunningAuditCleanlyAndAllowsRescan);
    return 0;
}
