#include "rsp_render.hpp"
#include "gpu_vulkan.hpp"

#include "context.hpp"
#include "device.hpp"
#include "rdp_device.hpp"

#include <atomic>
#include <bit>
#include <cstdint>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

namespace isle::rsp {
namespace {
constexpr std::size_t rdram_bytes = 8u << 20;
constexpr std::size_t hidden_bytes = rdram_bytes / 2;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

class ErrorSink final : public RDP::ValidationInterface {
public:
    void record(const char* message) {
        std::lock_guard lock(mutex_);
        if (errors_.fetch_add(1) == 0)
            first_ = message ? message : "no backend diagnostic";
    }
    void report_rdp_crash(RDP::ValidationError, const char* message) override {
        record(message);
    }
    void require_clean() {
        std::lock_guard lock(mutex_);
        if (errors_.load() != 0)
            throw std::runtime_error("canonical RSP/RDP backend error: " + first_);
    }
private:
    std::mutex mutex_;
    std::atomic<unsigned> errors_{0};
    std::string first_;
};

struct VulkanResources {
    // Keep diagnostic callbacks alive through processor, device and context
    // teardown, including when an executor fails during cold construction.
    ErrorSink errors;
    std::optional<Vulkan::Context> context{std::in_place};
    std::optional<Vulkan::Device> device;
    std::optional<RDP::CommandProcessor> processor;

    ~VulkanResources() {
        if (!context->get_instance()) return;
        const gpu::VulkanDispatchScope dispatch(&*context, true);
        processor.reset();
        device.reset();
        context.reset();
    }

    void check_work_error() const {
        const auto error = device->get_work_error();
        if (error.result != VK_SUCCESS)
            throw std::runtime_error(std::string("canonical Vulkan ") + error.operation +
                                     " failed (VkResult " + std::to_string(error.result) + ")");
    }

    void wait_device(const char* failure) const {
        const auto result = context->get_device_table().vkDeviceWaitIdle(context->get_device());
        // Drain accepted work even after a failure. Idle success cannot make
        // an earlier failed submit or fence wait safe for CPU publication.
        check_work_error();
        require(result == VK_SUCCESS, failure);
    }
};

const char* error_name(Error error) noexcept {
    switch (error) {
    case Error::none: return "none";
    case Error::invalid_task: return "invalid_task";
    case Error::address_out_of_range: return "address_out_of_range";
    case Error::execution_budget: return "execution_budget";
    case Error::malformed_packet: return "malformed_packet";
    case Error::packet_capacity: return "packet_capacity";
    case Error::sink_rejected: return "sink_rejected";
    case Error::unexpected_stop: return "unexpected_stop";
    }
    return "unknown";
}

[[noreturn]] void rsp_failure(const Result& result) {
    throw std::runtime_error(std::string("canonical actual RSP task failed: error=") + error_name(result.error) +
        " sp_status=" + std::to_string(result.sp_status) +
        " dma_reads=" + std::to_string(result.dma_reads) +
        " dma_writes=" + std::to_string(result.dma_writes) +
        " imem_writes=" + std::to_string(result.imem_writes) +
        " packets=" + std::to_string(result.packets) +
        " packet_words=" + std::to_string(result.packet_words) +
        " full_syncs=" + std::to_string(result.full_syncs));
}
} // namespace

struct CanonicalExecutor::Impl : VulkanResources {
    enum class GpuPhase { pending, failure_needs_owner, draining, ready };
    enum class GpuWork { none, execute, drain };

