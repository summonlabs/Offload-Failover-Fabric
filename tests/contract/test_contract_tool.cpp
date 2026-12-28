// Offload Failover Fabric - contract of the shipped programs.
// Copyright 2026 Summon Software Labs.
// Licensed under the Apache License, Version 2.0.
#include <chrono>
#include <thread>

#include "contract/contract.hpp"
#include "contract/programs.hpp"

namespace {

using namespace offtest;

/// Runs a script against a runtime without a store.
ProgramResult run_script(const std::string& name, const std::string& text) {
  const std::filesystem::path script = unique_directory(name) / "script.txt";
  write_bytes(script, std::vector<off::u8>(text.begin(), text.end()));
  return run_tool("--script \"" + script.string() + "\"");
}

const std::string kPlaced =
    "enroll op operator\nenroll topo topology_reporter\nenroll cap capability_reporter\n"
    "enroll rep failure_reporter\ntarget t1 h1 nic1 smart_nic edge 1 1\ntopology 1 topo\n"
    "capability t1 1 ipv4_forward 1 1 cap\nservice s1 edge stateless --caps ipv4_forward\n"
    "place s1 t1 op\n";

bool contains(const ProgramResult& result, const std::string& text) {
  return result.output.find(text) != std::string::npos;
}

OFF_TEST(contract, the_script_of_these_cases_places_the_service) {
  const ProgramResult result = run_script("contract-script", kPlaced);
  OFF_CHECK_EQ(result.status, 0);
  OFF_CHECK(contains(result, "ACCEPT_PLACEMENT_ESTABLISHED"));
}

OFF_TEST(contract, a_misspelled_flag_is_refused) {
  const ProgramResult result = run_script(
      "contract-flag", kPlaced + "fail s1 t1 target_unresponsive rep 1 --inc-host 1 --inc-dev 1 "
                                 "--ambigous 1\nstats\n");
  OFF_CHECK_NE(result.status, 0);
  OFF_CHECK(contains(result, "\"failures_ingested\":0"));
}

OFF_TEST(contract, a_flag_without_its_value_is_refused) {
  const ProgramResult result =
      run_script("contract-value", "enroll topo topology_reporter\n"
                                   "service s1 edge stateless --caps --state-gen 1\nview\n");
  OFF_CHECK_NE(result.status, 0);
  OFF_CHECK(contains(result, "\"services\":[]"));
}

OFF_TEST(contract, a_switch_is_zero_or_one) {
  const ProgramResult result =
      run_script("contract-switch", "policy 1 edge --allow-failback 2\nview\n");
  OFF_CHECK_NE(result.status, 0);
  OFF_CHECK(contains(result, "\"policy_generation\":0"));
}

OFF_TEST(contract, a_long_line_is_one_line) {
  const ProgramResult result = run_script(
      "contract-line", "#" + std::string(8190, 'x') + "enroll evil operator\nstats\n");
  OFF_CHECK_EQ(result.status, 0);
  OFF_CHECK(contains(result, "\"sources_enrolled\":0"));
}

OFF_TEST(contract, a_large_state_can_be_viewed_through_the_daemon) {
  Service service("--allow-remote-shutdown");
  OFF_REQUIRE(service.port() != 0);
  Connection connection(service.port());
  OFF_REQUIRE(connection.ready());
  off::CanonicalWriter role;
  role.put_text("topo");
  role.put_u8(static_cast<off::u8>(off::SourceRole::TopologyReporter));
  OFF_REQUIRE(connection.ask(off::WireRequestKind::EnrollSource, role.buffer()).has_value());
  for (int index = 0; index < 60; ++index) {
    off::TargetRecord record;
    record.name = target_name(("target-" + std::to_string(index)).c_str());
    record.host = host_name("h1");
    record.device = device_name(("device-" + std::to_string(index)).c_str());
    record.scope = scope_name("edge");
    record.incarnation.host = off::Incarnation::from_value(1);
    record.incarnation.device = off::Incarnation::from_value(1);
    off::CanonicalWriter writer;
    writer.put_text("topo");
    encode(writer, record);
    const auto answer = connection.ask(off::WireRequestKind::RegisterTarget, writer.buffer());
    OFF_REQUIRE(answer.has_value() && answer->accepted);
  }
  const auto view = connection.ask(off::WireRequestKind::QueryView);
  OFF_REQUIRE(view.has_value());
  OFF_CHECK(view->body.find("\"target-59\"") != std::string::npos);
  const ProgramResult tool =
      run_tool("--connect 127.0.0.1:" + std::to_string(service.port()) + " view");
  OFF_CHECK_EQ(tool.status, 0);
  OFF_CHECK(contains(tool, "\"target-59\""));
  OFF_CHECK(connection.ask(off::WireRequestKind::Shutdown).has_value());
  OFF_CHECK_EQ(service.wait(), 0);
}

OFF_TEST(contract, an_answer_that_does_not_fit_is_told) {
  Service service("--allow-remote-shutdown --max-frame-bytes 128");
  OFF_REQUIRE(service.port() != 0);
  Connection connection(service.port());
  OFF_REQUIRE(connection.ready());
  const auto view = connection.ask(off::WireRequestKind::QueryView);
  OFF_REQUIRE(view.has_value());
  OFF_CHECK(!view->accepted);
  OFF_CHECK_REASON(view->status, off::Reason::FrameTooLarge);
  OFF_CHECK(connection.ask(off::WireRequestKind::Shutdown).has_value());
  OFF_CHECK_EQ(service.wait(), 0);
}

OFF_TEST(contract, a_shutdown_nobody_allowed_is_refused) {
  Service service("");
  OFF_REQUIRE(service.port() != 0);
  Connection connection(service.port());
  OFF_REQUIRE(connection.ready());
  const auto answer = connection.ask(off::WireRequestKind::Shutdown);
  OFF_REQUIRE(answer.has_value());
  OFF_CHECK(!answer->accepted);
  OFF_CHECK_REASON(answer->status, off::Reason::NoAuthority);
  OFF_CHECK(connection.ask(off::WireRequestKind::Stats).has_value());
}

OFF_TEST(contract, a_shutdown_ends_a_connection_that_was_still_queued) {
  Service service("--allow-remote-shutdown --workers 1");
  OFF_REQUIRE(service.port() != 0);
  Connection served(service.port());
  OFF_REQUIRE(served.ready());
  std::string error;
  const std::optional<off::Socket> queued =
      off::Socket::connect_to("127.0.0.1", service.port(), error);
  OFF_REQUIRE(queued.has_value());
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  OFF_CHECK(served.ask(off::WireRequestKind::Shutdown).has_value());
  OFF_CHECK_EQ(service.wait(), 0);
}

}  // namespace
