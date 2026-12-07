/* assert-canary: exits 0 only when assert() is really evaluated in a test binary.
 * Deliberately has NO "#undef NDEBUG": it must see the flags the other tests are built with. */
#include <assert.h>
#include <stdio.h>

int main(void) {
    volatile int evaluated = 0;
    assert((evaluated = 1) == 1);   /* side effect on purpose: compiled out under NDEBUG */
    if (!evaluated) {
        fprintf(stderr, "assert-canary: assert() was NOT evaluated (NDEBUG defined): the tests in this build verify nothing\n");
        return 1;
    }
    return 0;
}
