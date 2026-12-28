#include "RtwConnectionLifecycle.hpp"
#include <cassert>
#include <cstring>

struct Lifecycle {
    bool suspended = false;
    bool interfaceEnabled = true;
    bool interfaceEnabledBeforeSleep = true;
    bool connected = true;
    bool queueRunning = true;
    bool interruptsEnabled = true;
    bool busMasterEnabled = true;
    bool camEmpty = false;
    bool bsdUp = true;
    unsigned h2cSequence = 0;
    unsigned h2cLastBox = 0;
    unsigned h2cWritePointer = 0;
    bool selectedMedium = true;
    bool linkActive = false;
    unsigned linkPublishOrder = 0;
    unsigned queueStartOrder = 0;
    unsigned orderCounter = 0;
    bool multicastSupported = true;
    bool controllerEnabled = true;
    bool running = true;

    void disconnect() {
        queueRunning = false;
        connected = false;
        camEmpty = true;
    }

    void disableInterface() {
        interfaceEnabled = false;
        queueRunning = false;
        if (connected) disconnect();
        else camEmpty = true;
    }

    void enableInterface() {
        if (suspended) interfaceEnabledBeforeSleep = true;
        else interfaceEnabled = true;
    }

    void reconcileBsdUp() {
        if (!suspended && !interfaceEnabled && bsdUp) enableInterface();
    }

    void suspend() {
        interfaceEnabledBeforeSleep = interfaceEnabled;
        interfaceEnabled = false;
        if (connected) disconnect();
        camEmpty = true;
        queueRunning = false;
        interruptsEnabled = false;
        busMasterEnabled = false;
        suspended = true;
        controllerEnabled = false;
        running = false;
    }

    void resume(bool success) {
        busMasterEnabled = true;
        if (!success) {
            interruptsEnabled = false;
            busMasterEnabled = false;
            interfaceEnabled = false;
            suspended = true;
            camEmpty = true;
            return;
        }
        suspended = false;
        interfaceEnabled = interfaceEnabledBeforeSleep;
        connected = false;
        queueRunning = false;
        camEmpty = true;
        interruptsEnabled = true;
    }

    bool restoreEthernetController() {
        controllerEnabled = true;
        if (!multicastSupported) {
            controllerEnabled = false;
            running = false;
            return false;
        }
        running = true;
        return true;
    }

    void firmwareDownloaded() {
        h2cSequence = 0;
        h2cLastBox = 0;
        h2cWritePointer = 0;
    }

    void activateDataPath() {
        queueRunning = true;
        queueStartOrder = ++orderCounter;
        assert(selectedMedium);
        linkActive = true;
        linkPublishOrder = ++orderCounter;
    }
};

struct PartialStart {
    bool superStarted = true;
    bool interruptsEnabled = false;
    bool busMasterEnabled = true;
    unsigned preparedMappings = 0;
    unsigned releasedMappings = 0;
    bool releasedWhileBusMastering = false;

    void allocateMapping() { preparedMappings++; }

    void fail() {
        interruptsEnabled = false;
        busMasterEnabled = false;
        while (releasedMappings < preparedMappings) {
            if (busMasterEnabled) releasedWhileBusMastering = true;
            releasedMappings++;
        }
        superStarted = false;
    }
};

struct LinkEvents {
    unsigned generation = 0;
    const char* type = "none";

    void publish(const char* nextType) {
        generation++;
        if (generation == 0) generation = 1;
        type = nextType;
    }

    void disconnect(const char* reason, bool authorized) {
        if (!authorized) return;
        bool local = reason &&
            (std::strcmp(reason, "user") == 0 ||
             std::strcmp(reason, "reconnect") == 0 ||
             std::strcmp(reason, "interface-disabled") == 0 ||
             std::strcmp(reason, "system-sleep") == 0 ||
             std::strcmp(reason, "connection-cancelled") == 0);
        publish(local ? "local-disconnect" : "disconnected");
    }
};

