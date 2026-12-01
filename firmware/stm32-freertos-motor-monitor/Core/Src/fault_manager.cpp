#include "fault_manager.hpp"

namespace {

// RAII: oluşturulunca mutex'i alır, kapsam bitince kendiliğinden bırakır
class Lock {
public:
  explicit Lock(SemaphoreHandle_t m) : m_(m) { xSemaphoreTake(m_, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(m_); }
  Lock(const Lock&) = delete;              // kopyalanamaz: mutex iki kez bırakılmasın
  Lock& operator=(const Lock&) = delete;
private:
  SemaphoreHandle_t m_;
};

}  // namespace

bool FaultManager::init()
{
  mutex_ = xSemaphoreCreateMutex();
  return mutex_ != nullptr;
}

void FaultManager::reportRollover(bool present)
{
  Lock lock(mutex_);
  if (present) {
    state_ = State::Active;
  } else if (state_ == State::Active) {
    state_ = State::Stored;     // arıza geçti, kayıt kalıyor
  }
}

bool FaultManager::clear()
{
  Lock lock(mutex_);
  if (state_ == State::Active) {
    return false;               // arıza hâlâ var: silinemez
  }
  state_ = State::Ok;
  return true;
}

bool FaultManager::isLatched() const
{
  Lock lock(mutex_);
  return state_ != State::Ok;
}

uint8_t FaultManager::rolloverStatus() const
{
  Lock lock(mutex_);
  switch (state_) {
    case State::Active: return kStatusTestFailed | kStatusConfirmed;   // 0x09
    case State::Stored: return kStatusConfirmed;                       // 0x08
    default:            return 0;
  }
}
