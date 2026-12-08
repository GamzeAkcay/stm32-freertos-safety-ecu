#pragma once

#include <cstdint>
#include "main.h"
#include "FreeRTOS.h"
#include "event_groups.h"

// Denetleyici: bütün task'lar "yaşıyorum" demedikçe bağımsız watchdog'u (IWDG) beslemez
class Watchdog {
public:
  static constexpr EventBits_t kTilt      = 1u << 0;
  static constexpr EventBits_t kHeartbeat = 1u << 1;
  static constexpr EventBits_t kCanRx     = 1u << 2;
  static constexpr EventBits_t kAll       = kTilt | kHeartbeat | kCanRx;

  explicit Watchdog(IWDG_HandleTypeDef& iwdg) : iwdg_(iwdg) {}

  bool init();
  void start(UBaseType_t priority);
  void checkIn(EventBits_t bit) { xEventGroupSetBits(group_, bit); }   // "yaşıyorum"

private:
  static void taskEntry(void* arg);
  void run();

  IWDG_HandleTypeDef& iwdg_;
  EventGroupHandle_t  group_ = nullptr;
};
