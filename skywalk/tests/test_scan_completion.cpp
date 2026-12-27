#include "RtwScanCompletion.hpp"
#include "RtwPassiveScan.hpp"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <array>

using Request = std::array<uint8_t, 0x1318>;

static void put32(Request &request, size_t at, uint32_t word) {
    for (unsigned i = 0; i < 4; ++i) request[at + i] = uint8_t(word >> (i * 8));
}

static void channel(Request &request, size_t index, uint32_t primary, uint32_t flags) {
    put32(request, 0x58 + index * 12, 1);
    put32(request, 0x5c + index * 12, primary);
    put32(request, 0x60 + index * 12, flags);
}

static void deadlineAndOneShot() {
    RtwScanCompletion state;
    RtwScanCompletion::Delivery delivery = {};
    assert(!state.takeDue(100, delivery));
    assert(!state.schedule(101, -1, true));
    assert(state.schedule(150, 0, false));
    assert(!state.schedule(151, 0, false));
    assert(!state.takeDue(149, delivery));
    assert(state.takeDue(150, delivery));
    assert(delivery.status == 0);
    assert(state.isCurrent(delivery));
    assert(!state.takeDue(151, delivery));
}

static void abortSupersedesSuccess() {
    RtwScanCompletion state;
    RtwScanCompletion::Delivery delivery = {};
    assert(state.schedule(150, 0, false));
    assert(state.schedule(120, -1, true));
    assert(!state.takeDue(119, delivery));
    assert(state.takeDue(120, delivery));
    assert(delivery.status == -1);
    assert(!state.takeDue(150, delivery));
}

static void staleCallbackCannotFinishNewRequestEarly() {
    RtwScanCompletion state;
    RtwScanCompletion::Delivery old = {}, next = {};
    assert(state.schedule(150, 0, false));
    assert(state.schedule(120, -1, true));
    assert(state.takeDue(120, old));
    assert(state.schedule(200, 0, false));
    assert(!state.takeDue(150, next));
    assert(!state.isCurrent(old));
    state.deliveryFailed(old);
    assert(state.phase() == RtwScanCompletion::Phase::Armed);
    assert(state.takeDue(200, next));
    assert(next.status == 0);
    assert(next.generation != old.generation);
}

static void deliveryFailureKeepsRequestForAbort() {
    RtwScanCompletion state;
    RtwScanCompletion::Delivery delivery = {};
    assert(state.schedule(150, 0, false));
    assert(state.takeDue(150, delivery));
    state.deliveryFailed(delivery);
    assert(state.phase() == RtwScanCompletion::Phase::Failed);
    assert(!state.schedule(200, 0, false));
    assert(!state.takeDue(200, delivery));
    assert(state.schedule(201, -1, true));
    assert(state.takeDue(201, delivery));
    assert(delivery.status == -1);
}

static void schedulingFailuresNeverEmitSuccess() {
    RtwScanCompletion state;
    RtwScanCompletion::Delivery delivery = {};
    assert(state.schedule(150, 0, false));
    state.schedulingFailed(false);
    assert(!state.takeDue(150, delivery));
    assert(state.schedule(200, 0, false));
    assert(state.schedule(190, -1, true));
    state.schedulingFailed(true);
    assert(!state.takeDue(200, delivery));
    assert(state.phase() == RtwScanCompletion::Phase::Failed);
}

static void reentrantCompletionCannotOverwriteNewGeneration() {
    RtwScanCompletion state;
    RtwScanCompletion::Delivery old = {}, next = {};
    assert(state.schedule(100, 0, false));
    assert(state.takeDue(100, old));
    assert(state.schedule(200, 0, false));
    assert(state.takeDue(200, next));
    state.deliveryFailed(old);
    assert(state.isCurrent(next));
}

static void stopInvalidatesEveryCallback() {
    RtwScanCompletion state;
    RtwScanCompletion::Delivery delivery = {};
    assert(state.schedule(100, 0, false));
    assert(state.takeDue(100, delivery));
    state.stop();
    state.deliveryFailed(delivery);
    assert(state.phase() == RtwScanCompletion::Phase::Stopped);
    assert(!state.isCurrent(delivery));
    assert(!state.schedule(101, 0, false));
    assert(!state.schedule(101, -1, true));
    assert(!state.takeDue(200, delivery));

    RtwScanCompletion armed;
    assert(armed.schedule(100, 0, false));
    armed.stop();
    assert(!armed.takeDue(200, delivery));
}

