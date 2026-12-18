#include "minitest.h"

int mt_checks;
int mt_failures;

int main(void)
{
    static const struct {
        const char *name;
        void (*fn)(void);
    } suites[] = {
        {"decode", suite_decode},
        {"symbolize", suite_symbolize},
        {"blame", suite_blame},
        {"json", suite_json},
        {"normalize", suite_normalize},
        {"seccomp", suite_seccomp},
        {"trace", suite_trace},
        {"gui-core", suite_gui_core},
    };
    for (size_t i = 0; i < sizeof suites / sizeof suites[0]; i++) {
        int before = mt_failures;
        suites[i].fn();
        fprintf(stderr, "unit: %-10s %s\n", suites[i].name, mt_failures == before ? "ok" : "FAILED");
    }
    fprintf(stderr, "unit: %d checks, %d failures\n", mt_checks, mt_failures);
    return mt_failures ? 1 : 0;
}
