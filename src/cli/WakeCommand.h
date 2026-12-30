// The `wake` command for everything beyond one plain magic packet: a saved
// computer, a wake command, a backup route, a home device to look at first. The
// plain form (--mac with --to or --local-networks) stays in main.cpp.
#pragma once

#include <iosfwd>
#include <string>
#include <vector>

namespace wakedeck::cli {

// True when one of the options that belong to this form is there.
bool isRouteWake(const std::vector<std::string>& args);
void printRouteWakeUsage(std::ostream& out);
int runRouteWake(int argc, char** argv, const std::vector<std::string>& args);

}  // namespace wakedeck::cli
