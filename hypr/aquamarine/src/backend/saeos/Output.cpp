#include <aquamarine/backend/Saeos.hpp>
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <format>
#include <saeos/display.h>
#include <sys/ioctl.h>

using namespace Aquamarine;
using namespace Hyprutils::Memory;
using namespace Hyprutils::Math;
#define SP CSharedPointer

// The kernel does not report a refresh rate, and VirtIO has none. This paces VirtIO.
static constexpr unsigned int REFRESH_MHZ = 60000;
static constexpr uint64_t     INTERVAL_NS = 1000000000000ULL / REFRESH_MHZ;
static constexpr uint64_t     SLACK_NS    = 2000000;

// From <linux/dma-buf.h>
struct SImportSyncFile {
    uint32_t flags;
    int32_t  fd;
};
static constexpr uint32_t      SYNC_WRITE       = 2;
static constexpr unsigned long IMPORT_SYNC_FILE = _IOW('b', 3, SImportSyncFile);

Aquamarine::CSaeosOutput::CSaeosOutput(const std::string& name_, CWeakPointer<CSaeosBackend> backend_, uint32_t id_) : backend(backend_), id(id_) {
    name        = name_;
    description = "SaeOS display " + name;

    frameReadyListener = sched.frameReady.listen([this]() { events.frame.emit(); });
    rescheduleListener = sched.rescheduleNeeded.listen([this]() { scheduleFrame(AQ_SCHEDULE_NEEDS_FRAME); });
}

Aquamarine::CSaeosOutput::~CSaeosOutput() {
    if (backend && backend->backend)
        backend->backend->removeIdleEvent(frameIdle);
}

bool Aquamarine::CSaeosOutput::commit() {
    return commitState(false);
}

bool Aquamarine::CSaeosOutput::test() {
    return commitState(true);
}

SP<IBackendImplementation> Aquamarine::CSaeosOutput::getBackend() {
    return backend.lock();
}

std::vector<SDRMFormat> Aquamarine::CSaeosOutput::getRenderFormats() {
    if (backend && backend->renderNode.isValid())
        return backend->getRenderFormats();
    return {SDRMFormat{.drmFormat = cpuFormat, .modifiers = {DRM_FORMAT_MOD_LINEAR}}};
}

bool Aquamarine::CSaeosOutput::pendingPageFlip() {
    return sched.frameInFlight();
}

bool Aquamarine::CSaeosOutput::pendingIdleFrame() {
    return sched.frameScheduled();
}

void Aquamarine::CSaeosOutput::loadModes(const Vector2D& hostSize_) {
    const int FD = backend->gpu->fd.get();
    hostSize     = hostSize_;

    // GPU_OUTPUT takes an index, but returns the ID that the other requests take.
    uint32_t count = 0, current = 0;
    for (uint32_t i = 0; i < backend->headCount; ++i) {
        saeos_gpu_output output = {.output_id = i};
        if (ioctl(FD, SAEOS_GPU_OUTPUT, &output) == 0 && output.output_id == id) {
            count   = output.info.mode_count;
            current = output.info.current_mode;
        }
    }

    // Consumers hold weak references to modes, so keep those that stay.
    const auto OLD = std::exchange(modes, {});
    modeIDs.clear();

    auto add = [&](uint32_t modeID, bool preferred) {
        saeos_gpu_mode mode = {.output_id = id, .mode = {.id = modeID}};
        if (ioctl(FD, SAEOS_GPU_MODE, &mode) < 0)
            return;

        const Vector2D SIZE = {(double)mode.mode.width, (double)mode.mode.height};
        if (cpuFormat == DRM_FORMAT_INVALID)
            cpuFormat = mode.mode.format == SAEOS_FORMAT_RGBX8888 ? DRM_FORMAT_XBGR8888 : DRM_FORMAT_XRGB8888;
        if (modeFor(SIZE))
            return;

        auto       entry = makeShared<SOutputMode>(SIZE, REFRESH_MHZ, preferred);
        const auto SAME  = std::ranges::find_if(OLD, [&SIZE](const auto& m) { return m->pixelSize == SIZE; });
        if (SAME != OLD.end()) {
            entry            = *SAME;
            entry->preferred = preferred;
        }
        modes.emplace_back(entry);
        modeIDs.emplace_back(SIZE, modeID);
    };

    const bool HOST = hostSize.x > 0 && hostSize.y > 0;
    for (uint32_t i = 0; i < count; ++i) {
        add(i, !HOST && i == current);
    }
    if (!HOST)
        return;

    // The host's size can be one of the fixed modes too.
    add(SAEOS_GPU_HOST_MODE, true);
    for (auto const& m : modes) {
        m->preferred = m->pixelSize == hostSize;
    }
}

