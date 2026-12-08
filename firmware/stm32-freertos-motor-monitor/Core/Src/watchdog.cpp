#include "watchdog.hpp"
#include "boot_info.hpp"

namespace {
constexpr TickType_t kWindow         = pdMS_TO_TICKS(200);   // her task bu sürede en az bir kez check-in yapmalı
constexpr uint32_t   kConfirmWindows = 25;                   // 25 x 200 ms = 5 s sağlıklı -> açılış onaylandı
}

bool Watchdog::init()
{
  group_ = xEventGroupCreate();
  return group_ != nullptr;
}

void Watchdog::start(UBaseType_t priority)
{
  xTaskCreate(&Watchdog::taskEntry, "Watchdog", 256, this, priority, nullptr);
}

void Watchdog::taskEntry(void* arg)
{
  static_cast<Watchdog*>(arg)->run();
}

void Watchdog::run()
{
  uint32_t healthyWindows = 0;
  bool confirmed = false;
  TickType_t lastWake = xTaskGetTickCount();

  for (;;) {
    vTaskDelayUntil(&lastWake, kWindow);

    // Son 200 ms'de kim check-in yaptı? Oku ve sıfırla (dönen değer: silinmeden önceki bitler)
    const EventBits_t seen = xEventGroupClearBits(group_, kAll);
    if ((seen & kAll) != kAll) {
      continue;   // en az bir task susmuş: besleme yok, IWDG kartı resetleyecek
    }

    HAL_IWDG_Refresh(&iwdg_);

    if (!confirmed && ++healthyWindows >= kConfirmWindows) {
      boot_info::confirmBoot();   // 5 s sağlıklı çalıştık: bootloader'ın sayacını sıfırla
      confirmed = true;
    }
  }
}
