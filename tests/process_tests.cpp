#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#if defined(_MSC_VER) && defined(_M_X64) && !defined(_M_ARM64EC)
#define ISLE_TEST_WIN_X64 1
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0602 // GetCurrentThreadStackLimits
#endif
#endif

#include "35mmisle/process.hpp"

#include <array>
#include <atomic>
#include <cfenv>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <thread>

#if defined(__linux__) && defined(__GLIBC__) && defined(__x86_64__) && !defined(__ILP32__) && \
    (defined(__GNUC__) || defined(__clang__))
#define ISLE_TEST_LINUX_X64 1
#include <cerrno>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/uio.h>
#include <unistd.h>
#endif

#if defined(ISLE_TEST_WIN_X64) && _WIN32_WINNT >= 0x0602
#define ISLE_TEST_WIN_STACK 1
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <string>
#include <string_view>
#endif

#if defined(ISLE_TEST_LINUX_X64) || defined(ISLE_TEST_WIN_X64)
#define ISLE_TEST_X64_FP 1
#include <xmmintrin.h>
#endif

#if defined(_MSC_VER)
#pragma fenv_access(on)
#elif defined(__clang__) && defined(ISLE_TEST_LINUX_X64)
#pragma STDC FENV_ACCESS ON
#endif

namespace {

using State = isle::Process::State;
int failures = 0;

void check(bool condition, const char* description) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << description << '\n';
    }
}

struct Lifetime {
    int& live;
    int& destroyed;
    Lifetime(int& live_count, int& destroyed_count) : live(live_count), destroyed(destroyed_count) {
        ++live;
    }
    ~Lifetime() { --live; ++destroyed; }
};

struct ThreadExit {
    std::atomic<int>& exits;
    ~ThreadExit() { exits.fetch_add(1, std::memory_order_relaxed); }
};

void entry_zero_and_return() {
    const auto owner = std::this_thread::get_id();
    int calls = 0;
    int step = 0;
    isle::Process process([&](isle::Yield& yield) {
        check(std::this_thread::get_id() != owner, "callback executes on its native worker");
        ++calls;
        step = 1;
        yield.wait(0);
        step = 2;
    });
    check(process.state() == State::ready && calls == 0, "construction parks without invoking callback");
    check(process.resume() == State::completed, "normal callback return completes first resume");
    check(step == 2 && calls == 1, "zero wait never returns control to owner");
    check(process.resume() == State::completed && calls == 1, "completed process never restarts");
    check(process.cancel() == State::completed, "cancelling a completed process preserves completion");

    bool rejected = false;
    try {
        isle::Process empty(isle::Process::Callback{});
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    check(rejected, "missing callback fails construction explicitly");
}

struct StackObservation {
    std::thread::id thread{};
    std::uintptr_t sp = 0;
    std::uintptr_t low = 0;
    std::uintptr_t high = 0;
    std::uintptr_t extent_low = 0;
    const char* guard = "unavailable";
    std::size_t guard_bytes = 0;
#if defined(ISLE_TEST_LINUX_X64)
    std::size_t pthread_guard_bytes = 0;
#elif defined(ISLE_TEST_WIN_STACK)
    std::size_t active_rw_bytes = 0;
#endif

    bool contains_sp() const { return low < sp && sp < high; }
};

#if defined(ISLE_TEST_LINUX_X64)
ssize_t read_own_stack_byte(std::uintptr_t address) {
    char scratch = 0;
    const iovec destination{&scratch, 1};
    const iovec source{reinterpret_cast<void*>(address), 1};
    return process_vm_readv(getpid(), &destination, 1, &source, 1, 0);
}

void observe_pthread_guard(StackObservation& stack) {
    const auto size = stack.pthread_guard_bytes;
    if (size == 0) {
        // In particular, the initial thread doesn't report a pthread guard.
        stack.guard = "not-reported-by-pthread";
        return;
    }
    const long page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0) {
        stack.guard = "page-size-unavailable";
        return;
    }
    const auto page = static_cast<std::size_t>(page_size);
    if (stack.low < size || stack.low % page != 0 || size % page != 0 || size / page > 64) {
        stack.guard = "outside-probe-bounds";
        return;
    }

    // glibc's downward-growing pthread extent excludes its guard. Validate
    // the readable side, then distinguish mapped-but-unreadable guard pages
    // from holes without dereferencing them or reading a process map.
    if (read_own_stack_byte(stack.low) != 1) {
        stack.guard = "read-control-unavailable";
        return;
    }
    for (auto address = stack.low - size; address < stack.low; address += page) {
        unsigned char residency = 0;
        if (mincore(reinterpret_cast<void*>(address), page, &residency) != 0) {
            stack.guard = "mapping-unconfirmed";
            return;
        }
        const auto result = read_own_stack_byte(address);
        if (result == 1) {
            stack.guard = "readable";
            check(false, "a mapped page attributed to the pthread guard is not readable");
            return;
        }
        if (result != -1 || errno != EFAULT) {
            stack.guard = "protection-unconfirmed";
            return;
        }
        stack.guard_bytes += page;
    }
    stack.guard = "mapped-unreadable";
}
#endif

