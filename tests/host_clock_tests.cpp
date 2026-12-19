#include "../src/host_clock.hpp"

#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace isle::host;
void check(bool condition, const char* description) {
    if (!condition) throw std::runtime_error(description);
}
void check_drained_draws(const GtlClock& clock, std::uint64_t completed, std::uint64_t failed,
                         std::uint64_t cancelled, const char* description) {
    const auto stats = clock.stats();
    check(stats.terminals == completed + failed + cancelled && stats.draws_completed == completed &&
          stats.draws_failed == failed && stats.draws_cancelled == cancelled, description);
}
FrameToken submit(GtlClock& clock) {
    check(clock.offer_retraces() == ClockError::none, "one retrace admitted");
    check(clock.poll().kind == ActionKind::update, "retrace permits update");
    check(clock.finish_update() == ClockError::none, "update returns to policy");
    const auto draw = clock.poll();
    check(draw.kind == ActionKind::draw, "available context permits draw");
    check(clock.accept_draw(draw.token) == ClockError::none, "draw transport admitted");
    return draw.token;
}
void bounded_ticks() {
    GtlClock clock({});
    check(clock.offer_retraces(6) == ClockError::full, "four-slot retrace queue drops newest");
    check(clock.buffered_retraces() == 4 && clock.stats().dropped_retraces == 2,
          "surplus retraces counted, not accumulated unboundedly");
    check(clock.poll().kind == ActionKind::update, "buffered retraces permit one update");
    check(clock.buffered_retraces() == 0, "surplus ticks drained before update");
    check(clock.finish_update() == ClockError::none, "finish single update");
    const auto draw = clock.poll();
    check(draw.kind == ActionKind::draw, "draw after bounded update");
    check(clock.accept_draw(draw.token) == ClockError::none, "admit draw");
    check(clock.poll().kind == ActionKind::wait && clock.stats().updates == 1,
          "no catch-up updates from drained ticks");

    GtlClock long_interval({6, 2, 1, true, 0});
    check(long_interval.offer_retraces(4) == ClockError::none, "first interval fragment");
    check(long_interval.poll().kind == ActionKind::wait && long_interval.buffered_retraces() == 0,
          "large interval consumes ticks individually");
    check(long_interval.offer_retraces(2) == ClockError::none, "second interval fragment");
    check(long_interval.poll().kind == ActionKind::update, "interval larger than capacity progresses");
    check(long_interval.finish_update() == ClockError::none, "finish interval update");
    check(long_interval.poll().kind == ActionKind::wait && long_interval.stats().submissions == 0,
          "draw interval suppresses draw, not update");

    GtlClock changed({6, 2, 1, true, 0});
    check(changed.offer_retraces(4) == ClockError::none && changed.poll().kind == ActionKind::wait,
          "interval change begins with an entered fifth blocking receive");
    check(changed.set_intervals(2, 2) == ClockError::none && changed.poll().kind == ActionKind::wait,
          "shrinking interval cannot cancel an already-entered receive");
    check(changed.offer_retraces() == ClockError::none && changed.poll().kind == ActionKind::update,
          "pending receive completes before changed interval is reconsidered");
    check(changed.finish_update() == ClockError::none && changed.stats().updates == 1,
          "interval shrink produces one update after actual tick credit");
}
void context_leases() {
    GtlClock clock({});
    const auto first = submit(clock);
    const auto second = submit(clock);
    check(first.context == 0 && second.context == 1, "lowest free context selected");
    check(clock.offer_retraces() == ClockError::none && clock.poll().kind == ActionKind::update,
          "third update precedes blocking context acquisition");
    check(clock.finish_update() == ClockError::none, "third update finished");
    check(clock.poll().kind == ActionKind::wait, "both borrowed contexts remain unavailable");
    check(clock.offer_retraces(6) == ClockError::full, "ticks stay bounded during context wait");
    check(clock.poll().kind == ActionKind::wait && clock.stats().updates == 3,
          "blocking draw cannot run another update");
    check(clock.offer_terminal(second, Terminal::completed) == ClockError::none,
          "newer consumer can complete before the older one");
    check(clock.offer_terminal(second, Terminal::failed) == ClockError::duplicate,
          "duplicate pending terminal cannot reclassify completion");
    check_drained_draws(clock, 0, 0, 0, "queued terminal is not counted before drain");
    const auto third = clock.poll();
    check(third.kind == ActionKind::draw && third.token.context == second.context && third.token != second,
          "out-of-order drain reuses only the exact retired context");
    check(clock.stats().draws_offered == 3 && clock.stats().submissions == 2,
          "offered token counts before transport accepts it");
    check(clock.accept_draw(third.token) == ClockError::none, "third draw admitted");
    check(clock.offer_terminal(second, Terminal::failed) == ClockError::stale,
          "old completion cannot retire reused context");
    check(clock.poll().kind == ActionKind::update, "buffered ticks release exactly next update");
    check(clock.finish_update() == ClockError::none && clock.poll().kind == ActionKind::wait,
          "new update still waits for actual terminal");
    check(clock.stats().updates == 4, "one buffered tick batch permits exactly one more update");
    check_drained_draws(clock, 1, 0, 0, "only the exact drained completion counts, not duplicate or stale reports");
    check(clock.offer_terminal(first, Terminal::completed) == ClockError::none, "older consumer finally completes");
    const auto fourth = clock.poll();
    check(fourth.kind == ActionKind::draw && fourth.token.context == first.context && fourth.token != first,
          "older context retires independently");
    check(clock.offer_terminal(fourth.token, Terminal::failed) == ClockError::not_ready,
          "an unaccepted draw cannot have a consumer terminal");
    check(clock.abandon_draw(third.token) == ClockError::not_ready && clock.stats().draws_abandoned == 0,
          "abandon cannot count an already accepted draw");
    check(clock.abandon_draw(fourth.token) == ClockError::none, "unadmitted producer can cancel safely");
    const auto abandoned = clock.stats();
    check(abandoned.draws_offered == 4 && abandoned.submissions == 3 && abandoned.draws_abandoned == 1,
          "abandon resolves an offer without accepting it");
    check(clock.poll().kind == ActionKind::wait, "stop waits for remaining accepted consumer");
    check(clock.offer_terminal(third.token, Terminal::cancelled) == ClockError::none, "last consumer ceased");
    check_drained_draws(clock, 2, 0, 0, "queued cancellation and producer abandon are not drained terminals");
    check(clock.poll().kind == ActionKind::stopped && !clock.failed(), "cancelled shutdown drains without fake completion");
    check(clock.offer_terminal(third.token, Terminal::completed) == ClockError::duplicate,
          "already drained token cannot be counted again");
    check_drained_draws(clock, 2, 0, 1, "stopped clock counts cancellation separately from completion");
    check(clock.reset({}) == ClockError::none, "quiescent reset opens new epoch");
    const auto reset = clock.stats();
    check(reset.draws_offered == 4 && reset.submissions == 3 && reset.draws_abandoned == 1,
          "reset retains cumulative offers, admissions and abandons");
    check_drained_draws(clock, 2, 0, 1, "reset retains cumulative terminal outcomes");
    const auto replacement = submit(clock);
    check(replacement.epoch != first.epoch && replacement.serial > third.token.serial,
          "reset preserves lifetime serial and changes epoch");
    check(clock.offer_terminal(first, Terminal::completed) == ClockError::stale, "pre-reset terminal rejected");
    GtlClock foreign({});
    const auto foreign_token = submit(foreign);
    check(clock.offer_terminal(foreign_token, Terminal::completed) == ClockError::stale,
          "same-slot foreign owner cannot complete this service");
    clock.request_stop();
    check(clock.offer_terminal(replacement, Terminal::completed) == ClockError::none &&
          clock.poll().kind == ActionKind::stopped, "only the replacement token can retire the new lease");
    const auto stopped = clock.stats();
    check(stopped.draws_offered == 5 && stopped.submissions == 4 && stopped.draws_abandoned == 1,
          "next stopped epoch adds to prior lease totals");
    check_drained_draws(clock, 3, 0, 1, "next stopped epoch adds only the new completion");
}
void opportunistic_and_pause() {
    GtlClock clock({1, 1, 2, false, 0});
    submit(clock);
    submit(clock);
    check(clock.offer_retraces() == ClockError::none && clock.poll().kind == ActionKind::update,
          "opportunistic update continues with busy contexts");
    check(clock.finish_update() == ClockError::none && clock.poll().kind == ActionKind::wait,
          "opportunistic draw skips rather than waits");
    const auto skipped = clock.stats();
    check(skipped.updates == 3 && skipped.draws_offered == 2 && skipped.submissions == 2 &&
          skipped.skipped_draws == 1, "skipped draw still runs game logic but never issues a draw lease");
    check(clock.request_pause() == ClockError::none && clock.resume() == ClockError::not_ready,
          "early resume is not a stored wake acknowledgement");
    check(clock.offer_retraces() == ClockError::none && clock.poll().kind == ActionKind::update,
          "pending pause does not interrupt an already-entered tick wait");
    check(clock.finish_update() == ClockError::none && clock.poll().kind == ActionKind::paused,
          "pause acknowledged only at next loop boundary");
    check(clock.paused() && clock.offer_retraces(6) == ClockError::full,
          "paused game still has bounded incoming retraces");
    check(clock.poll().kind == ActionKind::wait && clock.stats().updates == 4, "pause blocks update");
    check(clock.resume() == ClockError::none && clock.poll().kind == ActionKind::update,
          "acknowledged resume consumes one accumulated batch");
    check(clock.finish_update() == ClockError::none && clock.poll().kind == ActionKind::wait,
          "resumed opportunistic frame remains independent of presentation");
    check(clock.stats().updates == 5 && clock.stats().submissions == 2, "no post-resume catch-up burst");
}
void failure_and_wrap() {
    GtlClock paused({});
    const auto paused_frame = submit(paused);
    check(paused.request_pause() == ClockError::none && paused.poll().kind == ActionKind::paused,
          "pause with a live accepted consumer");
    check(paused.offer_terminal(paused_frame, Terminal::failed) == ClockError::none,
          "execution failure delivered while paused");
    check_drained_draws(paused, 0, 0, 0, "failed offer closes admission without prematurely counting a drain");
    check(paused.offer_retraces() == ClockError::closed && paused.failed() &&
          paused.poll().kind == ActionKind::stopped,
          "failure immediately closes admission and wakes paused shutdown without resume");
    check_drained_draws(paused, 0, 1, 0, "paused shutdown drains exactly one failed draw");
    GtlClock clock({1, 1, 2, true, UINT32_MAX});
    const auto first = submit(clock);
    check(clock.frame() == 0, "original frame low word wraps deliberately");
    const auto second = submit(clock);
    check(clock.offer_terminal(first, Terminal::failed) == ClockError::none, "failed execution terminal");
    clock.request_stop();
    check(clock.poll().kind == ActionKind::wait && clock.failed(), "failure stops but preserves other borrow");
    check(clock.reset({}) == ClockError::not_ready, "reset cannot invalidate live consumer");
    check(clock.offer_terminal(second, Terminal::cancelled) == ClockError::none, "peer execution ceased");
    check_drained_draws(clock, 0, 1, 0, "first failed draw drained while the peer cancellation remains queued");
    check(clock.poll().kind == ActionKind::stopped, "failed generation resolves every accepted consumer");
    check_drained_draws(clock, 0, 1, 1, "failure and peer cancellation count as distinct terminal outcomes");
    check(clock.reset({}) == ClockError::none && !clock.failed(), "reset clears stop failure for the new epoch");
    check_drained_draws(clock, 0, 1, 1, "reset retains both drained outcomes from failed epoch");
    GtlClock cancelled({});
    check(cancelled.offer_retraces() == ClockError::none && cancelled.poll().kind == ActionKind::update,
          "update reserved before cancellation");
    check(cancelled.abandon_update() == ClockError::none && cancelled.poll().kind == ActionKind::stopped &&
          cancelled.stats().updates == 0, "cancelled update is not fabricated game progress");
    GtlClock exhausted({});
    check(exhausted.offer_retraces(UINT64_MAX) == ClockError::full, "bulk backlog bounded without looping");
    check(exhausted.offer_retraces() == ClockError::exhausted && exhausted.poll().kind == ActionKind::stopped &&
          exhausted.failed(), "lifetime counter exhaustion fails closed, never wraps identity");
}
void rational_time() {
    RetraceClock clock(3, 2);
    check(clock.advance(666666666) == 0 && clock.nanoseconds_until_next() == 1,
          "fractional period rounds deadline upward, not tick count");
    check(clock.advance(666666667) == 1 && clock.advance(2000000000) == 2,
          "rational accumulation has no repeated-period drift");
    bool rejected = false;
    try { clock.advance(1999999999); } catch (const std::invalid_argument&) { rejected = true; }
    check(rejected && clock.advance(4000000000) == 3, "backwards clock rejection preserves accumulator");
    RetraceClock fragmented(7, 3);
    std::uint64_t ticks = 0;
    for (std::uint64_t ns = 1000000; ns <= 9000000000; ns += 1000000) ticks += fragmented.advance(ns);
    check(ticks == 21 && fragmented.nanoseconds_until_next() == 428571429,
          "arbitrary host polling partitions preserve rational cadence and next deadline");
    RetraceClock maximum(1000000000, 1);
    check(maximum.advance(UINT64_MAX) == UINT64_MAX && maximum.advance(UINT64_MAX) == 0,
          "maximum elapsed time avoids multiplication overflow");
    check(RetraceClock::guest_ticks(63) == 2 && RetraceClock::guest_ticks(64) == 3 &&
          RetraceClock::guest_ticks(1000000000) == 46875000 &&
          RetraceClock::guest_ticks(UINT64_MAX) == UINT64_C(864691128455135231),
          "public guest Count-domain projection is exact across boundaries and full host range");
}
}
int main() {
    try {
        bounded_ticks(); context_leases(); opportunistic_and_pause(); failure_and_wrap(); rational_time();
        std::cout << "GTL queue, context lease, pause/reset/failure and rational clock regressions passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
