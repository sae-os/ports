#include "test.hpp"

#include <map>
#include <sstream>

// The host gives a place for the names of destroyed objects.
static std::string* record;

struct Named {
    std::string name;
    ~Named() { *record += name; }
};
static Named first{"a"};
static Named second{"b"};

struct Greeter : Plugin {
    std::map<std::string, int> seen;
    std::string greet(const std::string& name) override
    {
        static Named local{"c"};
        try {
            if (++seen[name] == 2)
                throw_boom(3);
        } catch (const Boom& boom) {
            return boom.what();
        }
        std::ostringstream text;
        text << "hello " << name << local.name;
        return text.str();
    }
};

extern "C" Plugin* open_plugin(std::string* names)
{
    record = names;
    return new Greeter;
}

// As the start files of older SDKs did it. The library then has to stay.
extern "C" int __cxa_atexit(void (*)(void*), void*, void*);
extern "C" void stay_loaded()
{
    static void* handle = &handle;
    __cxa_atexit([](void*) { *record += "e"; }, nullptr, &handle);
}

__attribute__((destructor)) static void last_call() { *record += "d"; }
