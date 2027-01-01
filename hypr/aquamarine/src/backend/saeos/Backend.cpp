#include <aquamarine/backend/Saeos.hpp>
#include <aquamarine/allocator/GBM.hpp>
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <format>
#include <fcntl.h>
#include <poll.h>
#include <saeos/display.h>
#include <sys/epoll.h>
#include <sys/ioctl.h>
#include <sys/timerfd.h>
#include <unistd.h>
#include <xf86drm.h>

using namespace Aquamarine;
using namespace Hyprutils::Memory;
using namespace Hyprutils::Math;
using namespace Hyprutils::OS;
#define SP CSharedPointer

// A tablet: x and y from 0 to 65535, and the buttons.
static constexpr uint32_t SEAT_EVENT_POSITION = 6;

enum eSource : uint32_t {
    SOURCE_SEAT = 0,
    SOURCE_GPU,
    SOURCE_TIMER,
};

static constexpr unsigned long VT_ACTIVATE_REQUEST = 0x5606;
static constexpr int           ACTIVATION_TIMEOUT  = 1000; // ms

static uint64_t                monotonicNs() {
    timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec * 1000000000ULL + now.tv_nsec;
}

Aquamarine::CSaeosBackend::CSaeosBackend(SP<CBackend> backend_) : backend(backend_) {
    ;
}

Aquamarine::CSaeosBackend::~CSaeosBackend() {
    active = false;

    const auto OUTPUTS = std::exchange(outputs, {});
    for (auto const& o : OUTPUTS) {
        o->disconnect();
    }

    for (auto& [cookie, s] : std::exchange(submissions, {})) {
        if (s.frame.buffer)
            s.frame.buffer->backendUnpin();
    }

    // Buffers can keep the file open, so give the display back here.
    if (gpu)
        ioctl(gpu->fd.get(), SAEOS_DISPLAY_RELEASE, 0);
}

eBackendType Aquamarine::CSaeosBackend::type() {
    return AQ_BACKEND_SAEOS;
}

bool Aquamarine::CSaeosBackend::openSeat() {
    const char* const PATH = getenv("SAEOS_VT_TTY");
    tty                    = CFileDescriptor{open(PATH && *PATH ? PATH : "/dev/tty", O_RDWR | O_CLOEXEC | O_NOCTTY)};
    if (!tty.isValid()) {
        backend->log(AQ_LOG_ERROR, std::format("saeos: could not open the terminal: {}", strerror(errno)));
        return false;
    }

    seat = CFileDescriptor{ioctl(tty.get(), SAEOS_VT_ACQUIRE, 0)};
    if (!seat.isValid() || fcntl(seat.get(), F_SETFL, O_NONBLOCK) < 0) {
        backend->log(AQ_LOG_ERROR, std::format("saeos: could not acquire the seat: {}", strerror(errno)));
        return false;
    }

    return true;
}

// Opens a GPU if it can present frames.
SP<CSaeosGPU> Aquamarine::CSaeosBackend::probeGPU(CFileDescriptor fd, saeos_gpu_info& info) {
    if (!fd.isValid()) {
        backend->log(AQ_LOG_ERROR, std::format("saeos: could not open the GPU: {}", strerror(errno)));
        return nullptr;
    }

    info = {};
    if (ioctl(fd.get(), SAEOS_GPU_INFO, &info) < 0) {
        backend->log(AQ_LOG_ERROR, std::format("saeos: could not query the GPU: {}", strerror(errno)));
        return nullptr;
    }

    if (!(info.capabilities & SAEOS_CAP_MODESET) || !(info.capabilities & SAEOS_CAP_ASYNC) || (info.capabilities & SAEOS_CAP_FAILED)) {
        backend->log(AQ_LOG_ERROR, std::format("saeos: the GPU cannot present frames, capabilities 0x{:x}", info.capabilities));
        return nullptr;
    }

    auto result = makeShared<CSaeosGPU>();
    result->fd  = std::move(fd);
    return result;
}

