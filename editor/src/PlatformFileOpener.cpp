#include "PlatformFileOpener.h"

#include <cstdint>
#include <string>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#else
#include <cerrno>
#include <cstring>
#include <spawn.h>
#include <sys/wait.h>

extern char** environ;
#endif

namespace {
    bool reportError(std::string* error, const std::string& message) {
        if (error) *error = message;
        return false;
    }
} // namespace

namespace Levi {

    ExternalFileOpenRequest makeExternalFileOpenRequest(const std::filesystem::path& path) {
        ExternalFileOpenRequest request;
        request.target = path;
#ifdef _WIN32
        request.method = ExternalFileOpenMethod::NativeAssociation;
#elif __APPLE__
        request.method = ExternalFileOpenMethod::Process;
        request.executable = "open";
        request.arguments.push_back(path.string());
#else
        request.method = ExternalFileOpenMethod::Process;
        request.executable = "xdg-open";
        request.arguments.push_back(path.string());
#endif
        return request;
    }

    bool executeExternalFileOpenRequest(const ExternalFileOpenRequest& request, std::string* error) {
        if (request.target.empty()) return reportError(error, "cannot open an empty path");

#ifdef _WIN32
        if (request.method != ExternalFileOpenMethod::NativeAssociation)
            return reportError(error, "unsupported external file open method");

        const auto result = reinterpret_cast<std::intptr_t>(
            ShellExecuteW(nullptr, L"open", request.target.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
        if (result <= 32) return reportError(error, "ShellExecuteW failed with code " + std::to_string(result));
        return true;
#else
        if (request.method != ExternalFileOpenMethod::Process || request.executable.empty())
            return reportError(error, "invalid external file open process request");

        std::vector<char*> arguments;
        arguments.reserve(request.arguments.size() + 2);
        arguments.push_back(const_cast<char*>(request.executable.c_str()));
        for (const auto& argument : request.arguments) arguments.push_back(const_cast<char*>(argument.c_str()));
        arguments.push_back(nullptr);

        pid_t child = 0;
        const int spawnResult =
            posix_spawnp(&child, request.executable.c_str(), nullptr, nullptr, arguments.data(), environ);
        if (spawnResult != 0)
            return reportError(error, "could not launch " + request.executable + ": " + std::strerror(spawnResult));

        int status = 0;
        while (waitpid(child, &status, 0) == -1) {
            if (errno == EINTR) continue;
            return reportError(error, "could not wait for " + request.executable + ": " + std::strerror(errno));
        }
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
            return reportError(error, request.executable + " failed to open: " + request.target.string());
        return true;
#endif
    }

    bool openPathInSystem(const std::filesystem::path& path, std::string* error) {
        return executeExternalFileOpenRequest(makeExternalFileOpenRequest(path), error);
    }

} // namespace Levi
