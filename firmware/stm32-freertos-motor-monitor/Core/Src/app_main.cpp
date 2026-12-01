#include "app_main.h"
#include "main.h"
#include "FreeRTOS.h"
#include "task.h"
#include "can_bus.hpp"
#include "uds_server.hpp"
#include "fault_manager.hpp"
#include "fault_injection.hpp"

extern "C" {
extern SPI_HandleTypeDef hspi1;
extern CAN_HandleTypeDef hcan1;
}

namespace {

// ------------------------------------------------------------ TiltMonitor
// LIS3DSH'i 10 ms'de bir okur, devrilmeyi debounce eder ve FaultManager'a bildirir
class TiltMonitor {
public:
  TiltMonitor(SPI_HandleTypeDef& spi, FaultManager& faults, const FaultInjection& injection)
      : spi_(spi), faults_(faults), injection_(injection) {}

  void start(UBaseType_t priority) {
    xTaskCreate(&TiltMonitor::taskEntry, "Tilt", 256, this, priority, nullptr);
  }

private:
  static constexpr int16_t  kTiltLimit      = 11800;  // ~45 derece (1 g ~ 16700)
  static constexpr uint32_t kConfirmSamples = 50;     // 50 x 10 ms = 500 ms
  static constexpr uint8_t  kRegWhoAmI      = 0x0F;
  static constexpr uint8_t  kExpectedId     = 0x3F;   // LIS3DSH kimliği
  static constexpr uint8_t  kRegCtrl4       = 0x20;
  static constexpr uint8_t  kCtrl4Value     = 0x67;   // 100 Hz, X/Y/Z açık
  static constexpr uint8_t  kRegOutX        = 0x28;
  static constexpr uint8_t  kRegOutY        = 0x2A;

  static void taskEntry(void* arg) { static_cast<TiltMonitor*>(arg)->run(); }

  void run() {
    __HAL_SPI_ENABLE(&spi_);          // ilk aktarımdan önce SPI'ı aç (0xFF hatası)
    vTaskDelay(pdMS_TO_TICKS(10));

    if (readReg(kRegWhoAmI) != kExpectedId) {
      setLeds(false, true);           // sensör cevap vermiyor: kırmızı yak ve dur
      for (;;) { vTaskDelay(pdMS_TO_TICKS(1000)); }
    }
    writeReg(kRegCtrl4, kCtrl4Value);

    TickType_t lastWake = xTaskGetTickCount();
    for (;;) {
      // Gerçek sensör ya da test enjeksiyonu: ikisinden biri "eğik" diyorsa eğik say
      const bool tilted = injection_.rollover.load() ||
                          isTilted(readAxis(kRegOutX), readAxis(kRegOutY));

      // Debounce: kesintisiz eğimi say, bir kez bile düzse sıfırla
      if (tilted) {
        if (tiltCount_ < kConfirmSamples) { tiltCount_++; }
      } else {
        tiltCount_ = 0;
      }

      // Kararı FaultManager veriyor: biz sadece "şu an onaylı devrilme var mı" diyoruz
      faults_.reportRollover(tiltCount_ >= kConfirmSamples);

      const bool latched = faults_.isLatched();
      setLeds(!latched, latched);
      vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(10));
    }
  }

  static bool isTilted(int16_t x, int16_t y) {
    return x > kTiltLimit || x < -kTiltLimit || y > kTiltLimit || y < -kTiltLimit;
  }

  uint8_t readReg(uint8_t reg) {
    uint8_t tx = reg | 0x80;          // en üst bit 1 = okuma
    uint8_t rx = 0;
    csLow();
    HAL_SPI_Transmit(&spi_, &tx, 1, 10);
    HAL_SPI_Receive(&spi_, &rx, 1, 10);
    csHigh();
    return rx;
  }

  void writeReg(uint8_t reg, uint8_t val) {
    uint8_t tx[2] = { static_cast<uint8_t>(reg & 0x7F), val };   // en üst bit 0 = yazma
    csLow();
    HAL_SPI_Transmit(&spi_, tx, 2, 10);
    csHigh();
  }

  int16_t readAxis(uint8_t regLow) {
    const uint8_t lo = readReg(regLow);
    const uint8_t hi = readReg(static_cast<uint8_t>(regLow + 1));
    return static_cast<int16_t>((hi << 8) | lo);
  }

