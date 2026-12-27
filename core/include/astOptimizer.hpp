#ifndef NEVAARIZE_AST_OPTIMIZER_HPP
#define NEVAARIZE_AST_OPTIMIZER_HPP

#include "ast.hpp"

namespace nevaarize {

class AstOptimizer {
public:
    static size_t optimize(AST& ast);
};

size_t applyLoopInvariantCodeMotion(AST& ast);

} // namespace nevaarize

#endif // NEVAARIZE_AST_OPTIMIZER_HPP
