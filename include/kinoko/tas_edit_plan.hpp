#pragma once
#include "kinoko/replay.hpp"
#include <cstdint>
#include <istream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
namespace kinoko::tas {
// Little-endian input intentions only; checkpoints are produced by the game.
struct EditPlan {
    uint32_t first = 0, source_count = 0;
    std::vector<uint32_t> masks;
    void read(std::istream& in) {
        std::string version(8, '\0');
        if (!in.read(version.data(), 8) || (version != "KTASED01" && version != "KTASED02"))
            throw std::runtime_error("Invalid TAS edit plan header");
        const auto word = [&] {
            uint32_t value = 0;
            for (unsigned shift = 0; shift < 32; shift += 8) {
                const int byte = in.get();
                if (byte < 0) throw std::runtime_error("Truncated TAS edit plan");
                value |= static_cast<uint32_t>(byte) << shift;
            }
            return value;
        };
        EditPlan next;
        const auto size = word();
        next.first = word();
        next.source_count = version == "KTASED02" ? word() : size;
        if (!size || size > replay::maximum_frames || !next.source_count ||
            next.source_count > replay::maximum_frames || next.first >= size || next.first > next.source_count)
            throw std::runtime_error("Invalid TAS edit plan range");
        next.masks.reserve(size);
        for (uint32_t i = 0; i < size; ++i) {
            const auto mask = word();
            if (mask >> input::Count) throw std::runtime_error("Invalid TAS action mask");
            next.masks.push_back(mask);
        }
        if (in.peek() != std::char_traits<char>::eof()) throw std::runtime_error("Trailing TAS edit data");
        if (in.bad()) throw std::runtime_error("Cannot read TAS edit plan");
        *this = std::move(next);
    }
};
}
