#include "QTCommunication/CommLink.h"

#include "AsioRuntime.h"

namespace comm {

void configureRuntime(const RuntimeOptions& options) {
    qtc::AsioRuntime::instance().configure(options);
}

void shutdownRuntime() noexcept {
    qtc::AsioRuntime::instance().shutdown();
}

const char* version() noexcept {
    return QTCOMMUNICATION_VERSION_STRING;
}

}
