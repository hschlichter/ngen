#pragma once

#include <string>
#include <vector>

// The paths, comparisons and expect.json reading checked against cases with known answers: ngen-test --self-test. Returns each case that
// came out wrong; empty when all came out right.
auto runSelfTest() -> std::vector<std::string>;
