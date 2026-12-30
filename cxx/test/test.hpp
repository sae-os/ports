#pragma once
#include <functional>
#include <stdexcept>
#include <string>

struct Base {
    virtual ~Base();
    virtual int id() const { return 1; }
};
struct Derived : Base {
    int id() const override;
    int value = 42;
};
struct Other : Base {};
struct Boom : std::runtime_error {
    using runtime_error::runtime_error;
    int code = 7;
};

// In throw.cpp.
Base* make_derived();
Base* make_other();
[[noreturn]] void throw_boom(int depth);
extern int guards;

// In plugin.cpp, which dlopen loads.
struct Plugin {
    virtual ~Plugin() = default;
    virtual std::string greet(const std::string& name) = 0;
};

// In call.cpp.
bool call(const std::function<void()>& function, int& cleaned);
