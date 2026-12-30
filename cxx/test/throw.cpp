#include "test.hpp"

int guards;

Base::~Base() = default;
int Derived::id() const { return 2; }
Base* make_derived() { return new Derived; }
Base* make_other() { return new Other; }

struct Guard {
    int& count;
    ~Guard() { __atomic_add_fetch(&count, 1, __ATOMIC_RELAXED); }
};

void throw_boom(int depth)
{
    Guard guard{guards};
    if (depth > 0)
        throw_boom(depth - 1);
    throw Boom("from throw.so");
}
