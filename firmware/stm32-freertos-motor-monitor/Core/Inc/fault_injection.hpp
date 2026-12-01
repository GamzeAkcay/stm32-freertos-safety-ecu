#pragma once

#include <atomic>

// Test özelliği: donanıma dokunmadan sensör girdisini taklit eder (UDS 0x31)
// Üretim yazılımında derlemeden çıkarılır; burada demo ve HIL testi için açık
struct FaultInjection {
  std::atomic<bool> rollover{false};
};
