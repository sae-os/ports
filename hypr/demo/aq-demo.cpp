// Moving shapes on Aquamarine: GLES3 on a GPU with a render node, else the CPU.
// Move the mouse, press keys, and use Esc to leave.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <algorithm>
#include <aquamarine/allocator/GBM.hpp>
#include <aquamarine/backend/Backend.hpp>
#include <aquamarine/input/Input.hpp>
#include <aquamarine/output/Output.hpp>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <drm_fourcc.h>
#include <filesystem>
#include <fstream>
#include <gbm.h>
#include <map>
#include <memory>
#include <optional>
#include <poll.h>
#include <string>
#include <unistd.h>
#include <vector>

using namespace Aquamarine;
using namespace Hyprutils::Memory;
using namespace Hyprutils::Math;
using Hyprutils::Signal::CHyprSignalListener;
#define SP CSharedPointer

static constexpr int KEYS = 8;

struct SScene {
    float                   time = 0;
    Vector2D                cursor;
    bool                    button = false;
    std::array<float, KEYS> keys{}; // hues of the last keys, newest first; negative is empty
};

static void hue(float h, float* rgb) {
    for (int i = 0; i < 3; ++i) {
        rgb[i] = std::clamp(std::abs(std::fmod(h * 6 + (i == 0 ? 0 : i == 1 ? 4 : 2), 6.0F) - 3) - 1, 0.0F, 1.0F);
    }
}

class IRenderer {
  public:
    virtual ~IRenderer()                                              = default;
    virtual bool draw(const SP<IBuffer>& buffer, const SScene& scene) = 0;
    // For the drawing. The renderer keeps it until the next one.
    virtual int fence() {
        return -1;
    }
};

class CCPURenderer : public IRenderer {
  public:
    virtual bool draw(const SP<IBuffer>& buffer, const SScene& scene) {
        auto [data, format, length] = buffer->beginDataPtr(0);
        if (!data)
            return false;

        const int  STRIDE = buffer->dmabuf().strides[0] / 4, W = buffer->size.x, H = buffer->size.y;
        auto*      pixels = (uint32_t*)data;
        const bool RGB    = format == DRM_FORMAT_XRGB8888;

        auto       rect = [&](float x, float y, float w, float h, float r, float g, float b) {
            if (!RGB)
                std::swap(r, b);
            const uint32_t COLOR = 0xff000000U | (uint32_t(r * 255) << 16) | (uint32_t(g * 255) << 8) | uint32_t(b * 255);
            const int      X0 = std::clamp<int>(x, 0, W), X1 = std::clamp<int>(x + w, 0, W);
            for (int row = std::clamp<int>(y, 0, H); row < std::clamp<int>(y + h, 0, H); ++row) {
                std::fill(pixels + row * STRIDE + X0, pixels + row * STRIDE + X1, COLOR);
            }
        };

        rect(0, 0, W, H, 0.09, 0.09, 0.14);
        for (int i = 0; i < 5; ++i) {
            float rgb[3];
            hue(i / 5.0F, rgb);
            const float SIZE = H * 0.16F;
            rect((W - SIZE) * (0.5F + 0.45F * std::sin(scene.time * (0.6F + 0.13F * i) + i)), (H - SIZE) * (0.5F + 0.4F * std::sin(scene.time * (0.8F + 0.09F * i) + 2 * i)), SIZE,
                 SIZE, rgb[0], rgb[1], rgb[2]);
        }
        for (int i = 0; i < KEYS; ++i) {
            if (scene.keys[i] < 0)
                continue;
            float rgb[3];
            hue(scene.keys[i], rgb);
            rect(20 + i * 50, H - 60, 40, 40, rgb[0], rgb[1], rgb[2]);
        }
        rect(scene.cursor.x, scene.cursor.y, 14, 14, 1, scene.button ? 0.3 : 1, scene.button ? 0.3 : 1);
        buffer->endDataPtr();
        return true;
    }
};

class CGLRenderer : public IRenderer {
  public:
    static std::unique_ptr<CGLRenderer> create(int fd) {
        auto r = std::unique_ptr<CGLRenderer>(new CGLRenderer);
        return r->init(fd) ? std::move(r) : nullptr;
    }