static void checkWakeProfile() {
    using namespace RtwConnectionLifecycle;
    WakeProfile profile = {};
    profile.arm(false);
    assert(!profile.canScan(true,false)); // No authorized profile
    profile.valid = true;
    profile.arm(false);
    assert(!profile.canScan(false,false) && !profile.canScan(true,true));
    for (unsigned i = 0; i < 3; ++i) {
        // RTC maintenance wakes can repeat or promote directly.
        assert(!(profile.canScan(true,false) && allowWake(0,9,false)));
        assert(profile.valid && profile.pending);
        profile.consume();
        profile.arm(false);
    }
    assert(!allowWake(9,15,true) && allowWake(9,15,false));
    for (unsigned i = 0; i < 3; ++i) {
        assert(profile.canScan(true,false));
        profile.scanning = true;
        assert(!profile.canScan(true,false));
        profile.consume(); // Network seen, Auth/Assoc/M1 underway
        assert(profile.valid && !profile.canScan(true,false));
        profile.arm(false); // Sleeping again mid-handshake
    }
    profile.scanning = profile.triedFullSweep = true;
    profile.arm(false);
    assert(profile.canScan(true,false) && !profile.triedFullSweep);
    profile.arm(true);
    assert(!profile.canScan(true,false));
    profile = {}; // Cancel, absent AP or deliberate disconnect
    profile.arm(false);
    assert(!profile.pending && !profile.valid);
}

static void checkFirmwarePoll() {
    using namespace RtwConnectionLifecycle;
    for (unsigned readyAt = 0; readyAt <= 1101; ++readyAt) {
        unsigned reads = 0, busyUs = 0, sleepMs = 0;
        bool ok = waitFirmwareReady(
            [&] { return reads++ == readyAt ? 0xabccf078U : 0xffffffffU; },
            [&](unsigned us) { busyUs += us; }, [&](unsigned ms) { sleepMs += ms; });
        assert(ok == (readyAt <= 1100));
        assert(reads == (ok ? readyAt + 1 : 1101));
        assert(busyUs == (readyAt < 1000 ? readyAt * 10 : 10000));
        assert(sleepMs == (readyAt <= 1000 ? 0 : ok ? readyAt - 1000 : 100));
    }
}

static void checkOutputRestart() {
    using namespace RtwConnectionLifecycle;
    OutputRestart restart = {};
    assert(!restart.scanEnded(true));
    assert(restart.keysReady());
    assert(!restart.keysReady());
    assert(restart.scanEnded(false)); // M4 drain ended before Leave
    assert(!restart.keysReady());
    assert(!restart.scanEnded(true));
    restart = {}; // Teardown invalidates a pending restart
    assert(!restart.keysReady());
}

