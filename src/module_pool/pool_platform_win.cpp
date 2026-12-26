#include "pool_platform.h"

namespace module::pool {

std::vector<std::vector<std::string>> pythonCandidates() {
    return {{"python"}, {"py", "-3"}, {"python3"}};
}

} // namespace module::pool