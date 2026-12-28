// Offload Failover Fabric - contract of frames and sockets.
// Copyright 2026 Summon Software Labs.
// Licensed under the Apache License, Version 2.0.
#include <atomic>
#include <chrono>
#include <thread>

#include "contract/contract.hpp"

namespace {

using namespace offtest;

OFF_TEST(contract, an_answer_may_fill_a_frame) {
  off::WireResponse response;
  response.accepted = true;
  response.body.assign(200000, 'x');
  std::vector<off::u8> payload;
  OFF_CHECK_REASON(off::encode_response(response, payload, off::kDefaultMaxFramePayload),
                   off::Reason::Ok);
  off::WireResponse decoded;
  OFF_CHECK_REASON(off::decode_response(payload.data(), payload.size(), decoded), off::Reason::Ok);
  OFF_CHECK(decoded.body == response.body);
}

OFF_TEST(contract, an_interrupted_listener_keeps_its_handle_until_it_is_closed) {
  const off::SocketRuntime runtime;
  off::u16 port = 0;
  std::string error;
  std::optional<off::Socket> listener = off::Socket::listen_on("127.0.0.1", 0, port, error);
  OFF_REQUIRE(listener.has_value());
  std::atomic<bool> ended{false};
  std::thread acceptor([&listener, &ended]() {
    std::string accept_error;
    ended.store(!listener->accept(accept_error).has_value());
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  listener->interrupt();
  acceptor.join();
  OFF_CHECK(ended.load());
  OFF_CHECK(listener->valid());
}

OFF_TEST(contract, an_interrupted_receive_keeps_its_handle_until_it_is_closed) {
  const off::SocketRuntime runtime;
  off::u16 port = 0;
  std::string error;
  std::optional<off::Socket> listener = off::Socket::listen_on("127.0.0.1", 0, port, error);
  OFF_REQUIRE(listener.has_value());
  std::optional<off::Socket> client = off::Socket::connect_to("127.0.0.1", port, error);
  OFF_REQUIRE(client.has_value());
  std::atomic<bool> received{true};
  std::thread receiver([&client, &received]() {
    off::u8 byte = 0;
    received.store(client->recv_exact(&byte, 1));
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  client->interrupt();
  receiver.join();
  OFF_CHECK(!received.load());
  OFF_CHECK(client->valid());
}

}  // namespace
