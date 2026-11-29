#pragma once

#include <cstdint>
#include "can_bus.hpp"

// isotp.h bir C başlığı ve extern "C" koruması yok: biz ekliyoruz
extern "C" {
#include "isotp.h"
}

// Uygulamadaki UDS sunucusu: 0x7E0'dan istek alır, 0x7E8'den cevap verir
class UdsServer {
public:
  static constexpr uint32_t kRequestId  = 0x7E0;
  static constexpr uint32_t kResponseId = 0x7E8;

  explicit UdsServer(CanBus& can) : can_(can) {}

  void init(IsoTpCanSendFunc sendFunc);
  void onCanFrame(const CanFrame& frame);   // gelen her CAN mesajı buraya

private:
  void handleRequest(const uint8_t* req, uint16_t len);
  void handleReadDataById(const uint8_t* req, uint16_t len);
  void handleSessionControl(const uint8_t* req, uint16_t len);
  void sendResponse(const uint8_t* data, uint8_t len);
  void sendNegative(uint8_t service, uint8_t nrc);
  void enterBootloader();

  CanBus&      can_;
  IsoTpContext isotp_{};
};
