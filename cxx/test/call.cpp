#include "test.hpp"

struct Count {
    int& count;
    ~Count() { ++count; }
};

// Let an exception from another library pass through this one.
bool call(const std::function<void()>& function, int& cleaned)
{
    Count count{cleaned};
    try {
        function();
    } catch (const std::logic_error&) {
        return false;
    }
    return true;
}