StackObservation observe_stack() {
    StackObservation stack;
    stack.thread = std::this_thread::get_id();
#if defined(ISLE_TEST_LINUX_X64)
    // Read the register, not a local that ASan may place on its fake stack.
    __asm__ volatile("mov %%rsp, %0" : "=r"(stack.sp));
    pthread_attr_t attributes{};
    if (pthread_getattr_np(pthread_self(), &attributes) != 0) {
        return stack;
    }
    void* low = nullptr;
    std::size_t size = 0;
    const int bounds = pthread_attr_getstack(&attributes, &low, &size);
    const int guard = pthread_attr_getguardsize(&attributes, &stack.pthread_guard_bytes);
    pthread_attr_destroy(&attributes);
    if (bounds == 0) {
        stack.low = stack.extent_low = reinterpret_cast<std::uintptr_t>(low);
        stack.high = stack.low + size;
        if (stack.contains_sp() && guard == 0) {
            observe_pthread_guard(stack);
        }
    }
#elif defined(ISLE_TEST_WIN_STACK)
    CONTEXT context{};
    RtlCaptureContext(&context); // RSP of this caller, after the call returns.
    stack.sp = context.Rsp;
    GetCurrentThreadStackLimits(&stack.low, &stack.high);
    MEMORY_BASIC_INFORMATION region{};
    if (!stack.contains_sp() || VirtualQuery(reinterpret_cast<void*>(stack.sp), &region, sizeof(region)) == 0) {
        return stack;
    }

    // Query forward from the reservation base, not from RSP (where the
    // query could describe only the suffix of the current region).
    const void* const allocation = region.AllocationBase;
    stack.extent_low = reinterpret_cast<std::uintptr_t>(allocation);
    std::size_t preceding_guard = 0;
    auto address = stack.extent_low;
    for (int regions = 0; regions < 64 && address <= stack.sp; ++regions) {
        if (VirtualQuery(reinterpret_cast<void*>(address), &region, sizeof(region)) == 0 ||
            region.AllocationBase != allocation || region.RegionSize == 0) {
            break;
        }
        const auto end = address + region.RegionSize;
        if (stack.sp < end) {
            if (region.State == MEM_COMMIT && (region.Protect & PAGE_GUARD) == 0 &&
                (region.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)) != 0) {
                stack.active_rw_bytes = region.RegionSize;
                stack.guard_bytes = preceding_guard;
                stack.guard = preceding_guard != 0 ? "page-guard" : "page-guard-not-observed";
            }
            break;
        }
        preceding_guard = region.State == MEM_COMMIT && (region.Protect & PAGE_GUARD) != 0
            ? region.RegionSize : 0;
        address = end;
    }
#endif
    return stack;
}

void report_stack(const char* stage, const StackObservation& stack) {
    std::cout << "process-stack stage=" << stage;
#if defined(ISLE_TEST_LINUX_X64) || defined(ISLE_TEST_WIN_STACK)
    check(stack.contains_sp() && stack.sp % 16 == 0,
          "live stack pointer is inside its thread extent and ABI-aligned in the call frame");
    std::cout << " extent_bytes=" << (stack.extent_low < stack.high ? stack.high - stack.extent_low : 0)
              << " below_rsp_bytes=" << (stack.contains_sp() ? stack.sp - stack.low : 0)
              << " rsp_mod16=" << stack.sp % 16
              << " guard=" << stack.guard << " observed_guard_bytes=" << stack.guard_bytes;
#if defined(ISLE_TEST_LINUX_X64)
    std::cout << " pthread_guard_bytes=" << stack.pthread_guard_bytes;
#else
    check(stack.active_rw_bytes != 0, "live Windows stack pointer is in a committed read-write region");
    std::cout << " active_rw_region_bytes=" << stack.active_rw_bytes;
#endif
#else
    (void)stack;
    std::cout << " bounds=unavailable guard=unavailable";
#endif
    std::cout << " overflow=not-exercised\n";
}

#if defined(ISLE_TEST_WIN_STACK)
constexpr char overflow_child_arg[] = "--process-stack-overflow-child";
constexpr UINT overflow_observed_exit = 0x49534c45; // Not a raw exception exit status.
constexpr DWORD overflow_timeout_ms = 5000;

__declspec(noinline) bool touch_stack_frames(unsigned depth, isle::Yield* yield, bool* at_wait) {
    // Touch small frames as the stack grows, and read them on return so the
    // recursive call cannot be converted to a tail call.
    volatile unsigned char frame[256];
    const auto index = depth % 128;
    const auto value = static_cast<unsigned char>(depth);
    frame[index] = value;
    frame[index + 128] = static_cast<unsigned char>(~value);
    bool intact = true;
    if (depth != 0) {
        intact = touch_stack_frames(depth - 1, yield, at_wait);
    } else if (yield) {
        *at_wait = true;
        yield->wait(2);
        *at_wait = false;
    }
    return intact && frame[index] == value &&
        frame[index + 128] == static_cast<unsigned char>(~value);
}

