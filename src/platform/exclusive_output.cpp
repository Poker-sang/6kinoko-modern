#include "kinoko/exclusive_output.hpp"

#if defined(_WIN32)
#include <cstdint>
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#endif

namespace kinoko::io {
namespace {
std::FILE* create_file(const std::filesystem::path& path, bool binary) {
#if defined(_WIN32)
    // The CRT's "x" mode can follow a dangling symlink and create its target.
    // Claim the directory entry itself while retaining the CRT's file sharing.
    const auto handle = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                    CREATE_NEW, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return nullptr;
    const int fd = _open_osfhandle(reinterpret_cast<std::intptr_t>(handle),
                                   _O_WRONLY | (binary ? _O_BINARY : _O_TEXT));
    if (fd == -1) {
        CloseHandle(handle);
        return nullptr;
    }
    // Ownership passes from HANDLE to descriptor to FILE on each success.
    auto* file = _fdopen(fd, binary ? "wb" : "wt");
    if (!file) _close(fd);
    return file;
#else
    return std::fopen(path.c_str(), binary ? "wbx" : "wx");
#endif
}
}

void ExclusiveOutput::open(const std::filesystem::path& path, openmode mode) {
    if (is_open()) {
        setstate(failbit);
        return;
    }
    buffer_.file = create_file(path, (mode & binary) != 0);
    clear(is_open() ? goodbit : failbit);
}
}
