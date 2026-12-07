#include "native/NativeAssetAuditRuntime.h"

#include <exception>
#include <fstream>
#include <utility>

namespace stui::native {

NativeAssetAuditRuntime::NativeAssetAuditRuntime(
    std::filesystem::path looseRoot,
    std::filesystem::path reportOutputPath,
    NativeArchiveExistsBatch archiveExistsBatch,
    NativeAssetAuditCompletedCallback onCompleted)
    : m_looseRoot(std::move(looseRoot)),
      m_reportOutputPath(std::move(reportOutputPath)),
      m_archiveExistsBatch(std::move(archiveExistsBatch)),
      m_onCompleted(std::move(onCompleted)) {}

NativeAssetAuditRuntime::~NativeAssetAuditRuntime() {
    m_cancelRequested.store(true, std::memory_order_release);
    if (m_worker.joinable()) {
        m_worker.join();
    }
}

bool NativeAssetAuditRuntime::start(repository::TattooCatalogSnapshot catalog) {
    std::jthread previousWorker;
    {
        std::scoped_lock lock(m_mutex);
        if (m_state == NativeAssetAuditState::running) {
            return false;
        }
        previousWorker = std::move(m_worker);
        m_cancelRequested.store(false, std::memory_order_release);
        m_state = NativeAssetAuditState::running;
        m_errorMessage.clear();
        m_reportSaved = false;
    }
    if (previousWorker.joinable()) {
        previousWorker.join();
    }

    std::scoped_lock lock(m_mutex);
    m_worker = std::jthread([this, catalog = std::move(catalog)] {
        try {
            repository::TattooArchiveExistsBatch adapter;
            if (m_archiveExistsBatch) {
                adapter = [this](std::span<const std::string> resourcePaths) {
                    return m_archiveExistsBatch(resourcePaths, m_cancelRequested);
                };
            }
            auto report = std::make_shared<repository::TattooAssetAuditReport>(
                repository::auditTattooAssets(
                    catalog, m_looseRoot, adapter, &m_cancelRequested));
            if (report->cancelled || m_cancelRequested.load(std::memory_order_acquire)) {
                report->cancelled = true;
                std::scoped_lock doneLock(m_mutex);
                m_report = std::move(report);
                m_reportSaved = false;
                m_state = NativeAssetAuditState::cancelled;
                return;
            }

            bool saved = false;
            if (!m_reportOutputPath.empty()) {
                saved = writeReportFile(
                    m_reportOutputPath,
                    repository::formatTattooAssetAuditReport(*report));
            }
            {
                std::scoped_lock doneLock(m_mutex);
                m_report = report;
                m_reportSaved = saved;
                m_state = NativeAssetAuditState::completed;
            }
            if (m_onCompleted) {
                try { m_onCompleted(*report, saved); } catch (...) {}
            }
        } catch (const std::exception& error) {
            std::scoped_lock doneLock(m_mutex);
            m_errorMessage = error.what();
            m_reportSaved = false;
            m_state = NativeAssetAuditState::failed;
        } catch (...) {
            std::scoped_lock doneLock(m_mutex);
            m_errorMessage = "Unknown error during tattoo pack verification";
            m_reportSaved = false;
            m_state = NativeAssetAuditState::failed;
        }
    });
    return true;
}

void NativeAssetAuditRuntime::cancel() noexcept {
    m_cancelRequested.store(true, std::memory_order_release);
}

NativeAssetAuditSnapshot NativeAssetAuditRuntime::snapshot() const {
    std::scoped_lock lock(m_mutex);
    return NativeAssetAuditSnapshot{
        .state = m_state,
        .report = m_report,
        .savedReportPath = m_reportOutputPath,
        .reportSaved = m_reportSaved,
        .errorMessage = m_errorMessage,
    };
}

bool NativeAssetAuditRuntime::isRunning() const noexcept {
    std::scoped_lock lock(m_mutex);
    return m_state == NativeAssetAuditState::running;
}

bool NativeAssetAuditRuntime::writeReportFile(
    const std::filesystem::path& path,
    const std::string& content) {
    std::error_code error;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), error);
        if (error) return false;
    }
    auto temporary = path;
    temporary += L".tmp";
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output) return false;
        output.write(content.data(), static_cast<std::streamsize>(content.size()));
        output.flush();
        if (!output) {
            std::filesystem::remove(temporary, error);
            return false;
        }
    }
    std::filesystem::rename(temporary, path, error);
    if (error) {
        error.clear();
        std::filesystem::remove(path, error);
        error.clear();
        std::filesystem::rename(temporary, path, error);
        if (error) {
            std::filesystem::remove(temporary, error);
            return false;
        }
    }
    return true;
}

}  // namespace stui::native
