#pragma once

#include <cstdint>
#include "can_bus.hpp"
#include "fault_manager.hpp"
#include "fault_injection.hpp"

extern "C" {
#include "isotp.h"
}

// Uygulamadaki UDS sunucusu: 0x7E0'dan istek alır, 0x7E8'den cevap verir
class UdsServer {
public:
  static constexpr uint32_t kRequestId  = 0x7E0;
  static constexpr uint32_t kResponseId = 0x7E8;

  UdsServer(CanBus& can, FaultManager& faults, FaultInjection& injection)
      : can_(can), faults_(faults), injection_(injection) {}

  void init(IsoTpCanSendFunc sendFunc);
  void onCanFrame(const CanFrame& frame);

private:
  void handleRequest(const uint8_t* req, uint16_t len);
  void handleSessionControl(const uint8_t* req, uint16_t len);
  void handleReadDataById(const uint8_t* req, uint16_t len);
  void handleReadDtc(const uint8_t* req, uint16_t len);
  void handleClearDtc(const uint8_t* req, uint16_t len);
  void handleRoutineControl(const uint8_t* req, uint16_t len);
  void sendResponse(const uint8_t* data, uint8_t len);
  void sendNegative(uint8_t service, uint8_t nrc);
  void enterBootloader();

  CanBus&         can_;
  FaultManager&   faults_;
  FaultInjection& injection_;
  IsoTpContext    isotp_{};
};
