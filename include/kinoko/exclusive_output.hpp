#pragma once
#include <cstdio>
#include <filesystem>
#include <ostream>
#include <streambuf>
#include <utility>

namespace kinoko::io {
// C++17 ofstream has no exclusive-create mode. Keep the same FILE open
// through the last write so a concurrent creator cannot be truncated.
class ExclusiveOutput final : public std::ostream {
    struct Buffer final : std::streambuf {
        std::FILE* file = nullptr;

        ~Buffer() override { if (file) std::fclose(file); }
        std::streamsize xsputn(const char* data, std::streamsize size) override {
            if (!file || size <= 0) return 0;
            return static_cast<std::streamsize>(std::fwrite(data, 1, static_cast<size_t>(size), file));
        }
        int_type overflow(int_type ch) override {
            if (!file) return traits_type::eof();
            if (traits_type::eq_int_type(ch, traits_type::eof())) return traits_type::not_eof(ch);
            return std::fputc(ch, file) == EOF ? traits_type::eof() : ch;
        }
        int sync() override {
            return file && !std::fflush(file) && !std::ferror(file) ? 0 : -1;
        }
    } buffer_;
public:
    ExclusiveOutput() : std::ostream(nullptr) { rdbuf(&buffer_); }
    explicit ExclusiveOutput(const std::filesystem::path& path, openmode mode = out) : ExclusiveOutput() {
        open(path, mode);
    }
    void open(const std::filesystem::path& path, openmode mode = out) {
        if (is_open()) {
            setstate(failbit);
            return;
        }
#if defined(_WIN32)
        // Preserve the native Windows filename, including Unicode session directories.
        buffer_.file = _wfopen(path.c_str(), (mode & binary) ? L"wbx" : L"wx");
#else
        buffer_.file = std::fopen(path.c_str(), (mode & binary) ? "wbx" : "wx");
#endif
        clear(is_open() ? goodbit : failbit);
    }
    bool is_open() const noexcept { return buffer_.file != nullptr; }
    void close() {
        auto* file = std::exchange(buffer_.file, nullptr);
        const bool clean = file && !std::ferror(file);
        if (!file || std::fclose(file) != 0 || !clean) setstate(failbit);
    }
};
}
