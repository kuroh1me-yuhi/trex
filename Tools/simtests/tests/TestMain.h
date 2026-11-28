// world - minimal test framework shared by the engine-independent C++ core (S0+).
//
// Usage:
//   TEST("world.terrain")
//   {
//       CHECK(width > 0);
//       CHECK_EQ(chunk.X, 3);
//       REQUIRE(map != nullptr);
//   }
//
//   BENCH("world")
//   {
//       // fill the world and report ms/chunk via printf
//   }
//
// Exit codes of the generated binary: 0 = all passed, 1 = failures, 2 = bad args.
#pragma once

#include <string>

namespace simtest
{

struct TestCase
{
    const char* Name = nullptr;
    void (*Fn)() = nullptr;
};

struct BenchCase
{
    const char* Name = nullptr;
    void (*Fn)() = nullptr;
};

/// Thrown by REQUIRE / Fail-based aborts; already counted as a failure.
struct TestAborted final
{
};

void RegisterTest(const char* Name, void (*Fn)());
void RegisterBench(const char* Name, void (*Fn)());

/// Record one failed assertion; the test keeps running and is reported failed.
void Fail(const char* File, int Line, const std::string& Expression);

/// Record the failure and abort the current test.
[[noreturn]] void FailNow(const char* File, int Line, const std::string& Expression);

template <typename TLeft, typename TRight>
void CheckEq(const TLeft& Left, const TRight& Right,
             const char* LeftExpr, const char* RightExpr,
             const char* File, int Line)
{
    if (!(Left == Right))
    {
        Fail(File, Line, std::string(LeftExpr) + " == " + RightExpr);
    }
}

int RunAllTests();
int RunAllBenches();
int RunBench(const std::string& Name);
/// S49d：只跑名字包含 Substring 的测试（本地迭代用；ctest 不带参数，仍然跑全部）。
int RunTestsMatching(const std::string& Substring);
void List();
void PrintUsage(const char* ExecutableName);

} // namespace simtest

#define SIMTEST_CONCAT_INNER(A, B) A##B
#define SIMTEST_CONCAT(A, B) SIMTEST_CONCAT_INNER(A, B)

#define TEST(Name)                                                                        \
    static void SIMTEST_CONCAT(SimTestBody_, __LINE__)();                                 \
    [[maybe_unused]] static const bool SIMTEST_CONCAT(SimTestRegistered_, __LINE__) =     \
        (::simtest::RegisterTest((Name), &SIMTEST_CONCAT(SimTestBody_, __LINE__)), true); \
    static void SIMTEST_CONCAT(SimTestBody_, __LINE__)()

#define BENCH(Name)                                                                       \
    static void SIMTEST_CONCAT(SimBenchBody_, __LINE__)();                                \
    [[maybe_unused]] static const bool SIMTEST_CONCAT(SimBenchRegistered_, __LINE__) =    \
        (::simtest::RegisterBench((Name), &SIMTEST_CONCAT(SimBenchBody_, __LINE__)), true); \
    static void SIMTEST_CONCAT(SimBenchBody_, __LINE__)()

#define CHECK(Expr)                                       \
    do                                                    \
    {                                                     \
        if (!(Expr))                                      \
        {                                                 \
            ::simtest::Fail(__FILE__, __LINE__, #Expr);   \
        }                                                 \
    } while (false)

#define CHECK_EQ(Left, Right)                                                        \
    do                                                                               \
    {                                                                                \
        ::simtest::CheckEq((Left), (Right), #Left, #Right, __FILE__, __LINE__);      \
    } while (false)

#define REQUIRE(Expr)                                     \
    do                                                    \
    {                                                     \
        if (!(Expr))                                      \
        {                                                 \
            ::simtest::FailNow(__FILE__, __LINE__, #Expr); \
        }                                                 \
    } while (false)
