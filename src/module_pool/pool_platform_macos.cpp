#include "pool_platform.h"

namespace module::pool {

std::vector<std::vector<std::string>> pythonCandidates() {
    return {{"python3"},
            {"/usr/bin/python3"},
            {"/opt/homebrew/bin/python3"},
            {"/usr/local/bin/python3"},
            {"python"}};
}

} // namespace module::pool