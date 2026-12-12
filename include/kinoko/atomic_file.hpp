#pragma once
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>

namespace kinoko::io {
// Save to a sibling first: no failed write, flush, close or replacement may
// truncate the previous file. Exclusive creation prevents temporary-name races.
class AtomicFile final {
    SDL_IOStream* stream_ = nullptr;
    std::string target_, temporary_;
    bool owns_temporary_ = false;
    bool failed_ = false;
public:
    explicit AtomicFile(const char* path, bool utf8 = false) noexcept {
        if (!path || !*path) return;
        try {
            // Ordinary game paths retain the process ANSI encoding on Windows;
            // SDL paths, including --save-dir paths, always use UTF-8.
            // Commit and cleanup must still refer to the opening directory after a cwd change.
            const auto target = std::filesystem::absolute(
                utf8 ? std::filesystem::u8path(path) : std::filesystem::path(path));
            target_ = target.u8string();
            const auto directory = target.parent_path();
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            static std::atomic<uint64_t> sequence{0};
            for (unsigned attempt = 0; attempt < 64; ++attempt) {
                const auto name = ".kinoko-save-" + std::to_string(stamp) + "-" +
                    std::to_string(sequence.fetch_add(1, std::memory_order_relaxed)) + ".tmp";
                temporary_ = (directory / name).u8string();
                stream_ = SDL_IOFromFile(temporary_.c_str(), "wbx");
                if (stream_) { owns_temporary_ = true; return; }
                if (!SDL_GetPathInfo(temporary_.c_str(), nullptr)) return;
            }
        } catch (...) {
            // Path conversion/allocation failures have the same save-failure ABI.
        }
    }
    ~AtomicFile() {
        if (stream_) SDL_CloseIO(stream_);
        if (owns_temporary_) SDL_RemovePath(temporary_.c_str());
    }
    AtomicFile(const AtomicFile&) = delete;
    AtomicFile& operator=(const AtomicFile&) = delete;
    explicit operator bool() const noexcept { return stream_ != nullptr && !failed_; }
    bool write(const void* data, uint32_t size) noexcept {
        if (!stream_ || failed_) return false;
        failed_ = (!data && size) || (size && SDL_WriteIO(stream_, data, size) != size);
        return !failed_;
    }
    bool commit() noexcept {
        if (!stream_ || failed_) return false;
        const bool flushed = SDL_FlushIO(stream_);
        const bool closed = SDL_CloseIO(std::exchange(stream_, nullptr));
        if (!flushed || !closed || !SDL_RenamePath(temporary_.c_str(), target_.c_str()))
            return false;
        owns_temporary_ = false;
        return true;
    }
};
}
