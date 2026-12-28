// Offload Failover Fabric - what the contract cases share.
// Copyright 2026 Summon Software Labs.
// Licensed under the Apache License, Version 2.0.
//
// Every target and source is a synthetic fixture.
#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "fixture.hpp"
#include "off/off.hpp"
#include "testing.hpp"

namespace offtest {

inline off::FabricConfig stored(const std::filesystem::path& directory,
                                off::u64 max_journal_bytes = 8ULL << 20U) {
  off::FabricConfig config;
  config.store_directory = directory;
  config.max_journal_bytes = max_journal_bytes;
  return config;
}

/// Small enough that every commit writes a snapshot.
inline constexpr off::u64 kAlwaysCompact = 64;

inline std::vector<off::u8> bytes_of(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  return std::vector<off::u8>(text.begin(), text.end());
}

inline void write_bytes(const std::filesystem::path& path, const std::vector<off::u8>& bytes) {
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  file.write(reinterpret_cast<const char*>(bytes.data()),
             static_cast<std::streamsize>(bytes.size()));
  OFF_CHECK(file.good());
}

inline void add_service(Fixture& fixture, const char* name,
                        std::vector<off::DependencySpec> dependencies = {}) {
  off::ServiceDescriptor descriptor;
  descriptor.name = service_name(name);
  descriptor.scope = fixture.scope;
  descriptor.statefulness = off::Statefulness::Stateless;
  descriptor.dependencies = std::move(dependencies);
  OFF_CHECK(off::reason_is_accept(
      fixture.fabric.register_service(descriptor, fixture.topology_source, nullptr)));
}

inline off::DependencySpec needs(const char* name, off::DependencyRequirement requirement =
                                                       off::DependencyRequirement::AnyTarget) {
  return off::DependencySpec{service_name(name), off::DependencyKind::Hard, requirement};
}

inline off::Reason observe(Fixture& fixture, const char* service, const char* dependency,
                           off::DependencyHealth health, std::uint64_t sequence) {
  off::DependencyObservation observation;
  observation.service = service_name(service);
  observation.dependency = service_name(dependency);
  observation.health = health;
  observation.provenance.source = fixture.dependency_source;
  observation.provenance.sequence = off::EvidenceSeq::from_value(sequence);
  const off::FabricView view = fixture.fabric.view();
  observation.provenance.epoch = view.epoch;
  observation.provenance.boot = view.boot;
  observation.topology_generation = view.topology_generation;
  return fixture.fabric.ingest_dependency(observation, nullptr);
}

inline off::RecoveryDecision place(Fixture& fixture, const char* service,
                                   const off::TargetName& target, std::uint64_t key = 0) {
  off::PlacementRequest request;
  request.key = off::RequestKey::from_value(key);
  request.service = service_name(service);
  request.target = target;
  request.requester = fixture.operator_source;
  return fixture.fabric.establish_placement(request);
}

inline off::FailoverRequest operator_request(const Fixture& fixture, std::uint64_t key = 0) {
  off::FailoverRequest request;
  request.key = off::RequestKey::from_value(key);
  request.service = fixture.service;
  request.trigger = off::RecoveryTrigger::OperatorCommand;
  request.requester = fixture.operator_source;
  request.operator_authorized = true;
  return request;
}

inline off::RecoveryDecision failback(Fixture& fixture, const off::SourceName& requester,
                                      std::uint64_t key = 0) {
  const off::FabricView view = fixture.fabric.view();
  off::FailbackRequest request;
  request.key = off::RequestKey::from_value(key);
  request.service = fixture.service;
  request.preferred_target = fixture.t1;
  request.observed_topology_generation = view.topology_generation;
  request.observed_policy_generation = view.policy_generation;
  request.requester = requester;
  return fixture.fabric.request_failback(request);
}

inline off::RecoveryDecision resolve(Fixture& fixture, const off::EvidenceId& evidence,
                                     bool confirm, std::uint64_t key = 0) {
  off::AmbiguityResolution resolution;
  resolution.key = off::RequestKey::from_value(key);
  resolution.service = fixture.service;
  resolution.evidence = evidence;
  resolution.confirm_failure = confirm;
  resolution.resolved_by = fixture.operator_source;
  return fixture.fabric.resolve_ambiguity(resolution);
}

inline off::EvidenceId ambiguous_failure(Fixture& fixture, std::uint64_t sequence) {
  return fixture.report_failure(fixture.t1, off::FailureClass::TargetUnresponsive, sequence,
                                off::AmbiguityState::Ambiguous);
}

/// Acknowledges the current attempt as an enrolled executor.
inline off::RecoveryDecision acknowledge(Fixture& fixture, bool accepted) {
  const off::ServiceView view = fixture.service_view();
  return fixture.fabric.acknowledge_intent(
      fixture.ack(view.current_attempt, view.generation, view.fence, accepted));
}

/// An effect of the current attempt on its own target.
inline off::RecoveryDecision effect(Fixture& fixture, off::EffectKind kind, off::EffectResult result,
                                    std::uint64_t id, std::uint64_t state_generation = 0) {
  const off::ServiceView view = fixture.service_view();
  return fixture.report_effect(view.current_attempt, view.generation, view.fence,
                               view.active.value_or(off::TargetRef{}).target, kind, result,
                               state_generation, id);
}

inline void place_on_first(Fixture& fixture) {
  OFF_CHECK(fixture.place(fixture.t1).accepted);
}

/// Placed on t1, failed over, not verified.
inline void fail_over(Fixture& fixture, std::uint64_t sequence = 1) {
  place_on_first(fixture);
  OFF_CHECK(fixture
                .failover(fixture.report_failure(fixture.t1, off::FailureClass::TargetUnresponsive,
                                                 sequence))
                .accepted);
}

/// Placed on t1, failed over to t2 and serving there.
inline void serve_from_fallback(Fixture& fixture) {
  fail_over(fixture);
  const off::ServiceView view = fixture.service_view();
  fixture.verify_continuity(view.generation, view.fence, fixture.t2);
}

/// Brings t1 back at a newer incarnation with newer capability evidence.
inline void adopt_first_again(Fixture& fixture) {
  fixture.add_target(fixture.t1, "h1", "nic1", off::DeviceKind::SmartNic, 2, 1);
  fixture.add_capability(fixture.t1, 5, capabilities({off::CapabilityCode::IPv4Forward}), 2, 1);
}

inline void retire(Fixture& fixture, const off::TargetName& target) {
  OFF_CHECK(off::reason_is_accept(
      fixture.fabric.retire_target(target, fixture.topology_source, nullptr)));
}

inline void withdraw(Fixture& fixture) {
  OFF_CHECK(off::reason_is_accept(
      fixture.fabric.withdraw_service(fixture.service, fixture.operator_source, nullptr)));
}

/// Fresh capability evidence, as every restart asks for.
inline void confirm_capabilities(Fixture& fixture, std::uint64_t generation) {
  for (const off::TargetName& target : {fixture.t1, fixture.t2, fixture.t3}) {
    const off::TargetIncarnation incarnation = fixture.incarnation_of(target);
    fixture.add_capability(target, generation, capabilities({off::CapabilityCode::IPv4Forward}),
                           incarnation.host.value(), incarnation.device.value());
  }
}

inline bool explains(const off::RecoveryDecision& decision, off::Reason reason) {
  for (const off::ExplanationStep& step : decision.explanation.steps) {
    if (step.code == reason) {
      return true;
    }
  }
  return false;
}

inline off::FenceVerdict claim(const Fixture& fixture, const off::ServiceView& view) {
  off::FenceCheck check;
  check.service = fixture.service;
  check.holder = view.active.value_or(off::TargetRef{});
  check.presented = view.fence;
  return fixture.fabric.verify_fence(check);
}

/// A store together with what its open reported.
struct OpenedStore {
  off::RecoveryReport report{};
  std::vector<off::u8> snapshot{};
  std::vector<off::Record> records{};
  std::optional<off::Store> store{};
};

inline OpenedStore open_store(const std::filesystem::path& directory,
                              off::u64 max_journal_bytes = 1ULL << 20U) {
  off::Store::Options options;
  options.directory = directory;
  options.max_journal_bytes = max_journal_bytes;
  OpenedStore out;
  out.store = off::Store::open(options, out.report, out.snapshot, out.records);
  return out;
}

inline off::Record record_of(off::RecordKind kind, const std::vector<off::u8>& payload) {
  off::Record record;
  record.kind = kind;
  record.payload = payload;
  return record;
}

inline off::Reason commit(OpenedStore& opened, off::RecordKind kind,
                          const std::vector<off::u8>& payload) {
  return opened.store->commit_transaction({record_of(kind, payload)});
}

}  // namespace offtest
