#include "ui/device_connections.h"

#include <array>
#include <memory>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>

namespace ariamist {

std::vector<std::string> LocalAddresses() {
  std::vector<std::string> addresses;
  auto add = [&](const sockaddr* address) {
    if (!address || address->sa_family != AF_INET) return;
    std::array<char, INET_ADDRSTRLEN> text{};
    const auto& v4 = reinterpret_cast<const sockaddr_in*>(address)->sin_addr;
    if (inet_ntop(AF_INET, &v4, text.data(), text.size())) addresses.emplace_back(text.data());
  };
  constexpr ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
  ULONG size = 0;
  if (GetAdaptersAddresses(AF_INET, flags, nullptr, nullptr, &size) != ERROR_BUFFER_OVERFLOW) return {};
  auto buffer = std::make_unique<unsigned char[]>(size);
  auto* adapters = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.get());
  if (GetAdaptersAddresses(AF_INET, flags, nullptr, adapters, &size) != NO_ERROR) return {};
  for (auto* adapter = adapters; adapter; adapter = adapter->Next) {
    if (adapter->OperStatus != IfOperStatusUp || adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK ||
        adapter->IfType == IF_TYPE_TUNNEL) continue;
    for (auto* item = adapter->FirstUnicastAddress; item; item = item->Next) add(item->Address.lpSockaddr);
  }
  return addresses;
}

} // namespace ariamist
