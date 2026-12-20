#ifndef BENCHMARK_COMMON
#define BENCHMARK_COMMON

#include <cstdint>
#include <string>
#include <string_view>

int connect_server(const std::string& ip, std::uint16_t port);

void send_all(int fd, std::string_view data);

std::string recv_line(int fd, std::string& input_buffer);

#endif