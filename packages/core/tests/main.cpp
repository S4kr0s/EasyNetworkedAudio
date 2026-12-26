#include "test.h"
#include <cstring>
#ifdef _WIN32
#include <windows.h>
#include <timeapi.h>
#endif
std::vector<TestCase> &tests() { static std::vector<TestCase> all; return all; }
int main(int count, char **arguments) {
#ifdef _WIN32
    timeBeginPeriod(1); // the tests play devices with short sleeps, which last 16 ms otherwise
#endif
    int bad = 0, ran = 0;
    for (auto &t : tests()) {
        if (count > 1 && !std::strstr(t.name, arguments[1])) continue;
        const std::string error = t.run(); ++ran; bad += !error.empty();
        std::printf("%s %s%s%s\n", error.empty() ? "ok  " : "FAIL", t.name, error.empty() ? "" : ": ", error.c_str()); std::fflush(stdout);
    }
    std::printf("%d tests, %d failed\n", ran, bad);
    return bad || !ran;
}