int main() {
    using namespace RtwConnectionLifecycle;
    // Full -> sleep -> maintenance -> sleep -> maintenance -> full.
    assert(allowWake(0,15,false));
    assert(!allowWake(15,0,true));
    assert(!allowWake(0,9,false));
    assert(!allowWake(9,0,true));
    assert(!allowWake(0,9,false));
    assert(!allowWake(9,15,true));
    assert(allowWake(9,15,false));
    assert(!allowWake(15,9,true));
    assert(!allowWake(0,0,false));
    assert(!attemptExpired(1,true,true,false));
    assert(attemptExpired(1,true,false,false)); // queued across power-off
    assert(attemptExpired(1,false,false,false)); // orphaned pending result
    assert(attemptExpired(scanBudget,true,true,false));
    assert(!attemptExpired(attemptBudget-1,false,false,true));
    assert(attemptExpired(attemptBudget,false,false,true));
    RxBoundary boundary = {};
    assert(boundary.capture(500,510,2U << 16));
    for (unsigned i = 500; i < 504; ++i) assert(!boundary.reached(i));
    assert(boundary.reached(504));
    assert(boundary.capture(520,18,18U << 16) && boundary.reached(520));
    assert(!boundary.capture(521,19,0xffffffff));
    for (unsigned rp = 0; rp < 512; ++rp) {
        for (unsigned count = 0; count < 512; ++count) {
            const unsigned wp = (rp+count)%512;
            assert(boundary.capture(9000,rp,wp << 16));
            assert(!boundary.reached(8999+count) && boundary.reached(9000+count));
        }
    }
    checkWakeProfile();
    checkOutputRestart();
    checkFirmwarePoll();

    Lifecycle interfaceCycle;
    interfaceCycle.disableInterface();
    assert(!interfaceCycle.interfaceEnabled);
    assert(!interfaceCycle.connected);
    assert(!interfaceCycle.queueRunning);
    assert(interfaceCycle.camEmpty);
    interfaceCycle.enableInterface();
    assert(interfaceCycle.interfaceEnabled);
    assert(!interfaceCycle.connected);
    assert(!interfaceCycle.queueRunning);

    Lifecycle sleepCycle;
    sleepCycle.suspend();
    assert(sleepCycle.suspended);
    assert(!sleepCycle.interfaceEnabled);
    assert(!sleepCycle.interruptsEnabled);
    assert(!sleepCycle.busMasterEnabled);
    assert(sleepCycle.camEmpty);
    sleepCycle.h2cSequence = 37;
    sleepCycle.h2cLastBox = 3;
    sleepCycle.h2cWritePointer = 19;
    sleepCycle.firmwareDownloaded();
    assert(sleepCycle.h2cSequence == 0);
    assert(sleepCycle.h2cLastBox == 0);
    assert(sleepCycle.h2cWritePointer == 0);
    sleepCycle.resume(true);
    assert(!sleepCycle.suspended);
    assert(sleepCycle.interfaceEnabled);
    assert(!sleepCycle.connected);
    assert(!sleepCycle.queueRunning);
    assert(sleepCycle.interruptsEnabled);
    assert(sleepCycle.busMasterEnabled);
    assert(sleepCycle.camEmpty);
    assert(sleepCycle.restoreEthernetController());
    assert(sleepCycle.controllerEnabled);
    assert(sleepCycle.running);
    sleepCycle.activateDataPath();
    assert(sleepCycle.queueRunning);
    assert(sleepCycle.linkActive);
    assert(sleepCycle.queueStartOrder < sleepCycle.linkPublishOrder);

    Lifecycle missingFilterRestore;
    missingFilterRestore.suspend();
    missingFilterRestore.resume(true);
    missingFilterRestore.multicastSupported = false;
    assert(!missingFilterRestore.restoreEthernetController());
    assert(!missingFilterRestore.controllerEnabled);
    assert(!missingFilterRestore.running);

    Lifecycle failedResume;
    failedResume.suspend();
    failedResume.resume(false);
    assert(failedResume.suspended);
    assert(!failedResume.interfaceEnabled);
    assert(!failedResume.interruptsEnabled);
    assert(!failedResume.busMasterEnabled);
    assert(failedResume.camEmpty);

    Lifecycle retainedBsdUp;
    retainedBsdUp.disableInterface();
    assert(!retainedBsdUp.interfaceEnabled);
    retainedBsdUp.bsdUp = true;
    retainedBsdUp.reconcileBsdUp();
    assert(retainedBsdUp.interfaceEnabled);
    assert(!retainedBsdUp.connected);
    assert(!retainedBsdUp.queueRunning);

    // Every allocation boundary in start() must be safe to unwind. The PCI
    // function loses bus mastering before the first DMA mapping is released.
    for (unsigned failurePoint = 0; failurePoint <= 14; failurePoint++) {
        PartialStart start;
        for (unsigned i = 0; i < failurePoint; i++) start.allocateMapping();
        start.fail();
        assert(!start.superStarted);
        assert(!start.interruptsEnabled);
        assert(!start.busMasterEnabled);
        assert(start.releasedMappings == start.preparedMappings);
        assert(!start.releasedWhileBusMastering);
    }

    LinkEvents events;
    events.publish("connected");
    assert(events.generation == 1 && std::strcmp(events.type, "connected") == 0);
    events.disconnect("user", true);
    assert(events.generation == 2 &&
           std::strcmp(events.type, "local-disconnect") == 0);
    events.publish("connected");
    events.disconnect("peer-deauth", true);
    assert(events.generation == 4 &&
           std::strcmp(events.type, "disconnected") == 0);
    events.disconnect("timeout", false);
    assert(events.generation == 4);
    return 0;
}
