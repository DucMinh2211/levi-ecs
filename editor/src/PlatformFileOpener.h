#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace Levi {

    enum class ExternalFileOpenMethod { NativeAssociation, Process };

    struct ExternalFileOpenRequest {
        ExternalFileOpenMethod method = ExternalFileOpenMethod::NativeAssociation;
        std::filesystem::path target;
        std::string executable;
        std::vector<std::string> arguments;
    };

    ExternalFileOpenRequest makeExternalFileOpenRequest(const std::filesystem::path& path);
    bool executeExternalFileOpenRequest(const ExternalFileOpenRequest& request, std::string* error = nullptr);
    bool openPathInSystem(const std::filesystem::path& path, std::string* error = nullptr);

} // namespace Levi
