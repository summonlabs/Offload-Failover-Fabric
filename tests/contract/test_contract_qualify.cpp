// Offload Failover Fabric - contract of qualification and of evidence.
// Copyright 2026 Summon Software Labs.
// Licensed under the Apache License, Version 2.0.
#include "contract/contract.hpp"

namespace {

using namespace offtest;

constexpr off::DependencyHealth kHealthy = off::DependencyHealth::Healthy;

/// svc1 needs a and b, and both of them need c.
void build_diamond(Fixture& fixture, off::DependencyHealth health_seen_by_b) {
  fixture.dependencies = {needs("a"), needs("b")};
  fixture.build();
  add_service(fixture, "c");
  add_service(fixture, "a", {needs("c")});
  add_service(fixture, "b", {needs("c")});
  OFF_CHECK(off::reason_is_accept(observe(fixture, "svc1", "a", kHealthy, 1)));
  OFF_CHECK(off::reason_is_accept(observe(fixture, "svc1", "b", kHealthy, 2)));
  OFF_CHECK(off::reason_is_accept(observe(fixture, "a", "c", kHealthy, 3)));
  OFF_CHECK(off::reason_is_accept(observe(fixture, "b", "c", health_seen_by_b, 4)));
}

OFF_TEST(contract, a_shared_dependency_is_no_cycle) {
  Fixture fixture;
  build_diamond(fixture, kHealthy);
  OFF_CHECK_REASON(fixture.place(fixture.t1).outcome, off::Reason::AcceptPlacementEstablished);
}

OFF_TEST(contract, every_edge_to_a_shared_dependency_is_evaluated) {
  Fixture fixture;
  build_diamond(fixture, off::DependencyHealth::Failed);
  OFF_CHECK_REASON(fixture.place(fixture.t1).outcome, off::Reason::DependencyHardUnmet);
}

OFF_TEST(contract, a_dependency_that_leads_back_is_a_cycle) {
  Fixture fixture;
  fixture.dependencies = {needs("a")};
  fixture.build();
  add_service(fixture, "a", {needs("svc1")});
  OFF_CHECK(off::reason_is_accept(observe(fixture, "svc1", "a", kHealthy, 1)));
  OFF_CHECK(off::reason_is_accept(observe(fixture, "a", "svc1", kHealthy, 2)));
  OFF_CHECK_REASON(fixture.place(fixture.t1).outcome, off::Reason::DependencyCycle);
}

OFF_TEST(contract, a_dependency_below_the_depth_ceiling_is_not_assumed_healthy) {
  Fixture fixture;
  fixture.dependencies = {needs("a")};
  fixture.build();
  add_service(fixture, "c");
  add_service(fixture, "a", {needs("c")});
  off::PolicyDescriptor policy;
  policy.generation = off::PolicyGeneration::from_value(1);
  policy.scope = fixture.scope;
  policy.dependency_max_depth = 1;
  OFF_CHECK(off::reason_is_accept(fixture.fabric.set_policy(policy, nullptr)));
  OFF_CHECK(off::reason_is_accept(observe(fixture, "svc1", "a", kHealthy, 1)));
  OFF_CHECK_REASON(fixture.place(fixture.t1).outcome, off::Reason::DependencyDepthExceeded);
}

OFF_TEST(contract, a_distinct_target_requirement_keeps_two_services_apart) {
  Fixture fixture;
  fixture.extra_services.push_back(service_name("dns"));
  fixture.dependencies = {needs("dns", off::DependencyRequirement::DistinctTarget)};
  fixture.build();
  OFF_CHECK(place(fixture, "dns", fixture.t1).accepted);
  fixture.observe_dependency("dns", kHealthy, 1);
  OFF_CHECK_REASON(fixture.place(fixture.t1).outcome, off::Reason::FallbackDependencyUnmet);
  OFF_CHECK(fixture.place(fixture.t2).accepted);
}

OFF_TEST(contract, a_place_nobody_knows_is_not_in_the_same_scope) {
  Fixture fixture;
  fixture.extra_services.push_back(service_name("dns"));
  fixture.dependencies = {needs("dns", off::DependencyRequirement::SameScope)};
  fixture.build();
  fixture.observe_dependency("dns", kHealthy, 1);
  OFF_CHECK_REASON(fixture.place(fixture.t1).outcome, off::Reason::FallbackDependencyUnmet);
  OFF_CHECK(place(fixture, "dns", fixture.t2).accepted);
  OFF_CHECK(fixture.place(fixture.t1).accepted);
}

OFF_TEST(contract, a_failure_ends_with_the_incarnation_it_names) {
  Fixture fixture;
  fixture.build();
  serve_from_fallback(fixture);
  adopt_first_again(fixture);
  retire(fixture, fixture.t3);
  const off::RecoveryDecision decision = fixture.fabric.request_failover(operator_request(fixture));
  OFF_CHECK(decision.accepted);
  OFF_CHECK(fixture.service_view().active->target == fixture.t1);
}

OFF_TEST(contract, only_a_placement_request_creates_a_placement) {
  Fixture fixture;
  fixture.build();
  OFF_CHECK_REASON(fixture.fabric.request_failover(operator_request(fixture)).outcome,
                   off::Reason::InvalidState);
  OFF_CHECK(!fixture.service_view().active.has_value());
}

OFF_TEST(contract, failback_needs_an_enrolled_operator) {
  Fixture fixture;
  fixture.build();
  serve_from_fallback(fixture);
  adopt_first_again(fixture);
  OFF_CHECK_REASON(failback(fixture, source_name("stranger")).outcome, off::Reason::NoAuthority);
  OFF_CHECK_REASON(failback(fixture, fixture.failure_source).outcome, off::Reason::NoAuthority);
  OFF_CHECK(failback(fixture, fixture.operator_source).accepted);
}

OFF_TEST(contract, no_incarnation_of_a_target_goes_back) {
  Fixture fixture;
  fixture.build();
  fixture.add_target(fixture.t1, "h1", "nic1", off::DeviceKind::SmartNic, 1, 3);
  off::TargetRecord record;
  record.name = fixture.t1;
  record.host = host_name("h1");
  record.device = device_name("nic1");
  record.kind = off::DeviceKind::SmartNic;
  record.scope = fixture.scope;
  record.incarnation.host = off::Incarnation::from_value(2);
  record.incarnation.device = off::Incarnation::from_value(1);
  OFF_CHECK(!off::reason_is_accept(
      fixture.fabric.register_target(record, fixture.topology_source, nullptr)));
}

OFF_TEST(contract, unchanged_capabilities_can_be_confirmed_for_a_new_topology) {
  Fixture fixture;
  fixture.build();
  OFF_CHECK(off::reason_is_accept(fixture.fabric.set_topology_generation(
      off::TopologyGeneration::from_value(2), fixture.topology_source, nullptr)));
  fixture.add_capability(
      fixture.t1, 1,
      capabilities({off::CapabilityCode::IPv4Forward, off::CapabilityCode::L4LoadBalance}), 1, 1);
  OFF_CHECK_REASON(fixture.place(fixture.t1).outcome, off::Reason::AcceptPlacementEstablished);
}

OFF_TEST(contract, observations_stay_within_what_a_store_reads_back) {
  off::FabricConfig config;
  config.max_dependencies_per_service = 2;
  Fixture fixture(config);
  for (const char* name : {"d1", "d2", "d3"}) {
    fixture.extra_services.push_back(service_name(name));
  }
  fixture.build();
  OFF_CHECK(off::reason_is_accept(observe(fixture, "svc1", "d1", kHealthy, 1)));
  OFF_CHECK(off::reason_is_accept(observe(fixture, "svc1", "d2", kHealthy, 2)));
  OFF_CHECK_REASON(observe(fixture, "svc1", "d3", kHealthy, 3),
                   off::Reason::DependencyCapacityExceeded);
  OFF_CHECK(off::reason_is_accept(observe(fixture, "svc1", "d1", kHealthy, 4)));
}

OFF_TEST(contract, an_evidence_identifier_is_given_out_once) {
  Fixture fixture;
  fixture.build();
  place_on_first(fixture);
  const off::FabricView view = fixture.fabric.view();
  off::FailureEvidence chosen;
  chosen.id = off::EvidenceId::from_value(2);
  chosen.service = fixture.service;
  chosen.target = fixture.target_ref(fixture.t1);
  chosen.failure_class = off::FailureClass::TargetUnresponsive;
  chosen.provenance.source = fixture.failure_source;
  chosen.provenance.sequence = off::EvidenceSeq::from_value(1);
  chosen.provenance.epoch = view.epoch;
  chosen.provenance.boot = view.boot;
  chosen.topology_generation = view.topology_generation;
  OFF_CHECK_REASON(fixture.fabric.ingest_failure(chosen, nullptr),
                   off::Reason::AcceptFailureRecorded);
  const off::EvidenceId first =
      fixture.report_failure(fixture.t1, off::FailureClass::LinkDown, 2);
  const off::EvidenceId second =
      fixture.report_failure(fixture.t1, off::FailureClass::LinkDown, 3);
  OFF_CHECK(first != second);
  OFF_CHECK(first != chosen.id);
  OFF_CHECK(second != chosen.id);
}

}  // namespace