void Aquamarine::CSaeosOutput::resize(const Vector2D& hostSize_) {
    backend->backend->log(AQ_LOG_DEBUG, std::format("saeos: {} resized from {} to {}", name, hostSize, hostSize_));
    loadModes(hostSize_);
    if (hostSize.x > 0 && hostSize.y > 0)
        events.state.emit(SStateEvent{.size = hostSize});
}

std::optional<uint32_t> Aquamarine::CSaeosOutput::modeFor(const Vector2D& size) {
    for (const auto& [modeSize, modeID] : modeIDs) {
        if (modeSize == size)
            return modeID;
    }
    return std::nullopt;
}

// Returns 0 if the display cannot show this buffer.
uint32_t Aquamarine::CSaeosOutput::handleFor(const SP<IBuffer>& buffer, uint32_t modeID) {
    if (const auto OWN = dynamic_cast<CSaeosBuffer*>(buffer.get()); OWN)
        return OWN->gpu == backend->gpu && OWN->outputID == id && OWN->modeID == modeID ? OWN->handle : 0;

    if (const auto IT = imports.find(buffer.get()); IT != imports.end()) {
        if (IT->second.modeID == modeID)
            return IT->second.handle;
        dropImport(buffer.get());
    }

    const auto ATTRS = buffer->dmabuf();
    if (!backend->renderNode.isValid() || !ATTRS.success || ATTRS.planes != 1)
        return 0;

    saeos_gpu_import_dmabuf request = {
        .output_id = id,
        .mode_id   = modeID,
        .dmabuf_fd = ATTRS.fds[0],
        .width     = (uint32_t)ATTRS.size.x,
        .height    = (uint32_t)ATTRS.size.y,
        .stride    = ATTRS.strides[0],
        .offset    = ATTRS.offsets[0],
        .format    = ATTRS.format,
        .modifier  = ATTRS.modifier,
    };

    int result = ioctl(backend->gpu->fd.get(), SAEOS_GPU_IMPORT_DMABUF, &request);
    if (result < 0 && errno == ENOSPC) {
        dropIdleImports();
        result = ioctl(backend->gpu->fd.get(), SAEOS_GPU_IMPORT_DMABUF, &request);
    }
    if (result < 0) {
        backend->backend->log(
            AQ_LOG_DEBUG, std::format("saeos: cannot scan out a buffer of size {}, format 0x{:x}, modifier 0x{:x}: {}", ATTRS.size, ATTRS.format, ATTRS.modifier, strerror(errno)));
        return 0;
    }

    imports[buffer.get()] = SImport{
        .modeID    = modeID,
        .handle    = request.handle,
        .destroyed = buffer->events.destroy.listen([this, ptr = buffer.get()]() { dropImport(ptr); }),
    };
    return request.handle;
}

void Aquamarine::CSaeosOutput::dropImport(IBuffer* buffer) {
    const auto IMPORT = imports.extract(buffer);
    if (!IMPORT.empty() && backend)
        backend->gpu->destroyHandle(IMPORT.mapped().handle);
}

// Clients' buffers can use up the kernel's handles.
void Aquamarine::CSaeosOutput::dropIdleImports() {
    std::erase_if(imports, [this](const auto& entry) {
        if (entry.first->backendPinCount() > 0)
            return false;
        backend->gpu->destroyHandle(entry.second.handle);
        return true;
    });
}

bool Aquamarine::CSaeosOutput::supported(const COutputState::SInternalState& STATE) {
    const uint32_t COMMITTED = STATE.committed;

    // Consumers also commit the defaults, which need no support.
    const char* missing = nullptr;
    if (STATE.adaptiveSync)
        missing = "adaptive sync";
    else if (STATE.presentationMode != AQ_OUTPUT_PRESENTATION_VSYNC)
        missing = "immediate presentation";
    else if (STATE.wideColorGamut)
        missing = "a wide color gamut";
    else if ((COMMITTED & COutputState::AQ_OUTPUT_STATE_HDR) && STATE.hdrMetadata.hdmi_metadata_type1.eotf != 0)
        missing = "HDR";
    else if (!STATE.gammaLut.empty() || !STATE.degammaLut.empty())
        missing = "gamma tables";
    else if (STATE.ctm.getMatrix() != Mat3x3::identity().getMatrix())
        missing = "a color matrix";
    else if (!supportsExplicit && (COMMITTED & COutputState::AQ_OUTPUT_STATE_EXPLICIT_IN_FENCE) && STATE.explicitInFence >= 0)
        missing = "explicit fences";
    else if (COMMITTED & COutputState::AQ_OUTPUT_STATE_EXPLICIT_OUT_FENCE)
        missing = "a fence for the end of a frame";

    if (missing)
        backend->backend->log(AQ_LOG_ERROR, std::format("saeos: {} does not support {}", name, missing));
    return !missing;
}

