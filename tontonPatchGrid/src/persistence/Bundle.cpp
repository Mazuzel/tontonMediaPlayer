#include "persistence/Bundle.h"

#include <cstdlib>
#include <system_error>

namespace up {

std::filesystem::path findBundleRoot(const std::filesystem::path& rackFile) {
    std::error_code error;
    auto absolute = std::filesystem::absolute(rackFile, error);
    if (error)
        absolute = rackFile;
    const auto rackDir = absolute.lexically_normal().parent_path();

    for (auto dir = rackDir; ! dir.empty(); dir = dir.parent_path()) {
        if (std::filesystem::exists(dir / kBundleMarker, error))
            return dir;
        if (dir == dir.root_path())
            break;
    }
    return rackDir;
}

void exportBundleRoot(const std::filesystem::path& root) {
#ifdef _WIN32
    _putenv_s(kBundleEnvVar, root.empty() ? "" : root.string().c_str());
#else
    if (root.empty())
        unsetenv(kBundleEnvVar);
    else
        setenv(kBundleEnvVar, root.string().c_str(), 1);
#endif
}

} // namespace up
