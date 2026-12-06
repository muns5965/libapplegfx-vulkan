/* driver of gen-matrix-golden.sh: calls the kernel KERN(o, c, tid) of a matrix fixture compiled for the host and prints the 64 output words as hex */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
void KERN(uint32_t *o, uint32_t *c, uint32_t tid);
int main(void) {
    static uint32_t o[64], c[1024];
    for (uint32_t i = 0; i < 1024; i++) c[i] = (i & 1) ? i + 1 : 1000 + i;
    for (uint32_t t = 0; t < 64; t++) KERN(o, c, t);
    for (int i = 0; i < 64; i++) printf(i ? " %x" : "%x", o[i]);
    printf("\n");
    return 0;
}
