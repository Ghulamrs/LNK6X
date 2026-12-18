/* m3: code and data the command file places apart - .fast loaded in flash and run from L2,
   .fastdata the same, and a table kept in its own read-only range. */
#include <stdio.h>

#pragma CODE_SECTION(fastfn, ".fast")
#pragma DATA_SECTION(fastval, ".fastdata")
#pragma DATA_SECTION(lut, ".lut")

int fastval = 7;
const short lut[5] = { 10, 20, 30, 40, 50 };

int fastfn(int x)
{
    return x * fastval + lut[x % 5];
}

int main(void)
{
    printf("%d\n", fastfn(3));
    return 0;
}