// Keep SEH in a worker-only function with no C++ objects requiring unwinding.
__declspec(noinline) void exhaust_worker_stack() {
    __try {
        (void)touch_stack_frames(1u << 20, nullptr, nullptr);
    } __except (GetExceptionCode() == EXCEPTION_STACK_OVERFLOW
                    ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        // The guard moves as the stack grows. Do not try to recover or run
        // cleanup on this thread after exhausting the child's stack.
        TerminateProcess(GetCurrentProcess(), overflow_observed_exit);
    }
}

int stack_overflow_child() {
    SetErrorMode(SEM_NOGPFAULTERRORBOX);
    const auto owner = std::this_thread::get_id();
    bool at_wait = false;
    bool may_exhaust = false;
    isle::Process process([&](isle::Yield& yield) {
        const auto stack = observe_stack();
        report_stack("overflow-worker-entry", stack);
        check(stack.thread != owner && stack.guard_bytes != 0,
              "overflow worker has a separate stack with an adjacent committed PAGE_GUARD");
        constexpr unsigned control_depth = 8;
        check(touch_stack_frames(control_depth, &yield, &at_wait),
              "bounded worker frames retain their values across wait and resume");
        if (failures != 0 || !may_exhaust) {
            return;
        }
        // Reserve room for SEH dispatch and the handler's termination call
        // on this worker even after the normal stack is exhausted.
        ULONG emergency_stack = 64 * 1024;
        if (!SetThreadStackGuarantee(&emergency_stack)) {
            check(false, "reserve exception handling stack on the overflow worker");
            return;
        }
        std::cout << std::flush;
        exhaust_worker_stack();
        check(false, "worker stack exhaustion returned without handling EXCEPTION_STACK_OVERFLOW");
    });

    check(process.resume() == State::waiting && at_wait,
          "bounded worker frames are live during a genuine wait");
    check(process.resume() == State::waiting && at_wait,
          "first tick leaves the bounded worker frames parked");
    if (failures == 0) {
        may_exhaust = true;
        process.resume();
    }
    return 1; // Only the worker's exact SEH handler may report success.
}

void isolated_worker_stack_overflow() {
    std::wstring executable(32768, L'\0');
    const auto capacity = static_cast<DWORD>(executable.size());
    const auto length = GetModuleFileNameW(nullptr, executable.data(), capacity);
    if (length == 0 || length >= capacity) {
        check(false, "resolve Unicode executable path for overflow child");
        return;
    }
    executable.resize(length);
    // The explicit application path selects the executable. Keep argv[0]
    // ASCII so the child's narrow CRT argument parser need not parse its path.
    std::wstring command = L"process-tests ";
    command.append(overflow_child_arg, overflow_child_arg + sizeof(overflow_child_arg) - 1);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
                        0, nullptr, nullptr, &startup, &child)) {
        check(false, "launch isolated overflow child without inheriting handles");
        return;
    }
    CloseHandle(child.hThread);
    const DWORD wait = WaitForSingleObject(child.hProcess, overflow_timeout_ms);
    if (wait == WAIT_OBJECT_0) {
        DWORD exit_code = 0;
        const bool read_exit = GetExitCodeProcess(child.hProcess, &exit_code) != 0;
        check(read_exit && exit_code == overflow_observed_exit,
              "isolated worker must handle exactly EXCEPTION_STACK_OVERFLOW");
        if (read_exit) {
            std::cout << "process-stack stage=isolated-worker overflow="
                      << (exit_code == overflow_observed_exit ? "EXCEPTION_STACK_OVERFLOW" : "not-observed")
                      << " child_exit=0x" << std::hex << exit_code << std::dec << '\n';
        }
    } else {
        check(false, wait == WAIT_TIMEOUT ? "overflow child exceeded five seconds" : "waiting for overflow child failed");
        TerminateProcess(child.hProcess, 1);
        check(WaitForSingleObject(child.hProcess, overflow_timeout_ms) == WAIT_OBJECT_0,
              "overflow child exits after termination");
    }
    CloseHandle(child.hProcess);
}
#endif

void nested_wait(isle::Yield& yield, int& outer, int& step, int& live, int& destroyed,
                 std::array<StackObservation, 2>& worker) {
    Lifetime lifetime(live, destroyed);
    int inner = 23;
    const auto* const address = &inner;
    worker[0] = observe_stack();
    step = 2;
    yield.wait(3);
    worker[1] = observe_stack();
    check(inner == 23 && &inner == address && outer == 11,
          "nested stack values and addresses survive a multi-iteration wait");
    inner += outer;
    outer = inner;
    step = 3;
    yield.wait();
    check(inner == 34 && outer == 34, "modified nested locals survive a second wait");
    step = 4;
}