    virtual ~CGLRenderer() {
        if (display != EGL_NO_DISPLAY) {
            for (auto& [buffer, t] : targets) {
                drop(t);
            }
            eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            if (context != EGL_NO_CONTEXT)
                eglDestroyContext(display, context);
            eglTerminate(display);
        }
        if (gbm)
            gbm_device_destroy(gbm);
        closeFence();
    }

    virtual bool draw(const SP<IBuffer>& buffer, const SScene& scene) {
        const auto TARGET = targetFor(buffer);
        if (!TARGET)
            return false;

        glBindFramebuffer(GL_FRAMEBUFFER, *TARGET);
        glViewport(0, 0, buffer->size.x, buffer->size.y);
        glUseProgram(program);
        glUniform2f(glGetUniformLocation(program, "size"), buffer->size.x, buffer->size.y);
        glUniform1f(glGetUniformLocation(program, "time"), scene.time);
        glUniform3f(glGetUniformLocation(program, "cursor"), scene.cursor.x, scene.cursor.y, scene.button);
        glUniform1fv(glGetUniformLocation(program, "keys"), KEYS, scene.keys.data());
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        if (createSync) {
            const EGLSyncKHR SYNC = createSync(display, EGL_SYNC_NATIVE_FENCE_ANDROID, nullptr);
            glFlush();
            closeFence();
            drawn = dupFence(display, SYNC);
            destroySync(display, SYNC);
            if (drawn < 0)
                return false;
        } else // the kernel still waits for the drawing before it flips
            glFlush();
        return glGetError() == GL_NO_ERROR;
    }

    virtual int fence() {
        return drawn;
    }

  private:
    struct STarget {
        EGLImageKHR         image   = EGL_NO_IMAGE_KHR;
        GLuint              texture = 0, framebuffer = 0;
        CHyprSignalListener destroyed;
    };

    gbm_device*                       gbm     = nullptr;
    EGLDisplay                        display = EGL_NO_DISPLAY;
    EGLContext                        context = EGL_NO_CONTEXT;
    GLuint                            program = 0;
    std::map<IBuffer*, STarget>       targets;
    PFNEGLCREATEIMAGEKHRPROC          createImage = nullptr;
    PFNEGLCREATESYNCKHRPROC           createSync  = nullptr;
    PFNEGLDESTROYSYNCKHRPROC          destroySync = nullptr;
    PFNEGLDUPNATIVEFENCEFDANDROIDPROC dupFence    = nullptr;
    int                               drawn       = -1;

    void                              closeFence() {
        if (drawn >= 0)
            close(drawn);
        drawn = -1;
    }
    PFNEGLDESTROYIMAGEKHRPROC           destroyImage = nullptr;
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC imageTexture = nullptr;

    void                                drop(STarget& t) {
        glDeleteFramebuffers(1, &t.framebuffer);
        glDeleteTextures(1, &t.texture);
        destroyImage(display, t.image);
    }

    std::optional<GLuint> targetFor(const SP<IBuffer>& buffer) {
        if (const auto IT = targets.find(buffer.get()); IT != targets.end())
            return IT->second.framebuffer;

        const auto                   A          = buffer->dmabuf();
        const std::array<EGLint, 17> ATTRIBUTES = {EGL_WIDTH,
                                                   (EGLint)A.size.x,
                                                   EGL_HEIGHT,
                                                   (EGLint)A.size.y,
                                                   EGL_LINUX_DRM_FOURCC_EXT,
                                                   (EGLint)A.format,
                                                   EGL_DMA_BUF_PLANE0_FD_EXT,
                                                   A.fds[0],
                                                   EGL_DMA_BUF_PLANE0_OFFSET_EXT,
                                                   (EGLint)A.offsets[0],
                                                   EGL_DMA_BUF_PLANE0_PITCH_EXT,
                                                   (EGLint)A.strides[0],
                                                   EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT,
                                                   (EGLint)(A.modifier & 0xffffffff),
                                                   EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT,
                                                   (EGLint)(A.modifier >> 32),
                                                   EGL_NONE};
        STarget                      t;
        t.image = createImage(display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, ATTRIBUTES.data());
        if (t.image == EGL_NO_IMAGE_KHR) {
            printf("aq-demo: cannot draw into this buffer, EGL error 0x%x\n", eglGetError());
            return std::nullopt;
        }
        glGenTextures(1, &t.texture);
        glBindTexture(GL_TEXTURE_2D, t.texture);
        imageTexture(GL_TEXTURE_2D, t.image);
        glGenFramebuffers(1, &t.framebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, t.framebuffer);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.texture, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            drop(t);
            return std::nullopt;
        }

