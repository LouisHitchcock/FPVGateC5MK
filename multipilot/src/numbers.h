// Checks a console command's numbers. Portable.
#ifndef C5MK_NUMBERS_H
#define C5MK_NUMBERS_H

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

// True if text is one or more numbers separated by spaces or commas, whole
// unless `decimals`: a mistyped value is refused rather than read as 0.
inline bool allNumbers(const char* text, bool decimals = false) {
    int count = 0;
    for (text += strspn(text, " ,"); *text; text += strspn(text, " ,"), ++count) {
        char* end;
        errno = 0;
        const double v = decimals ? strtod(text, &end) : (double)strtol(text, &end, 10);
        if (end == text || errno || !isfinite(v) || fabs(v) > INT_MAX || !strchr(" ,", *end)) return false;
        text = end;
    }
    return count > 0;
}

#endif
