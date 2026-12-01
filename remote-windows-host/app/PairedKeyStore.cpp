#include "app/PairedKeyStore.hpp"

namespace remotewindows::app {

void PairedKeyStore::acquire(const std::string& key_hex) {
  if (key_hex.empty()) return;
  std::function<void(const std::string&)> on_new;
  {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = counts_.find(key_hex);
    if (it == counts_.end()) {
      counts_.emplace(key_hex, 1);
      on_new = on_new_key_;  // 0 -> 1 transition (copy: it may re-enter)
    } else {
      it->second++;
    }
    latest_ = key_hex;
  }
  if (on_new) on_new(key_hex);
}

void PairedKeyStore::release(const std::string& key_hex) {
  if (key_hex.empty()) return;
  std::lock_guard<std::mutex> lk(mu_);
  auto it = counts_.find(key_hex);
  if (it == counts_.end()) return;  // already gone: ignore (never negative)
  if (--it->second == 0) counts_.erase(it);
}

std::vector<std::string> PairedKeyStore::activeKeys() const {
  std::lock_guard<std::mutex> lk(mu_);
  std::vector<std::string> out;
  out.reserve(counts_.size());
  for (const auto& [k, n] : counts_)
    if (n > 0) out.push_back(k);
  return out;
}

std::string PairedKeyStore::latestKey() const {
  std::lock_guard<std::mutex> lk(mu_);
  return latest_;
}

bool PairedKeyStore::empty() const {
  std::lock_guard<std::mutex> lk(mu_);
  return counts_.empty();
}

size_t PairedKeyStore::size() const {
  std::lock_guard<std::mutex> lk(mu_);
  return counts_.size();
}

void PairedKeyStore::setOnNewKey(std::function<void(const std::string&)> cb) {
  std::lock_guard<std::mutex> lk(mu_);
  on_new_key_ = std::move(cb);
}

}  // namespace remotewindows::app
