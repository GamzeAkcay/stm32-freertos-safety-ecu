#pragma once

#include <atomic>

// Test özellikleri: donanıma dokunmadan arızayı taklit eder (UDS 0x31)

struct FaultInjection {
  std::atomic<bool> rollover{false};   // F001: devrilme taklidi
  std::atomic<bool> hangTilt{false};   // F002: TiltMonitor task'ını kilitle (watchdog testi)
};
