#pragma once

#include "repository/TattooAssetAuditor.h"

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace stui::native {

enum class NativeAssetAuditState {
    idle,
    running,
    completed,
    cancelled,
    failed,
};

struct NativeAssetAuditSnapshot {
    NativeAssetAuditState state{NativeAssetAuditState::idle};
    std::shared_ptr<const repository::TattooAssetAuditReport> report;
    std::filesystem::path savedReportPath;
    bool reportSaved{};
    std::string errorMessage;
};

using NativeArchiveExistsBatch = std::function<std::vector<bool>(
    std::span<const std::string> resourcePaths,
    const std::atomic_bool& cancelRequested)>;

using NativeAssetAuditCompletedCallback =
    std::function<void(const repository::TattooAssetAuditReport&, bool reportSaved)>;

class NativeAssetAuditRuntime {
public:
    NativeAssetAuditRuntime(
        std::filesystem::path looseRoot,
        std::filesystem::path reportOutputPath,
        NativeArchiveExistsBatch archiveExistsBatch = {},
        NativeAssetAuditCompletedCallback onCompleted = {});
    ~NativeAssetAuditRuntime();

    NativeAssetAuditRuntime(const NativeAssetAuditRuntime&) = delete;
    NativeAssetAuditRuntime& operator=(const NativeAssetAuditRuntime&) = delete;

    [[nodiscard]] bool start(repository::TattooCatalogSnapshot catalog);
    void cancel() noexcept;
    [[nodiscard]] NativeAssetAuditSnapshot snapshot() const;
    [[nodiscard]] bool isRunning() const noexcept;

private:
    static bool writeReportFile(
        const std::filesystem::path& path,
        const std::string& content);

    std::filesystem::path m_looseRoot;
    std::filesystem::path m_reportOutputPath;
    NativeArchiveExistsBatch m_archiveExistsBatch;
    NativeAssetAuditCompletedCallback m_onCompleted;

    mutable std::mutex m_mutex;
    NativeAssetAuditState m_state{NativeAssetAuditState::idle};
    std::shared_ptr<const repository::TattooAssetAuditReport> m_report;
    bool m_reportSaved{};
    std::string m_errorMessage;
    std::atomic_bool m_cancelRequested{};
    std::jthread m_worker;
};

}  // namespace stui::native
