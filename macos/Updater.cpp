// Runs from Contents/Helpers. No shell, privileges or destination supplied by the feed.
#include <mach-o/dyld.h>
#include <sys/wait.h>
#include <spawn.h>
#include <unistd.h>
#include <signal.h>
#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <regex>
#include <string>
#include <vector>

extern char** environ;
namespace fs = std::filesystem;

static pid_t launch(std::vector<std::string> args)
{
    std::vector<char*> argv;
    for (auto& arg : args) argv.push_back(arg.data());
    argv.push_back(nullptr);
    pid_t pid = -1;
    return posix_spawn(&pid, argv.front(), nullptr, nullptr, argv.data(), environ) == 0 ? pid : -1;
}

static bool run(std::vector<std::string> args)
{
    const pid_t pid = launch(std::move(args));
    int status = 0;
    return pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status);
}

static bool verified(const fs::path& app, const std::string& version)
{
    const std::string requirement =
        "anchor apple generic and certificate 1[field.1.2.840.113635.100.6.2.6] exists"
        " and certificate leaf[field.1.2.840.113635.100.6.1.13] exists"
        " and certificate leaf[subject.OU] = \"DPG2R9596A\""
        " and identifier \"com.wozouri.attendance\""
        " and info[CFBundleIdentifier] = \"com.wozouri.attendance\""
        " and info[CFBundleExecutable] = \"AttendanceApp\""
        " and info[CFBundleShortVersionString] = \"" + version + "\"";
    return !fs::is_symlink(app) && fs::is_directory(app)
        && run({"/usr/bin/codesign", "--verify", "--deep", "--strict", "-R=" + requirement, app.string()})
        && run({"/usr/sbin/spctl", "--assess", "--type", "execute", app.string()});
}

int main(int argc, char** argv) try
{
    if (argc != 5) return 1;
    const std::string mode = argv[1], folder = argv[2], version = argv[3];
    if (!std::regex_match(folder, std::regex(R"(\.attendance-update-[a-zA-Z0-9]{6})"))
        || !std::regex_match(version, std::regex(R"([0-9]{4}\.[0-9]{2}\.[0-9]{2})"))
        || version <= INSTALLED_VERSION) return 2;
    char path[PATH_MAX];
    uint32_t size = sizeof(path);
    if (_NSGetExecutablePath(path, &size) != 0) return 3;
    const auto current = fs::canonical(path).parent_path().parent_path().parent_path();
    const auto staging = current.parent_path() / folder;
    const auto candidate = staging / "AttendanceApp.app";
    if (current.extension() != ".app" || !fs::is_directory(staging) || fs::is_symlink(staging)) return 4;
    if (mode == "prepare") {
        if (!fs::is_empty(staging)) return 4;
        // macOS bsdtar rejects traversal through '..' or symlinked parent directories.
        if (!run({"/usr/bin/tar","-xf", argv[4], "-C", staging.string(), "--no-same-owner"})) return 5;
        for (const auto& entry : fs::directory_iterator(staging))
            if (entry.path() != candidate) return 5;
        return verified(candidate, version) ? 0 : 6;
    }
    if (mode != "apply" || !std::regex_match(argv[4], std::regex("[0-9]{1,8}"))) return 7;
    const auto parent = std::stoi(argv[4]);
    if (parent <= 1) return 7;
    for (int i = 0; i < 300 && kill(parent, 0) == 0; ++i) usleep(100000);
    if (kill(parent, 0) == 0) return 8;
    // Recheck immediately before swapping. Both bundles stay on the same volume.
    if (!verified(candidate, version) || renamex_np(current.c_str(), candidate.c_str(), RENAME_SWAP)) {
        launch({"/usr/bin/open", current.string()});
        return 9;
    }
    const auto pid = launch({"/usr/bin/open", "-n", "-W", current.string(), "--args",
                             "--attendance-updated=" + folder});
    std::error_code error;
    int status = 0;
    while (pid > 0) {
        if (fs::is_regular_file(staging / "started", error)) {
            fs::remove_all(staging, error);
            return 0;
        }
        const auto result = waitpid(pid, &status, WNOHANG);
        if (result == pid || (result < 0 && errno != EINTR)) break;
        usleep(200000);
    }
    if (fs::is_regular_file(staging / "started", error)) {
        fs::remove_all(staging, error);
        return 0;
    }
    // Never delete or overwrite the previous version if recovery itself fails.
    if (renamex_np(current.c_str(), candidate.c_str(), RENAME_SWAP) == 0)
        launch({"/usr/bin/open", current.string()});
    return 10;
} catch (...) {
    return 11;
}
