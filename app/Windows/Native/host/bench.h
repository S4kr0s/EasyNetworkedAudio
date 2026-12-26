#pragma once
#include <string>
#include <vector>
// Runs the measurement that the arguments ask for and returns its exit code, or -1 when they ask for none.
int bench(const std::vector<std::string> &arguments);
