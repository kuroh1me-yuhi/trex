// world - implementation of the minimal test framework (registry, runner, --bench).
#include "TestMain.h"

#include "FactorySim/Core/World/TerrainGenerator.h"

#include <chrono>
#include <cstdio>
#include <exception>
#include <string>
#include <vector>

namespace
{

struct FRegistry
{
    std::vector<simtest::TestCase> Tests;
    std::vector<simtest::BenchCase> Benches;
    int CurrentFailures = 0;
};

FRegistry& Registry()
{
    static FRegistry Instance;
    return Instance;
}

double ElapsedMilliseconds(const std::chrono::steady_clock::time_point& Start)
{
    const auto End = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::milli>(End - Start).count();
}

} // namespace

namespace simtest
{

void RegisterTest(const char* Name, void (*Fn)())
{
    Registry().Tests.push_back(TestCase{Name, Fn});
}

void RegisterBench(const char* Name, void (*Fn)())
{
    Registry().Benches.push_back(BenchCase{Name, Fn});
}

void Fail(const char* File, int Line, const std::string& Expression)
{
    ++Registry().CurrentFailures;
    std::printf("    FAIL %s:%d  %s\n", File, Line, Expression.c_str());
}

void FailNow(const char* File, int Line, const std::string& Expression)
{
    Fail(File, Line, Expression);
    throw TestAborted{};
}

int RunAllTests()
{
    FRegistry& R = Registry();
    const int Total = static_cast<int>(R.Tests.size());
    std::printf("[==========] %d test(s) registered\n", Total);

    int FailedCount = 0;
    for (const TestCase& Case : R.Tests)
    {        R.CurrentFailures = 0;
        std::printf("[ RUN      ] %s\n", Case.Name);
        try
        {
            Case.Fn();
        }
        catch (const TestAborted&)
        {
            // FailNow already recorded the failure.
        }
        catch (const std::exception& Ex)
        {
            ++R.CurrentFailures;
            std::printf("    FAIL %s: unexpected exception: %s\n", Case.Name, Ex.what());
        }
        catch (...)
        {
            ++R.CurrentFailures;
            std::printf("    FAIL %s: unexpected exception\n", Case.Name);
        }

        if (R.CurrentFailures == 0)
        {
            std::printf("[       OK ] %s\n", Case.Name);
        }
        else
        {
            ++FailedCount;
            std::printf("[  FAILED  ] %s (%d assertion failure(s))\n", Case.Name, R.CurrentFailures);
        }
    }

    std::printf("[==========] %d test(s) ran, %d passed, %d failed\n",
                Total, Total - FailedCount, FailedCount);
    return FailedCount == 0 ? 0 : 1;
}

int RunTestsMatching(const std::string& Substring)
{
    FRegistry& R = Registry();
    std::int32_t Selected = 0;
    for (const TestCase& Case : R.Tests)
    {
        if (std::string(Case.Name).find(Substring) != std::string::npos)
        {
            ++Selected;
        }
    }
    std::printf("[==========] %d/%d test(s) match '%s'\n", static_cast<int>(Selected),
                static_cast<int>(R.Tests.size()), Substring.c_str());
    int FailedCount = 0;
    for (const TestCase& Case : R.Tests)
    {
        if (std::string(Case.Name).find(Substring) == std::string::npos)
        {
            continue;
        }
        R.CurrentFailures = 0;
        std::printf("[ RUN      ] %s\n", Case.Name);
        try
        {
            Case.Fn();
        }
        catch (const TestAborted&)
        {
        }
        catch (const std::exception& Ex)
        {
            ++R.CurrentFailures;
            std::printf("    FAIL %s: unexpected exception: %s\n", Case.Name, Ex.what());
        }
        catch (...)
        {
            ++R.CurrentFailures;
            std::printf("    FAIL %s: unexpected exception\n", Case.Name);
        }
        if (R.CurrentFailures == 0)
        {
            std::printf("[       OK ] %s\n", Case.Name);
        }
        else
        {
            ++FailedCount;
            std::printf("[  FAILED  ] %s (%d assertion failure(s))\n", Case.Name, R.CurrentFailures);
        }
    }
    std::printf("[==========] %d test(s) ran, %d passed, %d failed\n", static_cast<int>(Selected),
                static_cast<int>(Selected) - FailedCount, FailedCount);
    return FailedCount == 0 ? 0 : 1;
}

int RunAllBenches()
{
    FRegistry& R = Registry();
    if (R.Benches.empty())
    {
        std::printf("[  BENCH   ] no benchmark registered\n");
        return 0;
    }

    for (const BenchCase& Case : R.Benches)
    {
        const auto Start = std::chrono::steady_clock::now();
        try
        {
            Case.Fn();
        }
        catch (...)
        {
            std::printf("[  BENCH   ] %s threw an exception\n", Case.Name);
            continue;
        }
        std::printf("[  BENCH   ] %-24s %10.3f ms\n", Case.Name, ElapsedMilliseconds(Start));
    }
    return 0;
}

int RunBench(const std::string& Name)
{
    for (const BenchCase& Case : Registry().Benches)
    {
        if (Name == Case.Name)
        {
            const auto Start = std::chrono::steady_clock::now();
            Case.Fn();
            std::printf("[  BENCH   ] %-24s %10.3f ms\n", Case.Name, ElapsedMilliseconds(Start));
            return 0;
        }
    }

    std::printf("unknown benchmark: %s\n", Name.c_str());
    List();
    return 2;
}

void List()
{
    FRegistry& R = Registry();
    std::printf("tests (%d):\n", static_cast<int>(R.Tests.size()));
    for (const TestCase& Case : R.Tests)
    {
        std::printf("  %s\n", Case.Name);
    }
    std::printf("benchmarks (%d):\n", static_cast<int>(R.Benches.size()));
    for (const BenchCase& Case : R.Benches)
    {
        std::printf("  %s\n", Case.Name);
    }
}

void PrintUsage(const char* ExecutableName)
{
    std::printf("usage: %s [--list | --bench [name] | --filter <substr> | --help]\n", ExecutableName);
    std::printf("  (no arguments)   run all registered tests\n");
    std::printf("  --bench          run all registered benchmarks\n");
    std::printf("  --bench <name>   run one benchmark\n");
    std::printf("  --filter <sub>   run only tests whose name contains <sub> (local iteration)\n");
    std::printf("  --list           list tests and benchmarks\n");
}

} // namespace simtest

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    // S49b：测试/离线工具必须走「阻塞模式」——缓存未命中时同步求解，
    // 保证 SampleHeightCm 逐位可复现（游戏里默认是非阻塞 + 异步预取）。
    World::WorldGen::TerrainGenerator::SetErosionBlocking(true);
    std::string Mode = "run";
    std::string BenchName;

    for (int Index = 1; Index < argc; ++Index)
    {
        const std::string Arg = argv[Index];
        if (Arg == "--bench")
        {
            Mode = "bench";
            if (Index + 1 < argc && argv[Index + 1][0] != '-')
            {
                BenchName = argv[++Index];
            }
        }
        else if (Arg.rfind("--bench=", 0) == 0)
        {
            Mode = "bench";
            BenchName = Arg.substr(8);
        }
        else if (Arg == "--list")
        {
            Mode = "list";
        }
        else if (Arg.rfind("--filter=", 0) == 0)
        {
            Mode = "filter";
            BenchName = Arg.substr(9);
        }
        else if (Arg == "--filter" && Index + 1 < argc)
        {
            Mode = "filter";
            BenchName = argv[++Index];
        }
        else if (Arg == "--help" || Arg == "-h")
        {
            simtest::PrintUsage(argv[0]);
            return 0;
        }
        else
        {
            std::printf("unknown argument: %s\n", Arg.c_str());
            simtest::PrintUsage(argv[0]);
            return 2;
        }
    }

    if (Mode == "list")
    {
        simtest::List();
        return 0;
    }
    if (Mode == "bench")
    {
        return BenchName.empty() ? simtest::RunAllBenches() : simtest::RunBench(BenchName);
    }
    if (Mode == "filter")
    {
        return simtest::RunTestsMatching(BenchName);
    }
    return simtest::RunAllTests();
}