        t.destroyed = buffer->events.destroy.listen([this, ptr = buffer.get()] {
            auto node = targets.extract(ptr);
            if (!node.empty())
                drop(node.mapped());
        });
        return targets.emplace(buffer.get(), std::move(t)).first->second.framebuffer;
    }

    static GLuint compile(GLenum type, const char* source) {
        const GLuint SHADER = glCreateShader(type);
        glShaderSource(SHADER, 1, &source, nullptr);
        glCompileShader(SHADER);
        GLint ok = 0;
        glGetShaderiv(SHADER, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[1000] = "";
            glGetShaderInfoLog(SHADER, sizeof(log), nullptr, log);
            printf("aq-demo: %s\n", log);
        }
        return ok ? SHADER : 0;
    }

    bool init(int fd) {
        gbm                   = gbm_create_device(fd);
        const auto GETDISPLAY = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
        createImage           = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
        destroyImage          = (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
        imageTexture          = (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)eglGetProcAddress("glEGLImageTargetTexture2DOES");
        if (!gbm || !GETDISPLAY || !createImage || !destroyImage || !imageTexture)
            return false;

        display = GETDISPLAY(EGL_PLATFORM_GBM_KHR, gbm, nullptr);
        if (display == EGL_NO_DISPLAY || !eglInitialize(display, nullptr, nullptr) || !eglBindAPI(EGL_OPENGL_ES_API))
            return false;
        const std::array<EGLint, 5> VERSION = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 0, EGL_NONE};
        context                             = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, VERSION.data());
        if (context == EGL_NO_CONTEXT || !eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context))
            return false;

        if (const char* const EXTENSIONS = eglQueryString(display, EGL_EXTENSIONS); EXTENSIONS && strstr(EXTENSIONS, "EGL_ANDROID_native_fence_sync")) {
            createSync  = (PFNEGLCREATESYNCKHRPROC)eglGetProcAddress("eglCreateSyncKHR");
            destroySync = (PFNEGLDESTROYSYNCKHRPROC)eglGetProcAddress("eglDestroySyncKHR");
            dupFence    = (PFNEGLDUPNATIVEFENCEFDANDROIDPROC)eglGetProcAddress("eglDupNativeFenceFDANDROID");
        }

        const GLuint VERTEX   = compile(GL_VERTEX_SHADER, R"(#version 300 es
void main() {
    gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 2.0 - 1.0, 0.0, 1.0);
})");
        const GLuint FRAGMENT = compile(GL_FRAGMENT_SHADER, R"(#version 300 es
precision highp float;
uniform vec2 size;
uniform float time;
uniform vec3 cursor;
uniform float keys[8];
out vec4 color;

vec3 hue(float h) {
    return clamp(abs(mod(h * 6.0 + vec3(0.0, 4.0, 2.0), 6.0) - 3.0) - 1.0, 0.0, 1.0);
}
float box(vec2 p, vec2 center, vec2 extent, float radius) {
    vec2 q = abs(p - center) - extent + radius;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
}
void main() {
    vec2 p = gl_FragCoord.xy;
    vec3 c = mix(vec3(0.07, 0.07, 0.12), vec3(0.16, 0.10, 0.22), p.y / size.y + 0.15 * sin(p.x / size.x * 5.0 + time));
    for (int i = 0; i < 5; ++i) {
        float f = float(i), s = size.y * 0.09;
        vec2 center = size * 0.5 + (size * 0.5 - s * 1.3) * vec2(sin(time * (0.6 + 0.13 * f) + f), sin(time * (0.8 + 0.09 * f) + 2.0 * f));
        float d = box(p, center, vec2(s), s * 0.35);
        vec3 tint = hue(f / 5.0);
        c += tint * 0.35 * exp(-max(d, 0.0) / (s * 0.35));
        c = mix(c, mix(tint, vec3(1.0), 0.2), 0.9 * smoothstep(1.0, -1.0, d));
    }
    for (int i = 0; i < 8; ++i) {
        if (keys[i] >= 0.0)
            c = mix(c, hue(keys[i]), smoothstep(1.0, -1.0, box(p, vec2(40.0 + float(i) * 50.0, size.y - 40.0), vec2(20.0), 8.0)));
    }
    float d = length(p - cursor.xy) - 9.0;
    c = mix(c, cursor.z > 0.5 ? vec3(1.0, 0.3, 0.3) : vec3(1.0), smoothstep(1.0, -1.0, d));
    color = vec4(c, 1.0);
})");
        if (!VERTEX || !FRAGMENT)
            return false;
        program = glCreateProgram();
        glAttachShader(program, VERTEX);
        glAttachShader(program, FRAGMENT);
        glLinkProgram(program);
        GLint ok = 0;
        glGetProgramiv(program, GL_LINK_STATUS, &ok);
        GLuint array = 0;
        glGenVertexArrays(1, &array);
        glBindVertexArray(array);
        printf("aq-demo: %s, %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
        return ok;
    }
};

