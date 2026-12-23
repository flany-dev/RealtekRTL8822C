#ifndef IO80211_DEPENDENCIES_HPP
#define IO80211_DEPENDENCIES_HPP

#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOCommandGate.h>

class IO80211WorkQueue : public IOWorkLoop {
public:
    static IO80211WorkQueue *workQueue();
};

class IO80211PostOffice : public OSObject {
public:
    static IO80211PostOffice *allocWithParams(IO80211WorkQueue *wq);
};

class IO80211CommandGate : public IOCommandGate {
public:
    static IO80211CommandGate *allocWithParams(OSObject *owner, IO80211WorkQueue *wq);
};

class IO80211IORecursiveLock : public OSObject {
public:
    static IO80211IORecursiveLock *allocWithParams(IO80211WorkQueue *wq);
};

#endif // IO80211_DEPENDENCIES_HPP
