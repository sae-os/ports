#pragma once

#include "./Backend.hpp"
#include "./FrameScheduler.hpp"
#include "../allocator/Swapchain.hpp"
#include "../input/Input.hpp"
#include "../output/Output.hpp"
#include <chrono>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>
#include <hyprutils/memory/WeakPtr.hpp>
#include <hyprutils/os/FileDescriptor.hpp>

struct saeos_gpu_info;
struct saeos_gpu_submit_entry;

namespace Aquamarine {
    class CSaeosAllocator;
    class CSaeosBackend;
    class CSaeosOutput;

    // The display file and its buffer handles. Buffers can outlive the backend, so they share it.
    class CSaeosGPU {
      public:
        Hyprutils::OS::CFileDescriptor fd;

        // The kernel refuses this for a buffer on screen, and while another VT is active.
        // Such handles wait for destroyDeferred().
        void destroyHandle(uint32_t handle);
        void destroyDeferred();

      private:
        std::vector<uint32_t> deferred;
    };

    // A buffer the CPU draws into and the display scans out.
    class CSaeosBuffer : public IBuffer {
      public:
        virtual ~CSaeosBuffer();

        virtual eBufferCapability                      caps();
        virtual eBufferType                            type();
        virtual void                                   update(const Hyprutils::Math::CRegion& damage);
        virtual bool                                   isSynchronous();
        virtual bool                                   good();
        virtual SDMABUFAttrs                           dmabuf(); // success is false, but the format and stride are valid
        virtual std::tuple<uint8_t*, uint32_t, size_t> beginDataPtr(uint32_t flags);
        virtual void                                   endDataPtr();

      private:
        CSaeosBuffer(Hyprutils::Memory::CSharedPointer<CSaeosGPU> gpu_, uint32_t outputID_, uint32_t modeID_);

        Hyprutils::Memory::CSharedPointer<CSaeosGPU> gpu;
        uint32_t                                     outputID = 0, modeID = 0, handle = 0;
        uint8_t*                                     data   = nullptr;
        size_t                                       length = 0;
        SDMABUFAttrs                                 attrs{.success = false};

        friend class CSaeosAllocator;
        friend class CSaeosOutput;
    };

    class CSaeosAllocator : public IAllocator {
      public:
        // The kernel allocates for one mode of one output, so the swapchain must belong to an output.
        virtual Hyprutils::Memory::CSharedPointer<IBuffer>  acquire(const SAllocatorBufferParams& params, Hyprutils::Memory::CSharedPointer<CSwapchain> swapchain);
        virtual Hyprutils::Memory::CSharedPointer<CBackend> getBackend();
        virtual int                                         drmFD();
        virtual eAllocatorType                              type();

      private:
        CSaeosAllocator(Hyprutils::Memory::CWeakPointer<CSaeosBackend> backend_);

        Hyprutils::Memory::CWeakPointer<CSaeosBackend> backend;

        friend class CSaeosBackend;
    };

    class CSaeosKeyboard : public IKeyboard {
      public:
        virtual const std::string& getName();

      private:
        std::set<uint32_t> pressed;

        friend class CSaeosBackend;
    };

    class CSaeosPointer : public IPointer {
      public:
        virtual const std::string& getName();

      private:
        uint32_t buttons = 0;

        friend class CSaeosBackend;
    };

    class CSaeosOutput : public IOutput {
      public:
        virtual ~CSaeosOutput();
        virtual bool                                                      commit();
        virtual bool                                                      test();
        virtual Hyprutils::Memory::CSharedPointer<IBackendImplementation> getBackend();
        virtual void                                                      scheduleFrame(const scheduleFrameReason reason = AQ_SCHEDULE_UNKNOWN);
        virtual std::vector<SDRMFormat>                                   getRenderFormats();
        virtual bool                                                      pendingPageFlip();
        virtual bool                                                      pendingIdleFrame();

        Hyprutils::Memory::CWeakPointer<CSaeosOutput>                     self;

      private:
        CSaeosOutput(const std::string& name_, Hyprutils::Memory::CWeakPointer<CSaeosBackend> backend_, uint32_t id_);

        // What the kernel needs to show a buffer.
        struct SScanout {
            Hyprutils::Memory::CSharedPointer<IBuffer> buffer;
            uint32_t                                   modeID = 0, handle = 0;
        };

        struct SImport {
            uint32_t                               modeID = 0, handle = 0;
            Hyprutils::Signal::CHyprSignalListener destroyed;
        };

        bool                                                         commitState(bool onlyTest);
        bool                                                         supported(const COutputState::SInternalState& STATE);
        int                                                          present(const SScanout& frame, bool onlyTest);
        bool                                                         disable(bool onlyTest);
        std::optional<uint32_t>                                      modeFor(const Hyprutils::Math::Vector2D& size);
        uint32_t                                                     handleFor(const Hyprutils::Memory::CSharedPointer<IBuffer>& buffer, uint32_t modeID);
        void                                                         dropImport(IBuffer* buffer);
        void                                                         dropIdleImports();

