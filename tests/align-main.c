#include <stdio.h>
extern int add3(int), tail0(int), big7(int, int), big9(int, int), nc5(int), fp3(int);
extern const int tbl[];
int main(void)
{
    printf("align %d %d %d %d %d %d %d\n", add3(39), tbl[1], tail0(8), big7(1, 7), big9(19, 9), nc5(1), fp3(1));
    return 0;
}
