#include "kinoko/runtime_paths.h"
#include "kinoko/runtime_options.hpp"
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_stdinc.h>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string_view>
namespace kinoko::runtime {
namespace {
Options settings;
constexpr const char* bridge_files[] = {
    "capabilities.tmp", "capabilities.txt", "error.tmp", "error.txt",
    "state.tmp", "state.txt", "image.tmp", "image.rgba",
    "shortcut.tmp", "seek-profile.txt", "command.txt", "input.txt", "edit.bin"
};
bool same_file(const std::filesystem::path& first, const std::filesystem::path& second) {
    if (first.empty() || second.empty()) return false;
    if (first == second) return true;
    std::error_code error;
    if (std::filesystem::equivalent(first, second, error)) return true;
    // Resolve existing parent links even when an output file does not exist yet.
    return std::filesystem::weakly_canonical(first) == std::filesystem::weakly_canonical(second);
}

bool bridge_path(const std::filesystem::path& file, const std::filesystem::path& directory, bool include_snapshots) {
    if (file.empty() || directory.empty()) return false;
    const auto name = file.filename().u8string();
    const bool local = same_file(file.parent_path(), directory);
    const auto matches = [&](const char* reserved) {
        // The output may not exist yet. Reserve control names independently
        // of case in the bridge itself, including on case-insensitive volumes.
        return (local && SDL_strcasecmp(name.c_str(), reserved) == 0) || same_file(file, directory / reserved);
    };
    for (const char* reserved : bridge_files)
        if (matches(reserved)) return true;
    if (include_snapshots && (matches("recording.tmp") || matches("recording.krec"))) return true;
    // The editor consumes shortcut-<sequence>.txt in addition to the fixed files.
    constexpr std::string_view prefix = "shortcut-", suffix = ".txt";
    if (!local || name.size() <= prefix.size() + suffix.size() ||
        SDL_strncasecmp(name.c_str(), prefix.data(), prefix.size()) != 0 ||
        SDL_strcasecmp(name.c_str() + name.size() - suffix.size(), suffix.data()) != 0) return false;
    const auto digits = std::string_view(name).substr(prefix.size(), name.size() - prefix.size() - suffix.size());
    return digits.find_first_not_of("0123456789") == std::string_view::npos;
}

void validate_session(const Options& parsed) {
    const bool recording = !parsed.recording.empty();
    const bool playing = !parsed.playback.empty();
    if (recording && playing) throw std::runtime_error("Choose --record or --replay");
    if (recording || playing) {
        if (parsed.save_dir.empty() || parsed.status.empty() || parsed.identity.size() != 64 ||
            parsed.identity.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
            throw std::runtime_error("Replay requires --save-dir, --replay-status and a 64-digit --replay-identity; use the session launcher");
        if (same_file(parsed.status, recording ? parsed.recording : parsed.playback))
            throw std::runtime_error("--replay-status must differ from the recording/replay file");
    }
    if (parsed.tas_window && parsed.tas_dir.empty())
        throw std::runtime_error("--tas-window requires --tas-dir");
    if (parsed.tas_dir.empty()) return;
    if ((!recording && !playing) || parsed.tas_output.empty())
        throw std::runtime_error("TAS requires isolated save and replay paths");
    if (!std::filesystem::is_directory(parsed.tas_dir))
        throw std::runtime_error("TAS directory does not exist");
    // A recording writes only to --record; --tas-output is for playback branches.
    if (playing && (same_file(parsed.tas_output, parsed.playback) || same_file(parsed.tas_output, parsed.status)))
        throw std::runtime_error("--tas-output must differ from the replay input and status files");

    // The bridge publishes capabilities before the replay input is opened. Its
    // failure path can write error and state files even when startup aborts.
    for (const auto* file : {&parsed.status, recording ? &parsed.recording : &parsed.playback,
                             playing ? &parsed.tas_output : nullptr})
        if (file && bridge_path(*file, parsed.tas_dir, file == &parsed.status))
            throw std::runtime_error("Replay paths conflict with TAS bridge file: " + file->filename().u8string());
}
}

const Options& options() { return settings; }

bool is_tas_bridge_file(const std::filesystem::path& path) {
    if (settings.tas_dir.empty()) return false;
    return bridge_path(std::filesystem::absolute(path), settings.tas_dir, true);
}

bool parse_options(int argc, char** argv, std::string& error) {
    settings = {};
    error.clear();
    try {
        Options parsed;
        for (int i = 1; i < argc; ++i) {
            const std::string key = argv[i];
            if (key == "--tas-window") {
                parsed.tas_window = true;
                continue;
            }

            std::filesystem::path* path = nullptr;
            if (key == "--save-dir") path = &parsed.save_dir;
            else if (key == "--record") path = &parsed.recording;
            else if (key == "--replay") path = &parsed.playback;
            else if (key == "--replay-status") path = &parsed.status;
            else if (key == "--tas-dir") path = &parsed.tas_dir;
            else if (key == "--tas-output") path = &parsed.tas_output;
            else if (key != "--replay-identity") throw std::runtime_error("Unknown argument: " + key);

            if (++i == argc || !*argv[i]) throw std::runtime_error("Missing value for " + key);
            if (path) *path = std::filesystem::absolute(std::filesystem::u8path(argv[i])).lexically_normal();
            else parsed.identity = argv[i];
        }
        validate_session(parsed);
        if (!parsed.save_dir.empty()) std::filesystem::create_directories(parsed.save_dir);
        settings = std::move(parsed);
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

std::string save_path(const char* name) {
    namespace fs = std::filesystem;
    if (!name || !*name) return {};
    try {
        if (settings.save_dir.empty()) return name;
        const auto relative = fs::u8path(name).lexically_normal();
        if (relative.has_root_path() || !relative.has_filename() || relative == "." || *relative.begin() == "..")
            return {};

        // A new leaf may not exist yet, but an existing parent can be a link.
        const auto candidate = settings.save_dir / relative;
        const auto root = fs::canonical(settings.save_dir);
        const auto resolved = fs::weakly_canonical(candidate).lexically_relative(root);
        if (resolved.empty() || resolved == "." || resolved.is_absolute() || *resolved.begin() == "..")
            return {};
        return candidate.u8string();
    } catch (const std::exception&) {
        return {};
    }
}
std::filesystem::path executable_directory(const char* sdl_base_path) {
    if (!sdl_base_path || !*sdl_base_path) return {};
    auto directory = std::filesystem::u8path(sdl_base_path).lexically_normal();
    if (directory.filename().empty()) directory = directory.parent_path();
    // SDL defaults to Contents/Resources in .app bundles. Kinoko stages assets beside the EXE.
    if (directory.filename() == "Resources" && directory.parent_path().filename() == "Contents"
        && directory.parent_path().parent_path().extension() == ".app")
        return directory.parent_path() / "MacOS";
    return directory;
}
std::vector<unsigned char> read_staged_file(const std::filesystem::path& relative) {
    const auto directory = executable_directory(SDL_GetBasePath());
    if (directory.empty()) throw std::runtime_error(SDL_GetError());
    const auto path = (directory / relative).u8string();
    size_t size = 0;
    std::unique_ptr<void, decltype(&SDL_free)> data(SDL_LoadFile(path.c_str(), &size), SDL_free);
    if (!data || !size) throw std::runtime_error("Cannot read staged file: " + path);
    const auto* first = static_cast<const unsigned char*>(data.get());
    return {first, first + size};
}
}
extern "C" int kinoko_use_executable_directory() {
    try {
        const auto directory = kinoko::runtime::executable_directory(SDL_GetBasePath());
        if (directory.empty()) return 0;
        std::error_code error;
        std::filesystem::current_path(directory,error);
        return !error;
    } catch(...) { return 0; }
}
