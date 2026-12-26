#ifndef NEVAARIZE_DAP_EXPR_HPP
#define NEVAARIZE_DAP_EXPR_HPP

#include "value.hpp"

#include <string>
#include <unordered_map>

namespace nevaarize::dap {

bool evaluateExpression(const std::string& expression,
                        const std::unordered_map<std::string, Value>& variables,
                        Value& out, std::string& error);

} // namespace nevaarize::dap

#endif