bool Aquamarine::CSaeosOutput::commitState(bool onlyTest) {
    if (!backend || !connected || !backend->active || backend->failed)
        return false;

    const auto     SNAPSHOT  = state->snapshot();
    const auto&    STATE     = SNAPSHOT.state();
    const uint32_t COMMITTED = STATE.committed;

    if (SNAPSHOT.error() || !supported(STATE))
        return false;

    if (!STATE.enabled) {
        if (!(COMMITTED & COutputState::AQ_OUTPUT_STATE_ENABLED) || !disable(onlyTest))
            return false;
    } else {
        const auto MODE    = STATE.mode ? STATE.mode.lock() : STATE.customMode;
        const auto MODE_ID = MODE ? modeFor(MODE->pixelSize) : std::nullopt;
        if (!MODE_ID) {
            backend->backend->log(AQ_LOG_ERROR, std::format("saeos: {} has no such mode", name));
            return false;
        }

        if (std::ranges::none_of(getRenderFormats(), [&STATE](const auto& f) { return f.drmFormat == STATE.drmFormat; })) {
            backend->backend->log(AQ_LOG_ERROR, std::format("saeos: {} does not support the format 0x{:x}", name, STATE.drmFormat));
            return false;
        }

        // Without a buffer, the mode applies to the next frame.
        if (COMMITTED & COutputState::AQ_OUTPUT_STATE_BUFFER) {
            if (!STATE.buffer || STATE.buffer->size != MODE->pixelSize) {
                backend->backend->log(AQ_LOG_ERROR, std::format("saeos: {} needs a buffer of size {}", name, MODE->pixelSize));
                return false;
            }

            if (!onlyTest && !SNAPSHOT.needsReconfig() && sched.frameInFlight()) {
                backend->backend->log(AQ_LOG_ERROR, std::format("saeos: {} still waits for the last frame", name));
                return false;
            }

            const SScanout FRAME = {.buffer = STATE.buffer, .modeID = *MODE_ID, .handle = handleFor(STATE.buffer, *MODE_ID)};
            if (!FRAME.handle)
                return false;

            // The kernel shows a buffer once all fences on it are done.
            if (!onlyTest && (COMMITTED & COutputState::AQ_OUTPUT_STATE_EXPLICIT_IN_FENCE) && STATE.explicitInFence >= 0) {
                SImportSyncFile request = {.flags = SYNC_WRITE, .fd = STATE.explicitInFence};
                if (ioctl(STATE.buffer->dmabuf().fds[0], IMPORT_SYNC_FILE, &request) < 0) {
                    backend->backend->log(AQ_LOG_ERROR, std::format("saeos: {} cannot wait for a fence: {}", name, strerror(errno)));
                    return false;
                }
            }

            if (const int ERROR = present(FRAME, onlyTest); ERROR) {
                // EACCES means that another VT took over, which the seat has yet to tell.
                backend->backend->log(ERROR == EACCES ? AQ_LOG_DEBUG : AQ_LOG_ERROR, std::format("saeos: {} did not accept a frame: {}", name, strerror(ERROR)));
                return false;
            }
        }

        if (!onlyTest)
            enabledState = true;
    }

    if (onlyTest)
        return true;

    events.commit.emit();
    state->consume(SNAPSHOT);
    needsFrame = false;
    return true;
}

// Returns 0 or an errno.
int Aquamarine::CSaeosOutput::present(const SScanout& frame, bool onlyTest) {
    const uint64_t COOKIE = onlyTest ? 0 : ++backend->nextCookie;
    // The kernel wants damage relative to this buffer's last upload, which consumers do not track.
    const saeos_gpu_submit_entry ENTRY = {.output_id = id, .mode_id = frame.modeID, .handle = frame.handle};
    if (const int ERROR = backend->submit(ENTRY, COOKIE, onlyTest); ERROR || onlyTest)
        return ERROR;

    frame.buffer->backendPin();
    backend->submissions[COOKIE] = {.output = self, .frame = frame};
    lastCookie                   = COOKIE;
    sched.onFrameSubmitted();
    return 0;
}

