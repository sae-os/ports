// Exceptions, type information and the library across shared objects.
#include "test.hpp"

#include <any>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <exception>
#include <expected>
#include <filesystem>
#include <flat_map>
#include <format>
#include <locale>
#include <memory>
#include <mutex>
#include <print>
#include <ranges>
#include <regex>
#include <sstream>
#include <thread>
#include <typeindex>
#include <unordered_map>
#include <vector>

#include <dlfcn.h>
#include <link.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace std::chrono_literals;

static int failures;

static void test(const char* name, bool (*body)())
{
    bool passed = false;
    try {
        passed = body();
    } catch (const std::exception& error) {
        std::printf("%s threw %s\n", name, error.what());
    }
    if (!passed) {
        std::printf("C++ runtime: %s: FAIL\n", name);
        ++failures;
    }
    std::fflush(stdout);
}

template <typename Error, typename Function>
static bool throws(Function function)
{
    try {
        function();
    } catch (const Error&) {
        return true;
    }
    return false;
}

static std::atomic<int> destroyed;
struct ThreadLocal {
    int value = 3;
    ~ThreadLocal() { ++destroyed; }
};
static thread_local ThreadLocal thread_value;
static int initialized = [] { return 5; }();

static bool cross_library_throw()
{
    int before = guards;
    try {
        throw_boom(20);
    } catch (const Boom& error) {
        return error.code == 7 && std::string(error.what()) == "from throw.so" &&
               guards == before + 21;
    }
    return false;
}

static bool nested()
{
    try {
        try {
            throw_boom(0);
        } catch (...) {
            std::throw_with_nested(std::logic_error("outer"));
        }
    } catch (const std::logic_error& error) {
        return throws<Boom>([&] { std::rethrow_if_nested(error); });
    }
    return false;
}

static bool passes_through_library()
{
    int cleaned = 0;
    bool thrown = throws<Boom>([&] { call([] { throw_boom(5); }, cleaned); });
    return thrown && cleaned == 1 && !call([] { throw std::logic_error("x"); }, cleaned);
}

static bool types()
{
    std::unique_ptr<Base> derived(make_derived()), other(make_other());
    std::unordered_map<std::type_index, int> map{{typeid(Derived), 9}};
    std::any any = Derived{};
    const Base& object = *derived;
    return dynamic_cast<Derived*>(derived.get()) && !dynamic_cast<Derived*>(other.get()) &&
           derived->id() == 2 && typeid(object) == typeid(Derived) &&
           map.contains(typeid(object)) && std::any_cast<Derived&>(any).value == 42;
}

static bool library_errors()
{
    volatile std::size_t huge = std::size_t(1) << 62;
    std::vector<int> empty;
    return throws<std::bad_alloc>([&] {
               void* volatile memory = ::operator new(huge);
               ::operator delete(memory);
           }) &&
           throws<std::length_error>([&] { empty.reserve(huge); }) &&
           throws<std::out_of_range>([&] { (void)empty.at(3); });
}

static bool pointer_to_other_thread()
{
    std::exception_ptr pointer;
    std::thread([&] {
        try {
            throw_boom(2);
        } catch (...) {
            pointer = std::current_exception();
        }
    }).join();
    return throws<Boom>([&] { std::rethrow_exception(pointer); });
}

static bool concurrent_throws()
{
    std::atomic<int> caught = 0;
    {
        std::vector<std::jthread> threads;
        for (int i = 0; i < 4; i++)
            threads.emplace_back([&] {
                for (int k = 0; k < 2000; k++)
                    caught += throws<Boom>([&] { throw_boom(k % 8); });
            });
    }
    return caught == 8000;
}

static bool thread_locals()
{
    int before = destroyed;
    std::jthread([] { thread_value.value = 1; }).join();
    if (destroyed != before + 1)
        return false;
    // A detached thread runs its destructors as well.
    for (int i = 0; i < 50; i++)
        std::thread([] { thread_value.value = 1; }).detach();
    for (int i = 0; destroyed != before + 51; i++) {
        if (i == 5000)
            return false;
        std::this_thread::sleep_for(1ms);
    }
    return true;
}

static bool call_once()
{
    std::once_flag flag;
    int runs = 0;
    bool thrown = throws<Boom>([&] {
        std::call_once(flag, [&] {
            ++runs;
            throw_boom(0);
        });
    });
    std::call_once(flag, [&] { ++runs; });
    std::call_once(flag, [&] { ++runs; });
    return thrown && runs == 2;
}

static bool stop_token()
{
    std::atomic<bool> stopped = false;
    {
        std::jthread thread([&](std::stop_token token) {
            while (!token.stop_requested())
                std::this_thread::yield();
            stopped = true;
        });
    }
    return stopped;
}

