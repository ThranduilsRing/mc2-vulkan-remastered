// tests/unit/test_main.cpp
// doctest entry-point translation unit. The macro must appear in exactly
// ONE TU; every other test*.cpp just `#include "doctest.h"`.
//
// Custom main instead of DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN: on the Linux box mc2_tests printed
// "[doctest] Status:" and then hung in exit (futex_wait on a thread that never ran), holding the GPU
// lock for an hour. Static destructors of linked engine code can wait for threads that are never
// joined, so skip them: flush the streams and leave through _Exit with the doctest result.
#define DOCTEST_CONFIG_IMPLEMENT
#include "doctest.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

#include "Platform/FolderLock.hpp"

namespace {

// --cases-ran=<file>: the name of every case that ended, one a line, then "end <result>". tools/build_contract_harnesses.py compares it
// with the case list. The printed log cannot show that: a program that a case starts writes into the middle of its lines.
std::FILE* cases_ran = nullptr;

struct CasesRan : doctest::IReporter {
    const doctest::TestCaseData* current = nullptr;
    explicit CasesRan(const doctest::ContextOptions&) {}
    void report_query(const doctest::QueryData&) override {}
    void test_run_start() override {}
    void test_run_end(const doctest::TestRunStats&) override {}
    void test_case_start(const doctest::TestCaseData& in) override { current = &in; }
    void test_case_reenter(const doctest::TestCaseData&) override {}
    void test_case_end(const doctest::CurrentTestCaseStats&) override {
        if (cases_ran != nullptr && current != nullptr) {
            std::fprintf(cases_ran, "%s\n", current->m_name);
            std::fflush(cases_ran);
        }
    }
    void test_case_exception(const doctest::TestCaseException&) override {}
    void subcase_start(const doctest::SubcaseSignature&) override {}
    void subcase_end() override {}
    void log_assert(const doctest::AssertData&) override {}
    void log_message(const doctest::MessageData&) override {}
    void test_case_skipped(const doctest::TestCaseData&) override {}
};
REGISTER_LISTENER("cases_ran", 1, CasesRan);

}  // namespace

// Path of this executable, for the cases that start a copy of it as a child process.
std::string test_self_exe;

int main(int argc, char** argv) {
    test_self_exe = std::filesystem::absolute(argv[0]).string();
    // --folder-lock-child=<dir>: take the folder lock, say so with <dir>/ready, and wait to be killed (test_folder_lock.cpp).
    constexpr char lockChild[] = "--folder-lock-child=";
    for (int i = 1; i < argc; ++i)
        if (std::strncmp(argv[i], lockChild, sizeof(lockChild) - 1) == 0) {
            const std::filesystem::path dir = argv[i] + sizeof(lockChild) - 1;
            const auto lock = mc2::platform::FolderLock::take(dir);
            if (!lock.held()) return 2;
            std::ofstream(dir / "ready") << "ready";
            for (;;) std::this_thread::sleep_for(std::chrono::hours(1));
        }
    constexpr char option[] = "--cases-ran=";
    for (int i = 1; i < argc; ++i)
        if (std::strncmp(argv[i], option, sizeof(option) - 1) == 0)
            cases_ran = std::fopen(argv[i] + sizeof(option) - 1, "wb");
    doctest::Context context;
    context.applyCommandLine(argc, argv);
    const int rc = context.run();
    if (cases_ran != nullptr) {
        std::fprintf(cases_ran, "end %d\n", rc);
        std::fclose(cases_ran);
    }
    std::fflush(stdout);
    std::fflush(stderr);
    std::_Exit(rc);
}
