// Copyright (c) Choreo contributors

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace choreo::test {

#ifdef _WIN32
using Socket = SOCKET;
constexpr Socket kInvalidSocket = INVALID_SOCKET;
inline void CloseSocket(Socket socket) {
  closesocket(socket);
}
#else
using Socket = int;
constexpr Socket kInvalidSocket = -1;
inline void CloseSocket(Socket socket) {
  close(socket);
}
#endif

inline Socket ConnectToPort(std::uint16_t port) {
  Socket socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (socket == kInvalidSocket) {
    return kInvalidSocket;
  }
#ifdef _WIN32
  DWORD timeout = 3000;
  setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO,
             reinterpret_cast<const char*>(&timeout), sizeof(timeout));
#else
  timeval timeout{3, 0};
  setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
#endif
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = htons(port);
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (connect(socket, reinterpret_cast<const sockaddr*>(&address),
              sizeof(address)) != 0) {
    CloseSocket(socket);
    return kInvalidSocket;
  }
  return socket;
}

inline bool SendAll(Socket socket, std::string_view data) {
  while (!data.empty()) {
#ifdef _WIN32
    const auto written =
        send(socket, data.data(), static_cast<int>(data.size()), 0);
#else
    const auto written = send(socket, data.data(), data.size(), 0);
#endif
    if (written <= 0) {
      return false;
    }
    data.remove_prefix(static_cast<std::size_t>(written));
  }
  return true;
}

inline std::string ReadAll(Socket socket) {
  std::string response;
  char buffer[2048];
  for (;;) {
    const auto count = recv(socket, buffer, sizeof(buffer), 0);
    if (count <= 0) {
      break;
    }
    response.append(buffer, static_cast<std::size_t>(count));
  }
  return response;
}

inline std::string ReadUntil(Socket socket, std::string_view marker) {
  std::string response;
  char buffer[2048];
  while (response.find(marker) == std::string::npos) {
    const auto count = recv(socket, buffer, sizeof(buffer), 0);
    if (count <= 0) {
      break;
    }
    response.append(buffer, static_cast<std::size_t>(count));
  }
  return response;
}

inline std::string Exchange(std::uint16_t port, std::string_view request) {
  const auto socket = ConnectToPort(port);
  if (socket == kInvalidSocket) {
    return {};
  }
  const bool sent = SendAll(socket, request);
  auto response = sent ? ReadAll(socket) : std::string{};
  CloseSocket(socket);
  return response;
}

}  // namespace choreo::test
