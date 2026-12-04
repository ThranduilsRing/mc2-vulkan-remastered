#pragma once
#include <filesystem>
#include <initializer_list>

namespace mc2::platform {
std::filesystem::path CurrentExecutable();
std::filesystem::path contractExecutable(const char* name);
int runContractChild(const std::filesystem::path& executable, std::initializer_list<const char*> args, unsigned timeoutMs = 60000);
}
