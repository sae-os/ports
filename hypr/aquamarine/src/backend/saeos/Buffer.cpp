#include <aquamarine/backend/Saeos.hpp>
#include <cerrno>
#include <cstring>
#include <format>
#include <saeos/display.h>
#include <sys/ioctl.h>
#include <sys/mman.h>

using namespace Aquamarine;
using namespace Hyprutils::Memory;
using namespace Hyprutils::Math;
#define SP CSharedPointer

void Aquamarine::CSaeosGPU::destroyHandle(uint32_t handle) {
    if (handle && ioctl(fd.get(), SAEOS_DISPLAY_DESTROY, &handle) < 0 && (errno == EACCES || errno == EBUSY))
        deferred.emplace_back(handle);
}

void Aquamarine::CSaeosGPU::destroyDeferred() {
    const auto HANDLES = std::exchange(deferred, {});
    for (const auto& h : HANDLES) {
        destroyHandle(h);
    }
}

Aquamarine::CSaeosBuffer::CSaeosBuffer(SP<CSaeosGPU> gpu_, uint32_t outputID_, uint32_t modeID_) : gpu(gpu_), outputID(outputID_), modeID(modeID_) {
    saeos_gpu_allocate allocate = {.output_id = outputID, .mode_id = modeID};
    const int          RESULT   = ioctl(gpu->fd.get(), SAEOS_GPU_ALLOCATE, &allocate);
    if (RESULT <= 0)
        return;
    handle = RESULT;

    // The request takes the handle in the first word.
    saeos_gpu_buffer info = {.output_id = handle};
    if (ioctl(gpu->fd.get(), SAEOS_GPU_BUFFER, &info) < 0)
        return;

    length          = (info.buf.size + 4095) & ~4095ULL;
    void* const PTR = mmap(nullptr, length, PROT_READ | PROT_WRITE, MAP_SHARED, gpu->fd.get(), info.buf.offset);
    if (PTR == MAP_FAILED)
        return;

    data             = (uint8_t*)PTR;
    size             = Vector2D{(double)info.buf.width, (double)info.buf.height};
    attrs.size       = size;
    attrs.format     = info.buf.format == SAEOS_FORMAT_RGBX8888 ? DRM_FORMAT_XBGR8888 : DRM_FORMAT_XRGB8888;
    attrs.modifier   = DRM_FORMAT_MOD_LINEAR;
    attrs.strides[0] = info.buf.stride;
}

Aquamarine::CSaeosBuffer::~CSaeosBuffer() {
    events.destroy.emit();
    if (data)
        munmap(data, length);
    gpu->destroyHandle(handle);
}

eBufferCapability Aquamarine::CSaeosBuffer::caps() {
    return BUFFER_CAPABILITY_DATAPTR;
}

eBufferType Aquamarine::CSaeosBuffer::type() {
    return BUFFER_TYPE_MISC;
}

void Aquamarine::CSaeosBuffer::update(const CRegion& damage) {
    ;
}

bool Aquamarine::CSaeosBuffer::isSynchronous() {
    return true;
}

bool Aquamarine::CSaeosBuffer::good() {
    return data;
}

SDMABUFAttrs Aquamarine::CSaeosBuffer::dmabuf() {
    return attrs;
}

std::tuple<uint8_t*, uint32_t, size_t> Aquamarine::CSaeosBuffer::beginDataPtr(uint32_t flags) {
    return {data, attrs.format, length};
}

void Aquamarine::CSaeosBuffer::endDataPtr() {
    ;
}

Aquamarine::CSaeosAllocator::CSaeosAllocator(CWeakPointer<CSaeosBackend> backend_) : backend(backend_) {
    ;
}

SP<IBuffer> Aquamarine::CSaeosAllocator::acquire(const SAllocatorBufferParams& params, SP<CSwapchain> swapchain) {
    if (!backend)
        return nullptr;

    for (auto const& o : backend->outputs) {
        if (o->swapchain != swapchain)
            continue;

        const auto MODE = o->modeFor(params.size);
        if (!MODE || (params.format != DRM_FORMAT_INVALID && params.format != o->cpuFormat)) {
            backend->backend->log(AQ_LOG_ERROR, std::format("saeos: {} cannot show a buffer of size {} and format 0x{:x}", o->name, params.size, params.format));
            return nullptr;
        }

        auto buffer = SP<CSaeosBuffer>(new CSaeosBuffer(backend->gpu, o->id, *MODE));
        if (buffer->good())
            return buffer;

        backend->backend->log(AQ_LOG_ERROR, std::format("saeos: could not allocate a buffer for {}: {}", o->name, strerror(errno)));
        return nullptr;
    }

    backend->backend->log(AQ_LOG_ERROR, "saeos: only an output's swapchain can have buffers");
    return nullptr;
}

SP<CBackend> Aquamarine::CSaeosAllocator::getBackend() {
    return backend ? backend->backend.lock() : nullptr;
}

int Aquamarine::CSaeosAllocator::drmFD() {
    return -1;
}

eAllocatorType Aquamarine::CSaeosAllocator::type() {
    return AQ_ALLOCATOR_TYPE_SAEOS;
}
