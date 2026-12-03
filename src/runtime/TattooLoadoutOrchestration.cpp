#include "runtime/TattooLoadoutOrchestration.h"

#include <optional>
#include <utility>

namespace stui::runtime {
namespace {

core::TattooLoadoutRestoreResultValue result(
    const std::uint32_t actorFormId,
    const core::TattooLoadoutRestoreState state) {
    return {.actorFormId = actorFormId, .state = state};
}

core::TattooLoadoutRestoreResultValue incompleteRollback(
    const std::uint32_t actorFormId,
    core::TattooLoadoutVerification verification) {
    auto value = result(actorFormId, core::TattooLoadoutRestoreState::rollbackIncomplete);
    value.affectedSlots = std::move(verification.affectedSlots);
    return value;
}

core::ServiceError invalidRetryError() {
    return {
        .code = core::ServiceErrorCode::synchronizeFailed,
        .message = "Tattoo loadout synchronization retry is stale or belongs to another Actor",
    };
}

}  // namespace

std::optional<core::RestoreTattooLoadoutResult> rollbackTattooLoadout(
    const core::TattooLoadoutPlan& plan,
    const core::TattooLoadoutRollbackSnapshot& snapshot,
    ITattooLoadoutBackend& backend,
    TattooLoadoutRetryRegistry& retries) {
    const auto progress = backend.applyRollback(plan, snapshot);
    if (!progress) {
        return incompleteRollback(plan.actorFormId, backend.verifyRollback(snapshot));
    }
    if (*progress == TattooLoadoutActionProgress::waitForQueuedAdd) {
        return std::nullopt;
    }
    if (!backend.synchronize(plan.actorFormId)) {
        auto pending = result(
            plan.actorFormId,
            core::TattooLoadoutRestoreState::rollbackSynchronizationPending);
        pending.synchronizationRetryAvailable = true;
        pending.retryId = retries.store({
            .actorFormId = plan.actorFormId,
            .phase = TattooLoadoutRetryPhase::rollbackSync,
            .forwardPlan = plan,
            .rollbackSnapshot = snapshot,
        });
        return pending;
    }
    auto verification = backend.verifyRollback(snapshot);
    if (!verification.matches) {
        return incompleteRollback(plan.actorFormId, std::move(verification));
    }
    return result(plan.actorFormId, core::TattooLoadoutRestoreState::rollbackComplete);
}

core::TattooLoadoutRetryId TattooLoadoutRetryRegistry::store(
    TattooLoadoutRetryContext context) {
    const auto id = m_nextId++;
    context.id = id;
    m_contexts.insert_or_assign(id, std::move(context));
    return id;
}

std::optional<TattooLoadoutRetryContext> TattooLoadoutRetryRegistry::take(
    const core::TattooLoadoutRetryId id,
    const std::uint32_t actorFormId) {
    const auto found = m_contexts.find(id);
    if (found == m_contexts.end()) return std::nullopt;
    if (found->second.actorFormId != actorFormId) {
        m_contexts.erase(found);
        return std::nullopt;
    }
    auto context = std::move(found->second);
    m_contexts.erase(found);
    return context;
}

void TattooLoadoutRetryRegistry::erase(const core::TattooLoadoutRetryId id) noexcept {
    m_contexts.erase(id);
}

std::optional<core::RestoreTattooLoadoutResult> continueTattooLoadout(
    TattooLoadoutExecution& execution,
    ITattooLoadoutBackend& backend,
    TattooLoadoutRetryRegistry& retries) {
    if (!execution.active) {
        return core::RestoreTattooLoadoutResult(std::unexpected(core::ServiceError{
            .code = core::ServiceErrorCode::applyFailed,
            .message = "Tattoo loadout execution is not active",
        }));
    }

    while (execution.nextActionIndex < execution.plan.actions.size()) {
        const auto progress = backend.applyAction(execution.plan.actions[execution.nextActionIndex]);
        if (!progress) {
            execution.active = false;
            return rollbackTattooLoadout(execution.plan, execution.snapshot, backend, retries);
        }
        if (*progress == TattooLoadoutActionProgress::waitForQueuedAdd) {
            return std::nullopt;
        }
        ++execution.nextActionIndex;
    }

    if (!backend.synchronize(execution.plan.actorFormId)) {
        execution.active = false;
        auto pending = result(execution.plan.actorFormId,
            core::TattooLoadoutRestoreState::forwardSynchronizationPending);
        pending.synchronizationRetryAvailable = true;
        pending.retryId = retries.store({
            .actorFormId = execution.plan.actorFormId,
            .phase = TattooLoadoutRetryPhase::forwardSync,
            .forwardPlan = execution.plan,
            .rollbackSnapshot = execution.snapshot,
        });
        return pending;
    }

    const auto verification = backend.verifyForward(execution.plan);
    if (!verification.matches) {
        execution.active = false;
        return rollbackTattooLoadout(execution.plan, execution.snapshot, backend, retries);
    }
    execution.active = false;
    return result(execution.plan.actorFormId, core::TattooLoadoutRestoreState::success);
}

std::optional<core::RestoreTattooLoadoutResult> beginTattooLoadout(
    const core::RestoreTattooLoadoutRequest& request,
    TattooLoadoutExecution& execution,
    ITattooLoadoutBackend& backend,
    TattooLoadoutRetryRegistry& retries) {
    auto planned = backend.preflight({
        .actorFormId = request.actorFormId,
        .loadout = request.loadout,
    });
    if (!planned) {
        auto rejected = result(
            request.actorFormId, core::TattooLoadoutRestoreState::preflightRejected);
        rejected.blockers = std::move(planned.error());
        return rejected;
    }

    if (request.approvedPlan && *request.approvedPlan != *planned) {
        auto rejected = result(request.actorFormId, core::TattooLoadoutRestoreState::preflightRejected);
        rejected.blockers.push_back({.message = "Actor or tattoo state changed since preview. Run Preflight again."});
        return rejected;
    }
    auto snapshot = backend.captureRollback(*planned);
    if (!snapshot) {
        return core::RestoreTattooLoadoutResult(std::unexpected(std::move(snapshot.error())));
    }

    execution = TattooLoadoutExecution{
        .plan = std::move(*planned),
        .snapshot = std::move(*snapshot),
        .nextActionIndex = 0,
        .active = true,
    };
    return continueTattooLoadout(execution, backend, retries);
}

core::RestoreTattooLoadoutResult executeTattooLoadout(
    const core::RestoreTattooLoadoutRequest& request,
    ITattooLoadoutBackend& backend,
    TattooLoadoutRetryRegistry& retries) {
    TattooLoadoutExecution execution;
    auto step = beginTattooLoadout(request, execution, backend, retries);
    while (!step) {
        const auto resumed = backend.resumePausedAction();
        if (!resumed) {
            execution.active = false;
            auto rolled = rollbackTattooLoadout(
                execution.plan, execution.snapshot, backend, retries);
            if (!rolled) {
                backend.abandonLatentLoadoutWork();
                return std::unexpected(core::ServiceError{
                    .code = core::ServiceErrorCode::applyFailed,
                    .message = "Queued tattoo add did not appear during loadout rollback",
                    .mutationSideEffect = core::MutationSideEffect::mayHaveOccurred,
                });
            }
            return *rolled;
        }
        if (*resumed == TattooLoadoutActionProgress::waitForQueuedAdd) {
            // Sync execute cannot wait across frames; callers must use the latent poll path.
            execution.active = false;
            backend.abandonLatentLoadoutWork();
            return std::unexpected(core::ServiceError{
                .code = core::ServiceErrorCode::applyFailed,
                .message = "Queued tattoo add did not appear in slot during loadout restore",
                .mutationSideEffect = core::MutationSideEffect::mayHaveOccurred,
            });
        }
        ++execution.nextActionIndex;
        step = continueTattooLoadout(execution, backend, retries);
    }
    return *step;
}

core::RestoreTattooLoadoutResult retryTattooLoadoutSynchronization(
    const core::RetryTattooLoadoutSynchronizationRequest& request,
    ITattooLoadoutBackend& backend,
    TattooLoadoutRetryRegistry& retries) {
    auto context = retries.take(request.retryId, request.actorFormId);
    if (!context) return std::unexpected(invalidRetryError());

    if (!backend.synchronize(request.actorFormId)) {
        const auto phase = context->phase;
        const auto id = retries.store(std::move(*context));
        auto pending = result(request.actorFormId,
            phase == TattooLoadoutRetryPhase::forwardSync ?
                core::TattooLoadoutRestoreState::forwardSynchronizationPending :
                core::TattooLoadoutRestoreState::rollbackSynchronizationPending);
        pending.synchronizationRetryAvailable = true;
        pending.retryId = id;
        return pending;
    }

    if (context->phase == TattooLoadoutRetryPhase::forwardSync) {
        const auto verification = backend.verifyForward(context->forwardPlan);
        if (!verification.matches) {
            auto rolled = rollbackTattooLoadout(
                context->forwardPlan, context->rollbackSnapshot, backend, retries);
            if (!rolled) {
                // SlaveTatsRuntime keeps m_pendingRollback for pollLatentLoadoutRestore.
                // Sync-only backends should override abandonLatentLoadoutWork if needed.
                return std::unexpected(core::ServiceError{
                    .code = core::ServiceErrorCode::applyFailed,
                    .message = "Queued tattoo add did not appear during loadout rollback",
                    .mutationSideEffect = core::MutationSideEffect::mayHaveOccurred,
                });
            }
            return *rolled;
        }
        return result(request.actorFormId, core::TattooLoadoutRestoreState::success);
    }

    auto verification = backend.verifyRollback(context->rollbackSnapshot);
    if (!verification.matches) {
        return incompleteRollback(request.actorFormId, std::move(verification));
    }
    return result(request.actorFormId, core::TattooLoadoutRestoreState::rollbackComplete);
}

}  // namespace stui::runtime
