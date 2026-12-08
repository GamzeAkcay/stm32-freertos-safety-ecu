#include "uds_server.hpp"
#include "boot_info.hpp"
#include "main.h"
#include "FreeRTOS.h"
#include "task.h"
#include <cstring>

namespace {

// F189: yazılım sürümü (4 karakter: cevap tek çerçeveye sığmalı)
constexpr uint8_t kSwVersion[4] = { 'v', '1', '.', '4' };

// Bootloader'a bırakılan not: CCM RAM'in başı, reset sonrası silinmez
volatile uint32_t* const kBootRequest = reinterpret_cast<volatile uint32_t*>(0x10000000);
constexpr uint32_t kBootRequestMagic  = 0x50524F47;   // ASCII "PROG"

// UDS servis numaraları
constexpr uint8_t kSidSessionControl = 0x10;
constexpr uint8_t kSidClearDtc       = 0x14;
constexpr uint8_t kSidReadDtc        = 0x19;
constexpr uint8_t kSidReadDataById   = 0x22;
constexpr uint8_t kSidRoutineControl = 0x31;
constexpr uint8_t kNegativeResponse  = 0x7F;

// Hata kodları (NRC: Negative Response Code)
constexpr uint8_t kNrcServiceNotSupported     = 0x11;
constexpr uint8_t kNrcSubFunctionNotSupported = 0x12;
constexpr uint8_t kNrcIncorrectLength         = 0x13;
constexpr uint8_t kNrcConditionsNotCorrect    = 0x22;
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
    case kSidSessionControl: handleSessionControl(req, len); break;
    case kSidClearDtc:       handleClearDtc(req, len);       break;
    case kSidReadDtc:        handleReadDtc(req, len);        break;
    case kSidReadDataById:   handleReadDataById(req, len);   break;
    case kSidRoutineControl: handleRoutineControl(req, len); break;
    default:                 sendNegative(req[0], kNrcServiceNotSupported); break;
  }
}

// 10 01 -> 50 01, 10 02 -> 50 02 + bootloader'a geç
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

// 22 F1 89 -> sürüm, 22 FD 00 -> son reset nedeni, 22 FD 01 -> onaylanmamış açılış sayısı
void UdsServer::handleReadDataById(const uint8_t* req, uint16_t len)
{
  if (len != 3) {
    sendNegative(kSidReadDataById, kNrcIncorrectLength);
    return;
  }
  const uint16_t did = static_cast<uint16_t>((req[1] << 8) | req[2]);

  if (did == 0xF189) {
    uint8_t resp[7] = { 0x62, req[1], req[2] };
    std::memcpy(&resp[3], kSwVersion, sizeof(kSwVersion));
    sendResponse(resp, sizeof(resp));
  } else if (did == 0xFD00) {
    const uint8_t resp[4] = { 0x62, req[1], req[2],
                              static_cast<uint8_t>(boot_info::resetCause()) };
    sendResponse(resp, sizeof(resp));
  } else if (did == 0xFD01) {
    const uint32_t n = boot_info::bootCount();
    const uint8_t resp[4] = { 0x62, req[1], req[2],
                              static_cast<uint8_t>(n > 255 ? 255 : n) };
    sendResponse(resp, sizeof(resp));
  } else {
    sendNegative(kSidReadDataById, kNrcRequestOutOfRange);
  }
}

// 19 02 <maske> -> 59 02 <desteklenen bitler> [DTC (3 byte) + durum]
void UdsServer::handleReadDtc(const uint8_t* req, uint16_t len)
{
  if (len != 3) {
    sendNegative(kSidReadDtc, kNrcIncorrectLength);
    return;
  }
  if (req[1] != 0x02) {   // sadece reportDTCByStatusMask
    sendNegative(kSidReadDtc, kNrcSubFunctionNotSupported);
    return;
  }

  const uint8_t mask   = req[2];
  const uint8_t status = faults_.rolloverStatus();

  uint8_t resp[7] = { 0x59, 0x02, FaultManager::kStatusAvailabilityMask };
  uint8_t n = 3;
  if ((status & mask) != 0) {
    resp[n++] = static_cast<uint8_t>(FaultManager::kDtcRollover >> 16);
    resp[n++] = static_cast<uint8_t>(FaultManager::kDtcRollover >> 8);
    resp[n++] = static_cast<uint8_t>(FaultManager::kDtcRollover);
    resp[n++] = status;
  }
  sendResponse(resp, n);
}

// 14 FF FF FF -> 54 (silindi) ya da 7F 14 22 (arıza hâlâ aktif)
void UdsServer::handleClearDtc(const uint8_t* req, uint16_t len)
{
  if (len != 4) {
    sendNegative(kSidClearDtc, kNrcIncorrectLength);
    return;
  }
  if (req[1] != 0xFF || req[2] != 0xFF || req[3] != 0xFF) {   // sadece "hepsi"
    sendNegative(kSidClearDtc, kNrcRequestOutOfRange);
    return;
  }
  if (!faults_.clear()) {
    sendNegative(kSidClearDtc, kNrcConditionsNotCorrect);
    return;
  }
  const uint8_t resp[1] = { 0x54 };
  sendResponse(resp, sizeof(resp));
}

// 31 01/02 F0 01 -> devrilme taklidi başlat/durdur
// 31 01/02 F0 02 -> TiltMonitor task'ını kilitle/bırak (watchdog testi)
void UdsServer::handleRoutineControl(const uint8_t* req, uint16_t len)
{
  if (len != 4) {
    sendNegative(kSidRoutineControl, kNrcIncorrectLength);
    return;
  }
  const uint8_t  sub = req[1];
  const uint16_t rid = static_cast<uint16_t>((req[2] << 8) | req[3]);

  std::atomic<bool>* target = nullptr;
  if (rid == 0xF001) {
    target = &injection_.rollover;
  } else if (rid == 0xF002) {
    target = &injection_.hangTilt;
  } else {
    sendNegative(kSidRoutineControl, kNrcRequestOutOfRange);
    return;
  }

  if (sub == 0x01) {
    target->store(true);
  } else if (sub == 0x02) {
    target->store(false);
  } else {
    sendNegative(kSidRoutineControl, kNrcSubFunctionNotSupported);
    return;
  }
  const uint8_t resp[4] = { 0x71, sub, req[2], req[3] };
  sendResponse(resp, sizeof(resp));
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
  vTaskDelay(pdMS_TO_TICKS(20));
  __HAL_RCC_CCMDATARAMEN_CLK_ENABLE();
  *kBootRequest = kBootRequestMagic;
  NVIC_SystemReset();
}
