#pragma once

#include <cstdint>
#include "FreeRTOS.h"
#include "semphr.h"

// Arıza yöneticisi: debounce edilmiş arıza bilgisini alır, kilitler ve DTC olarak sunar
class FaultManager {
public:
  // UDS DTC (3 byte): B1001-00, gövde ("B") grubundan devrilme kodu
  static constexpr uint32_t kDtcRollover = 0x900100;

  // DTC durum byte'ı bitleri (ISO 14229)
  static constexpr uint8_t kStatusTestFailed = 0x01;   // arıza şu an var
  static constexpr uint8_t kStatusConfirmed  = 0x08;   // arıza onaylandı ve kayıtlı
  static constexpr uint8_t kStatusAvailabilityMask = kStatusTestFailed | kStatusConfirmed;

  enum class State : uint8_t {
    Ok,       // arıza yok
    Active,   // arıza şu an var: silinemez
    Stored,   // arıza geçti ama kayıt duruyor: silinmeyi bekliyor
  };

  bool    init();
  void    reportRollover(bool present);   // TiltMonitor her 10 ms'de çağırır
  bool    clear();                        // UDS 0x14 ya da buton: aktif değilse siler
  bool    isLatched() const;              // Active ya da Stored
  uint8_t rolloverStatus() const;         // DTC durum byte'ı (0 = kayıt yok)

private:
  SemaphoreHandle_t mutex_ = nullptr;
  State state_ = State::Ok;
};