bool Aquamarine::CSaeosBackend::openGPU() {
    saeos_gpu_info    info   = {};
    const char* const DEVICE = getenv("SAEOS_GPU_DEV");
    if (DEVICE && *DEVICE)
        gpu = probeGPU(CFileDescriptor{open(DEVICE, O_RDWR | O_CLOEXEC | O_NONBLOCK)}, info);
    else {
        if (!openSeat())
            return false;

        // Prefer a GPU that can render what it shows.
        for (uint32_t i = 0; i == 0 || !(info.capabilities & SAEOS_CAP_DMABUF); ++i) {
            CFileDescriptor fd{ioctl(seat.get(), SAEOS_VT_OPEN_GPU, (void*)(uintptr_t)i)};
            if (i > 0 && !fd.isValid())
                break; // there are no more

            saeos_gpu_info found = {};
            const auto     GPU   = probeGPU(std::move(fd), found);
            if (GPU && (!gpu || (found.capabilities & SAEOS_CAP_DMABUF))) {
                gpu  = GPU;
                info = found;
            }
        }
    }
    if (!gpu)
        return false;

    headCount = std::min<uint32_t>(info.output_count, SAEOS_GPU_MAX_OUTPUTS);
    if (info.capabilities & SAEOS_CAP_DMABUF)
        openRenderNode(info.pci);

    backend->log(AQ_LOG_DEBUG,
                 std::format("saeos: GPU {} with {} outputs, {}", std::string{info.name, std::min<size_t>(info.name_len, sizeof(info.name))}, headCount,
                             renderNode.isValid() ? "rendering on " + renderPath : "drawing on the CPU"));
    return true;
}

void Aquamarine::CSaeosBackend::openRenderNode(uint32_t pci) {
    for (int minor = 128; minor < 136; ++minor) {
        const auto      PATH = std::format("/dev/dri/renderD{}", minor);
        CFileDescriptor node{open(PATH.c_str(), O_RDWR | O_CLOEXEC)};
        drmDevicePtr    device = nullptr;
        if (!node.isValid() || drmGetDevice2(node.get(), 0, &device) || !device)
            continue;

        const bool MATCH =
            device->bustype == DRM_BUS_PCI && (((uint32_t)device->businfo.pci->bus << 16) | ((uint32_t)device->businfo.pci->dev << 8) | device->businfo.pci->func) == pci;
        drmFreeDevice(&device);

        if (MATCH) {
            renderNode = std::move(node);
            renderPath = PATH;
            if (const auto VERSION = drmGetVersion(renderNode.get()); VERSION) {
                renderDriver = std::string{VERSION->name, (size_t)VERSION->name_len};
                drmFreeVersion(VERSION);
            }
            return;
        }
    }

    backend->log(AQ_LOG_WARNING, "saeos: the GPU has no render node");
}

bool Aquamarine::CSaeosBackend::watch(int fd, uint32_t events, uint32_t source) {
    epoll_event event = {.events = events, .data = {.u32 = source}};
    if (epoll_ctl(epoll.get(), EPOLL_CTL_ADD, fd, &event) == 0)
        return true;

    backend->log(AQ_LOG_ERROR, std::format("saeos: could not watch fd {}: {}", fd, strerror(errno)));
    return false;
}

bool Aquamarine::CSaeosBackend::start() {
    if (!openGPU())
        return false;

    // One epoll file covers everything. It reports hotplugs, which are POLLPRI, and can drop a dead file.
    epoll = CFileDescriptor{epoll_create1(EPOLL_CLOEXEC)};
    timer = CFileDescriptor{timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK)};
    if (!watch(timer.get(), EPOLLIN, SOURCE_TIMER) || !watch(gpu->fd.get(), EPOLLIN | EPOLLPRI, SOURCE_GPU) || (seat.isValid() && !watch(seat.get(), EPOLLIN, SOURCE_SEAT)) ||
        !readTopology()) {
        epoll.reset();
        return false;
    }

    if (renderNode.isValid()) {
        // The allocator closes its file, so it needs its own.
        CFileDescriptor node{open(renderPath.c_str(), O_RDWR | O_CLOEXEC)};
        auto            gbm = node.isValid() ? CGBMAllocator::create(node.get(), backend) : nullptr;
        if (!gbm) {
            backend->log(AQ_LOG_ERROR, "saeos: could not create a GBM allocator");
            epoll.reset();
            return false;
        }
        node.take();
        allocator = gbm;
    } else
        allocator = SP<CSaeosAllocator>(new CSaeosAllocator(self));

    if (!seat.isValid()) {
        activate();
        return active;
    }

    backend->session           = makeShared<CSession>();
    backend->session->self     = backend->session;
    backend->session->backend  = backend;
    backend->session->seatName = "seat0";
    backend->session->active   = false;

    // The user may have left for another VT, which is not an error.
    pollfd waiting = {.fd = seat.get(), .events = POLLIN};
    if (poll(&waiting, 1, ACTIVATION_TIMEOUT) > 0)
        dispatchSeat(EPOLLIN);
    if (!active)
        backend->log(AQ_LOG_WARNING, "saeos: started on an inactive VT");
    return true;
}

