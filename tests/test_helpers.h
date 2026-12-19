#pragma once
// A small harness for the GUI tests: CHECK(cond) reports a failure on stderr; main ends with
// `return cp::test::summary("name");` (exit code 0 = pass).
#include <cstdio>

namespace cp::test {

inline int& fail_count() {
    static int n = 0;
    return n;
}
inline int& check_count() {
    static int n = 0;
    return n;
}
inline void report(bool ok, const char* expr, const char* file, int line) {
    ++check_count();
    if (!ok) {
        ++fail_count();
        std::fprintf(stderr, "  FAIL %s:%d  %s\n", file, line, expr);
    }
}
inline int summary(const char* name) {
    if (fail_count() == 0) {
        std::fprintf(stderr, "ok   %s (%d checks)\n", name, check_count());
        return 0;
    }
    std::fprintf(stderr, "FAIL %s (%d/%d checks failed)\n", name, fail_count(), check_count());
    return 1;
}

}  // namespace cp::test

#define CHECK(cond) ::cp::test::report((cond), #cond, __FILE__, __LINE__)