void exact_waits_and_nested_locals() {
    int step = 0;
    int calls = 0;
    int live = 0;
    int destroyed = 0;
    std::atomic<int> thread_exits{0};
    std::array<StackObservation, 2> worker{};
    isle::Process process([&](isle::Yield& yield) {
        thread_local ThreadExit exit{thread_exits};
        ++calls;
        Lifetime lifetime(live, destroyed);
        int outer = 11;
        const auto* const address = &outer;
        step = 1;
        nested_wait(yield, outer, step, live, destroyed, worker);
        check(&outer == address && outer == 34, "outer stack frame survives nested suspension");
        step = 5;
    });
    const auto owner_before = observe_stack();
    check(process.resume() == State::waiting && step == 2, "first iteration enters nested wait");
    const auto owner_parked = observe_stack();
    check(live == 2 && destroyed == 0, "suspension retains both automatic lifetimes");
    check(process.resume() == State::waiting && step == 2, "wait three stays parked after one iteration");
    check(process.resume() == State::waiting && step == 2, "wait three stays parked after two iterations");
    check(thread_exits.load(std::memory_order_relaxed) == 0, "the countdown has not retired the live worker");
    check(process.resume() == State::waiting && step == 3,
          "third scheduled iteration resumes the nested stack and reaches its second wait");
    const auto owner_after_wait = observe_stack();
    check(thread_exits.load(std::memory_order_relaxed) == 0, "resuming to a second wait does not retire the worker");
    check(process.resume() == State::completed && step == 5, "default wait resumes after one iteration");
    check(calls == 1 && live == 0 && destroyed == 2, "callback is entered once and returns through both frames");
    check(thread_exits.load(std::memory_order_relaxed) == 1, "normal completion joins through thread-local destruction");

    report_stack("owner-before-wait", owner_before);
    report_stack("worker-before-wait", worker[0]);
    report_stack("owner-while-parked", owner_parked);
    report_stack("worker-after-wait", worker[1]);
    report_stack("owner-after-wait", owner_after_wait);
    check(owner_before.thread == owner_parked.thread && owner_before.thread == owner_after_wait.thread &&
              worker[0].thread != owner_parked.thread && worker[0].thread == worker[1].thread,
          "nested wait resumes on the same native worker, separate from the owner");
#if defined(ISLE_TEST_LINUX_X64) || defined(ISLE_TEST_WIN_STACK)
    check(worker[0].extent_low == worker[1].extent_low && worker[0].high == worker[1].high,
          "the worker resumes within the same native stack extent");
    check(owner_parked.high <= worker[0].extent_low || worker[0].high <= owner_parked.extent_low,
          "the live owner and parked worker have disjoint native stack extents");
#endif
#if defined(ISLE_TEST_WIN_STACK)
    isolated_worker_stack_overflow();
#endif
}

void finish_nested(isle::Yield& yield, int& live, int& destroyed) {
    Lifetime lifetime(live, destroyed);
    yield.wait();
    yield.finish();
}

void self_finish() {
    int live = 0;
    int destroyed = 0;
    bool after_finish = false;
    isle::Process process([&](isle::Yield& yield) {
        Lifetime lifetime(live, destroyed);
        finish_nested(yield, live, destroyed);
        after_finish = true;
    });
    check(process.resume() == State::waiting && live == 2, "nested self-finish first suspends normally");
    check(process.resume() == State::completed, "nested self-finish reports completion, not failure");
    check(!after_finish && live == 0 && destroyed == 2, "self-finish unwinds all suspended automatic objects");
    isle::Process immediate([&](isle::Yield& yield) {
        Lifetime lifetime(live, destroyed);
        yield.finish();
    });
    check(immediate.resume() == State::completed && live == 0 && destroyed == 3,
          "self-finish also works before any suspension");
}

struct CallbackFailure { int value; };

bool receives_failure(isle::Process& process, int value) {
    try {
        process.resume();
    } catch (const CallbackFailure& failure) {
        return failure.value == value;
    } catch (...) {
        return false;
    }
    return false;
}

void exception_transport() {
    isle::Process immediate([](isle::Yield&) { throw CallbackFailure{17}; });
    check(receives_failure(immediate, 17), "callback entry failure reaches owner with original type and value");
    check(immediate.state() == State::failed, "entry failure has explicit failed state");
    check(receives_failure(immediate, 17), "later resume rethrows recorded failure without restarting");
    check(immediate.cancel() == State::failed, "cancellation cannot replace failure with success");

    int live = 0;
    int destroyed = 0;
    std::atomic<int> thread_exits{0};
    isle::Process suspended([&](isle::Yield& yield) {
        thread_local ThreadExit exit{thread_exits};
        Lifetime lifetime(live, destroyed);
        yield.wait();
        throw CallbackFailure{29};
    });
    check(suspended.resume() == State::waiting && live == 1, "failing callback first preserves suspended stack");
    check(receives_failure(suspended, 29), "failure after suspension reaches the owner");
    check(suspended.state() == State::failed && live == 0 && destroyed == 1,
          "failed callback unwinds before owner regains control");
    check(thread_exits.load(std::memory_order_relaxed) == 1, "failure joins worker through thread-local destruction");
}

void cancellation_before_entry() {
    bool entered = false;
    isle::Process process([&](isle::Yield&) { entered = true; });
    check(process.cancel() == State::cancelled, "cancellation wakes and joins a never-started worker");
    check(!entered && process.state() == State::cancelled, "pre-entry cancellation never runs callback");
    check(process.cancel() == State::cancelled && process.resume() == State::cancelled,
          "cancelled process remains terminal on repeated owner operations");
}

void cancellation_nested(isle::Yield& yield, int& live, int& destroyed, bool& after_wait) {
    Lifetime lifetime(live, destroyed);
    yield.wait(std::numeric_limits<std::uint64_t>::max());
    after_wait = true;
}

