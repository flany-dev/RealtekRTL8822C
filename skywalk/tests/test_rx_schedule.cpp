#include "RtwRxSchedule.hpp"
#include <assert.h>
#include <stdio.h>

int main() {
    RtwRxSchedule schedule;
    assert(!schedule.intervalMS(true));
    schedule.start();
    assert(schedule.intervalMS(false) == 20 && schedule.intervalMS(true) == 1);
    schedule.observe(true, false); // Spurious interrupt.
    assert(!schedule.delivering());
    schedule.observe(true, true);
    assert(schedule.delivering() && schedule.intervalMS(true) == 4);
    schedule.observe(false, false); // Idle watchdog tick.
    assert(schedule.delivering());
    schedule.observe(false, true); // The timer had to collect an event.
    assert(!schedule.delivering() && schedule.intervalMS(true) == 1);
    schedule.observe(true, true);
    schedule.stop();
    schedule.observe(true, true); // A delayed callback cannot reopen the epoch.
    assert(!schedule.intervalMS(false) && !schedule.intervalMS(true) && !schedule.delivering());
    schedule.start();
    assert(schedule.intervalMS(true) == 1);
    puts("RX schedule: MSI delivery, lost event fallback, stale callbacks and restart passed.");
}