static void requestedChannelPlan() {
    Request request = {};
    RtwPassiveScan::Plan plan;
    assert(RtwPassiveScan::decode(request.data(), request.size(), plan));
    const uint8_t expected[] = {1,2,3,4,5,6,7,8,9,10,11,12,13,
        36,40,44,48,52,56,60,64,100,104,108,112,116,120,124,128,132,136,140,144,
        149,153,157,161,165};
    assert(plan.count == sizeof(expected) && plan.dwellMS == 110);
    assert(memcmp(plan.channels, expected, sizeof(expected)) == 0);
    put32(request, 0x54, 3); put32(request, 0x4c, 220);
    channel(request, 0, 2, 0x8);
    channel(request, 1, 36, 0x10);
    channel(request, 2, 2, 0x8);
    assert(RtwPassiveScan::decode(request.data(), request.size(), plan));
    assert(plan.count == 2 && plan.channels[0] == 2 && plan.channels[1] == 36);
    assert(plan.dwellMS == 220 && !plan.contains(1));
    put32(request, 0x4c, 20); // Active dwell cannot shorten the passive dwell.
    assert(RtwPassiveScan::decode(request.data(), request.size(), plan));
    assert(plan.dwellMS == 110);
    put32(request, 0x54, 400);
    for (size_t i = 0; i < 400; ++i) channel(request, i, 6, 0x408);
    assert(RtwPassiveScan::decode(request.data(), request.size(), plan));
    assert(plan.count == 1 && plan.channels[0] == 6);
}

static void invalidRequestDoesNotPublishPartialPlan() {
    RtwPassiveScan::Plan plan;
    plan.channels[0] = 149; plan.count = 1; plan.dwellMS = 222;
    const auto before = plan;
    auto rejects = [&](const void *data, size_t bytes) {
        assert(!RtwPassiveScan::decode(data, bytes, plan));
        assert(plan.count == before.count && plan.dwellMS == before.dwellMS);
        assert(memcmp(plan.channels, before.channels, sizeof(plan.channels)) == 0);
    };
    Request request = {};
    rejects(nullptr, request.size());
    for (size_t bytes = 0; bytes < request.size(); ++bytes) rejects(request.data(), bytes);
    put32(request, 0x54, 401); rejects(request.data(), request.size());
    put32(request, 0x54, 2); channel(request, 0, 6, 0x8);
    for (uint32_t flags : {0U, 0x8U, 0x18U, 0x2010U}) {
        channel(request, 1, 36, flags); rejects(request.data(), request.size());
    }
    for (uint32_t primary : {0U, 14U, 35U, 68U, 145U, 166U, 65536U}) {
        channel(request, 1, primary, 0x10); rejects(request.data(), request.size());
    }
    channel(request, 1, 2, 0x2000); rejects(request.data(), request.size());
    channel(request, 1, 2, 0x10); rejects(request.data(), request.size());
    channel(request, 1, 36, 0x10);
    put32(request, 0x4c, 1001); rejects(request.data(), request.size());
    put32(request, 0x54, 0); put32(request, 0x4c, 1000);
    rejects(request.data(), request.size()); // 38 seconds exceeds the policy budget.
}

static void boundedPlanBudget() {
    Request request = {};
    put32(request, 0x4c, 1000); put32(request, 0x54, 10);
    for (size_t i = 0; i < 11; ++i) channel(request, i, uint32_t(i + 1), 0x8);
    RtwPassiveScan::Plan plan;
    assert(RtwPassiveScan::decode(request.data(), request.size(), plan));
    assert(plan.count == 10 && plan.dwellMS == 1000);
    put32(request, 0x54, 11);
    assert(!RtwPassiveScan::decode(request.data(), request.size(), plan));
    assert(plan.count == 10);
}

static RtwPassiveScan::Plan twoChannelPlan() {
    Request request = {};
    put32(request, 0x54, 2);
    channel(request, 0, 2, 0x8); channel(request, 1, 36, 0x10);
    RtwPassiveScan::Plan plan;
    assert(RtwPassiveScan::decode(request.data(), request.size(), plan));
    return plan;
}