void cancellation_while_parked() {
    int live = 0;
    int destroyed = 0;
    int catch_count = 0;
    bool after_wait = false;
    std::atomic<int> thread_exits{0};
    isle::Process process([&](isle::Yield& yield) {
        thread_local ThreadExit exit{thread_exits};
        Lifetime lifetime(live, destroyed);
        try {
            cancellation_nested(yield, live, destroyed, after_wait);
        } catch (...) {
            ++catch_count;
            throw;
        }
    });
    check(process.resume() == State::waiting && live == 2, "large wait parks with nested stack intact");
    check(process.resume() == State::waiting && live == 2, "maximum wait count does not overflow or resume early");
    check(process.cancel() == State::cancelled, "parked cancellation wakes before joining");
    check(live == 0 && destroyed == 2 && catch_count == 1 && !after_wait,
          "cancellation unwinds nested objects through rethrowing application handlers");
    check(thread_exits.load(std::memory_order_relaxed) == 1, "cancellation joins through thread-local destruction");
    check(process.resume() == State::cancelled, "cancelled stack cannot be resumed or restarted");
}

void destruction_cancels() {
    bool entered = false;
    {
        isle::Process never_started([&](isle::Yield&) { entered = true; });
    }
    check(!entered, "destruction wakes and joins a ready worker without callback entry");

    int live = 0;
    int destroyed = 0;
    bool after_wait = false;
    std::atomic<int> thread_exits{0};
    {
        isle::Process parked([&](isle::Yield& yield) {
            thread_local ThreadExit exit{thread_exits};
            Lifetime lifetime(live, destroyed);
            cancellation_nested(yield, live, destroyed, after_wait);
        });
        check(parked.resume() == State::waiting && live == 2, "destructor fixture has a genuinely suspended stack");
    }
    check(live == 0 && destroyed == 2 && !after_wait, "destruction safely unwinds parked nested stack");
    check(thread_exits.load(std::memory_order_relaxed) == 1, "destruction retains ownership until worker fully exits");
}

void owner_and_yield_boundaries() {
    isle::Yield* suspended_yield = nullptr;
    isle::Process* self = nullptr;
    bool callback_rejected = false;
    isle::Process process([&](isle::Yield& yield) {
        suspended_yield = &yield;
        try {
            self->resume();
        } catch (const std::logic_error&) {
            callback_rejected = true;
        }
        yield.wait();
    });
    self = &process;
    bool resume_rejected = false;
    bool state_rejected = false;
    bool cancel_rejected = false;
    std::thread foreign([&] {
        try { process.resume(); } catch (const std::logic_error&) { resume_rejected = true; }
        try { process.state(); } catch (const std::logic_error&) { state_rejected = true; }
        try { process.cancel(); } catch (const std::logic_error&) { cancel_rejected = true; }
    });
    foreign.join();
    check(resume_rejected && state_rejected && cancel_rejected, "non-owner API calls fail explicitly without running callback");
    check(process.state() == State::ready, "rejected foreign operations leave process ready");
    check(process.resume() == State::waiting && callback_rejected, "callback cannot recursively become its own owner");
    bool wait_rejected = false;
    bool finish_rejected = false;
    try { suspended_yield->wait(0); } catch (const std::logic_error&) { wait_rejected = true; }
    bool action_rejected = false;
    try { suspended_yield->finish(); } catch (const std::logic_error&) { finish_rejected = true; }
    try { suspended_yield->on_owner(+[](void*) {}, nullptr); }
    catch (const std::logic_error&) { action_rejected = true; }
    check(wait_rejected && finish_rejected && action_rejected,
          "wait, finish, and owner actions require the actual callback worker");
    check(process.resume() == State::completed, "boundary errors do not damage later valid handoff");
}

void serialized_execution() {
    std::atomic<int> execution{1}; // 1 owner, 2 callback, 0 handoff
    std::atomic<int> phase{0};
    std::array<int, 8> trace{};
    std::size_t used = 0;
    const auto owner = std::this_thread::get_id();
    auto body = [&](isle::Yield& yield, int process_index) {
        const auto worker = std::this_thread::get_id();
        for (int iteration = 0; iteration < 4; ++iteration) {
            check(execution.exchange(2) == 0, "callback starts only after owner hands off execution");
            check(phase.load() == iteration * 2 + process_index, "callback cannot run before its scheduled owner iteration");
            check(worker != owner && worker == std::this_thread::get_id(), "process retains a single separate worker identity");
            trace[used++] = iteration * 2 + process_index;
            check(execution.exchange(0) == 2, "callback alone owns each callback execution segment");
            if (iteration != 3) {
                yield.wait();
            }
        }
    };
    isle::Process first([&](isle::Yield& yield) { body(yield, 0); });
    isle::Process second([&](isle::Yield& yield) { body(yield, 1); });
    for (int iteration = 0; iteration < 4; ++iteration) {
        for (int process_index = 0; process_index < 2; ++process_index) {
            phase.store(iteration * 2 + process_index);
            check(execution.exchange(0) == 1, "owner alone executes between handoffs");
            auto& process = process_index == 0 ? first : second;
            const auto result = process.resume();
            check(execution.exchange(1) == 0, "resume returns only after callback relinquishes execution");
            check(result == (iteration == 3 ? State::completed : State::waiting), "each serialized callback yields or returns at its boundary");
            check(used == static_cast<std::size_t>(iteration * 2 + process_index + 1), "exactly one callback segment runs per handoff");
        }
    }
    for (std::size_t i = 0; i < trace.size(); ++i) {
        check(trace[i] == static_cast<int>(i), "multiple processes follow only explicit owner order");
    }
}

