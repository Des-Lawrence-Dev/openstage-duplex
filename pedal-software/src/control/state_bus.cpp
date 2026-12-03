#include "control/state_bus.hpp"

#include <algorithm>

namespace pedal {

bool StateBus::set(const std::string& key, const Json& value) {
  std::vector<Sub> toNotify;
  {
    std::lock_guard<std::mutex> lk(m_);
    auto it = values_.find(key);
    if (it != values_.end() && it->second.dump() == value.dump()) return false;
    values_[key] = value;
    ++rev_;
    for (const auto& s : subs_)
      if (key.compare(0, s.prefix.size(), s.prefix) == 0) toNotify.push_back(s);
  }
  for (const auto& s : toNotify) s.cb(key, value);
  return true;
}

Json StateBus::get(const std::string& key) const {
  std::lock_guard<std::mutex> lk(m_);
  auto it = values_.find(key);
  return it == values_.end() ? Json() : it->second;
}

bool StateBus::has(const std::string& key) const {
  std::lock_guard<std::mutex> lk(m_);
  return values_.count(key) > 0;
}

std::map<std::string, Json> StateBus::snapshot(const std::string& prefix) const {
  std::lock_guard<std::mutex> lk(m_);
  std::map<std::string, Json> out;
  for (auto it = values_.lower_bound(prefix); it != values_.end() && it->first.compare(0, prefix.size(), prefix) == 0; ++it)
    out.insert(*it);
  return out;
}

uint64_t StateBus::revision() const {
  std::lock_guard<std::mutex> lk(m_);
  return rev_;
}

int StateBus::subscribe(const std::string& prefix, Listener cb) {
  std::lock_guard<std::mutex> lk(m_);
  subs_.push_back({nextId_, prefix, std::move(cb)});
  return nextId_++;
}

void StateBus::unsubscribe(int id) {
  std::lock_guard<std::mutex> lk(m_);
  subs_.erase(std::remove_if(subs_.begin(), subs_.end(), [id](const Sub& s) { return s.id == id; }), subs_.end());
}

}  // namespace pedal
