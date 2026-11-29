#include "uds_server.hpp"
#include "main.h"
#include "FreeRTOS.h"
#include "task.h"
#include <cstring>

namespace {

// F189: yazılım sürümü (4 karakter: cevap tek çerçeveye sığmalı)
constexpr uint8_t kSwVersion[4] = { 'v', '1', '.', '0' };

// Bootloader'a bırakılan not: CCM RAM'in başı, reset sonrası silinmez
volatile uint32_t* const kBootRequest = reinterpret_cast<volatile uint32_t*>(0x10000000);
constexpr uint32_t kBootRequestMagic  = 0x50524F47;   // ASCII "PROG"

// UDS servis numaraları
constexpr uint8_t kSidSessionControl = 0x10;
constexpr uint8_t kSidReadDataById   = 0x22;
constexpr uint8_t kNegativeResponse  = 0x7F;

// Hata kodları (NRC: Negative Response Code)
constexpr uint8_t kNrcServiceNotSupported     = 0x11;
constexpr uint8_t kNrcSubFunctionNotSupported = 0x12;
constexpr uint8_t kNrcIncorrectLength         = 0x13;
constexpr uint8_t kNrcRequestOutOfRange       = 0x31;

}  // namespace

void UdsServer::init(IsoTpCanSendFunc sendFunc)
{
  IsoTp_Init(&isotp_, sendFunc);
}

void UdsServer::onCanFrame(const CanFrame& frame)
{
  if (frame.id != kRequestId) {
    return;
  }
  if (IsoTp_OnCanFrameReceived(&isotp_, frame.data, frame.len) == ISOTP_COMPLETE) {
    handleRequest(isotp_.buffer, isotp_.received_len);
  }
}

void UdsServer::handleRequest(const uint8_t* req, uint16_t len)
{
  if (len == 0) {
    return;
  }
  switch (req[0]) {
    case kSidReadDataById:   handleReadDataById(req, len);   break;
    case kSidSessionControl: handleSessionControl(req, len); break;
    default:                 sendNegative(req[0], kNrcServiceNotSupported); break;
  }
}

// 22 F1 89 -> 62 F1 89 'v' '1' '.' '0'
void UdsServer::handleReadDataById(const uint8_t* req, uint16_t len)
{
  if (len != 3) {
    sendNegative(kSidReadDataById, kNrcIncorrectLength);
    return;
  }
  const uint16_t did = static_cast<uint16_t>((req[1] << 8) | req[2]);
  if (did != 0xF189) {
    sendNegative(kSidReadDataById, kNrcRequestOutOfRange);
    return;
  }
  uint8_t resp[7] = { 0x62, req[1], req[2] };
  std::memcpy(&resp[3], kSwVersion, sizeof(kSwVersion));
  sendResponse(resp, sizeof(resp));
}

// 10 01 -> 50 01 (normal oturum), 10 02 -> 50 02 + bootloader'a geç
void UdsServer::handleSessionControl(const uint8_t* req, uint16_t len)
{
  if (len != 2) {
    sendNegative(kSidSessionControl, kNrcIncorrectLength);
    return;
  }
  const uint8_t sub = req[1];
  if (sub == 0x01) {
    const uint8_t resp[2] = { 0x50, 0x01 };
    sendResponse(resp, sizeof(resp));
  } else if (sub == 0x02) {
    const uint8_t resp[2] = { 0x50, 0x02 };
    sendResponse(resp, sizeof(resp));
    enterBootloader();
  } else {
    sendNegative(kSidSessionControl, kNrcSubFunctionNotSupported);
  }
}

// Tek çerçeve cevap: [uzunluk, veri...], en fazla 7 byte veri
void UdsServer::sendResponse(const uint8_t* data, uint8_t len)
{
  if (len > 7) {
    return;
  }
  uint8_t frame[8] = {};
  frame[0] = len;
  std::memcpy(&frame[1], data, len);
  can_.send(kResponseId, frame, static_cast<uint8_t>(len + 1), pdMS_TO_TICKS(10));
}

void UdsServer::sendNegative(uint8_t service, uint8_t nrc)
{
  const uint8_t resp[3] = { kNegativeResponse, service, nrc };
  sendResponse(resp, sizeof(resp));
}

void UdsServer::enterBootloader()
{
  vTaskDelay(pdMS_TO_TICKS(20));             // 50 02 cevabının hatta çıkmasını bekle
  __HAL_RCC_CCMDATARAMEN_CLK_ENABLE();       // CCM RAM'in saati açık olsun
  *kBootRequest = kBootRequestMagic;         // bootloader'a not: "güncelleme modunda kal"
  NVIC_SystemReset();                        // işlemciyi yazılımla resetle
}