  static void csLow()  { HAL_GPIO_WritePin(GPIOE, GPIO_PIN_3, GPIO_PIN_RESET); }
  static void csHigh() { HAL_GPIO_WritePin(GPIOE, GPIO_PIN_3, GPIO_PIN_SET); }

  static void setLeds(bool green, bool red) {
    HAL_GPIO_WritePin(GPIOD, GPIO_PIN_12, green ? GPIO_PIN_SET : GPIO_PIN_RESET);
    HAL_GPIO_WritePin(GPIOD, GPIO_PIN_14, red ? GPIO_PIN_SET : GPIO_PIN_RESET);
  }

  SPI_HandleTypeDef&    spi_;
  FaultManager&         faults_;
  const FaultInjection& injection_;
  uint32_t              tiltCount_ = 0;
};

// -------------------------------------------------------------- Heartbeat
// Her 100 ms'de bir 0x100: [durum, çalışma süresi (ms, 4 byte)]
class Heartbeat {
public:
  Heartbeat(CanBus& can, const FaultManager& faults) : can_(can), faults_(faults) {}

  void start(UBaseType_t priority) {
    xTaskCreate(&Heartbeat::taskEntry, "Heartbeat", 256, this, priority, nullptr);
  }

private:
  static constexpr uint32_t kId = 0x100;

  static void taskEntry(void* arg) { static_cast<Heartbeat*>(arg)->run(); }

  void run() {
    TickType_t lastWake = xTaskGetTickCount();
    for (;;) {
      const uint32_t uptime = xTaskGetTickCount();   // 1 tick = 1 ms
      const uint8_t data[5] = {
        static_cast<uint8_t>(faults_.isLatched() ? 1 : 0),
        static_cast<uint8_t>(uptime >> 24),
        static_cast<uint8_t>(uptime >> 16),
        static_cast<uint8_t>(uptime >> 8),
        static_cast<uint8_t>(uptime),
      };
      can_.send(kId, data, sizeof(data), pdMS_TO_TICKS(10));
      vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(100));
    }
  }

  CanBus&             can_;
  const FaultManager& faults_;
};

// -------------------------------------------------------------- CanRouter
// Gelen CAN mesajlarını kuyruktan alır ve ilgili modüle dağıtır
class CanRouter {
public:
  CanRouter(CanBus& can, UdsServer& uds) : can_(can), uds_(uds) {}

  void start(UBaseType_t priority) {
    xTaskCreate(&CanRouter::taskEntry, "CanRx", 512, this, priority, nullptr);
  }

private:
  static void taskEntry(void* arg) { static_cast<CanRouter*>(arg)->run(); }

  void run() {
    CanFrame f;
    for (;;) {
      if (can_.receive(f, portMAX_DELAY)) {
        HAL_GPIO_TogglePin(GPIOD, GPIO_PIN_15);   // mavi: mesaj geldi
        uds_.onCanFrame(f);
      }
    }
  }

  CanBus&    can_;
  UdsServer& uds_;
};

// Statik nesneler: new yok, program başlarken bir kez oluşturulur
CanBus         canBus(hcan1);
FaultManager   faultManager;
FaultInjection faultInjection;
TiltMonitor    tiltMonitor(hspi1, faultManager, faultInjection);
Heartbeat      heartbeat(canBus, faultManager);
UdsServer      udsServer(canBus, faultManager, faultInjection);
CanRouter      canRouter(canBus, udsServer);

// ISO-TP'nin Flow Control göndermek için kullandığı fonksiyon
void udsCanSend(const uint8_t* data, uint8_t len)
{
  canBus.send(UdsServer::kResponseId, data, len, pdMS_TO_TICKS(10));
}

}  // namespace

extern "C" void app_main(void)
{
  if (!canBus.init() || !faultManager.init()) {
    Error_Handler();
  }
  udsServer.init(udsCanSend);
  tiltMonitor.start(4);
  canRouter.start(3);
  heartbeat.start(2);
}

// Buton (main.c): yerel "arızayı temizle", UDS 0x14 ile aynı kural
extern "C" void app_request_clear(void)
{
  faultManager.clear();
}

// CAN kesmesi: HAL bu fonksiyonu çağırır. Adı birebir aynı olmalı, extern "C" şart
extern "C" void HAL_CAN_RxFifo0MsgPendingCallback(CAN_HandleTypeDef* hcan)
{
  if (hcan == &hcan1) {
    canBus.onRxInterrupt();
  }
}
