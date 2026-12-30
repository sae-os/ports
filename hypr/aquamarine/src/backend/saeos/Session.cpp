// CSession without libseat, udev and libinput. The backend owns the seat.
#include <aquamarine/backend/Saeos.hpp>

using namespace Aquamarine;
using namespace Hyprutils::Memory;
#define SP CSharedPointer

Aquamarine::CSessionDevice::~CSessionDevice() {
    ;
}

Aquamarine::CLibinputDevice::~CLibinputDevice() {
    ;
}

Aquamarine::CSession::~CSession() {
    events.destroy.emit();
}

SP<CSession> Aquamarine::CSession::attempt(SP<CBackend> backend_) {
    return nullptr;
}

std::vector<SP<SPollFD>> Aquamarine::CSession::pollFDs() {
    return {};
}

void Aquamarine::CSession::onReady() {
    ;
}

void Aquamarine::CSession::dispatchPendingEventsAsync() {
    if (!backend)
        return;

    for (auto const& i : backend->getImplementations()) {
        if (i->type() == AQ_BACKEND_SAEOS)
            i->dispatchEvents();
    }
}

void Aquamarine::CSession::dispatchUdevEvents() {
    ;
}

void Aquamarine::CSession::dispatchLibinputEvents() {
    ;
}

void Aquamarine::CSession::dispatchLibseatEvents() {
    ;
}

bool Aquamarine::CSession::switchVT(uint32_t vt) {
    if (!backend)
        return false;

    for (auto const& i : backend->getImplementations()) {
        if (i->type() == AQ_BACKEND_SAEOS)
            return ((CSaeosBackend*)i.get())->switchVT(vt);
    }

    return false;
}