struct CountingCallback {
    int& copies;
    int& moves;
    int& segments;
    CountingCallback(int& copy_count, int& move_count, int& segment_count)
        : copies(copy_count), moves(move_count), segments(segment_count) {}
    CountingCallback(const CountingCallback& other)
        : copies(other.copies), moves(other.moves), segments(other.segments) { ++copies; }
    CountingCallback(CountingCallback&& other) noexcept
        : copies(other.copies), moves(other.moves), segments(other.segments) { ++moves; }
    void operator()(isle::Yield& yield) {
        for (int i = 0; i < 128; ++i) {
            ++segments;
            yield.wait();
        }
    }
};

void callback_retention() {
    int copies = 0;
    int moves = 0;
    int segments = 0;
    isle::Process process(CountingCallback{copies, moves, segments});
    const int initial_copies = copies;
    const int initial_moves = moves;
    for (int i = 0; i < 128; ++i) {
        check(process.resume() == State::waiting && segments == i + 1, "retained callback continues from each prior wait");
    }
    check(process.resume() == State::completed, "retained callback returns after its final wait");
    check(copies == initial_copies && moves == initial_moves, "handoff never copies, moves, or reconstructs callback");
}

struct OwnerActions {
    std::thread::id owner;
    isle::Process* source = nullptr;
    std::unique_ptr<isle::Process> child;
    int live = 0;
    int destroyed = 0;
    int child_step = 0;
    int parent_step = 0;
};

void create_owner_child(void* payload) {
    auto& data = *static_cast<OwnerActions*>(payload);
    check(std::this_thread::get_id() == data.owner, "owner service executes on the constructing thread");
    check(data.source->state() == State::running, "source remains running while owner services its request");
    data.child = std::make_unique<isle::Process>([&data](isle::Yield& yield) {
        Lifetime lifetime(data.live, data.destroyed);
        data.child_step = 1;
        yield.wait(7);
        data.child_step = 2;
    });
    check(data.child->state() == State::ready && data.child_step == 0,
          "owner service constructs a real parked child without dispatching it");
    bool source_resume_rejected = false;
    bool source_cancel_rejected = false;
    bool child_resume_rejected = false;
    try { data.source->resume(); }
    catch (const std::logic_error&) { source_resume_rejected = true; }
    try { data.source->cancel(); }
    catch (const std::logic_error&) { source_cancel_rejected = true; }
    try { data.child->resume(); }
    catch (const std::logic_error&) { child_resume_rejected = true; }
    check(source_resume_rejected && source_cancel_rejected && child_resume_rejected,
          "owner service rejects source reentry/cancellation and nested gameplay dispatch");
}

void cancel_owner_child(void* payload) {
    auto& data = *static_cast<OwnerActions*>(payload);
    check(std::this_thread::get_id() == data.owner, "child cancellation returns to the actual owner");
    check(data.child->cancel() == State::cancelled,
          "owner service synchronously cancels a distinct real child");
    check(data.live == 0 && data.destroyed == 1 && data.child_step == 1,
          "owner-service cancellation unwinds the child before the caller reuses its data");
    data.child.reset();
}

void owner_actions_preserve_waits() {
    OwnerActions data{};
    data.owner = std::this_thread::get_id();
    isle::Process process([&](isle::Yield& yield) {
        bool null_rejected = false;
        try { yield.on_owner(nullptr, &data); }
        catch (const std::invalid_argument&) { null_rejected = true; }
        check(null_rejected, "a null owner action is rejected without stranding the worker");
        yield.on_owner(create_owner_child, &data);
        check(data.child != nullptr && data.child_step == 0,
              "child construction is complete before its creating callback continues");
        data.parent_step = 1;
        yield.wait(3);
        data.parent_step = 2;
        yield.on_owner(cancel_owner_child, &data);
        check(data.child == nullptr && data.live == 0,
              "worker continues only after owner cancellation and destruction have joined");
        yield.wait();
        data.parent_step = 3;
    });
    data.source = &process;
    check(process.resume() == State::waiting && data.parent_step == 1,
          "creation rendezvous does not cause resume to return before the real wait");
    check(data.child->resume() == State::waiting && data.live == 1,
          "callback-created child belongs to the central owner and dispatches later");
    check(process.resume() == State::waiting && data.parent_step == 1,
          "owner action does not consume the first of three wait ticks");
    check(process.resume() == State::waiting && data.parent_step == 1,
          "owner action does not consume the second of three wait ticks");
    check(process.resume() == State::waiting && data.parent_step == 2 && !data.child,
          "third tick resumes the original stack, cancels child, and reaches the next real wait");
    check(process.resume() == State::completed && data.parent_step == 3,
          "owner rendezvous preserves a later one-tick wait");
}

