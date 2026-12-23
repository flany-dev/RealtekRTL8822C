#ifndef RTW_FAULT_REPORTER_HPP
#define RTW_FAULT_REPORTER_HPP

#include "IO80211FaultReporter.hpp"

class IOService;
class IOWorkLoop;
class CCPipe;

// The wrapper retains the stream and work loop through its native CC reporter.
// The caller owns the returned wrapper and the started data pipe.
IO80211FaultReporter *rtwCreateFaultReporter(IOService *provider, IOWorkLoop *loop, CCPipe *&pipe);
void rtwCloseFaultPipe(CCPipe *&pipe);

#endif
