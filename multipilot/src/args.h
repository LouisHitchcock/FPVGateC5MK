// The arguments of one console command, read left to right. Portable.
#ifndef C5MK_ARGS_H
#define C5MK_ARGS_H

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

class Args {
public:
    // text is modified, and may be null (no arguments).
    explicit Args(char* text) : p_(text) { skip(); }
    bool empty() const { return !p_ || !*p_; }
    // The next word, or nullptr.
    char* word() {
        if (empty()) return nullptr;
        char* start = p_;
        while (*p_ && *p_ != ' ') ++p_;
        if (*p_) *p_++ = 0;
        skip();
        return start;
    }
    // Everything not read yet, or nullptr.
    char* rest() {
        char* start = empty() ? nullptr : p_;
        p_ = nullptr;
        return start;
    }
    // True, taking the word, if the next one is `want`.
    bool is(const char* want) {
        size_t n = strlen(want);
        if (empty() || strncmp(p_, want, n) || (p_[n] && p_[n] != ' ')) return false;
        word();
        return true;
    }
    // The next word as a whole number. False if there is none or it isn't one,
    // so a mistyped value is refused rather than read as 0.
    bool number(int* out) { return parse(word(), out); }
    // The same, with `missing` if there are no more words.
    bool number(int* out, int missing) {
        if (!empty()) return number(out);
        *out = missing;
        return true;
    }
    bool number(float* out) {
        const char* w = word();
        if (!w) return false;
        char* end;
        *out = strtof(w, &end);
        return end != w && !*end;
    }
    static bool parse(const char* w, int* out) {
        if (!w) return false;
        char* end;
        errno = 0;
        long v = strtol(w, &end, 10);
        if (end == w || *end || errno || v < INT_MIN || v > INT_MAX) return false;
        *out = (int)v;
        return true;
    }

private:
    char* p_;
    void skip() {
        while (p_ && *p_ == ' ') ++p_;
    }
};

#endif
