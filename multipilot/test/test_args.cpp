// PC tests for the console's argument reader (src/args.h).
#include "args.h"

#include <stdio.h>

#include <initializer_list>

static int checks = 0, failed = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++failed; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

int main() {
    int v = 7;
    float f = 0;
    {
        Args none(nullptr);
        CHECK(none.empty() && !none.word() && !none.rest() && !none.number(&v) && !none.is(""));
        CHECK(none.number(&v, 37) && v == 37);
    }
    {   // Only spaces used to reach atoi() as a null pointer.
        char s[] = "   ";
        Args a(s);
        CHECK(a.empty() && !a.number(&v) && !a.word() && !a.rest());
    }
    {
        char s[] = "  5658  -35 0.25 ";
        Args a(s);
        CHECK(a.number(&v) && v == 5658);
        CHECK(a.number(&v, 1) && v == -35);
        CHECK(a.number(&f) && f == 0.25f);
        CHECK(a.empty());
    }
    for (const char* bad : {"", "12x", "x", "1.5", "99999999999", "+", "-"}) {
        char s[16];
        snprintf(s, sizeof s, "%s", bad);
        Args a(s);
        CHECK(!a.number(&v));
    }
    {   // A malformed optional value is refused, not taken as missing.
        char s[] = "abc";
        Args a(s);
        CHECK(!a.number(&v, 5));
    }
    {
        char s[] = "once on F,5658;G,30 ;Q";
        Args a(s);
        CHECK(!a.is("on") && a.is("once") && a.is("on"));
        const char* rest = a.rest();
        CHECK(rest && !strcmp(rest, "F,5658;G,30 ;Q"));
        CHECK(a.empty() && !a.rest());
    }
    printf("console arguments: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
