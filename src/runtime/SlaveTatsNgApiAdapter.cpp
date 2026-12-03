#include "runtime/SlaveTatsNgApiAdapter.h"

namespace stui::runtime {

SlaveTatsNgApiAdapter SlaveTatsNgApiAdapter::fromV1(
    const slavetats::interface::Addresses* api) {
    SlaveTatsNgApiAdapter out;
    if (!api) return out;
    out.addAndGet = [api](Actor actor, int tattoo, int slot) -> SlaveTatsAddOutcome {
        const int handle = api->add_and_get_tattoo(actor, tattoo, slot, false, false, true);
        if (handle == 0) return {.kind = SlaveTatsAddOutcomeKind::failed};
        return {.kind = SlaveTatsAddOutcomeKind::ready, .handle = handle};
    };
    out.removeFromSlot = [api](Actor actor, RE::BSFixedString area, int slot) {
        return api->remove_tattoo_from_slot(actor, area, slot, false, false);
    };
    out.synchronize = [api](Actor actor) { return api->synchronize_tattoos(actor, false); };
    out.getInSlot = [api](Actor actor, RE::BSFixedString area, int slot) {
        return api->get_applied_tattoo_in_slot(actor, area, slot);
    };
    out.queryAvailable = [api](int a_template, int matches, int applied, RE::BSFixedString domain) {
        return api->query_available_tattoos(a_template, matches, applied, domain);
    };
    out.queryApplied = [api](
                           Actor actor,
                           int a_template,
                           int matches,
                           RE::BSFixedString except_area,
                           int except_slot) {
        return api->query_applied_tattoos(actor, a_template, matches, except_area, except_slot);
    };
    out.externalSlots = [api](Actor actor, RE::BSFixedString area, int matches) {
        return api->external_slots(actor, area, matches);
    };
    return out;
}

SlaveTatsNgApiAdapter SlaveTatsNgApiAdapter::fromV2(
    const slavetats::interface_v2::Addresses* api) {
    SlaveTatsNgApiAdapter out;
    if (!api) return out;
    out.addAndGet = [api](Actor actor, int tattoo, int slot) -> SlaveTatsAddOutcome {
        // true = queue refused; false = queued. No handle yet.
        if (api->add_and_get_tattoo(actor, tattoo, slot, false, std::nullopt)) {
            return {.kind = SlaveTatsAddOutcomeKind::failed};
        }
        return {.kind = SlaveTatsAddOutcomeKind::queued};
    };
    out.removeFromSlot = [api](Actor actor, RE::BSFixedString area, int slot) {
        return api->remove_tattoo_from_slot(actor, area, slot, false);
    };
    out.synchronize = [api](Actor actor) {
        return api->synchronize_tattoos(actor, std::nullopt);
    };
    out.getInSlot = [api](Actor actor, RE::BSFixedString area, int slot) {
        return api->get_applied_tattoo_in_slot(actor, area, slot);
    };
    out.queryAvailable = [api](int a_template, int matches, int applied, RE::BSFixedString domain) {
        return api->query_available_tattoos(a_template, matches, applied, domain);
    };
    out.queryApplied = [api](
                           Actor actor,
                           int a_template,
                           int matches,
                           RE::BSFixedString except_area,
                           int except_slot) {
        return api->query_applied_tattoos(actor, a_template, matches, except_area, except_slot);
    };
    out.externalSlots = [api](Actor actor, RE::BSFixedString area, int matches) {
        return api->external_slots(actor, area, matches);
    };
    return out;
}

}  // namespace stui::runtime
