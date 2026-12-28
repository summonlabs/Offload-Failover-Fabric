// Offload Failover Fabric - contract of request keys, cancellation and answers.
// Copyright 2026 Summon Software Labs.
// Licensed under the Apache License, Version 2.0.
#include <atomic>
#include <thread>

#include "contract/contract.hpp"

namespace {

using namespace offtest;

OFF_TEST(contract, a_refused_ingest_is_explained_as_refused) {
  Fixture fixture;
  fixture.build();
  off::FailureEvidence evidence;
  evidence.service = fixture.service;
  evidence.target = fixture.target_ref(fixture.t1);
  evidence.provenance.source = source_name("stranger");
  off::Explanation explanation;
  OFF_CHECK_REASON(fixture.fabric.ingest_failure(evidence, &explanation),
                   off::Reason::EvidenceReporterUnauthorized);
  OFF_CHECK_REASON(explanation.outcome, off::Reason::EvidenceReporterUnauthorized);
  OFF_CHECK(!explanation.accepted);
}

OFF_TEST(contract, a_key_never_answers_for_another_service) {
  Fixture fixture;
  fixture.build();
  add_service(fixture, "svc2");
  OFF_CHECK(fixture.place(fixture.t1, 7).accepted);
  const off::RecoveryDecision other = place(fixture, "svc2", fixture.t1, 7);
  OFF_CHECK(!other.accepted);
  OFF_CHECK_REASON(other.outcome, off::Reason::RequestKeyConflict);
  OFF_CHECK(!other.intent.has_value());
}

OFF_TEST(contract, a_key_never_answers_for_another_operation) {
  Fixture fixture;
  fixture.build();
  OFF_CHECK(fixture.place(fixture.t1, 7).accepted);
  const off::RecoveryDecision other = fixture.fabric.request_failover(operator_request(fixture, 7));
  OFF_CHECK(!other.accepted);
  OFF_CHECK_REASON(other.outcome, off::Reason::RequestKeyConflict);
}

OFF_TEST(contract, a_refusal_is_not_handed_to_a_changed_request) {
  Fixture fixture;
  fixture.build();
  OFF_CHECK_REASON(fixture.place(target_name("absent"), 8).outcome, off::Reason::UnknownTarget);
  const off::RecoveryDecision repeated = fixture.place(target_name("absent"), 8);
  OFF_CHECK_REASON(repeated.outcome, off::Reason::UnknownTarget);
  OFF_CHECK(repeated.duplicate);
  OFF_CHECK_REASON(fixture.place(fixture.t1, 8).outcome, off::Reason::RequestKeyConflict);
}

OFF_TEST(contract, an_acknowledgement_takes_no_request_key) {
  Fixture fixture;
  fixture.build();
  off::IntentAck stray = fixture.ack(off::AttemptId::from_value(99),
                                     off::FailoverGeneration::from_value(1),
                                     off::FenceToken::from_value(1), true);
  stray.key = off::RequestKey::from_value(5);
  OFF_CHECK(!fixture.fabric.acknowledge_intent(stray).accepted);
  OFF_CHECK_REASON(fixture.place(fixture.t1, 5).outcome, off::Reason::AcceptPlacementEstablished);
}

OFF_TEST(contract, a_cancellation_reaches_a_request_in_flight) {
  Fixture fixture;
  fixture.build();
  std::atomic<bool> stop{false};
  std::atomic<bool> done{false};
  std::atomic<off::u64> current{1000};
  std::vector<std::thread> threads;
  for (int index = 0; index < 3; ++index) {
    threads.emplace_back([&]() {
      while (!stop.load()) {
        (void)fixture.fabric.export_canonical(false);
      }
    });
  }
  threads.emplace_back([&]() {
    // Each request waits for a reader and is refused for its missing evidence.
    for (int round = 0; round < 2000 && !stop.load(); ++round) {
      (void)fixture.failover(off::EvidenceId{}, current.fetch_add(1) + 1);
    }
    done.store(true);
  });
  bool landed = false;
  while (!landed && !done.load()) {
    landed = fixture.fabric.cancel(off::RequestKey::from_value(current.load()), nullptr) ==
             off::Reason::Cancelled;
  }
  stop.store(true);
  for (std::thread& thread : threads) {
    thread.join();
  }
  OFF_CHECK(landed);
}

OFF_TEST(contract, a_reopened_runtime_starts_without_old_keys_and_intents) {
  Fixture fixture;
  fixture.build();
  OFF_CHECK(fixture.place(fixture.t1, 5).accepted);
  OFF_CHECK_EQ(fixture.fabric.pending_intents().size(), 1);
  OFF_CHECK_REASON(fixture.fabric.close(), off::Reason::Ok);
  fixture.build();
  OFF_CHECK_EQ(fixture.fabric.pending_intents().size(), 0);
  OFF_CHECK_REASON(fixture.place(fixture.t1, 5).outcome, off::Reason::AcceptPlacementEstablished);
}

OFF_TEST(contract, an_invalid_initial_policy_is_refused) {
  off::FabricConfig config;
  config.initial_policy.max_plan_steps = 0;
  off::Fabric fabric(config);
  OFF_CHECK_REASON(fabric.open(), off::Reason::ImpossibleValue);
  OFF_CHECK(!fabric.is_open());
}

OFF_TEST(contract, a_withdrawn_service_authorises_no_holder) {
  Fixture fixture;
  fixture.build();
  place_on_first(fixture);
  const off::ServiceView view = fixture.service_view();
  OFF_CHECK(claim(fixture, view).authorized);
  withdraw(fixture);
  OFF_CHECK(!claim(fixture, view).authorized);
}

OFF_TEST(contract, a_closed_runtime_authorises_no_holder) {
  Fixture fixture;
  fixture.build();
  place_on_first(fixture);
  const off::ServiceView view = fixture.service_view();
  OFF_CHECK_REASON(fixture.fabric.close(), off::Reason::Ok);
  const off::FenceVerdict verdict = claim(fixture, view);
  OFF_CHECK(!verdict.authorized);
  OFF_CHECK_REASON(verdict.code, off::Reason::ShuttingDown);
}

}  // namespace
