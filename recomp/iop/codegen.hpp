#pragma once

#include "r3000.hpp"

#include <cstdint>
#include <string>

namespace ioprecomp {

struct CodegenOptions {
    std::string name;    // display name, e.g. SIO2MAN
    std::string symbol;  // C++ namespace suffix, e.g. sio2man
    std::string origin;  // input path, only for the generated header comment
    std::uint32_t base = 0;
    std::uint32_t hash = 0;       // FNV-1a of the original file
    std::uint32_t code_hash = 0;  // FNV-1a of the relocated code words
    bool quiet = false;
};

// Writes the translation (.cpp) and, when header is not empty, a small declaration header.
void generate(const Program &program, const CodegenOptions &options, const std::string &cpp_path, const std::string &header_path);

}  // namespace ioprecomp
