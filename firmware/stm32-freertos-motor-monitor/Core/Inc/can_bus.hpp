#pragma once

#include <cstdint>
#include "main.h"
#include "FreeRTOS.h"
#include "queue.h"
#include "semphr.h"

struct CanFrame {
  uint32_t id;
  uint8_t  len;
  uint8_t  data[8];
};

// CAN donanımını saran sınıf: kesmeyle alma (ISR -> kuyruk), mutex ile gönderme
class CanBus {
public:
  explicit CanBus(CAN_HandleTypeDef& hcan) : hcan_(hcan) {}

  bool init();                                                       // kuyruk, mutex, filtre, başlat
  bool send(uint32_t id, const uint8_t* data, uint8_t len, TickType_t timeout);
  bool receive(CanFrame& frame, TickType_t timeout);                 // kuyruktan bir mesaj al

  void onRxInterrupt();                                              // sadece kesmeden çağrılır

private:
  CAN_HandleTypeDef& hcan_;
  QueueHandle_t      rxQueue_ = nullptr;
  SemaphoreHandle_t  txMutex_ = nullptr;
};
