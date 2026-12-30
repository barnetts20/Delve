#pragma once

#include <cmath>
#include <string>
#include <vector>

namespace delve
{
class TestContext
{
public:
    explicit TestContext(std::vector<std::string>& inFailures)
        : failures(inFailures)
    {
    }

    void IsTrue(bool condition, const std::string& what)
    {
        if (!condition)
        {
            failures.push_back(what);
        }
    }

    void IsNear(double actual, double expected, double tolerance, const std::string& what)
    {
        if (!(std::abs(actual - expected) <= tolerance))
        {
            failures.push_back(what + ": expected " + std::to_string(expected) + ", got " + std::to_string(actual));
        }
    }

private:
    std::vector<std::string>& failures;
};

struct SelfTestEntry
{
    const char* name;
    void (*run)(TestContext&);
};

void AddCombatTests(std::vector<SelfTestEntry>& entries);
void AddMilestoneTests(std::vector<SelfTestEntry>& entries);
void AddPlayerTests(std::vector<SelfTestEntry>& entries);
void AddCardTests(std::vector<SelfTestEntry>& entries);
}
