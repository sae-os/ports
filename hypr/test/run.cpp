// Init of the Aquamarine test image. Each argument names a test.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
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

static pid_t                   start(const std::vector<std::string>& args, const char* errors = nullptr) {
    fflush(stdout);
    const pid_t CHILD = fork();
    if (CHILD != 0)
        return CHILD;

    if (errors)
        dup2(open(errors, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600), 2);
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

// Output of a program, which must succeed.
static std::string read(const std::vector<std::string>& args) {
    int out[2];
    if (pipe(out) < 0)
        return "";
    fflush(stdout);
    const pid_t CHILD = fork();
    if (CHILD == 0) {
        dup2(out[1], 1);
        close(out[0]);
        close(out[1]);
        _exit(finished(start(args)) ? 0 : 1);
    }
    close(out[1]);
    std::string text;
    char        part[4096];
    for (ssize_t length; (length = ::read(out[0], part, sizeof(part))) > 0;) {
        text.append(part, length);
    }
    close(out[0]);
    return finished(CHILD) ? text : "";
}

static bool eventually(const std::function<bool()>& condition) {
    for (int i = 0; i < 300; ++i) {
        if (condition())
            return true;
        usleep(100000);
    }
    return false;
}

static std::string hyprctl(const std::string& command, const std::string& arguments = "") {
    std::vector<std::string> args{"/usr/bin/hyprctl", command};
    if (!arguments.empty())
        args.push_back(arguments);
    return read(args);
}

// Leaves a picture of the screen on a disk for the host, if there is one.
static void keepPicture() {
    if (access("/dev/vda", F_OK) != 0)
        return;
    const auto IMAGE = read({"/usr/bin/grim", "-"});
    const int  DISK  = open("/dev/vda", O_WRONLY | O_CLOEXEC);
    for (size_t at = 0; at < IMAGE.size();) {
        const ssize_t LENGTH = write(DISK, IMAGE.data() + at, IMAGE.size() - at);
        if (LENGTH <= 0) {
            perror("/dev/vda");
            break;
        }
        at += LENGTH;
    }
    close(DISK);
}

// The share of a screenshot that has this color, in percent.
static int covered(int red, int green, int blue) {
    const auto IMAGE = read({"/usr/bin/grim", "-t", "ppm", "-"});
    int        width = 0, height = 0, start = 0;
    if (sscanf(IMAGE.c_str(), "P6 %d %d 255%n", &width, &height, &start) != 2 || IMAGE.size() < (size_t)start + 1 + (size_t)width * height * 3)
        return -1;
    const auto PIXELS = (const unsigned char*)IMAGE.data() + start + 1;
    int        hits   = 0;
    for (int i = 0; i < width * height; ++i) {
        const auto P = PIXELS + (size_t)i * 3;
        hits += abs(P[0] - red) + abs(P[1] - green) + abs(P[2] - blue) <= 6;
    }
    return hits * 100LL / (width * height);
}

static size_t count(const std::string& text, const std::string& part) {
    size_t found = 0;
    for (size_t at = 0; (at = text.find(part, at)) != std::string::npos; ++at) {
        ++found;
    }
    return found;
}

// Waits until Hyprland has a monitor and answers hyprctl.
static bool hyprlandReady() {
    std::string instance;
    const bool  STARTED = eventually([&instance] {
        DIR* const LIST = opendir("/tmp/run/hypr");
        if (!LIST)
            return false;
        while (const dirent* entry = readdir(LIST)) {
            if (entry->d_name[0] != '.')
                instance = entry->d_name;
        }
        closedir(LIST);
        return !instance.empty() && access(("/tmp/run/hypr/" + instance + "/.socket.sock").c_str(), F_OK) == 0;
    });
    if (!STARTED)
        return false;
    setenv("HYPRLAND_INSTANCE_SIGNATURE", instance.c_str(), 1);
    setenv("WAYLAND_DISPLAY", "wayland-1", 1);

    if (!eventually([] { return hyprctl("monitors").find("SAEOS-1") != std::string::npos; }))
        return false;
    printf("%s", hyprctl("monitors").c_str());
    return true;
}

// Drives Hyprland as its user would: windows, a screenshot, another VT, the end.
static bool useHyprland(int tty) {
    if (!hyprlandReady())
        return false;

    // Two programs draw next to each other, on a dark blue background.
    const pid_t GL[] = {start({"/bin/polaris-wl-gl"}), start({"/bin/polaris-wl-gl"})};
    if (!eventually([] { return count(hyprctl("clients"), "class: polaris-wl-gl") == 2; }))
        return false;
    int share = 0;
    if (!eventually([&share] { return (share = covered(13, 23, 41)) >= 40; }))
        return printf("aq-test: the windows cover %d%% of the screen\n", share) < 0;
    printf("aq-test: the windows cover %d%% of the screen\n", share);

    switches(tty);
    sleep(1);
    if (covered(13, 23, 41) < 40)
        return false;
    for (const pid_t CLIENT : GL) {
        kill(CLIENT, SIGTERM);
        if (!finished(CLIENT))
            return false;
    }

    const auto BEFORE = std::chrono::steady_clock::now();
    if (!finished(start({"/bin/polaris-wl-gl", "--frames", "300"})))
        return false;
    const std::chrono::duration<double> TIME = std::chrono::steady_clock::now() - BEFORE;
    printf("aq-test: a window drew %.0f frames per second\n", 300 / TIME.count());
    printf("%s", hyprctl("dispatch", "hl.dsp.exit()").c_str());
    return true;
}

// Starts the cube, with its messages in a file.
static pid_t startCube(std::vector<std::string> args = {}) {
    args.insert(args.begin(), "/bin/vkcube");
    return start(args, "/tmp/vkcube");
}

static bool cubeVisible(int share) {
    int gray = 0;
    if (eventually([&] { return (gray = covered(51, 51, 51)) >= share; }))
        return true;
    return printf("aq-test: %d%% of the screen belong to the cube\n", gray) < 0;
}

// A Vulkan program next to one with OpenGL. It gets killed, and another one ends.
static bool useVulkan(int tty, const std::string& gpu) {
    if (!hyprlandReady())
        return false;
    const pid_t GL = start({"/bin/polaris-wl-gl"});
    if (!eventually([] { return count(hyprctl("clients"), "class: polaris-wl-gl") == 1; }))
        return false;
    const pid_t CUBE = startCube();
    if (!eventually([] { return count(hyprctl("clients"), "title: vkcube") == 1; }) || !cubeVisible(25))
        return false;
    const auto GPU = read({"/bin/cat", "/tmp/vkcube"});
    printf("%s", GPU.c_str());
    if (GPU.find(gpu) == std::string::npos || GPU.find("llvmpipe") != std::string::npos)
        return false;
    keepPicture();

    switches(tty);
    sleep(1);
    if (!cubeVisible(25) || covered(13, 23, 41) < 15)
        return false;
    kill(CUBE, SIGKILL);
    waitpid(CUBE, nullptr, 0);
    if (!eventually([] { return covered(51, 51, 51) == 0 && covered(13, 23, 41) >= 40; }))
        return false;

    for (int i = 0; i < 10; ++i) {
        const pid_t SHORT = startCube();
        usleep(i * 50000);
        kill(SHORT, SIGKILL);
        waitpid(SHORT, nullptr, 0);
    }
    for (const char* mode : {"2", "0"}) {
        const auto BEFORE = std::chrono::steady_clock::now();
        if (!finished(startCube({"--c", "600", "--present_mode", mode})))
            return false;
        const std::chrono::duration<double> TIME = std::chrono::steady_clock::now() - BEFORE;
        printf("aq-test: the cube drew %.0f frames per second in mode %s\n", 600 / TIME.count(), mode);
    }
    kill(GL, SIGTERM);
    if (!finished(GL))
        return false;
    printf("%s", hyprctl("dispatch", "hl.dsp.exit()").c_str());
    return true;
}

// SuperTuxKart drives a race by itself.
static bool race(const std::string& driver, const std::string& renderer) {
    if (!hyprlandReady())
        return false;
    const auto readLog = [] { return read({"/bin/cat", "/tmp/.config/supertuxkart/config-0.10/stdout.log"}); };
    const auto loaded  = [&readLog] { return readLog().find("Overall scene complexity") != std::string::npos; };
    const pid_t GAME = start({"/usr/bin/supertuxkart", "--render-driver=" + driver, "--track=olivermath", "--numkarts=5", "--no-sound", "--profile-time=40", "--fps-debug", "--no-console-log"});
    if (!eventually([] { return count(hyprctl("clients"), "class: supertuxkart") == 1; }) || !(eventually(loaded) || eventually(loaded)))
        return false;
    sleep(15);
    keepPicture();
    if (!finished(GAME))
        return false;
    // The game's own average counts steps of its physics, not pictures.
    const auto   LOG  = readLog();
    const auto   AT   = LOG.find("Number of frames: ");
    int          steps;
    float        seconds;
    if (AT == std::string::npos || sscanf(LOG.c_str() + AT, "Number of frames: %d time %f", &steps, &seconds) != 2)
        return false;
    printf("aq-test: the game drew %.0f frames per second\n", count(LOG, "fps: time ") / seconds);
    printf("%s", hyprctl("dispatch", "hl.dsp.exit()").c_str());
    return LOG.find(renderer) != std::string::npos && LOG.find("llvmpipe") == std::string::npos;
}

// Runs Hyprland on tty1 for a normal user. `use` gets the terminal and Hyprland.
static bool session(const std::function<bool(int, pid_t)>& use) {
    fflush(stdout);
    const pid_t LEADER = fork();
    if (LEADER == 0) {
        if (chown("/dev/tty1", 1000, 1000))
            _exit(126);
        chown("/dev/vda", 1000, 1000);
        const int TTY = takeTerminal("/dev/tty1");
        if (setgid(1000) || setuid(1000) || mkdir("/tmp/run", 0700) || setenv("XDG_RUNTIME_DIR", "/tmp/run", 1) || setenv("HOME", "/tmp", 1))
            _exit(126);
        const pid_t HYPRLAND = start({"/usr/bin/Hyprland", "--config", "/etc/xdg/hypr/hyprland.lua"});
        unsetenv("LD_PRELOAD");
        const bool WORKED = use(TTY, HYPRLAND);
        fflush(stdout);
        if (!WORKED)
            kill(HYPRLAND, SIGKILL);
        _exit(WORKED ? 0 : 1);
    }
    return finished(LEADER);
}

// After a memory error, Hyprland must still write its report and abort.
static bool crash(int, pid_t hyprland) {
    if (!hyprlandReady())
        return false;
    close(open("/tmp/crash", O_WRONLY | O_CREAT | O_CLOEXEC, 0600));
    int status = 0;
    if (waitpid(hyprland, &status, 0) != hyprland || !WIFSIGNALED(status) || WTERMSIG(status) != SIGABRT)
        return printf("aq-test: Hyprland ended with status %#x\n", status) < 0;
    const auto REPORT = read({"/bin/cat", "/tmp/.cache/hyprland/hyprlandCrashReport" + std::to_string(hyprland) + ".txt"});
    printf("%s\n", REPORT.c_str());
    return REPORT.find("Hyprland received signal 11") != std::string::npos && REPORT.find("Log tail:") != std::string::npos;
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
        {"session", [] { return session([](int tty, pid_t hyprland) { return useHyprland(tty) && finished(hyprland); }); }},
        {"vulkan", [] { return session([](int tty, pid_t hyprland) { return useVulkan(tty, "Virtio-GPU Venus") && finished(hyprland); }); }},
        {"vulkan-native", [] { return session([](int tty, pid_t hyprland) { return useVulkan(tty, "RADV") && finished(hyprland); }); }},
        {"race", [] { return session([](int, pid_t hyprland) { return race("opengl", "virgl") && finished(hyprland); }); }},
        {"race-native", [] { return session([](int, pid_t hyprland) { return race("opengl", "radeonsi, ") && finished(hyprland); }); }},
        {"race-vulkan", [] { return session([](int, pid_t hyprland) { return race("vulkan", "Virtio-GPU Venus") && finished(hyprland); }); }},
        {"race-vulkan-native", [] { return session([](int, pid_t hyprland) { return race("vulkan", "RADV") && finished(hyprland); }); }},
        {"crash", [] { return setenv("LD_PRELOAD", "/test/crash.so", 1) == 0 && session(crash) && unsetenv("LD_PRELOAD") == 0; }},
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