struct SMonitor {
    SP<IOutput>                      output;
    std::vector<CHyprSignalListener> listeners;
    int                              frames = 0;
};

class CDemo {
  public:
    int  frameLimit = 0;
    bool verbose    = false;

    bool run() {
        SBackendOptions options;
        options.logFunction = [this](eBackendLogLevel level, std::string message) {
            // GBM also logs an error when it only falls back, as Mesa has no modifiers for Polaris.
            failed += level == AQ_LOG_ERROR && !message.starts_with("GBM: ");
            if (verbose ? level >= AQ_LOG_DEBUG : level >= AQ_LOG_ERROR)
                printf("aq-demo: [%d] %s\n", (int)level, message.c_str());
        };
        SBackendImplementationOptions saeos;
        saeos.backendType        = AQ_BACKEND_SAEOS;
        saeos.backendRequestMode = AQ_BACKEND_REQUEST_MANDATORY;
        backend                  = CBackend::create({saeos}, options);
        if (!backend)
            return false;

        listeners.emplace_back(backend->events.newOutput.listen([this](const SP<IOutput>& o) { addOutput(o); }));
        listeners.emplace_back(backend->events.newKeyboard.listen([this](const SP<IKeyboard>& k) { addKeyboard(k); }));
        listeners.emplace_back(backend->events.newPointer.listen([this](const SP<IPointer>& p) { addPointer(p); }));
        started = std::chrono::steady_clock::now();
        scene.keys.fill(-1);
        if (!backend->start())
            return false;
        if (backend->session)
            listeners.emplace_back(backend->session->events.changeActive.listen([this] {
                ++switches;
                retry = false;
                printf("aq-demo: %s after %d frames\n", backend->session->active ? "active" : "inactive", shown);
                fflush(stdout);
            }));

        loop();
        const auto SECONDS = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        printf("aq-demo: %d frames in %.1f s, %d failed, %d refused, %d dropped, %d zero-copy, %d late, %d with a fence (%d still drawing), longest gap %.1f ms, %d switches, %d "
               "wakeups\n",
               shown, SECONDS, failed, refused, dropped, zeroCopy, late, fenced, early, longestGap, switches, wakeups);
        fflush(stdout);

        monitors.clear();
        inputs.clear();
        listeners.clear();
        const bool GOOD = failed == 0 && refused == 0;
        keyboard.reset();
        pointer.reset();
        backend.reset();
        renderer.reset();
        return GOOD;
    }

