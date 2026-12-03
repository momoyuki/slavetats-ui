#pragma once

// Vendored struct only from SlaveTatsNG tag v0.9.4 (9895d66) / master CMake 0.9.5.
// Interface number is 2 on both. Do not copy upstream wrappers or logger::info in from_void.

#include <cstdint>
#include <optional>

#include "RE/Skyrim.h"

#ifdef interface
#  undef interface
#endif

namespace slavetats {
typedef bool fail_t;

namespace interface_v2 {

struct Addresses {
    enum { version = 2 };

    uint32_t current_version;

    static const Addresses* from_void(void* iface) {
        if (!iface) return nullptr;
        return static_cast<Addresses*>(iface)->current_version == version
            ? static_cast<Addresses*>(iface)
            : nullptr;
    }

    fail_t (*simple_add_tattoo)(
        RE::Actor* target,
        RE::BSFixedString section,
        RE::BSFixedString name,
        int color,
        bool last,
        float alpha,
        std::optional<RE::VMStackID> a_stack_id);
    fail_t (*simple_remove_tattoo)(
        RE::Actor* target, RE::BSFixedString section, RE::BSFixedString name, bool last);
    fail_t (*synchronize_tattoos)(RE::Actor* target, std::optional<RE::VMStackID> a_stack_id);
    void (*log_tattoo)(RE::BSFixedString message, int tattoo);

    bool (*tattoo_matches)(int a_template, int tattoo, bool include_configurable);
    void (*_append)(int dest, int val);
    void (*_extend_matching)(
        int dest, int src, int a_template, int applied, RE::BSFixedString domain);
    fail_t (*query_available_tattoos)(
        int a_template, int matches, int applied, RE::BSFixedString domain);
    fail_t (*query_applied_tattoos)(
        RE::Actor* target,
        int a_template,
        int matches,
        RE::BSFixedString except_area,
        int except_slot);
    fail_t (*query_applied_tattoos_with_attribute)(
        RE::Actor* target,
        RE::BSFixedString attrib,
        int matches,
        RE::BSFixedString except_area,
        int except_slot);
    bool (*has_applied_tattoos_with_attribute)(
        RE::Actor* target,
        RE::BSFixedString attrib,
        RE::BSFixedString except_area,
        int except_slot);
    fail_t (*remove_tattoos)(RE::Actor* target, int a_template, bool ignore_lock);
    fail_t (*remove_tattoo_from_slot)(
        RE::Actor* target, RE::BSFixedString area, int slot, bool ignore_lock);
    int (*get_applied_tattoo_in_slot)(RE::Actor* target, RE::BSFixedString area, int slot);
    fail_t (*get_applied_tattoos_by_area)(
        RE::Actor* target, int on_body, int on_face, int on_hands, int on_feet);
    fail_t (*external_slots)(RE::Actor* target, RE::BSFixedString area, int matches);
    fail_t (*add_tattoo)(
        RE::Actor* target,
        int tattoo,
        int slot,
        bool ignore_lock,
        std::optional<RE::VMStackID> a_stack_id);
    // Returns fail_t: true = queue refused; false = queued. No applied handle.
    fail_t (*add_and_get_tattoo)(
        RE::Actor* target,
        int tattoo,
        int slot,
        bool ignore_lock,
        std::optional<RE::VMStackID> a_stack_id);
    RE::TESForm* (*get_form)(
        int tattoo,
        RE::BSFixedString plugin_field,
        RE::BSFixedString formid_field,
        RE::TESForm* a_default);
    void (*_log_jcontainer)(int jc, RE::BSFixedString indent);
    int (*compile_cache)();
};

}  // namespace interface_v2
}  // namespace slavetats
