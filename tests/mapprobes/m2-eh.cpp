// m2: C++ with exception tables - a polymorphic class, a throw of a class and of an int,
// catches by reference and by value, and a destructor run while unwinding.
#include <stdio.h>

struct Shape {
    virtual ~Shape() {}
    virtual int area() const = 0;
};
struct Square : Shape {
    int s;
    explicit Square(int n) : s(n) {}
    int area() const { return s * s; }
};
struct Oops {
    int code;
    explicit Oops(int c) : code(c) {}
};
struct Guard {
    int *p;
    explicit Guard(int *q) : p(q) {}
    ~Guard() { ++*p; }
};

static int dtors;

static int risky(int n)
{
    Guard g(&dtors);
    if (n > 2) throw Oops(n);
    if (n < 0) throw n;
    return n;
}

int main()
{
    Square sq(4);
    Shape *s = &sq;
    int total = s->area();
    for (int i = -1; i < 5; i++) {
        try { total += risky(i); }
        catch (const Oops &e) { total += e.code; }
        catch (int v) { total -= v; }
    }
    printf("%d %d\n", total, dtors);
    return 0;
}