void owner_action_exception_transport() {
    std::unique_ptr<isle::Process> child;
    bool caught = false;
    int phase = 0;
    struct FailureAction {
        std::unique_ptr<isle::Process>* child;
        static void perform(void* payload) {
            auto& data = *static_cast<FailureAction*>(payload);
            *data.child = std::make_unique<isle::Process>([](isle::Yield&) {});
            throw CallbackFailure{83};
        }
    } action{&child};
    isle::Process process([&](isle::Yield& yield) {
        try { yield.on_owner(FailureAction::perform, &action); }
        catch (const CallbackFailure& failure) { caught = failure.value == 83; }
        phase = 1;
        yield.wait(2);
        phase = 2;
    });
    check(process.resume() == State::waiting && caught && phase == 1,
          "an owner action exception is delivered to the worker, not escaped from resume");
    check(child && child->state() == State::ready,
          "throwing service still constructed a real centrally owned child");
    check(child->cancel() == State::cancelled, "owner can cancel that child after service exception recovery");
    child.reset();
    check(process.resume() == State::waiting && phase == 1,
          "action exception recovery does not consume wait ticks");
    check(process.resume() == State::completed && phase == 2,
          "worker remains usable and joined after an owner action exception");

    isle::Process failed([](isle::Yield& yield) {
        yield.on_owner(+[](void*) { throw CallbackFailure{89}; }, nullptr);
    });
    check(receives_failure(failed, 89) && failed.state() == State::failed,
          "an uncaught owner action exception becomes the worker's retained failure");
    check(receives_failure(failed, 89), "owner action failure rethrows on each later resume");
}

struct EnvironmentRestore {
    std::fenv_t environment{};
    bool captured = std::fegetenv(&environment) == 0;
#if defined(ISLE_TEST_X64_FP)
    unsigned mxcsr = _mm_getcsr();
#endif
    ~EnvironmentRestore() {
        if (captured) {
            std::fesetenv(&environment);
        }
#if defined(ISLE_TEST_X64_FP)
        _mm_setcsr(mxcsr);
#endif
    }
};

#if defined(ISLE_TEST_X64_FP)
constexpr unsigned mxcsr_ftz = 0x8000;
constexpr unsigned mxcsr_default_controls = 0x1f80;
#endif

void set_flush_to_zero(bool enabled) {
#if defined(ISLE_TEST_X64_FP)
    _mm_setcsr((_mm_getcsr() & ~mxcsr_ftz) | (enabled ? mxcsr_ftz : 0u));
#else
    (void)enabled;
#endif
}

void raise_fp_flag(int flag) {
#if defined(ISLE_TEST_X64_FP)
    // Use real binary32 division so the raw MXCSR flag is attributable to
    // SSE, independently of where the CRT implements feraiseexcept.
    volatile float numerator = flag == FE_INVALID ? 0.0f : 1.0f;
    volatile float zero = 0.0f;
    volatile float quotient = numerator / zero;
    (void)quotient;
#else
    check(std::feraiseexcept(flag) == 0, "test can raise an FP exception flag");
#endif
}

void observe_fp(const char* stage, int rounding, int flags, bool ftz) {
    // The halfway sums set FE_INEXACT. Save the incoming flags and restore
    // the environment so this probe doesn't seed the next handoff.
    EnvironmentRestore restore;
    check(restore.captured, "FP observation can preserve the incoming environment");
    const int actual_rounding = std::fegetround();
    const int actual_flags = std::fetestexcept(FE_ALL_EXCEPT);
    check(actual_rounding == rounding && actual_flags == flags, stage);
#if defined(ISLE_TEST_X64_FP)
    const unsigned rounding_bits = rounding == FE_TONEAREST ? 0u : rounding == FE_DOWNWARD ? 1u
                                 : rounding == FE_UPWARD ? 2u : 3u;
    const unsigned mxcsr_flags = flags == FE_INVALID ? 0x01u : flags == FE_DIVBYZERO ? 0x04u : 0u;
    check(restore.mxcsr == (mxcsr_default_controls | (rounding_bits << 13) |
                            (ftz ? mxcsr_ftz : 0u) | mxcsr_flags),
          "raw MXCSR has the expected exception flags/masks, rounding, DAZ and FTZ");
#else
    (void)ftz;
#endif
#if defined(ISLE_TEST_LINUX_X64)
    unsigned short control = 0;
    unsigned short status = 0;
    __asm__ volatile("fnstcw %0" : "=m"(control));
    __asm__ volatile("fnstsw %0" : "=m"(status));
    check((control & 0x0f3fu) == (0x033fu | (rounding_bits << 10)) && (status & 0x007fu) == 0,
          "raw x87 rounding, extended precision, exception masks and clean status match");
#endif

    const char* arithmetic = "unavailable";
    if constexpr (std::numeric_limits<float>::is_iec559 && std::numeric_limits<float>::digits == 24) {
        volatile float even = 1.0f;
        volatile float odd = 0x1.000002p0f;
        volatile float negative_even = -1.0f;
        volatile float halfway = 0x1p-24f;
        volatile float even_sum = even + halfway;
        volatile float odd_sum = odd + halfway;
        volatile float negative_sum = negative_even - halfway;
        // Even/odd ties above +1 distinguish nearest/even from truncation;
        // the negative tie distinguishes down from toward zero.
        const bool effective = even_sum == (rounding == FE_UPWARD ? 0x1.000002p0f : 1.0f) &&
            odd_sum == (rounding == FE_UPWARD || rounding == FE_TONEAREST ? 0x1.000004p0f : 0x1.000002p0f) &&
            negative_sum == (rounding == FE_DOWNWARD ? -0x1.000002p0f : -1.0f);
        const bool inexact = std::fetestexcept(FE_ALL_EXCEPT) == (flags | FE_INEXACT);
        check(effective && inexact, "live binary32 halfway arithmetic uses the observed rounding and preserves sticky flags");
        arithmetic = effective && inexact ? "pass" : "fail";
    }

    std::cout << "process-fp stage=" << stage << " fenv_round=" << actual_rounding
              << " fenv_flags=0x" << std::hex << actual_flags;
#if defined(ISLE_TEST_X64_FP)
    std::cout << " mxcsr=0x" << restore.mxcsr;
#else
    std::cout << " mxcsr=unavailable";
#endif
#if defined(ISLE_TEST_LINUX_X64)
    std::cout << " x87_control=0x" << control << " x87_status=0x" << status;
#else
    std::cout << " x87=unavailable";
#endif
    std::cout << std::dec << " binary32_halfway=" << arithmetic << '\n';
}