    Impl(bool require_cpu, Limits requested)
        : limits(requested), packets(requested.packet_words), receipt([&] {
            context->set_notification_callback([this](const char* message) { errors.record(message); });
            return gpu::initialize_vulkan(*context, gpu::request_for(require_cpu));
        }()) {
        {
            const gpu::VulkanDispatchScope dispatch(&*context);
            errors.require_clean();
            device.emplace().set_context(*context);
            try {
                processor.emplace(*device, nullptr, 0, rdram_bytes, hidden_bytes,
                    RDP::COMMAND_PROCESSOR_FLAG_HOST_VISIBLE_HIDDEN_RDRAM_BIT);
                processor->set_validation_interface(&errors);
                require(processor->device_is_supported(),
                        "canonical Vulkan device does not support pinned paraLLEl-RDP");
                processor->idle();
            } catch (...) {
                // No RAM-borrowing JIT has been constructed yet. Tear down
                // any initialized ring before allowing another Volk binding.
                processor.reset();
                throw;
            }
            wait_device("canonical cold device completion failed");
            auto* memory = static_cast<std::uint32_t*>(processor->begin_read_rdram());
            check_work_error();
            require(memory != nullptr, "canonical processor-owned RDRAM mapping failed");
            require(reinterpret_cast<std::uintptr_t>(memory) % alignof(std::uint32_t) == 0,
                    "canonical RDRAM mapping is not word aligned");
            words = {memory, rdram_bytes / sizeof(std::uint32_t)};
        }
        // The pinned processor has already initialized hidden to 0x03 once,
        // during cold construction. Never redundantly fill it from the CPU or
        // reset it on a task. Caller admission initializes task-used RDRAM.
        errors.require_clean();
        machine.emplace(words, PacketBuffer::sink, &packets);
        gpu_worker = std::thread([this] { run_gpu(); });
    }
    ~Impl() {
        {
            std::lock_guard lock(gpu_mutex);
            gpu_stopping = true;
        }
        gpu_condition.notify_one();
        if (gpu_worker.joinable()) gpu_worker.join();
    }

    void run_gpu() noexcept {
        for (;;) {
            GpuWork work;
            {
                std::unique_lock lock(gpu_mutex);
                gpu_condition.wait(lock, [this] { return gpu_work != GpuWork::none || gpu_stopping; });
                if (gpu_stopping) return;
                work = std::exchange(gpu_work, GpuWork::none);
            }
            if (work == GpuWork::drain) {
                // The creating thread has already destroyed the RAM-borrowing
                // JIT. Keep all backend dependencies alive through this drain.
                {
                    const gpu::VulkanDispatchScope dispatch(&*context);
                    processor.reset();
                }
                completed_rdram = completed_hidden = nullptr;
                {
                    std::lock_guard lock(gpu_mutex);
                    gpu_phase.store(GpuPhase::ready, std::memory_order_release);
                }
                gpu_condition.notify_one();
                continue;
            }
            auto phase = GpuPhase::ready;
            std::optional<gpu::VulkanDispatchScope> ring_dispatch;
            try {
                errors.require_clean();
                ring_dispatch.emplace(&*context);
                // CPU preparation and the real RSP have ceased all RAM access.
                // Packets remain immutable until completed() retires this token.
                for (const auto& packet : packets.packets())
                    processor->enqueue_command(static_cast<unsigned>(packet.count),
                                               packets.words().data() + packet.offset);
                // MetaSignalTimeline flushes queues and resets the pending
                // counters (no later GPU work from MetaIdle).
                processor->idle();
                ring_dispatch.reset();
                // Device wait and mapping use only the committed device table.
                wait_device("canonical Vulkan device completion failed");
                errors.require_clean();
                constexpr auto mapping_failure = "canonical completed memory mapping failed or changed address";
                auto* rdram = static_cast<const std::byte*>(processor->begin_read_rdram());
                check_work_error();
                require(rdram == reinterpret_cast<const std::byte*>(words.data()), mapping_failure);
                auto* hidden = static_cast<const std::byte*>(processor->begin_read_hidden_rdram());
                check_work_error();
                require(hidden != nullptr, mapping_failure);
                errors.require_clean();
                completed_rdram = rdram;
                completed_hidden = hidden;
            } catch (...) {
                gpu_failure = std::current_exception();
                if (ring_dispatch) {
                    // Submission can fail with packets already queued. Idle
                    // bypasses the dump writer and waits for its coherency
                    // marker before another executor can rebind Volk.
                    processor->idle();
                    ring_dispatch.reset();
                }
                // The owner must retire the JIT before the worker can destroy
                // the processor that owns its RAM. Neither handoff holds Volk.
                phase = GpuPhase::failure_needs_owner;
            }
            {
                std::lock_guard lock(gpu_mutex);
                gpu_phase.store(phase, std::memory_order_release);
            }
            gpu_condition.notify_one();
        }
    }

