#pragma once

#include <stddef.h>
#include <string.h>

namespace nodelink {

// ESP-IDF app descriptors have a fixed-width version field, including the NUL.
inline const char* descriptorProfile(const char (&version)[32]) {
    const char* end = static_cast<const char*>(memchr(version, 0, sizeof(version)));
    if (!end) return nullptr;
    const char* plus = strchr(version, '+');
    if (!plus || plus == version || plus + 1 == end) return nullptr;
    const char* board = plus + 1;
    if (!strcmp(board, "xiaoc5") && plus - version >= 5 && !memcmp(plus - 5, "-d6d7", 5))
        return "c5mkaio";
    return board;
}

inline bool compatibleImage(const char (&running)[32], const char (&candidate)[32]) {
    const char* current = descriptorProfile(running);
    const char* next = descriptorProfile(candidate);
    return current && next && !strcmp(current, next);
}

}  // namespace nodelink