void floating_point_isolation() {
    EnvironmentRestore restore;
    check(restore.captured, "owner FP environment can be preserved for test cleanup");
    check(std::fesetenv(FE_DFL_ENV) == 0 && std::fesetround(FE_DOWNWARD) == 0,
          "owner installs a nondefault initial rounding mode");
    set_flush_to_zero(true);
    raise_fp_flag(FE_INVALID);
    observe_fp("owner-before-construction", FE_DOWNWARD, FE_INVALID, true);
    isle::Process process([&](isle::Yield& yield) {
        observe_fp("worker-entry", FE_TONEAREST, 0, false);
        check(std::fesetround(FE_TOWARDZERO) == 0, "worker changes its private rounding mode");
        set_flush_to_zero(true);
        raise_fp_flag(FE_DIVBYZERO);
        observe_fp("worker-before-owner-action", FE_TOWARDZERO, FE_DIVBYZERO, true);
        yield.on_owner(+[](void*) {
            observe_fp("owner-action-before-wait", FE_UPWARD, FE_INVALID, false);
            check(std::fesetround(FE_TONEAREST) == 0, "owner action changes its own rounding mode");
        }, nullptr);
        observe_fp("worker-after-owner-action", FE_TOWARDZERO, FE_DIVBYZERO, true);
        yield.wait(2);
        observe_fp("worker-after-wait", FE_TOWARDZERO, FE_DIVBYZERO, true);
        yield.on_owner(+[](void*) {
            observe_fp("owner-action-after-wait", FE_DOWNWARD, FE_INVALID, false);
        }, nullptr);
        observe_fp("worker-after-second-owner-action", FE_TOWARDZERO, FE_DIVBYZERO, true);
    });
    check(std::fesetround(FE_UPWARD) == 0, "owner can change rounding after process construction");
    set_flush_to_zero(false);
    check(process.resume() == State::waiting, "FP fixture genuinely suspends");
    observe_fp("owner-while-worker-parked", FE_TONEAREST, FE_INVALID, false);
    check(std::feclearexcept(FE_ALL_EXCEPT) == 0 && std::fesetround(FE_DOWNWARD) == 0,
          "owner changes its environment while worker is parked");
    raise_fp_flag(FE_INVALID);
    check(process.resume() == State::waiting, "FP wait countdown consumes one scheduled iteration");
    check(process.resume() == State::completed, "FP worker resumes on exact second iteration");
    observe_fp("owner-after-join", FE_DOWNWARD, FE_INVALID, false);
}

} // namespace

#if defined(ISLE_TEST_WIN_STACK)
int main(int argc, char** argv) {
#else
int main() {
#endif
    try {
#if defined(ISLE_TEST_WIN_STACK)
        if (argc == 2 && std::string_view(argv[1]) == overflow_child_arg) {
            return stack_overflow_child();
        }
#endif
        entry_zero_and_return();
        exact_waits_and_nested_locals();
        self_finish();
        exception_transport();
        cancellation_before_entry();
        cancellation_while_parked();
        destruction_cancels();
        owner_and_yield_boundaries();
        serialized_execution();
        callback_retention();
        floating_point_isolation();
        owner_actions_preserve_waits();
        owner_action_exception_transport();
    } catch (const std::exception& error) {
        check(false, error.what());
    } catch (...) {
        check(false, "unexpected nonstandard exception reached test runner");
    }
    if (failures != 0) {
        std::cerr << failures << " process checks failed\n";
        return 1;
    }
    std::cout << "process checks passed\n";
    return 0;
}
