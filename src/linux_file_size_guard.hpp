#pragma once

#include <cerrno>
#include <cstdint>
#include <pthread.h>
#include <signal.h>
#include <sys/resource.h>

namespace isle::detail {

inline int file_size_limit_error(std::uintmax_t end) noexcept {
    struct rlimit limit{};
    if (getrlimit(RLIMIT_FSIZE, &limit) != 0) return errno;
    return limit.rlim_cur < end ? EFBIG : 0;
}

// Linux sends SIGXFSZ to the writing thread as well as returning EFBIG.
// Block it only here, without changing the process disposition. Both callbacks
// return a native errno or zero. Include any buffered flush in write().
template<class PendingCheck, class Write>
int guard_file_size_write(const PendingCheck& pending_check, const Write& write) noexcept {
    sigset_t signals{}, previous{}, pending{};
    sigemptyset(&signals);
    sigaddset(&signals, SIGXFSZ);
    if (const int error = pthread_sigmask(SIG_BLOCK, &signals, &previous)) return error;
    int result;
    if (sigpending(&pending) != 0) {
        result = errno;
    } else if (sigismember(&pending, SIGXFSZ) == 1) {
        // A process-pending signal and a new thread-pending signal can coexist.
        // Avoid a known refusal without taking either of the caller's signals.
        result = pending_check();
        if (!result) result = write();
    } else {
        result = write();
        if (result == EFBIG) {
            // Filesystem EFBIG need not generate a signal; never wait for one.
            const timespec now{};
            while (sigtimedwait(&signals, nullptr, &now) < 0 && errno == EINTR) {}
        }
    }
    pthread_sigmask(SIG_SETMASK, &previous, nullptr);
    return result;
}

} // namespace isle::detail