static void dwellsKeepOneCompletionGeneration() {
    RtwPassiveScan scan;
    RtwScanCompletion completion;
    RtwScanCompletion::Delivery delivery = {};
    scan.begin(twoChannelPlan());
    assert(completion.schedule(1, 0, false));
    auto generation = completion.generation();
    assert(scan.active() && !scan.dwelling() && scan.channel() == 2);
    scan.tuned(); assert(completion.defer(111));
    assert(!completion.takeDue(1, delivery) && scan.completed() == 0);
    // A contended RX/tune attempt extends the deadline without losing its channel.
    assert(completion.defer(113));
    assert(scan.channel() == 2 && scan.dwelling());
    assert(!completion.takeDue(111, delivery));
    scan.received(); assert(scan.active() && scan.completed() == 1 && scan.channel() == 36);
    scan.tuned(); assert(completion.defer(223));
    assert(!completion.takeDue(113, delivery));
    scan.received(); assert(!scan.active() && scan.completed() == 2);
    completion.finishWithStatus(0); assert(completion.defer(0));
    assert(completion.takeDue(223, delivery) && delivery.status == 0);
    assert(delivery.generation == generation && !completion.takeDue(224, delivery));
    assert(!completion.defer(300));
}

static void abortAndStopEndChannelVisits() {
    RtwPassiveScan scan;
    RtwScanCompletion completion;
    RtwScanCompletion::Delivery delivery = {};
    scan.begin(twoChannelPlan());
    assert(completion.schedule(1, 0, false));
    scan.tuned(); assert(completion.defer(111));
    const auto generation = completion.generation();
    scan.cancel(); assert(completion.schedule(51, -1, true));
    assert(!scan.active() && !scan.dwelling() && scan.completed() == 0);
    assert(completion.takeDue(51, delivery) && delivery.status == -1);
    assert(delivery.generation != generation && !completion.takeDue(111, delivery));
    scan.begin(twoChannelPlan()); assert(completion.schedule(200, 0, false));
    scan.cancel(); completion.stop();
    assert(!scan.active() && !completion.defer(300) && !completion.takeDue(300, delivery));
}

static void acceptedRequestTimerFailureCompletesWithError() {
    RtwPassiveScan scan;
    RtwScanCompletion completion;
    RtwScanCompletion::Delivery delivery = {};
    scan.begin(twoChannelPlan());
    assert(completion.schedule(1, 0, false));
    const auto generation = completion.generation();
    scan.tuned(); assert(completion.defer(111));
    // Rescheduling a dwell/early callback failed after the setter had returned.
    scan.cancel(); completion.finishWithStatus(-7); assert(completion.defer(0));
    assert(completion.takeDue(50, delivery) && delivery.status == -7);
    assert(delivery.generation == generation && !scan.active());
    assert(!completion.takeDue(111, delivery));
    assert(completion.schedule(300, 0, false));
}

static void splitConnectedRequests() {
    RtwPassiveScan::Visits visits;
    auto plan = twoChannelPlan();
    visits.record(36,100);
    assert(visits.schedule(plan,101)==74 && plan.count==1 && plan.channels[0]==2);
    visits.record(2,200);
    plan = twoChannelPlan();
    assert(visits.schedule(plan,201)==25 && !plan.count);
    plan = twoChannelPlan();
    assert(visits.schedule(plan,4100)==1 && plan.count==1 && plan.channels[0]==36);
    plan = twoChannelPlan();
    plan.connectedVisits(36,15);
    assert(visits.schedule(plan,4200)==1 && plan.count==1 && plan.dwellMS==15);
    plan = twoChannelPlan();
    visits = {};
    assert(visits.schedule(plan,210)==1 && plan.count==2);
}

int main() {
    splitConnectedRequests();
    deadlineAndOneShot();
    abortSupersedesSuccess();
    staleCallbackCannotFinishNewRequestEarly();
    deliveryFailureKeepsRequestForAbort();
    schedulingFailuresNeverEmitSuccess();
    reentrantCompletionCannotOverwriteNewGeneration();
    stopInvalidatesEveryCallback();
    requestedChannelPlan();
    invalidRequestDoesNotPublishPartialPlan();
    boundedPlanBudget();
    dwellsKeepOneCompletionGeneration();
    abortAndStopEndChannelVisits();
    acceptedRequestTimerFailureCompletesWithError();
    puts("Scan completion/request plan: 14 tests passed (local state only).");
}