static bool containers()
{
    std::expected<int, std::string> expected = std::unexpected("no");
    std::flat_map<int, int> map{{2, 4}, {1, 1}};
    auto odd = std::views::iota(1, 6) | std::views::filter([](int i) { return i % 2 != 0; }) |
               std::ranges::to<std::vector>();
    return !expected && expected.error() == "no" && map.begin()->first == 1 && odd.size() == 3;
}

static bool text()
{
    std::stringstream stream;
    double real;
    int integer;
    stream << 1.5 << ' ' << 7;
    stream >> real >> integer;
    std::println("C++ runtime: println {}", 26);
    return real == 1.5 && integer == 7 &&
           std::format("{:>5}|{:.2f}|{:x}|{}", 42, 3.14159, 255, std::vector{1, 2}) ==
               "   42|3.14|ff|[1, 2]" &&
           std::regex_match("eDP-1", std::regex("[A-Za-z]+-[0-9]+"));
}

static bool filesystem()
{
    std::filesystem::path path = "/tmp/cxx-test/a/b";
    std::filesystem::create_directories(path);
    bool created = std::filesystem::is_directory(path);
    std::filesystem::remove_all("/tmp/cxx-test");
    return created && !std::filesystem::exists("/tmp/cxx-test");
}

static bool locales()
{
    std::ostringstream stream;
    stream.imbue(std::locale(""));
    stream << 1234.5;
    return stream.str() == "1234.5" && std::locale::classic().name() == "C" &&
           throws<std::runtime_error>([] { std::locale unknown("xx_YY.unknown"); });
}

static bool uncaught()
{
    int status;
    std::fflush(stdout);
    pid_t child = fork();
    if (child == 0)
        []() noexcept { throw_boom(1); }();
    return child > 0 && waitpid(child, &status, 0) == child && WIFSIGNALED(status) &&
           WTERMSIG(status) == SIGABRT;
}

static bool loaded(const std::string& path)
{
    return dl_iterate_phdr(
        [](dl_phdr_info* info, std::size_t, void* wanted) -> int {
            return *static_cast<const std::string*>(wanted) == info->dlpi_name;
        },
        const_cast<std::string*>(&path));
}

// dlclose destroys the objects of a library and unloads it.
static bool unloading(const std::string& path)
{
    std::string destroyed;
    for (int round = 0; round < 3; round++) {
        void* library = dlopen(path.c_str(), RTLD_NOW);
        if (!library)
            return false;
        destroyed.clear();
        auto open = reinterpret_cast<Plugin* (*)(std::string*)>(dlsym(library, "open_plugin"));
        std::unique_ptr<Plugin> plugin{open(&destroyed)};
        if (!loaded(path) || plugin->greet("you") != "hello youc" || plugin->greet("you") != "from throw.so")
            return false;
        plugin.reset();
        if (dlclose(library) || destroyed != "dcba" || loaded(path))
            return false;
    }
    void* library = dlopen(path.c_str(), RTLD_NOW);
    // The library uses this until the program exits.
    auto& at_exit = *new std::string;
    reinterpret_cast<Plugin* (*)(std::string*)>(dlsym(library, "open_plugin"))(&at_exit);
    reinterpret_cast<void (*)()>(dlsym(library, "stay_loaded"))();
    return !dlclose(library) && at_exit.empty() && loaded(path);
}

int main(int, char** argv)
{
    static std::string plugin =
        std::string("/usr/lib/plugin-") + std::filesystem::path(argv[0]).filename().string() + ".so";
    test("static initializer", [] { return initialized == 5; });
    test("throw across libraries", cross_library_throw);
    test("catch by base", [] { return throws<std::exception>([] { throw_boom(3); }); });
    test("rethrow", [] {
        return throws<Boom>([] {
            try {
                throw_boom(0);
            } catch (...) {
                throw;
            }
        });
    });
    test("nested exception", nested);
    test("throw through a library", passes_through_library);
    test("type information", types);
    test("library errors", library_errors);
    test("exception_ptr", pointer_to_other_thread);
    test("concurrent throws", concurrent_throws);
    test("thread_local destructors", thread_locals);
    test("call_once", call_once);
    test("stop_token", stop_token);
    test("containers", containers);
    test("text", text);
    test("filesystem", filesystem);
    test("locales", locales);
    test("uncaught exception", uncaught);
    test("unloading", [] { return unloading(plugin); });
    if (failures == 0)
        std::puts("saeos cxx runtime: PASS");
    return failures != 0;
}
