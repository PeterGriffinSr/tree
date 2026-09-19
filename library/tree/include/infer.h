#pragma once

#include <optional>
#include <vector>

#include "type.h"

namespace tree {

class DiagnosticEngine;
struct Program;
struct Resolution;

struct TypeScheme {
    std::vector<TypeVarId> quantified;
    TypeId type;
};

struct TypeInference {
    TypeContext types;
    std::vector<TypeId> expression_types;
    std::vector<TypeId> pattern_types;
    std::vector<std::optional<TypeScheme>> binding_schemes;
};

TypeInference infer(const Program& program,
                    const Resolution& resolution,
                    DiagnosticEngine& diagnostics);

}  // namespace tree
