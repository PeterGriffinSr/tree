#pragma once

#include <cstdint>
#include <limits>
#include <vector>

#include "ast.h"
#include "name.h"
#include "span.h"

namespace tree {

class DiagnosticEngine;

struct BindingId {
    uint32_t index = std::numeric_limits<uint32_t>::max();

    [[nodiscard]] constexpr bool valid() const noexcept {
        return index != std::numeric_limits<uint32_t>::max();
    }

    friend constexpr bool operator==(BindingId, BindingId) = default;
};

enum class BindingKind : uint8_t {
    TopLevelValue,
    TopLevelFn,
    Parameter,
    Local,
};

struct BindingInfo {
    BindingKind kind{};
    NameId name;
    Span span;
    ExprId top_level_expr;
};

struct Resolution {
    std::vector<BindingId> identifier_binding;
    std::vector<BindingId> pattern_binding;
    std::vector<BindingInfo> bindings;
    // Indexed by BindingId. Empty entries have no dependencies.
    std::vector<std::vector<BindingId>> top_level_deps;
    std::vector<std::vector<BindingId>> binding_groups;

    [[nodiscard]] const BindingInfo& get(BindingId id) const {
        return bindings.at(id.index);
    }
};

Resolution resolve(const Program& program, DiagnosticEngine& diag);

}  // namespace tree