  private:
    SP<CBackend>                           backend;
    std::unique_ptr<IRenderer>             renderer;
    std::vector<std::unique_ptr<SMonitor>> monitors;
    std::vector<CHyprSignalListener>       listeners, inputs;
    SP<IKeyboard>                          keyboard;
    SP<IPointer>                           pointer;
    SScene                                 scene;
    std::chrono::steady_clock::time_point  started;
    bool                                   quit = false, retry = false;
    int                                    shown = 0, failed = 0, refused = 0, zeroCopy = 0, dropped = 0, late = 0, fenced = 0, early = 0, switches = 0, wakeups = 0;
    double                                 longestGap = 0, lastPresent = 0;

    void                                   loop() {
        const auto          FDS = backend->getPollFDs();
        std::vector<pollfd> polls;
        for (auto const& f : FDS) {
            polls.push_back({.fd = f->fd, .events = POLLIN});
        }
        while (!quit) {
            if (poll(polls.data(), polls.size(), -1) < 0)
                break;
            ++wakeups;
            for (size_t i = 0; i < polls.size() && !quit; ++i) {
                if (polls[i].revents)
                    FDS[i]->onSignal();
            }
            std::erase_if(monitors, [](const auto& m) { return !m->output; });
        }
    }

    bool configure(SMonitor& m, const Vector2D& size) {
        auto& output = m.output;
        for (auto const& mode : output->modes) {
            if (size == Vector2D{} ? !mode->preferred : mode->pixelSize != size)
                continue;
            output->state->setEnabled(true);
            output->state->setMode(mode);
            output->state->setFormat(output->getRenderFormats().at(0).drmFormat);
            output->swapchain->reconfigure({.length = 2, .size = mode->pixelSize, .format = output->getRenderFormats().at(0).drmFormat, .scanout = true, .scanoutOutput = output});
            printf("aq-demo: %s is %dx%d\n", output->name.c_str(), (int)mode->pixelSize.x, (int)mode->pixelSize.y);
            fflush(stdout);
            scene.cursor = mode->pixelSize / 2;
            return true;
        }
        printf("aq-demo: no mode for %s\n", output->name.c_str());
        return false;
    }

    void addOutput(const SP<IOutput>& output) {
        if (!renderer) {
            if (backend->drmFD() >= 0)
                renderer = CGLRenderer::create(backend->drmFD());
            else
                renderer = std::make_unique<CCPURenderer>();
            if (!renderer) {
                puts("aq-demo: could not set up GLES");
                quit = true;
                ++failed;
                return;
            }
        }

        auto& m  = *monitors.emplace_back(std::make_unique<SMonitor>());
        m.output = output;
        m.listeners.emplace_back(output->events.frame.listen([this, &m] { frame(m); }));
        m.listeners.emplace_back(output->events.present.listen([this](const IOutput::SPresentEvent& e) { presented(e); }));
        m.listeners.emplace_back(output->events.state.listen([this, &m](const IOutput::SStateEvent& e) {
            if (configure(m, e.size))
                m.output->scheduleFrame();
        }));
        m.listeners.emplace_back(output->events.destroy.listen([&m] {
            // Aquamarine sends this again when the output is freed.
            if (!m.output)
                return;
            printf("aq-demo: %s is gone\n", m.output->name.c_str());
            fflush(stdout);
            const auto OUTPUT = std::exchange(m.output, nullptr);
        }));
        configure(m, {});
    }

    void frame(SMonitor& m) {
        refused += std::exchange(retry, false);
        scene.time        = std::chrono::duration<float>(std::chrono::steady_clock::now() - started).count();
        const auto BUFFER = m.output->swapchain->next(nullptr);
        if (!BUFFER || !renderer->draw(BUFFER, scene)) {
            ++failed;
            quit = true;
            return;
        }
        m.output->state->setBuffer(BUFFER);
        if (const int FENCE = renderer->fence(); FENCE >= 0 && m.output->supportsExplicit) {
            m.output->state->setExplicitInFence(FENCE);
            ++fenced;
            pollfd state = {.fd = FENCE, .events = POLLIN};
            early += poll(&state, 1, 0) == 0;
        }
        if (!m.output->commit()) {
            m.output->swapchain->rollback();
            // Another VT can take over before the seat tells. Then no frame follows.
            retry = true;
            m.output->scheduleFrame();
        }
    }

