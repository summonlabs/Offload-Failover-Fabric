// Offload Failover Fabric - the shipped programs as child processes.
// Copyright 2026 Summon Software Labs.
// Licensed under the Apache License, Version 2.0.
//
// The programs are started from the build directory, which is
// the working directory of the test programs.
#pragma once

#include <cstdio>
#include <string>
#include <utility>

#include "contract/contract.hpp"

#ifdef _WIN32
#define OFF_CONTRACT_POPEN _popen
#define OFF_CONTRACT_PCLOSE _pclose
#else
#define OFF_CONTRACT_POPEN popen
#define OFF_CONTRACT_PCLOSE pclose
#endif

namespace offtest {

/// cmd.exe takes the outer pair of quotes away, and it may be told not to look
/// for programs in the current directory.
inline std::FILE* start_program(const std::string& program, const std::string& arguments) {
#ifdef _WIN32
  const std::string command = "\".\\" + program + " " + arguments + "\"";
#else
  const std::string command = "./" + program + " " + arguments;
#endif
  return OFF_CONTRACT_POPEN(command.c_str(), "r");
}

struct ProgramResult {
  int status{-1};
  std::string output{};
};

/// Runs the tool to its end.
inline ProgramResult run_tool(const std::string& arguments) {
  ProgramResult result;
  std::FILE* pipe = start_program("off", arguments);
  if (pipe == nullptr) {
    return result;
  }
  char buffer[4096];
  while (std::fgets(buffer, static_cast<int>(sizeof(buffer)), pipe) != nullptr) {
    result.output += buffer;
  }
  result.status = OFF_CONTRACT_PCLOSE(pipe);
  return result;
}

/// A daemon on a free loopback port. It ends with its shutdown request, or with
/// the test program that started it.
class Service {
 public:
  explicit Service(const std::string& options) {
    pipe_ = start_program("offd", "--listen 127.0.0.1:0 --ready " + options);
    char line[256];
    if (pipe_ == nullptr || std::fgets(line, static_cast<int>(sizeof(line)), pipe_) == nullptr) {
      return;
    }
    const std::string text(line);
    const std::size_t colon = text.rfind(':');
    std::size_t end = text.size();
    while (end > 0 && (text[end - 1] == '\n' || text[end - 1] == '\r')) {
      --end;
    }
    off::u64 port = 0;
    if (colon != std::string::npos &&
        off::parse_decimal(std::string_view(text).substr(colon + 1, end - colon - 1), port)) {
      port_ = static_cast<off::u16>(port);
    }
  }
  Service(const Service&) = delete;
  Service& operator=(const Service&) = delete;
  ~Service() = default;

  [[nodiscard]] off::u16 port() const { return port_; }
  /// Waits until the daemon is gone and gives its exit status.
  int wait() { return OFF_CONTRACT_PCLOSE(std::exchange(pipe_, nullptr)); }

 private:
  std::FILE* pipe_{nullptr};
  off::u16 port_{0};
};

/// A client connection after its handshake.
class Connection {
 public:
  explicit Connection(off::u16 port) {
    std::string error;
    std::optional<off::Socket> socket = off::Socket::connect_to("127.0.0.1", port, error);
    if (!socket.has_value()) {
      return;
    }
    channel_.emplace(std::move(*socket), off::kDefaultMaxFramePayload);
    off::Frame hello;
    hello.kind = off::WireMessage::Hello;
    off::CanonicalWriter writer;
    writer.put_u16(off::kProtocolVersion);
    writer.put_text("contract");
    hello.payload = writer.buffer();
    off::Frame welcome;
    off::Reason error_code = off::Reason::Ok;
    if (!channel_->send_frame(hello) || !channel_->recv_frame(welcome, error_code) ||
        welcome.kind != off::WireMessage::Welcome) {
      channel_.reset();
    }
  }

  [[nodiscard]] bool ready() const { return channel_.has_value(); }

  /// The answer to a request, or nothing when the connection ended.
  std::optional<off::WireResponse> ask(off::WireRequestKind kind,
                                       const std::vector<off::u8>& body = {}) {
    off::WireRequest request;
    request.kind = kind;
    request.body = body;
    off::Frame frame;
    frame.kind = off::WireMessage::Request;
    frame.correlation = ++correlation_;
    off::Frame reply;
    off::Reason error = off::Reason::Ok;
    off::WireResponse response;
    if (off::encode_request(request, frame.payload) != off::Reason::Ok ||
        !channel_->send_frame(frame) || !channel_->recv_frame(reply, error) ||
        reply.kind != off::WireMessage::Response ||
        off::decode_response(reply.payload.data(), reply.payload.size(), response) !=
            off::Reason::Ok) {
      return std::nullopt;
    }
    return response;
  }

 private:
  off::SocketRuntime runtime_{};
  std::optional<off::FrameChannel> channel_{};
  off::u64 correlation_{0};
};

}  // namespace offtest
