// `ready`: is this computer ready to be woken from far away, and on request a
// real wake test.
#pragma once

#include <string>
#include <vector>

namespace wakedeck::cli {

int runReady(int argc, char** argv, const std::vector<std::string>& args);

}  // namespace wakedeck::cli