    void presented(const IOutput::SPresentEvent& e) {
        // The output can change while a frame is on its way.
        if (!e.presented) {
            ++dropped;
            return;
        }
        const double NOW = e.when->tv_sec * 1e3 + e.when->tv_nsec / 1e6;
        if (shown) {
            longestGap = std::max(longestGap, NOW - lastPresent);
            if (NOW - lastPresent > 25) { // missed a refresh at 60 Hz
                ++late;
                if (verbose)
                    printf("aq-demo: frame %d is late, gap %.1f ms\n", shown, NOW - lastPresent);
            }
        }
        lastPresent = NOW;
        zeroCopy += (e.flags & IOutput::AQ_OUTPUT_PRESENT_ZEROCOPY) != 0;
        if (++shown == 1)
            puts("aq-demo: first frame");
        if (shown % 300 == 0)
            printf("aq-demo: %d frames, longest gap %.1f ms\n", shown, longestGap);
        fflush(stdout);
        if (frameLimit && shown >= frameLimit)
            quit = true;
    }

    void addKeyboard(const SP<IKeyboard>& k) {
        keyboard = k;
        inputs.emplace_back(k->events.key.listen([this](const IKeyboard::SKeyEvent& e) {
            printf("aq-demo: key %u %s\n", e.key, e.pressed ? "down" : "up");
            fflush(stdout);
            if (!e.pressed)
                return;
            std::ranges::shift_right(scene.keys, 1);
            scene.keys[0] = std::fmod(e.key * 0.618034F, 1.0F);
            if (e.key == 1)
                quit = true;
        }));
    }

    void addPointer(const SP<IPointer>& p) {
        pointer = p;
        inputs.emplace_back(p->events.move.listen([this](const IPointer::SMoveEvent& e) {
            scene.cursor = scene.cursor + e.delta;
            if (!monitors.empty() && monitors.front()->output) {
                const auto SIZE = monitors.front()->output->swapchain->currentOptions().size;
                scene.cursor    = {std::clamp(scene.cursor.x, 0.0, SIZE.x), std::clamp(scene.cursor.y, 0.0, SIZE.y)};
            }
        }));
        inputs.emplace_back(p->events.button.listen([this](const IPointer::SButtonEvent& e) {
            scene.button = e.pressed;
            printf("aq-demo: button 0x%x %s at %d,%d\n", e.button, e.pressed ? "down" : "up", (int)scene.cursor.x, (int)scene.cursor.y);
            fflush(stdout);
        }));
    }
};

// Open files plus mappings, which must not grow with every round.
static size_t resources() {
    size_t count = 0;
    for ([[maybe_unused]] const auto& f : std::filesystem::directory_iterator("/proc/self/fd")) {
        ++count;
    }
    std::ifstream maps("/proc/self/maps");
    for (std::string line; std::getline(maps, line);) {
        ++count;
    }
    return count;
}

int main(int argc, char** argv) {
    int  frames = 0, rounds = 1;
    bool verbose = false;
    for (int i = 1; i < argc; ++i) {
        const std::string ARG = argv[i];
        if (ARG == "--frames" && i + 1 < argc)
            frames = atoi(argv[++i]);
        else if (ARG == "--rounds" && i + 1 < argc)
            rounds = atoi(argv[++i]);
        else if (ARG == "--verbose")
            verbose = true;
        else {
            fprintf(stderr, "usage: aq-demo [--frames N] [--rounds N] [--verbose]\n");
            return 2;
        }
    }

    size_t before = 0;
    for (int i = 0; i < rounds; ++i) {
        if (i == rounds / 2)
            before = resources();
        CDemo demo;
        demo.frameLimit = frames;
        demo.verbose    = verbose;
        if (!demo.run()) {
            puts("aq-demo: FAIL");
            return 1;
        }
    }
    if (rounds > 1) {
        const size_t AFTER = resources();
        printf("aq-demo: %zu files and mappings halfway, %zu at the end\n", before, AFTER);
        if (AFTER > before) {
            puts("aq-demo: FAIL");
            return 1;
        }
    }
    return 0;
}
