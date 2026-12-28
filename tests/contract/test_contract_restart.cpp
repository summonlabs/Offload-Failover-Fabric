// Offload Failover Fabric - contract of what a restart keeps.
// Copyright 2026 Summon Software Labs.
// Licensed under the Apache License, Version 2.0.
#include <limits>

#include "contract/contract.hpp"

namespace {

using namespace offtest;

constexpr off::EffectResult kPositive = off::EffectResult::Positive;

/// Runs one session on the store and closes it.
template <class Body>
void session(const off::FabricConfig& config, Body&& body) {
  Fixture fixture(config);
  fixture.build();
  body(fixture);
  OFF_CHECK_REASON(fixture.fabric.close(), off::Reason::Ok);
}

void reopen(Fixture& fixture) { OFF_CHECK_REASON(fixture.fabric.open(), off::Reason::Ok); }

OFF_TEST(contract, a_first_open_reports_the_epoch_it_runs_under) {
  Fixture fixture(stored(unique_directory("contract-first")));
  fixture.build();
  OFF_CHECK(fixture.fabric.restart_summary().epoch == fixture.fabric.view().epoch);
  OFF_CHECK(fixture.fabric.restart_summary().boot == fixture.fabric.view().boot);
}

OFF_TEST(contract, identifiers_go_on_after_a_restart) {
  const off::FabricConfig config = stored(unique_directory("contract-ids"));
  off::LogicalTick before{};
  session(config, [&before](Fixture& fixture) {
    add_service(fixture, "svc2");
    place_on_first(fixture);
    before = fixture.fabric.view().tick;
  });
  Fixture again(config);
  reopen(again);
  OFF_CHECK(again.fabric.view().tick >= before);
  confirm_capabilities(again, 2);
  const off::RecoveryDecision decision = place(again, "svc2", again.t2);
  OFF_REQUIRE(decision.accepted);
  OFF_CHECK(decision.intent->attempt != again.service_view().current_attempt);
}

OFF_TEST(contract, a_decided_key_is_known_after_a_crash) {
  const off::FabricConfig config = stored(unique_directory("contract-key"));
  off::RecoveryDecision first;
  session(config, [&first](Fixture& fixture) { first = fixture.place(fixture.t1, 9); });
  Fixture again(config);
  reopen(again);
  const off::RecoveryDecision repeated = again.place(again.t1, 9);
  OFF_CHECK(repeated.accepted);
  OFF_CHECK(repeated.duplicate);
  OFF_REQUIRE(first.intent.has_value() && repeated.intent.has_value());
  OFF_CHECK(repeated.intent->attempt == first.intent->attempt);
  OFF_CHECK(repeated.intent->epoch == first.intent->epoch);
  OFF_CHECK_REASON(place(again, "other", again.t1, 9).outcome, off::Reason::RequestKeyConflict);
}

OFF_TEST(contract, a_replayed_answer_from_a_snapshot_keeps_its_epoch) {
  const off::FabricConfig config =
      stored(unique_directory("contract-key-snapshot"), kAlwaysCompact);
  off::RecoveryDecision first;
  session(config, [&first](Fixture& fixture) {
    first = fixture.place(fixture.t1, 9);
    fixture.add_capability(fixture.t1, 2, capabilities({off::CapabilityCode::IPv4Forward}), 1, 1);
  });
  Fixture again(config);
  reopen(again);
  const off::RecoveryDecision repeated = again.place(again.t1, 9);
  OFF_CHECK(repeated.duplicate);
  OFF_REQUIRE(first.intent.has_value() && repeated.intent.has_value());
  OFF_CHECK(repeated.intent->epoch == first.intent->epoch);
}

OFF_TEST(contract, the_oldest_key_is_forgotten_first_after_a_snapshot) {
  off::FabricConfig config = stored(unique_directory("contract-key-order"), kAlwaysCompact);
  config.max_request_cache = 2;
  session(config, [](Fixture& fixture) {
    OFF_CHECK_REASON(place(fixture, "absent", fixture.t1, 9).outcome, off::Reason::UnknownService);
    add_service(fixture, "svc2");
    OFF_CHECK_REASON(place(fixture, "absent", fixture.t1, 1).outcome, off::Reason::UnknownService);
    add_service(fixture, "svc3");
  });
  Fixture again(config);
  reopen(again);
  (void)place(again, "absent", again.t1, 5);
  OFF_CHECK(place(again, "absent", again.t1, 1).duplicate);
}

OFF_TEST(contract, a_withdrawn_service_stays_withdrawn_after_a_restart) {
  const off::FabricConfig config = stored(unique_directory("contract-withdrawn"));
  session(config, [](Fixture& fixture) {
    fail_over(fixture);
    withdraw(fixture);
  });
  Fixture again(config);
  reopen(again);
  OFF_CHECK_EQ(again.service_view().lifecycle, off::LifecyclePhase::Withdrawn);
  OFF_CHECK(!again.fabric.resume_recovery(operator_request(again)).accepted);
}

OFF_TEST(contract, an_unresolved_ambiguity_survives_a_restart) {
  const off::FabricConfig config = stored(unique_directory("contract-ambiguity"));
  off::EvidenceId evidence{};
  session(config, [&evidence](Fixture& fixture) {
    place_on_first(fixture);
    evidence = ambiguous_failure(fixture, 1);
  });
  Fixture again(config);
  reopen(again);
  OFF_CHECK(again.service_view().ambiguity_pending);
  OFF_CHECK_EQ(again.service_view().recovery, off::RecoveryPhase::AmbiguityPending);
  OFF_CHECK(!again.fabric.resume_recovery(operator_request(again)).accepted);
  OFF_CHECK(resolve(again, evidence, false).accepted);
}

OFF_TEST(contract, a_confirmation_does_not_rewind_its_reporter) {
  const off::FabricConfig config = stored(unique_directory("contract-watermark"));
  session(config, [](Fixture& fixture) {
    place_on_first(fixture);
    const off::EvidenceId evidence = ambiguous_failure(fixture, 5);
    (void)fixture.report_failure(fixture.t1, off::FailureClass::LinkDown, 6);
    OFF_CHECK(resolve(fixture, evidence, true).accepted);
  });
  Fixture again(config);
  reopen(again);
  OFF_CHECK(!off::reason_is_accept(
      again.try_report_failure(again.t2, off::FailureClass::LinkDown, 6)));
}

OFF_TEST(contract, a_failback_is_over_after_a_restart) {
  const off::FabricConfig config = stored(unique_directory("contract-failback"));
  session(config, [](Fixture& fixture) {
    serve_from_fallback(fixture);
    adopt_first_again(fixture);
    OFF_CHECK(failback(fixture, fixture.operator_source).accepted);
  });
  Fixture again(config);
  reopen(again);
  confirm_capabilities(again, 9);
  OFF_CHECK(!again.service_view().failover_recorded);
  OFF_CHECK_REASON(failback(again, again.operator_source).outcome,
                   off::Reason::FailbackNoFailoverRecorded);
}

OFF_TEST(contract, a_verified_service_can_be_verified_again_after_a_restart) {
  const off::FabricConfig config = stored(unique_directory("contract-verify"));
  session(config, [](Fixture& fixture) { serve_from_fallback(fixture); });
  Fixture again(config);
  reopen(again);
  OFF_CHECK_REASON(effect(again, off::EffectKind::ActivationAccepted, kPositive, 1).outcome,
                   off::Reason::AcceptEffectVerified);
  OFF_CHECK_REASON(effect(again, off::EffectKind::ServiceHealthy, kPositive, 2).outcome,
                   off::Reason::AcceptContinuityVerified);
}

OFF_TEST(contract, a_failed_attempt_is_not_resumed_after_a_restart) {
  const off::FabricConfig config = stored(unique_directory("contract-failed"));
  session(config, [](Fixture& fixture) {
    fail_over(fixture);
    OFF_CHECK_REASON(effect(fixture, off::EffectKind::ActivationAccepted,
                            off::EffectResult::Negative, 1)
                         .outcome,
                     off::Reason::EffectNegative);
  });
  Fixture again(config);
  reopen(again);
  confirm_capabilities(again, 2);
  OFF_CHECK_EQ(again.service_view().lifecycle, off::LifecyclePhase::Failed);
  OFF_CHECK_REASON(again.fabric.resume_recovery(operator_request(again)).outcome,
                   off::Reason::NoFailoverInProgress);
}

OFF_TEST(contract, an_acknowledgement_does_not_replace_the_resume) {
  const off::FabricConfig config = stored(unique_directory("contract-ack"));
  session(config, [](Fixture& fixture) { fail_over(fixture); });
  Fixture again(config);
  reopen(again);
  confirm_capabilities(again, 2);
  OFF_CHECK_REASON(acknowledge(again, true).outcome, off::Reason::AuthoritySuperseded);
  OFF_CHECK_EQ(again.service_view().recovery, off::RecoveryPhase::IntentRecorded);
  OFF_CHECK(again.fabric.resume_recovery(operator_request(again)).accepted);
  OFF_CHECK(acknowledge(again, true).accepted);
}

OFF_TEST(contract, a_resume_asks_the_dependencies_again) {
  const off::FabricConfig needing = stored(unique_directory("contract-resume-dependency"));
  {
    Fixture fixture(needing);
    fixture.extra_services.push_back(service_name("dns"));
    fixture.dependencies = {needs("dns")};
    fixture.build();
    fixture.observe_dependency("dns", off::DependencyHealth::Healthy, 1);
    place_on_first(fixture);
  }
  Fixture again(needing);
  reopen(again);
  confirm_capabilities(again, 2);
  OFF_CHECK(!again.fabric.resume_recovery(operator_request(again)).accepted);
  again.observe_dependency("dns", off::DependencyHealth::Healthy, 2);
  OFF_CHECK(again.fabric.resume_recovery(operator_request(again)).accepted);
}

OFF_TEST(contract, a_reported_failure_is_known_from_a_snapshot) {
  const off::FabricConfig config = stored(unique_directory("contract-unhealthy"), kAlwaysCompact);
  session(config, [](Fixture& fixture) {
    place_on_first(fixture);
    (void)fixture.report_failure(fixture.t1, off::FailureClass::TargetUnresponsive, 1);
  });
  Fixture again(config);
  reopen(again);
  confirm_capabilities(again, 2);
  OFF_CHECK_REASON(again.fabric.resume_recovery(operator_request(again)).outcome,
                   off::Reason::FallbackUnhealthy);
}

OFF_TEST(contract, a_settled_attempt_is_not_unknown_after_a_restart) {
  const off::FabricConfig config = stored(unique_directory("contract-settled"));
  session(config, [](Fixture& fixture) { serve_from_fallback(fixture); });
  Fixture again(config);
  reopen(again);
  OFF_CHECK_EQ(again.fabric.restart_summary().attempts_marked_unknown, 0U);
  OFF_CHECK_EQ(again.fabric.restart_summary().services_downgraded, 0U);
}

OFF_TEST(contract, retained_evidence_stays_bounded_through_restarts) {
  off::FabricConfig config = stored(unique_directory("contract-bounded"));
  config.max_evidence_records = 4;
  session(config, [](Fixture& fixture) {
    place_on_first(fixture);
    for (std::uint64_t sequence = 1; sequence <= 8; ++sequence) {
      (void)fixture.report_failure(fixture.t1, off::FailureClass::LinkDown, sequence);
    }
  });
  config.max_journal_bytes = kAlwaysCompact;
  for (int round = 0; round < 2; ++round) {
    Fixture again(config);
    OFF_CHECK_REASON(again.fabric.open(), off::Reason::Ok);
  }
}

OFF_TEST(contract, an_exhausted_epoch_does_not_start_over) {
  const std::filesystem::path directory = unique_directory("contract-epoch");
  {
    OpenedStore opened = open_store(directory);
    OFF_REQUIRE(opened.store.has_value());
    off::CanonicalWriter writer;
    writer.put_u64((std::numeric_limits<off::u64>::max)());
    writer.put_u64(1);
    OFF_CHECK_REASON(commit(opened, off::RecordKind::EpochAdvanced, writer.buffer()),
                     off::Reason::Ok);
  }
  off::Fabric fabric(stored(directory));
  OFF_CHECK_REASON(fabric.open(), off::Reason::GenerationExhausted);
}

OFF_TEST(contract, a_refused_store_leaves_nothing_behind) {
  const off::FabricConfig config = stored(unique_directory("contract-refused"));
  session(config, [](Fixture& fixture) { place_on_first(fixture); });
  {
    OpenedStore opened = open_store(*config.store_directory);
    OFF_REQUIRE(opened.store.has_value());
    OFF_CHECK_REASON(commit(opened, off::RecordKind::ServiceRegistered, {1}), off::Reason::Ok);
  }
  off::Fabric fabric(config);
  OFF_CHECK(fabric.open() != off::Reason::Ok);
  OFF_CHECK(!fabric.is_open());
  OFF_CHECK(fabric.view().services.empty());
  OFF_CHECK(open_store(*config.store_directory).store.has_value());
}

OFF_TEST(contract, a_failed_compaction_does_not_refuse_what_was_committed) {
  const off::FabricConfig config = stored(unique_directory("contract-compaction"));
  session(config, [](Fixture&) {});
  const off::FabricConfig compacting = stored(*config.store_directory, kAlwaysCompact);
  const std::filesystem::path block =
      *config.store_directory / (off::snapshot_file_name(2) + ".tmp");
  std::filesystem::create_directory(block);
  {
    Fixture fixture(compacting);
    reopen(fixture);
    confirm_capabilities(fixture, 2);
    OFF_CHECK_REASON(fixture.place(fixture.t1).outcome, off::Reason::AcceptPlacementEstablished);
  }
  std::filesystem::remove(block);
  Fixture again(compacting);
  reopen(again);
  OFF_CHECK(again.service_view().active.has_value());
}

}  // namespace
