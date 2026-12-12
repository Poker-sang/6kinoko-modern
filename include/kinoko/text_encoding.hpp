#pragma once
#include <cstdint>
#include <cstddef>
namespace kinoko::text {
inline bool lead_byte(unsigned char c){return (c>=0x81&&c<=0x9f)||(c>=0xe0&&c<=0xfc);}
inline const char* next(const char* p){return !p||!*p?p:p+(lead_byte(static_cast<unsigned char>(*p))&&p[1]?2:1);}
// Length-delimited strings can contain a zero byte. It occupies one byte
// rather than ending the scan, and an orphaned lead byte cannot cross end.
inline const char* next(const char* p, const char* end) {
    if (p == end) return end;
    return p + (end - p > 1 && lead_byte(static_cast<unsigned char>(*p)) && p[1] ? 2 : 1);
}
uint32_t codepoint(const char* character);
}