std::vector<SP<SPollFD>> Aquamarine::CSaeosBackend::pollFDs() {
    if (!epoll.isValid())
        return {};
    return {makeShared<SPollFD>(epoll.get(), [this]() { dispatchEvents(); })};
}

int Aquamarine::CSaeosBackend::drmFD() {
    return renderNode.get();
}

int Aquamarine::CSaeosBackend::drmRenderNodeFD() {
    return renderNode.get();
}

uint32_t Aquamarine::CSaeosBackend::capabilities() {
    return AQ_BACKEND_CAPABILITY_POINTER;
}

void Aquamarine::CSaeosBackend::onReady() {
    ready    = true;
    keyboard = makeShared<CSaeosKeyboard>();
    pointer  = makeShared<CSaeosPointer>();

    applyTopology();
    // As with libinput, announce input devices only from the event loop.
    // Hyprland is not ready for them before.
    backend->addIdleEvent(makeShared<std::function<void(void)>>([weak = self]() {
        const auto SELF = weak.lock();
        if (!SELF)
            return;
        SELF->backend->events.newKeyboard.emit(SP<IKeyboard>(SELF->keyboard));
        SELF->backend->events.newPointer.emit(SP<IPointer>(SELF->pointer));
    }));
}

std::vector<SDRMFormat> Aquamarine::CSaeosBackend::getRenderFormats() {
    if (!renderNode.isValid())
        return {SDRMFormat{.drmFormat = outputs.empty() ? DRM_FORMAT_XRGB8888 : outputs.front()->cpuFormat, .modifiers = {DRM_FORMAT_MOD_LINEAR}}};

    return {SDRMFormat{.drmFormat = DRM_FORMAT_XRGB8888, .modifiers = {DRM_FORMAT_MOD_LINEAR}}, SDRMFormat{.drmFormat = DRM_FORMAT_ARGB8888, .modifiers = {DRM_FORMAT_MOD_LINEAR}}};
}

std::vector<SDRMFormat> Aquamarine::CSaeosBackend::getCursorFormats() {
    return {}; // no cursor plane
}

bool Aquamarine::CSaeosBackend::createOutput(const std::string& name) {
    return false;
}

SP<IAllocator> Aquamarine::CSaeosBackend::preferredAllocator() {
    return allocator;
}

std::vector<SP<IAllocator>> Aquamarine::CSaeosBackend::getAllocators() {
    return {allocator};
}

CWeakPointer<IBackendImplementation> Aquamarine::CSaeosBackend::getPrimary() {
    return {};
}

eBackendGPUDriver Aquamarine::CSaeosBackend::gpuDriver() {
    return renderDriver == "amdgpu" ? AQ_BACKEND_GPU_DRIVER_AMD : AQ_BACKEND_GPU_DRIVER_UNKNOWN;
}

bool Aquamarine::CSaeosBackend::switchVT(uint32_t vt) {
    return tty.isValid() && ioctl(tty.get(), VT_ACTIVATE_REQUEST, (void*)(uintptr_t)vt) == 0;
}

bool Aquamarine::CSaeosBackend::dispatchEvents() {
    // An event can end in the destruction of this backend.
    const auto                 KEEP = self.lock();
    std::array<epoll_event, 4> ready_;
    const int                  COUNT = epoll_wait(epoll.get(), ready_.data(), ready_.size(), 0);
    if (COUNT < 0 && errno != EINTR) {
        backend->log(AQ_LOG_ERROR, std::format("saeos: epoll_wait failed: {}", strerror(errno)));
        return false;
    }

    for (int i = 0; i < COUNT; ++i) {
        switch (ready_[i].data.u32) {
            case SOURCE_SEAT: dispatchSeat(ready_[i].events); break;
            case SOURCE_GPU: dispatchGPU(ready_[i].events); break;
            case SOURCE_TIMER: dispatchTimer(); break;
            default: break;
        }
    }
    return true;
}

