#pragma once

#include "DelveCore/Api.h"

#include <string>
#include <vector>

namespace delve
{
struct SelfTestResult
{
    std::string name;
    std::vector<std::string> failures; // empty when the test passed
};

// The rules tests. The command line and Unreal run this same list,
// so a pass in one place means the same thing as a pass in the other.
DELVECORE_API std::vector<SelfTestResult> RunSelfTests();
}
