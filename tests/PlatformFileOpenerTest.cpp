#include "PlatformFileOpener.h"

#include <array>
#include <filesystem>

int main() {
    const std::array paths = {
        std::filesystem::path("folder with spaces/file.txt"),
        std::filesystem::path("quotes-\"-'-$HOME-$(touch pwned)-&-;-|.txt"),
        std::filesystem::path(u8"Unicode-đường-dẫn-文件.txt"),
        std::filesystem::path("this-file-does-not-exist.txt"),
    };

    for (const auto& path : paths) {
        const auto request = Levi::makeExternalFileOpenRequest(path);
        if (request.target != path) return 1;
#ifdef _WIN32
        if (request.method != Levi::ExternalFileOpenMethod::NativeAssociation) return 2;
        if (!request.executable.empty() || !request.arguments.empty()) return 3;
#else
        if (request.method != Levi::ExternalFileOpenMethod::Process) return 4;
#ifdef __APPLE__
        if (request.executable != "open") return 5;
#else
        if (request.executable != "xdg-open") return 6;
#endif
        if (request.arguments.size() != 1 || request.arguments.front() != path.string()) return 7;
#endif
    }

    std::string error;
    if (Levi::executeExternalFileOpenRequest({}, &error) || error.empty()) return 8;
    return 0;
}