bool Aquamarine::CSaeosOutput::disable(bool onlyTest) {
    if (onlyTest || !enabledState)
        return true;

    if (front || sched.frameInFlight()) {
        const uint64_t               COOKIE = ++backend->nextCookie;
        const saeos_gpu_submit_entry ENTRY  = {.output_id = id, .flags = SAEOS_UPDATE_DISABLE};
        if (const int ERROR = backend->submit(ENTRY, COOKIE, false); ERROR) {
            backend->backend->log(AQ_LOG_ERROR, std::format("saeos: could not turn {} off: {}", name, strerror(ERROR)));
            return false;
        }
        backend->submissions[COOKIE] = {.output = self};
    }

    enabledState = false;
    lastCookie   = 0;
    frameDue.reset();
    sched.invalidate();
    return true;
}

void Aquamarine::CSaeosOutput::completed(uint64_t cookie, const SScanout& frame, uint32_t status, uint64_t when) {
    const auto  KEEP = self.lock();

    SP<IBuffer> retired = frame.buffer;
    if (status == 0) {
        retired = front ? front->buffer : nullptr;
        front   = frame.buffer ? std::optional{frame} : std::nullopt;
    } else // EAGAIN means that an output changed in the meantime
        backend->backend->log(status == EAGAIN ? AQ_LOG_DEBUG : AQ_LOG_ERROR, std::format("saeos: {} did not show a frame: {}", name, strerror(status)));

    if (retired)
        retired->backendUnpin();

    // A modeset can replace a frame that was still in flight.
    if (!frame.buffer || cookie != lastCookie)
        return;

    sched.onFrameComplete();

    {
        CFrameRunningGuard running(sched);
        uint32_t           flags = AQ_OUTPUT_PRESENT_HW_COMPLETION;
        if (backend->gpuDriver() == AQ_BACKEND_GPU_DRIVER_AMD) // a real display, which flips at vblank
            flags |= AQ_OUTPUT_PRESENT_VSYNC;
        if (!dynamic_cast<CSaeosBuffer*>(frame.buffer.get()))
            flags |= AQ_OUTPUT_PRESENT_ZEROCOPY;

        timespec presented = {.tv_sec = (time_t)(when / 1000000000), .tv_nsec = (long)(when % 1000000000)};
        events.present.emit(SPresentEvent{
            .presented = status == 0,
            .when      = &presented,
            .refresh   = (int)INTERVAL_NS,
            .flags     = flags,
        });
    }

    if (backend && backend->active)
        pace(when);
}

// VirtIO completes frames at once, so hold the next frame until it is due.
void Aquamarine::CSaeosOutput::pace(uint64_t when) {
    if (!enabledState || sched.frameScheduled() || sched.frameInFlight())
        return;

    const uint64_t DUE = lastFrame + INTERVAL_NS;
    if (when + SLACK_NS >= DUE) {
        lastFrame = when;
        emitFrame();
        return;
    }

    lastFrame = DUE;
    frameDue  = DUE;
    sched.setFrameScheduled(true);
    backend->updateTimer();
}

void Aquamarine::CSaeosOutput::emitFrame() {
    if (!connected || !enabledState || !backend->active || sched.frameScheduled() || sched.frameInFlight() || sched.frameRunning())
        return;

    const auto         KEEP = self.lock();
    CFrameRunningGuard running(sched);
    sched.frameReady.emit();
}

void Aquamarine::CSaeosOutput::scheduleFrame(const scheduleFrameReason reason) {
    needsFrame = true;

    // restore() asks for a frame when the seat is active again.
    if (!backend || !connected || !enabledState || !backend->active)
        return;

    if (sched.frameRunning()) {
        sched.requestReschedule();
        return;
    }

    if (!sched.canSchedule())
        return;

    sched.setFrameScheduled(true);

    if (!frameIdle)
        frameIdle = makeShared<std::function<void(void)>>([weak = self]() {
            const auto OUTPUT = weak.lock();
            if (!OUTPUT || OUTPUT->frameDue)
                return;
            OUTPUT->sched.setFrameScheduled(false);
            OUTPUT->emitFrame();
        });

    backend->backend->addIdleEvent(frameIdle);
}

// Another VT had the display.
void Aquamarine::CSaeosOutput::restore() {
    if (!connected || !enabledState || sched.frameInFlight())
        return;

    if (front && modeFor(front->buffer->size) == front->modeID && present(*front, false) == 0)
        return;

    scheduleFrame(AQ_SCHEDULE_NEEDS_FRAME);
}

void Aquamarine::CSaeosOutput::disconnect() {
    const auto KEEP = self.lock();
    connected       = false;
    frameDue.reset();
    sched.invalidate();

    if (const auto FRONT = std::exchange(front, std::nullopt); FRONT)
        FRONT->buffer->backendUnpin();

    // Without a backend, the display was given back with all of its handles.
    for (const auto& [buffer, import] : std::exchange(imports, {})) {
        if (backend)
            backend->gpu->destroyHandle(import.handle);
    }

    events.destroy.emit();
}