    void require_creator() const {
        require(creator == std::this_thread::get_id(),
                "canonical executor must be used on its creating thread");
    }
    void require_creator_noexcept() const noexcept {
        if (creator != std::this_thread::get_id()) std::terminate();
    }
    void begin_failure_drain() noexcept {
        require_creator_noexcept();
        poisoned = true;
        // Only the owner may touch the shared upstream JIT globals. The worker
        // published failure_needs_owner after leaving all processor accesses,
        // and cannot destroy its RAM until this owner-to-worker handoff.
        machine.reset();
        {
            std::lock_guard lock(gpu_mutex);
            gpu_phase.store(GpuPhase::draining, std::memory_order_release);
            gpu_work = GpuWork::drain;
        }
        gpu_condition.notify_one();
    }

    void wait_for_gpu() {
        require_creator();
        for (;;) {
            const auto phase = gpu_phase.load(std::memory_order_acquire);
            if (phase == GpuPhase::ready) return;
            if (phase == GpuPhase::failure_needs_owner) {
                begin_failure_drain();
                continue;
            }
            std::unique_lock lock(gpu_mutex);
            gpu_condition.wait(lock, [this] {
                const auto observed = gpu_phase.load(std::memory_order_acquire);
                return observed == GpuPhase::ready || observed == GpuPhase::failure_needs_owner;
            });
        }
    }

    void poison() noexcept {
        poisoned = true;
        // The JIT retains the mapped RAM pointer. Destroy it BEFORE the actual
        // processor allocation, also on failure/cancellation, never afterwards.
        machine.reset();
        const gpu::VulkanDispatchScope dispatch(&*context);
        processor.reset();
        words = {};
    }

