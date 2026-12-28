// Offload Failover Fabric - contract of attempts, effects and ambiguity.
// Copyright 2026 Summon Software Labs.
// Licensed under the Apache License, Version 2.0.
#include "contract/contract.hpp"

namespace {

using namespace offtest;

constexpr off::EffectKind kActivated = off::EffectKind::ActivationAccepted;
constexpr off::EffectKind kHealthyEffect = off::EffectKind::ServiceHealthy;
constexpr off::EffectKind kTransferred = off::EffectKind::StateTransferComplete;
constexpr off::EffectResult kPositive = off::EffectResult::Positive;

OFF_TEST(contract, a_target_declared_alive_stays_active) {
  Fixture fixture;
  fixture.build();
  place_on_first(fixture);
  const off::EvidenceId evidence = ambiguous_failure(fixture, 1);
  OFF_CHECK(resolve(fixture, evidence, false).accepted);
  OFF_CHECK_EQ(fixture.service_view().lifecycle, off::LifecyclePhase::Active);
  OFF_CHECK(effect(fixture, kActivated, kPositive, 1).accepted);
  OFF_CHECK_REASON(effect(fixture, kHealthyEffect, kPositive, 2).outcome,
                   off::Reason::AcceptContinuityVerified);
}

OFF_TEST(contract, a_repeated_denial_gets_the_recorded_answer) {
  Fixture fixture;
  fixture.build();
  place_on_first(fixture);
  const off::EvidenceId evidence = ambiguous_failure(fixture, 1);
  OFF_CHECK(resolve(fixture, evidence, false, 12).accepted);
  const off::RecoveryDecision repeated = resolve(fixture, evidence, false, 12);
  OFF_CHECK(repeated.accepted);
  OFF_CHECK(repeated.duplicate);
  OFF_CHECK_REASON(repeated.outcome, off::Reason::AcceptAmbiguityResolvedNoFailover);
}

OFF_TEST(contract, a_confirmed_failure_explains_who_confirmed_it) {
  Fixture fixture;
  fixture.build();
  place_on_first(fixture);
  const off::EvidenceId evidence = ambiguous_failure(fixture, 1);
  const off::RecoveryDecision decision = resolve(fixture, evidence, true);
  OFF_CHECK(decision.accepted);
  OFF_CHECK(explains(decision, off::Reason::AcceptAmbiguityResolvedFailover));
}

OFF_TEST(contract, an_attempt_that_failed_takes_no_further_effect) {
  Fixture fixture;
  fixture.build();
  fail_over(fixture);
  OFF_CHECK_REASON(effect(fixture, kActivated, off::EffectResult::Negative, 1).outcome,
                   off::Reason::EffectNegative);
  OFF_CHECK(!effect(fixture, kActivated, kPositive, 2).accepted);
  OFF_CHECK(!effect(fixture, kHealthyEffect, kPositive, 3).accepted);
  OFF_CHECK_EQ(fixture.service_view().lifecycle, off::LifecyclePhase::Failed);
}

OFF_TEST(contract, an_attempt_that_failed_takes_no_acknowledgement) {
  Fixture fixture;
  fixture.build();
  fail_over(fixture);
  OFF_CHECK_REASON(effect(fixture, kActivated, off::EffectResult::Negative, 1).outcome,
                   off::Reason::EffectNegative);
  OFF_CHECK(!acknowledge(fixture, true).accepted);
  OFF_CHECK_EQ(fixture.service_view().recovery, off::RecoveryPhase::EffectReported);
}

OFF_TEST(contract, a_live_placement_has_nothing_to_resume) {
  Fixture fixture;
  fixture.build();
  place_on_first(fixture);
  OFF_CHECK_REASON(fixture.fabric.resume_recovery(operator_request(fixture)).outcome,
                   off::Reason::NoFailoverInProgress);
  OFF_CHECK_EQ(fixture.service_view().lifecycle, off::LifecyclePhase::Active);
}

OFF_TEST(contract, the_outcome_of_an_attempt_follows_its_effects) {
  Fixture fixture;
  fixture.build();
  fail_over(fixture);
  OFF_CHECK(effect(fixture, kActivated, kPositive, 1).accepted);
  OFF_CHECK_EQ(fixture.service_view().last_outcome, off::AttemptOutcome::EffectReported);
  OFF_CHECK(effect(fixture, kHealthyEffect, kPositive, 2).accepted);
  OFF_CHECK_EQ(fixture.service_view().last_outcome, off::AttemptOutcome::Verified);
}

OFF_TEST(contract, a_first_placement_serves_as_active) {
  Fixture fixture;
  fixture.build();
  place_on_first(fixture);
  OFF_CHECK(effect(fixture, kActivated, kPositive, 1).accepted);
  OFF_CHECK(effect(fixture, kHealthyEffect, kPositive, 2).accepted);
  OFF_CHECK_EQ(fixture.service_view().lifecycle, off::LifecyclePhase::Active);
}

OFF_TEST(contract, state_never_goes_back_behind_a_verified_transfer) {
  Fixture fixture;
  fixture.statefulness = off::Statefulness::Stateful;
  fixture.preconditions.insert(off::Precondition::StateTransfer);
  fixture.service_state_generation = off::StateGeneration::from_value(1);
  fixture.build();
  fail_over(fixture);
  OFF_CHECK_REASON(effect(fixture, kTransferred, kPositive, 1, 5).outcome,
                   off::Reason::AcceptStateTransferVerified);
  OFF_CHECK(effect(fixture, kActivated, kPositive, 2).accepted);
  OFF_CHECK(effect(fixture, kHealthyEffect, kPositive, 3).accepted);
  OFF_CHECK(fixture
                .failover(fixture.report_failure(fixture.t2,
                                                 off::FailureClass::TargetUnresponsive, 2))
                .accepted);
  OFF_CHECK_REASON(effect(fixture, kTransferred, kPositive, 4, 3).outcome,
                   off::Reason::StateGenerationStale);
  // The descriptor is still the registered one.
  fixture.register_service();
}

OFF_TEST(contract, a_required_transfer_is_required_of_every_service) {
  Fixture fixture;
  fixture.preconditions.insert(off::Precondition::StateTransfer);
  fixture.build();
  fail_over(fixture);
  OFF_CHECK(effect(fixture, kActivated, kPositive, 1).accepted);
  (void)effect(fixture, kHealthyEffect, kPositive, 2);
  OFF_CHECK_EQ(fixture.service_view().continuity, off::ContinuityClass::Degraded);
}

OFF_TEST(contract, only_an_enrolled_executor_acknowledges) {
  Fixture fixture;
  fixture.build();
  fail_over(fixture);
  const off::ServiceView view = fixture.service_view();
  off::IntentAck ack = fixture.ack(view.current_attempt, view.generation, view.fence, false);
  ack.executor = source_name("stranger");
  OFF_CHECK_REASON(fixture.fabric.acknowledge_intent(ack).outcome,
                   off::Reason::EffectReporterUnauthorized);
  OFF_CHECK_EQ(fixture.service_view().lifecycle, off::LifecyclePhase::RecoveryAuthorized);
}

OFF_TEST(contract, a_repeated_acknowledgement_is_accepted_as_a_duplicate) {
  Fixture fixture;
  fixture.build();
  fail_over(fixture);
  OFF_CHECK(acknowledge(fixture, true).accepted);
  const off::RecoveryDecision repeated = acknowledge(fixture, true);
  OFF_CHECK(repeated.accepted);
  OFF_CHECK(repeated.duplicate);
}

OFF_TEST(contract, an_acknowledgement_cannot_be_turned_around) {
  Fixture fixture;
  fixture.build();
  fail_over(fixture);
  OFF_CHECK(acknowledge(fixture, true).accepted);
  OFF_CHECK_REASON(acknowledge(fixture, false).outcome, off::Reason::TransitionRefused);
}

OFF_TEST(contract, a_withdrawn_service_takes_no_acknowledgement_and_no_effect) {
  Fixture fixture;
  fixture.build();
  fail_over(fixture);
  withdraw(fixture);
  OFF_CHECK(!acknowledge(fixture, false).accepted);
  OFF_CHECK(!effect(fixture, kActivated, kPositive, 1).accepted);
  OFF_CHECK_EQ(fixture.service_view().lifecycle, off::LifecyclePhase::Withdrawn);
}

OFF_TEST(contract, a_withdrawn_service_takes_no_failure_and_no_failback) {
  Fixture fixture;
  fixture.build();
  serve_from_fallback(fixture);
  adopt_first_again(fixture);
  withdraw(fixture);
  OFF_CHECK_REASON(fixture.try_report_failure(fixture.t2, off::FailureClass::LinkDown, 2,
                                              off::AmbiguityState::Ambiguous),
                   off::Reason::ServiceStateIncompatible);
  OFF_CHECK_REASON(failback(fixture, fixture.operator_source).outcome,
                   off::Reason::ServiceStateIncompatible);
  OFF_CHECK_EQ(fixture.service_view().lifecycle, off::LifecyclePhase::Withdrawn);
}

OFF_TEST(contract, a_withdrawn_service_has_no_ambiguity_to_resolve) {
  Fixture fixture;
  fixture.build();
  place_on_first(fixture);
  const off::EvidenceId evidence = ambiguous_failure(fixture, 1);
  withdraw(fixture);
  OFF_CHECK(!resolve(fixture, evidence, false).accepted);
  OFF_CHECK(!resolve(fixture, evidence, true).accepted);
  OFF_CHECK_EQ(fixture.service_view().lifecycle, off::LifecyclePhase::Withdrawn);
}

}  // namespace
