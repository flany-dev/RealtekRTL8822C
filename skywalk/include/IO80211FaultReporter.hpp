#ifndef IO80211_FAULT_REPORTER_HPP
#define IO80211_FAULT_REPORTER_HPP

#include <libkern/c++/OSObject.h>

class CCFaultReporter;

// Factory-only native type. No local allocation, subclass, or virtual overrides.
class CommonFaultReporter : public OSObject {};
class IO80211FaultReporter : public CommonFaultReporter {
public:
    static IO80211FaultReporter *allocWithParams(CCFaultReporter *reporter);
};

#endif
