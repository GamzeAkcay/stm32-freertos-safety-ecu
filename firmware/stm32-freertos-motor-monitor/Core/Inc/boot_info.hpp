#pragma once

#include <cstdint>
#include "main.h"

// Bootloader ile paylaşılan CCM RAM alanı (reset sonrası silinmez, elektrik kesilince silinir)
//   0x10000000  "PROG" isteği: bootloader'da kal (uds_server.cpp)
//   0x10000004  bootloader'ın geçerlilik işareti
//   0x10000008  reset nedeni: bootloader açılışta RCC->CSR'yi buraya kopyalar
//   0x1000000C  onaylanmamış açılış sayısı: bootloader artırır, uygulama sıfırlar
namespace boot_info {

inline volatile uint32_t& resetCauseRaw() { return *reinterpret_cast<volatile uint32_t*>(0x10000008); }
inline volatile uint32_t& bootCount()     { return *reinterpret_cast<volatile uint32_t*>(0x1000000C); }

enum class ResetCause : uint8_t {
  Unknown  = 0,
  PowerOn  = 1,
  Watchdog = 2,
  Software = 3,
  ResetPin = 4,
};

// Sıra önemli: watchdog ve yazılım reseti NRST pin bayrağını da kaldırır
inline ResetCause resetCause()
{
  const uint32_t csr = resetCauseRaw();
  if (csr & RCC_CSR_IWDGRSTF)                    return ResetCause::Watchdog;
  if (csr & RCC_CSR_SFTRSTF)                     return ResetCause::Software;
  if (csr & (RCC_CSR_PORRSTF | RCC_CSR_BORRSTF)) return ResetCause::PowerOn;
  if (csr & RCC_CSR_PINRSTF)                     return ResetCause::ResetPin;
  return ResetCause::Unknown;
}

// Uygulama sağlıklı açıldı: bootloader'ın sayacını sıfırla
inline void confirmBoot() { bootCount() = 0; }

}  // namespace boot_info