void Aquamarine::CSaeosBackend::dispatchSeat(uint32_t events) {
    saeos_seat_event event;
    while (read(seat.get(), &event, sizeof(event)) == sizeof(event)) {
        switch (event.kind) {
            case SAEOS_SEAT_EVENT_ACTIVATE:
                resetInput(event.timestamp_ns);
                activate();
                break;
            case SAEOS_SEAT_EVENT_DEACTIVATE:
                resetInput(event.timestamp_ns);
                deactivate();
                break;
            case SAEOS_SEAT_EVENT_KEY: handleKey(event.timestamp_ns, event.a, event.b); break;
            case SAEOS_SEAT_EVENT_POINTER: handlePointer(event.timestamp_ns, (int32_t)event.a, (int32_t)event.b, event.c); break;
            case SEAT_EVENT_POSITION: handlePosition(event.timestamp_ns, event.a, event.b, event.c); break;
            case SAEOS_SEAT_EVENT_RESET: resetInput(event.timestamp_ns); break;
            default: break;
        }
    }

    if (!(events & (EPOLLHUP | EPOLLERR)))
        return;

    // The job lost the foreground, and the seat never comes back.
    backend->log(AQ_LOG_CRITICAL, "saeos: the seat was revoked");
    epoll_ctl(epoll.get(), EPOLL_CTL_DEL, seat.get(), nullptr);
    resetInput(monotonicNs());
    deactivate();
}

void Aquamarine::CSaeosBackend::activate() {
    uint32_t mask = 0;
    for (auto const& h : heads) {
        mask |= 1U << h.id;
    }

    if (ioctl(gpu->fd.get(), SAEOS_GPU_CLAIM, &mask) < 0) {
        backend->log(AQ_LOG_ERROR, std::format("saeos: could not claim the outputs: {}", strerror(errno)));
        return;
    }

    active = true;
    gpu->destroyDeferred();
    readTopology();
    drainResults();
    if (backend->session) {
        backend->session->active = true;
        backend->session->events.changeActive.emit();
    }
    applyTopology();

    const auto OUTPUTS = outputs;
    for (auto const& o : OUTPUTS) {
        o->restore();
    }
}

void Aquamarine::CSaeosBackend::deactivate() {
    if (!active)
        return;

    active = false;
    for (auto const& o : outputs) {
        if (o->frameDue)
            o->sched.setFrameScheduled(false);
        o->frameDue.reset();
    }
    updateTimer();

    if (backend->session) {
        backend->session->active = false;
        backend->session->events.changeActive.emit();
    }
}

void Aquamarine::CSaeosBackend::dispatchGPU(uint32_t events) {
    drainResults();

    if (events & (EPOLLERR | EPOLLHUP)) {
        backend->log(AQ_LOG_CRITICAL, "saeos: the GPU failed");
        epoll_ctl(epoll.get(), EPOLL_CTL_DEL, gpu->fd.get(), nullptr);
        failed = true;
        applyTopology();
        return;
    }

    if ((events & EPOLLPRI) && readTopology())
        applyTopology();
}

void Aquamarine::CSaeosBackend::drainResults() {
    saeos_gpu_result result;
    while (ioctl(gpu->fd.get(), SAEOS_GPU_RESULT, &result) == 0) {
        const auto IT = submissions.find(result.cookie);
        if (IT == submissions.end())
            continue;

        const auto SUBMISSION = IT->second;
        submissions.erase(IT);

        if (SUBMISSION.output)
            SUBMISSION.output->completed(result.cookie, SUBMISSION.frame, result.status, result.completion_ns);
        else if (SUBMISSION.frame.buffer)
            SUBMISSION.frame.buffer->backendUnpin();
    }

    if (active)
        gpu->destroyDeferred();
}

void Aquamarine::CSaeosBackend::dispatchTimer() {
    uint64_t expirations;
    read(timer.get(), &expirations, sizeof(expirations));

    const auto OUTPUTS = outputs;
    const auto NOW     = monotonicNs();
    for (auto const& o : OUTPUTS) {
        if (!o->frameDue || *o->frameDue > NOW)
            continue;

        o->frameDue.reset();
        o->sched.setFrameScheduled(false);
        o->emitFrame();
    }

    updateTimer();
}

void Aquamarine::CSaeosBackend::updateTimer() {
    uint64_t due = 0; // disarmed
    for (auto const& o : outputs) {
        if (o->frameDue && (!due || *o->frameDue < due))
            due = *o->frameDue;
    }

    const itimerspec TIME = {.it_value = {.tv_sec = (time_t)(due / 1000000000), .tv_nsec = (long)(due % 1000000000)}};
    if (timerfd_settime(timer.get(), TFD_TIMER_ABSTIME, &TIME, nullptr) < 0)
        backend->log(AQ_LOG_ERROR, std::format("saeos: could not set the frame timer: {}", strerror(errno)));
}

