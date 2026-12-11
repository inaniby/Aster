#pragma once

#include "lexer/cn_lexer.hpp"

#include <string>

namespace aster_cn {

std::string formatSource(const std::string& source, Language language);

}  // namespace aster_cn
