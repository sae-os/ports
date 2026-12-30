// Init of the Aquamarine test image. Each argument names a test.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <functional>
#include <map>
#include <signal.h>
#include <string>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include <vector>

static constexpr unsigned long VT_ACTIVATE_REQUEST = 0x5606;

static pid_t                   start(const std::vector<std::string>& args) {
    fflush(stdout);
    const pid_t CHILD = fork();
    if (CHILD != 0)
        return CHILD;

    std::vector<char*> argv;
    for (auto const& a : args) {
        argv.push_back(const_cast<char*>(a.c_str()));
    }
    argv.push_back(nullptr);
    execv(argv[0], argv.data());
    perror(argv[0]);
    _exit(127);
}

// Only the foreground job of a terminal can take its seat.
static int takeTerminal(const char* path) {
    setsid();
    const int FD = open(path, O_RDWR | O_CLOEXEC);
    if (FD < 0 || ioctl(FD, TIOCSCTTY, 0) < 0 || tcsetpgrp(FD, getpid()) < 0) {
        perror(path);
        _exit(126);
    }
    return FD;
}

static bool finished(pid_t pid) {
    int status = 0;
    return waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static bool onTerminal(const std::vector<std::string>& args, const std::function<void(int)>& meanwhile = {}) {
    fflush(stdout);
    const pid_t LEADER = fork();
    if (LEADER == 0) {
        const int   TTY  = takeTerminal("/dev/tty1");
        const pid_t DEMO = start(args);
        if (meanwhile)
            meanwhile(TTY);
        _exit(finished(DEMO) ? 0 : 1);
    }
    return finished(LEADER);
}

static void switches(int tty) {
    for (int i = 0; i < 20; ++i) {
        usleep(200000);
        if (ioctl(tty, VT_ACTIVATE_REQUEST, (void*)(uintptr_t)(i % 2 ? 1 : 2)) < 0)
            perror("VT_ACTIVATE");
    }
}

// Without its seat, the demo has nothing to do and must sleep.
static bool revoked() {
    fflush(stdout);
    const pid_t LEADER = fork();
    if (LEADER == 0) {
        signal(SIGTTOU, SIG_IGN);
        const int   TTY  = takeTerminal("/dev/tty1");
        const pid_t DEMO = fork();
        if (DEMO == 0) {
            setpgid(0, 0);
            tcsetpgrp(TTY, getpid());
            execl("/bin/aq-demo", "aq-demo", nullptr);
            _exit(127);
        }
        sleep(2);
        tcsetpgrp(TTY, getpid());
        usleep(300000);

        auto ticks = [DEMO] {
            char       text[512] = "";
            const auto PATH      = "/proc/" + std::to_string(DEMO) + "/stat";
            const int  FD        = open(PATH.c_str(), O_RDONLY | O_CLOEXEC);
            const auto LENGTH    = read(FD, text, sizeof(text) - 1);
            close(FD);
            unsigned long user = 0, system = 0;
            const char*   rest = strrchr(text, ')');
            if (LENGTH <= 0 || !rest || sscanf(rest, ") %*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu", &user, &system) != 2)
                return -1L;
            return (long)(user + system);
        };
        const long BEFORE = ticks();
        sleep(2);
        const long AFTER = ticks();
        printf("aq-test: %ld ticks of CPU time in 2 s without a seat\n", AFTER - BEFORE);
        fflush(stdout);
        kill(DEMO, SIGKILL);
        waitpid(DEMO, nullptr, 0);
        _exit(BEFORE >= 0 && AFTER - BEFORE <= 10 ? 0 : 1);
    }
    return finished(LEADER);
}

int main(int argc, char** argv) {
    const std::map<std::string, std::function<bool()>> TESTS = {
        {"library", [] { return finished(start({"/test/attachments"})) && finished(start({"/test/output"})); }},
        {"frames", [] { return onTerminal({"/bin/aq-demo", "--frames", "1000"}); }},
        {"direct", [] { return setenv("SAEOS_GPU_DEV", "/dev/gpu/0/modeset", 1) == 0 && finished(start({"/bin/aq-demo", "--frames", "60"})) && unsetenv("SAEOS_GPU_DEV") == 0; }},
        {"rounds", [] { return onTerminal({"/bin/aq-demo", "--rounds", "50", "--frames", "3"}); }},
        {"switches", [] { return onTerminal({"/bin/aq-demo", "--frames", "300"}, switches); }},
        {"revoked", revoked},
        {"input", [] { return onTerminal({"/bin/aq-demo"}); }},
        {"changes", [] { return onTerminal({"/bin/aq-demo", "--frames", "600"}); }},
        {"hyprland",
         [] {
             fflush(stdout);
             const pid_t USER = fork();
             if (USER == 0) {
                 // Hyprland is not for root.
                 if (setgid(1000) || setuid(1000) || mkdir("/tmp/run", 0700) || setenv("XDG_RUNTIME_DIR", "/tmp/run", 1) || setenv("HOME", "/tmp", 1))
                     _exit(126);
                 const bool LOADS = finished(start({"/usr/bin/Hyprland", "--version"}));
                 _exit(LOADS && finished(start({"/usr/bin/Hyprland", "--verify-config", "--config", "/etc/xdg/hypr/hyprland.lua"})) ? 0 : 1);
             }
             return finished(USER);
         }},
    };

    bool good = argc > 1;
    for (int i = 1; i < argc; ++i) {
        const auto IT     = TESTS.find(argv[i]);
        const bool PASSED = IT != TESTS.end() && IT->second();
        printf("aq-test: %s %s\n", argv[i], PASSED ? "PASS" : "FAIL");
        good = good && PASSED;
    }
    puts(good ? "aq-test: all PASS" : "aq-test: FAIL");
    fflush(stdout);
    return good ? 0 : 1;
}
