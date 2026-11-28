// world - S0 smoke tests: proves the g++ / CMake / Ninja / CTest chain works.
#include "TestMain.h"

#include <string>
#include <vector>

namespace
{

int Sum(const std::vector<int>& Values)
{
    int Total = 0;
    for (const int Value : Values)
    {
        Total += Value;
    }
    return Total;
}

} // namespace

TEST("smoke.arithmetic")
{
    CHECK(1 + 1 == 2);
    CHECK_EQ(2 * 3, 6);
    CHECK(!(1 == 2));
}

TEST("smoke.standard_library")
{
    const std::string Text = "world";
    CHECK_EQ(Text.size(), static_cast<std::size_t>(5));
    CHECK_EQ(Text.substr(0, 2), std::string("wo"));

    const std::vector<int> Values{1, 2, 3, 4};
    CHECK_EQ(Values.size(), static_cast<std::size_t>(4));
    CHECK_EQ(Sum(Values), 10);
}

TEST("smoke.require_aborts_test")
{
    // REQUIRE must abort the current test only; the runner keeps going.
    REQUIRE(true);
    CHECK(true);
}

BENCH("smoke")
{
    // Only proves the --bench entry point runs; this number has no meaning.
    volatile long long Accumulator = 0;
    for (int Index = 0; Index < 1000000; ++Index)
    {
        Accumulator += Index;
    }
    (void)Accumulator;
}
