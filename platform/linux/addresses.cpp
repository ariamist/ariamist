#include "ui/device_connections.h"

#include <array>
#include <memory>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>

namespace ariamist {

std::vector<std::string> LocalAddresses() {
  std::vector<std::string> addresses;
  auto add = [&](const sockaddr* address) {
    if (!address || address->sa_family != AF_INET) return;
    std::array<char, INET_ADDRSTRLEN> text{};
    const auto& v4 = reinterpret_cast<const sockaddr_in*>(address)->sin_addr;
    if (inet_ntop(AF_INET, &v4, text.data(), text.size())) addresses.emplace_back(text.data());
  };
  ifaddrs* list = nullptr;
  if (getifaddrs(&list)) return {};
  std::unique_ptr<ifaddrs, decltype(&freeifaddrs)> guard(list, freeifaddrs);
  for (auto* item = list; item; item = item->ifa_next) {
    if ((item->ifa_flags & IFF_UP) && !(item->ifa_flags & (IFF_LOOPBACK | IFF_POINTOPOINT))) add(item->ifa_addr);
  }
  return addresses;
}

} // namespace ariamist
