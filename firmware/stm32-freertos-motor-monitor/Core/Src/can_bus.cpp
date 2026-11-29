#include "can_bus.hpp"
#include <cstring>

bool CanBus::init()
{
  // Kuyruk ve mutex başlangıçta bir kez oluşturulur (scheduler başlamadan önce)
  rxQueue_ = xQueueCreate(16, sizeof(CanFrame));
  txMutex_ = xSemaphoreCreateMutex();
  if (rxQueue_ == nullptr || txMutex_ == nullptr) {
    return false;
  }

  // Filtre: maske 0 = bütün standart ID'leri kabul et, FIFO0'a koy
  CAN_FilterTypeDef f = {};
  f.FilterBank           = 0;
  f.FilterMode           = CAN_FILTERMODE_IDMASK;
  f.FilterScale          = CAN_FILTERSCALE_32BIT;
  f.FilterIdHigh         = 0;
  f.FilterIdLow          = 0;
  f.FilterMaskIdHigh     = 0;
  f.FilterMaskIdLow      = 0;
  f.FilterFIFOAssignment = CAN_FILTER_FIFO0;
  f.FilterActivation     = ENABLE;
  f.SlaveStartFilterBank = 14;

  if (HAL_CAN_ConfigFilter(&hcan_, &f) != HAL_OK) return false;
  if (HAL_CAN_Start(&hcan_) != HAL_OK) return false;
  if (HAL_CAN_ActivateNotification(&hcan_, CAN_IT_RX_FIFO0_MSG_PENDING) != HAL_OK) return false;
  return true;
}

bool CanBus::send(uint32_t id, const uint8_t* data, uint8_t len, TickType_t timeout)
{
  if (len > 8) {
    return false;
  }

  // Sadece bir task aynı anda CAN'e yazabilir
  if (xSemaphoreTake(txMutex_, timeout) != pdTRUE) {
    return false;
  }

  // 3 gönderim kutusundan (mailbox) biri boşalana kadar bekle
  const TickType_t start = xTaskGetTickCount();
  while (HAL_CAN_GetTxMailboxesFreeLevel(&hcan_) == 0) {
    if ((xTaskGetTickCount() - start) >= timeout) {
      xSemaphoreGive(txMutex_);
      return false;
    }
    vTaskDelay(1);
  }

  CAN_TxHeaderTypeDef h = {};
  h.StdId = id;
  h.IDE   = CAN_ID_STD;
  h.RTR   = CAN_RTR_DATA;
  h.DLC   = len;

  uint8_t buf[8] = {};
  if (len > 0) {
    std::memcpy(buf, data, len);
  }

  uint32_t mailbox = 0;
  const bool ok = (HAL_CAN_AddTxMessage(&hcan_, &h, buf, &mailbox) == HAL_OK);

  xSemaphoreGive(txMutex_);
  return ok;
}

bool CanBus::receive(CanFrame& frame, TickType_t timeout)
{
  return xQueueReceive(rxQueue_, &frame, timeout) == pdTRUE;
}

void CanBus::onRxInterrupt()
{
  CAN_RxHeaderTypeDef h;
  CanFrame f;
  BaseType_t woken = pdFALSE;

  // FIFO0'daki bütün mesajları boşalt (en fazla 3)
  while (HAL_CAN_GetRxFifoFillLevel(&hcan_, CAN_RX_FIFO0) > 0) {
    if (HAL_CAN_GetRxMessage(&hcan_, CAN_RX_FIFO0, &h, f.data) != HAL_OK) {
      break;
    }
    if (h.IDE != CAN_ID_STD) {
      continue;   // sadece standart (11 bit) ID'ler
    }
    f.id  = h.StdId;
    f.len = static_cast<uint8_t>(h.DLC);
    xQueueSendFromISR(rxQueue_, &f, &woken);   // kuyruk doluysa mesaj düşer
  }

  portYIELD_FROM_ISR(woken);
}
