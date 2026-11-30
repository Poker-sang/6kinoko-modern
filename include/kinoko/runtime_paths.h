#pragma once
#ifdef __cplusplus
extern "C" {
#endif
/* Call on startup before launching workers. Uses the executable directory,
   never the reference asset directory. Returns 0 without changing cwd on error. */
int kinoko_use_executable_directory(void);
#ifdef __cplusplus
}

#include <filesystem>
#include <vector>
namespace kinoko::runtime {
std::filesystem::path executable_directory(const char* sdl_base_path);
std::vector<unsigned char> read_staged_file(const std::filesystem::path& relative);
}
#endif
