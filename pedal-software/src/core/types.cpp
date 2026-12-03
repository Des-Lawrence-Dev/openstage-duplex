#include "core/types.hpp"

namespace pedal {

const std::vector<std::string>& inputBusNames() {
  static const std::vector<std::string> names{"in1", "in2", "usb_in_1", "usb_in_2", "usb_in_3", "usb_in_4"};
  return names;
}

const std::vector<std::string>& outputBusNames() {
  static const std::vector<std::string> names{"main_l",    "main_r",    "usb_out_1", "usb_out_2",
                                              "usb_out_3", "usb_out_4", "phones_l",  "phones_r"};
  return names;
}

static int indexIn(const std::vector<std::string>& v, const std::string& s) {
  for (size_t i = 0; i < v.size(); ++i)
    if (v[i] == s) return static_cast<int>(i);
  return -1;
}

int inputBusIndex(const std::string& name) { return indexIn(inputBusNames(), name); }
int outputBusIndex(const std::string& name) { return indexIn(outputBusNames(), name); }

}  // namespace pedal