    // Derived members (especially the RAM-borrowing machine) are destroyed
    // before VulkanResources drains its processor and destroys the context.
    const std::thread::id creator = std::this_thread::get_id();
    Limits limits;
    PacketBuffer packets;
    const gpu::VulkanReceipt receipt;
    Result result{};
    bool result_valid = false;
    std::optional<Machine> machine;
    std::span<std::uint32_t> words;
    bool preparing = false;
    bool executing = false;
    bool leased = false;
    bool poisoned = false;
    std::mutex gpu_mutex;
    std::condition_variable gpu_condition;
    std::thread gpu_worker;
    std::atomic<GpuPhase> gpu_phase{GpuPhase::pending};
    GpuWork gpu_work = GpuWork::none;
    bool gpu_stopping = false;
    std::exception_ptr gpu_failure;
    const std::byte *completed_rdram = nullptr, *completed_hidden = nullptr;
    std::uint64_t next_token = 0, active_token = 0, completed_token = 0;
};

CanonicalExecutor::CanonicalExecutor(bool require_cpu, Limits limits) {
    if constexpr (std::endian::native != std::endian::little)
        throw std::runtime_error("canonical RSP/RDP requires a little-endian word-swapped host");
    impl_ = std::make_unique<Impl>(require_cpu, limits);
}

CanonicalExecutor::~CanonicalExecutor() {
    impl_->require_creator_noexcept();
    if (impl_->preparing || impl_->leased) std::terminate();
    if (impl_->executing) {
        try { retire(impl_->active_token); }
        catch (...) { /* Retire already drained/poisoned; destruction cannot report a frame. */ }
    }
}

const gpu::VulkanReceipt& CanonicalExecutor::vulkan_device() const noexcept {
    impl_->require_creator_noexcept();
    return impl_->receipt;
}

CanonicalExecutor::PreparationLease::PreparationLease(Impl& owner) noexcept : owner_(&owner) {}
CanonicalExecutor::PreparationLease::~PreparationLease() { cancel(); }

CanonicalExecutor::PreparationLease::PreparationLease(PreparationLease&& other) noexcept {
    if (other.owner_) other.owner_->require_creator_noexcept();
    owner_ = std::exchange(other.owner_, nullptr);
}

CanonicalExecutor::PreparationLease&
CanonicalExecutor::PreparationLease::operator=(PreparationLease&& other) noexcept {
    if (owner_) owner_->require_creator_noexcept();
    if (other.owner_) other.owner_->require_creator_noexcept();
    if (this != &other) {
        cancel();
        owner_ = std::exchange(other.owner_, nullptr);
    }
    return *this;
}

CanonicalExecutor::PreparationLease::operator bool() const noexcept {
    if (owner_) owner_->require_creator_noexcept();
    return owner_ != nullptr;
}

std::span<std::uint32_t> CanonicalExecutor::PreparationLease::words() const noexcept {
    if (!owner_) return {};
    owner_->require_creator_noexcept();
    if (!owner_->preparing || owner_->executing || owner_->leased) std::terminate();
    return owner_->words;
}

void CanonicalExecutor::PreparationLease::cancel() noexcept {
    if (!owner_) return;
    owner_->require_creator_noexcept();
    if (!owner_->preparing || owner_->executing || owner_->leased) std::terminate();
    owner_->poison();
    owner_->preparing = false;
    owner_ = nullptr;
}

CanonicalExecutor::MemoryLease::MemoryLease(
    Impl& owner, std::span<const std::byte> rdram, std::span<const std::byte> hidden) noexcept
    : owner_(&owner), rdram_(rdram), hidden_(hidden) {}

CanonicalExecutor::MemoryLease::~MemoryLease() { release(); }

CanonicalExecutor::MemoryLease::MemoryLease(MemoryLease&& other) noexcept {
    if (other.owner_) other.owner_->require_creator_noexcept();
    owner_ = std::exchange(other.owner_, nullptr);
    rdram_ = std::exchange(other.rdram_, {});
    hidden_ = std::exchange(other.hidden_, {});
    postprocessing_ = std::exchange(other.postprocessing_, false);
}

CanonicalExecutor::MemoryLease&
CanonicalExecutor::MemoryLease::operator=(MemoryLease&& other) noexcept {
    if (owner_) owner_->require_creator_noexcept();
    if (other.owner_) other.owner_->require_creator_noexcept();
    if (this != &other) {
        release();
        owner_ = std::exchange(other.owner_, nullptr);
        rdram_ = std::exchange(other.rdram_, {});
        hidden_ = std::exchange(other.hidden_, {});
        postprocessing_ = std::exchange(other.postprocessing_, false);
    }
    return *this;
}

CanonicalExecutor::MemoryLease::operator bool() const noexcept {
    if (owner_) owner_->require_creator_noexcept();
    return owner_ != nullptr;
}

std::span<const std::byte> CanonicalExecutor::MemoryLease::rdram() const noexcept {
    if (owner_) owner_->require_creator_noexcept();
    return rdram_;
}

std::span<const std::byte> CanonicalExecutor::MemoryLease::hidden() const noexcept {
    if (owner_) owner_->require_creator_noexcept();
    return hidden_;
}
std::span<std::uint32_t> CanonicalExecutor::MemoryLease::postprocess_words() {
    require(owner_ != nullptr,"canonical postprocess requires an active completed lease");
    owner_->require_creator();
    require(owner_->leased && !owner_->preparing && !owner_->executing && !owner_->poisoned && !postprocessing_,
            "canonical completed CPU write phase is already active or invalid");
    postprocessing_ = true;
    return owner_->words;
}

void CanonicalExecutor::MemoryLease::finish_postprocess() {
    require(owner_ != nullptr,"canonical postprocess completion requires an active lease");
    owner_->require_creator();
    require(owner_->leased && !owner_->preparing && !owner_->executing && postprocessing_,
            "canonical completed CPU write phase is not active");
    try {
        // The actual GPU/readback already completed. Do not remap/invalidate
        // these CPU writes; write them back before presentation or RAM reuse.
        owner_->processor->end_write_rdram();
        owner_->check_work_error();
        owner_->errors.require_clean();
        postprocessing_ = false;
    } catch (...) {
        postprocessing_ = false;
        owner_->poison();
        rdram_ = {}; hidden_ = {};
        throw;
    }
}


const Result& CanonicalExecutor::MemoryLease::rsp_result() const {
    require(owner_ != nullptr, "canonical result lease is not active");
    owner_->require_creator();
    return owner_->result;
}

const PacketBuffer& CanonicalExecutor::MemoryLease::packets() const {
    require(owner_ != nullptr, "canonical result lease is not active");
    owner_->require_creator();
    return owner_->packets;
}

void CanonicalExecutor::MemoryLease::release() noexcept {
    if (!owner_) return;
    owner_->require_creator_noexcept();
    if (!owner_->leased || owner_->preparing || owner_->executing) std::terminate();
    if (postprocessing_) { owner_->poison(); postprocessing_ = false; }
    owner_->leased = false;
    owner_ = nullptr;
    rdram_ = {};
    hidden_ = {};
}

const Result* CanonicalExecutor::attempted_result() const noexcept {
    impl_->require_creator_noexcept();
    return impl_->result_valid ? &impl_->result : nullptr;
}

bool CanonicalExecutor::quiescent() const noexcept {
    impl_->require_creator_noexcept();
    return !impl_->preparing && !impl_->executing && !impl_->leased;
}

CanonicalExecutor::PreparationLease CanonicalExecutor::begin_preparation() {
    auto& state = *impl_;
    state.require_creator();
    require(!state.preparing && !state.executing && !state.leased,
            "canonical memory is already preparing, executing or leased");
    require(!state.poisoned, "canonical executor is poisoned; a new cold session is required");
    const gpu::VulkanDispatchScope dispatch(&*state.context);
    state.preparing = true;
    try {
        state.errors.require_clean();
        auto& processor = *state.processor;
        processor.idle();
        // Prior real execution is complete and its result lease retired before
        // any command-pool reuse or CPU mapping. This is the ONLY invalidation
        // before the owner and RSP write; execute never remaps those writes.
        state.check_work_error();
        processor.begin_frame_context();
        // Frame advancement can submit pending work and wait on a reused frame.
        state.check_work_error();
        auto* mapped = static_cast<std::uint32_t*>(processor.begin_read_rdram());
        state.check_work_error();
        require(mapped == state.words.data(), "canonical RDRAM mapping changed its persistent address");
        state.errors.require_clean();
        return PreparationLease(state);
    } catch (...) {
        state.poison();
        state.preparing = false;
        throw;
    }
}

CanonicalExecutor::Token CanonicalExecutor::begin(
    PreparationLease&& preparation, const Task& task, std::span<const std::byte> boot) {
    auto& state = *impl_;
    state.require_creator();
    state.result_valid = false;
    require(preparation.owner_ == &state && state.preparing && !state.executing && !state.leased,
            "canonical execution requires this executor's exclusive preparation lease");
    require(!state.poisoned, "canonical executor is poisoned; a new cold session is required");
    preparation.owner_ = nullptr;
    // A new actual task replaces the prior receipt's result/packet evidence.
    state.completed_token = 0;
    state.preparing = false;
    state.executing = true;
    try {
        state.errors.require_clean();
        state.packets.clear();
        // The native borrower has ceased access. The actual persistent RSP
        // executes on the exact processor-owned words; only packets are copied.
        state.result = state.machine->execute(task, boot, state.limits);
        state.result_valid = true;
        if (!state.result) rsp_failure(state.result);
        require(!state.packets.rejected() && state.result.packet_words == state.packets.words().size() &&
                state.result.packets == state.packets.packets().size(),
                "canonical RSP packet evidence does not match the bounded sink");
        auto& processor = *state.processor;
        // Flush BOTH native and RSP writes before any GPU command consumes RAM.
        // No intervening read-map invalidation may discard noncoherent writes.
        processor.end_write_rdram();
        state.check_work_error();
        state.errors.require_clean();
        require(state.next_token != UINT64_MAX, "canonical execution token exhausted");
        state.active_token = ++state.next_token;
        state.completed_rdram = nullptr;
        state.completed_hidden = nullptr;
        state.gpu_failure = nullptr;
        state.gpu_phase.store(Impl::GpuPhase::pending, std::memory_order_relaxed);
        {
            std::lock_guard lock(state.gpu_mutex);
            state.gpu_work = Impl::GpuWork::execute;
        }
        state.gpu_condition.notify_one();
        return state.active_token;
    } catch (...) {
        // Invalid partial packet output never reaches the RDP, and no failed
        // execution publishes ready storage. Teardown drains any enqueued work.
        state.poison();
        state.executing = false;
        throw;
    }
}

bool CanonicalExecutor::poll(Token token) {
    auto& state = *impl_;
    state.require_creator();
    require(token != 0 && token == state.active_token && state.executing,
            "canonical completion requires the outstanding execution token");
    const auto phase = state.gpu_phase.load(std::memory_order_acquire);
    if (phase == Impl::GpuPhase::failure_needs_owner) {
        state.begin_failure_drain();
        return false;
    }
    if (phase != Impl::GpuPhase::ready) return false;
    if (state.gpu_failure) {
        const auto failure = state.gpu_failure;
        // The persistent worker has now destroyed/drained the processor, after
        // owner-only JIT retirement. No failed mapping or live storage escapes.
        state.words = {};
        state.active_token = 0;
        state.executing = false;
        std::rethrow_exception(failure);
    }
    return true;
}

CanonicalExecutor::MemoryLease CanonicalExecutor::completed(Token token) {
    require(poll(token), "canonical GPU execution has not completed");
    auto& state = *impl_;
    state.completed_token = token;
    state.leased = true;
    state.executing = false;
    state.active_token = 0;
    return MemoryLease(state, {state.completed_rdram, rdram_bytes},
                       {state.completed_hidden, hidden_bytes});
}

CanonicalExecutor::MemoryLease CanonicalExecutor::wait_completed(Token token) {
    auto& state = *impl_;
    state.require_creator();
    require(token != 0 && token == state.active_token && state.executing,
            "canonical completion requires the outstanding execution token");
    // The owner must retire the JIT before the worker destroys the failed
    // processor. completed() consumes/rethrows the failure after destruction.
    state.wait_for_gpu();
    return completed(token);
}

void CanonicalExecutor::release_preparation(PreparationLease&& preparation) {
    auto& state = *impl_;
    state.require_creator();
    require(preparation.owner_ == &state && state.preparing && !state.executing && !state.leased,
            "canonical CPU release requires this executor's exclusive preparation lease");
    require(!state.poisoned, "canonical executor is poisoned; a new cold session is required");
    preparation.owner_ = nullptr;
    state.preparing = false;
    try {
        state.errors.require_clean();
        state.processor->end_write_rdram();
        state.check_work_error();
        state.errors.require_clean();
    } catch (...) {
        state.poison();
        throw;
    }
}

CanonicalExecutor::MemoryLease CanonicalExecutor::finish_preparation(
    PreparationLease&& preparation, Token receipt) {
    auto& state = *impl_;
    state.require_creator();
    require(preparation.owner_ == &state && state.preparing && !state.executing && !state.leased,
            "canonical CPU completion requires this executor's exclusive preparation lease");
    require(!state.poisoned, "canonical executor is poisoned; a new cold session is required");
    require(receipt != 0 && receipt == state.completed_token,
            "canonical CPU completion requires the latest successful actual task receipt");
    preparation.owner_ = nullptr;
    state.preparing = false;
    try {
        state.errors.require_clean();
        require(state.completed_rdram == reinterpret_cast<const std::byte*>(state.words.data()) &&
                state.completed_hidden,
                "canonical CPU completion lost its persistent completed mappings");
        // The prior real GPU task and result lease already ended. Preparation
        // may only have CPU writes since then: flush, never invalidate/remap or
        // submit synthetic work. Hidden and the real task evidence are unchanged.
        state.processor->end_write_rdram();
        state.check_work_error();
        state.errors.require_clean();
        state.leased = true;
        return MemoryLease(state, {state.completed_rdram, rdram_bytes},
                           {state.completed_hidden, hidden_bytes});
    } catch (...) {
        state.poison();
        throw;
    }
}

void CanonicalExecutor::retire(Token token) {
    auto lease = wait_completed(token);
    lease.release();
}

CanonicalExecutor::MemoryLease CanonicalExecutor::execute(
    PreparationLease&& preparation, const Task& task, std::span<const std::byte> boot) {
    const auto token = begin(std::move(preparation), task, boot);
    return wait_completed(token);
}
} // namespace isle::rsp