        void                                                         loadModes(const Hyprutils::Math::Vector2D& hostSize_);
        void                                                         resize(const Hyprutils::Math::Vector2D& hostSize_);
        void                                                         restore();
        void                                                         disconnect();
        void                                                         completed(uint64_t cookie, const SScanout& frame, uint32_t status, uint64_t when);
        void                                                         pace(uint64_t when);
        void                                                         emitFrame();

        Hyprutils::Memory::CWeakPointer<CSaeosBackend>               backend;
        uint32_t                                                     id        = 0;
        uint32_t                                                     cpuFormat = 0;
        bool                                                         connected = true, enabledState = true;

        Hyprutils::Math::Vector2D                                    hostSize;
        std::vector<std::pair<Hyprutils::Math::Vector2D, uint32_t>>  modeIDs;

        std::unordered_map<IBuffer*, SImport>                        imports;
        std::optional<SScanout>                                      front;
        uint64_t                                                     lastCookie = 0;

        CFrameScheduler                                              sched;
        Hyprutils::Signal::CHyprSignalListener                       frameReadyListener, rescheduleListener;
        Hyprutils::Memory::CSharedPointer<std::function<void(void)>> frameIdle;
        uint64_t                                                     lastFrame = 0;
        std::optional<uint64_t>                                      frameDue;

        friend class CSaeosAllocator;
        friend class CSaeosBackend;
    };

    class CSaeosBackend : public IBackendImplementation {
      public:
        virtual ~CSaeosBackend();
        virtual eBackendType                                               type();
        virtual bool                                                       start();
        virtual std::vector<Hyprutils::Memory::CSharedPointer<SPollFD>>    pollFDs();
        virtual int                                                        drmFD();
        virtual int                                                        drmRenderNodeFD();
        virtual bool                                                       dispatchEvents();
        virtual uint32_t                                                   capabilities();
        virtual void                                                       onReady();
        virtual std::vector<SDRMFormat>                                    getRenderFormats();
        virtual std::vector<SDRMFormat>                                    getCursorFormats();
        virtual bool                                                       createOutput(const std::string& name = "");
        virtual Hyprutils::Memory::CSharedPointer<IAllocator>              preferredAllocator();
        virtual std::vector<Hyprutils::Memory::CSharedPointer<IAllocator>> getAllocators();
        virtual Hyprutils::Memory::CWeakPointer<IBackendImplementation>    getPrimary();
        virtual eBackendGPUDriver                                          gpuDriver();

        bool                                                               switchVT(uint32_t vt);

        Hyprutils::Memory::CWeakPointer<CSaeosBackend>                     self;

      private:
        CSaeosBackend(Hyprutils::Memory::CSharedPointer<CBackend> backend_);

        struct SHead {
            uint32_t                  id        = 0;
            bool                      connected = false;
            Hyprutils::Math::Vector2D size;
        };

        struct SSubmission {
            Hyprutils::Memory::CWeakPointer<CSaeosOutput> output;
            CSaeosOutput::SScanout                        frame; // no buffer if this turned the output off
        };

        bool                                                         openSeat();
        Hyprutils::Memory::CSharedPointer<CSaeosGPU> probeGPU(Hyprutils::OS::CFileDescriptor fd, saeos_gpu_info& info);
        bool                                                         openGPU();
        void                                                         openRenderNode(uint32_t pci);
        bool                                                         watch(int fd, uint32_t events, uint32_t source);

        void                                                         dispatchSeat(uint32_t events);
        void                                                         dispatchGPU(uint32_t events);
        void                                                         dispatchTimer();
        void                                                         updateTimer();
        void                                                         drainResults();

        void                                                         activate();
        void                                                         deactivate();
        void                                                         handleKey(uint64_t when, uint32_t scancode, bool pressed);
        void                                                         handlePointer(uint64_t when, int32_t dx, int32_t dy, uint32_t buttons);
        void                                                         handlePosition(uint64_t when, uint32_t x, uint32_t y, uint32_t buttons);
        void                                                         resetInput(uint64_t when);

        bool                                                         readTopology();
        void                                                         applyTopology();
        void                                                         connect(const SHead& head);
        int                                                          submit(const saeos_gpu_submit_entry& entry, uint64_t cookie, bool onlyTest);

        Hyprutils::Memory::CWeakPointer<CBackend>                    backend;
        Hyprutils::Memory::CSharedPointer<CSaeosGPU>                 gpu;
        Hyprutils::OS::CFileDescriptor                               tty, seat, renderNode, epoll, timer;
        std::string                                                  renderPath, renderDriver;
        Hyprutils::Memory::CSharedPointer<IAllocator>                allocator;

        bool                                                         active = false, ready = false, failed = false;
        uint32_t                                                     headCount  = 0;
        uint64_t                                                     generation = 0, nextCookie = 0;
        std::vector<SHead>                                           heads;
        std::vector<Hyprutils::Memory::CSharedPointer<CSaeosOutput>> outputs;
        std::unordered_map<uint64_t, SSubmission>                    submissions;
        Hyprutils::Memory::CSharedPointer<std::function<void(void)>> topologyIdle;

        Hyprutils::Memory::CSharedPointer<CSaeosKeyboard>            keyboard;
        Hyprutils::Memory::CSharedPointer<CSaeosPointer>             pointer;

        friend class CBackend;
        friend class CSaeosAllocator;
        friend class CSaeosOutput;
    };
};