// This also tells the kernel that the change was seen, so applyTopology() must follow.
bool Aquamarine::CSaeosBackend::readTopology() {
    saeos_gpu_topology topology = {};
    if (ioctl(gpu->fd.get(), SAEOS_GPU_TOPOLOGY, &topology) < 0) {
        backend->log(AQ_LOG_ERROR, std::format("saeos: could not read the topology: {}", strerror(errno)));
        return false;
    }

    generation = topology.generation;
    heads.clear();
    for (uint32_t i = 0; i < headCount; ++i) {
        const auto& ENTRY = topology.entries[i];
        heads.emplace_back(SHead{
            .id        = ENTRY.output_id,
            .connected = (ENTRY.flags & SAEOS_OUTPUT_CONNECTED) != 0,
            .size      = {(double)ENTRY.preferred_width, (double)ENTRY.preferred_height},
        });
    }
    return true;
}

void Aquamarine::CSaeosBackend::applyTopology() {
    // While inactive, commits fail. The next activation gets here again.
    if (!ready || (!active && !failed && !outputs.empty()))
        return;

    const auto HEADS = heads;
    for (auto const& h : HEADS) {
        const auto IT        = std::ranges::find_if(outputs, [&h](const auto& o) { return o->id == h.id; });
        const bool CONNECTED = h.connected && !failed;

        if (IT == outputs.end()) {
            if (CONNECTED)
                connect(h);
            continue;
        }

        const auto OUTPUT = *IT;
        if (!CONNECTED) {
            backend->log(AQ_LOG_DEBUG, std::format("saeos: {} disconnected", OUTPUT->name));
            outputs.erase(IT);
            OUTPUT->disconnect();
        } else if (OUTPUT->hostSize != h.size)
            OUTPUT->resize(h.size);
    }
}

void Aquamarine::CSaeosBackend::connect(const SHead& head) {
    auto output  = SP<CSaeosOutput>(new CSaeosOutput(std::format("SAEOS-{}", head.id + 1), self, head.id));
    output->self = output;
    output->loadModes(head.size);
    if (output->modes.empty()) {
        backend->log(AQ_LOG_ERROR, std::format("saeos: {} has no modes", output->name));
        return;
    }

    backend->log(AQ_LOG_DEBUG, std::format("saeos: {} connected with {} modes, preferred size {}", output->name, output->modes.size(), head.size));
    uint64_t timelines       = 0;
    output->supportsExplicit = renderNode.isValid() && drmGetCap(renderNode.get(), DRM_CAP_SYNCOBJ_TIMELINE, &timelines) == 0 && timelines;
    outputs.emplace_back(output);
    output->swapchain = CSwapchain::create(allocator, self.lock());
    output->swapchain->reconfigure(SSwapchainOptions{.length = 0, .scanout = true, .scanoutOutput = output});
    output->needsFrame = true;
    backend->events.newOutput.emit(SP<IOutput>(output));
    output->scheduleFrame(IOutput::AQ_SCHEDULE_NEW_CONNECTOR);
}

// Returns 0 or an errno.
int Aquamarine::CSaeosBackend::submit(const saeos_gpu_submit_entry& entry, uint64_t cookie, bool onlyTest) {
    saeos_gpu_submit request = {.flags = onlyTest ? SAEOS_COMMIT_TEST_ONLY : 0, .count = 1, .cookie = cookie, .generation = generation, .entries = {entry}};
    if (ioctl(gpu->fd.get(), SAEOS_GPU_SUBMIT, &request) == 0)
        return 0;
    if (errno != EAGAIN)
        return errno;

    // An output changed. This is inside the consumer's commit, so tell it later.
    if (!readTopology())
        return EIO;
    if (request.generation == generation)
        return EAGAIN;

    if (!topologyIdle)
        topologyIdle = makeShared<std::function<void(void)>>([weak = self]() {
            if (weak)
                weak->applyTopology();
        });
    backend->removeIdleEvent(topologyIdle);
    backend->addIdleEvent(topologyIdle);

    request.generation = generation;
    return ioctl(gpu->fd.get(), SAEOS_GPU_SUBMIT, &request) == 0 ? 0 : errno;
}
