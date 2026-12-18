/* m1: a plain C program - initialised and zeroed data, near and far, a constant table, strings,
   a static function and printf from the runtime. */
#include <stdio.h>
#include <string.h>

int counter = 5;
int zeroed[16];
far int big[64];
far int farinit[4] = { 1, 2, 3, 4 };
const int table[8] = { 1, 1, 2, 3, 5, 8, 13, 21 };
static char buf[32];

static int sum(const int *p, int n)
{
    int s = 0;
    while (n--) s += *p++;
    return s;
}

int main(void)
{
    strcpy(buf, "map probe");
    zeroed[3] = sum(table, 8);
    big[1] = farinit[2] + counter;
    printf("%s %d %d\n", buf, zeroed[3], big[1]);
    return 0;
}
