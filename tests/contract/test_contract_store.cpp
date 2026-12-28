// Offload Failover Fabric - contract of the durable store.
// Copyright 2026 Summon Software Labs.
// Licensed under the Apache License, Version 2.0.
#include "contract/contract.hpp"

namespace {

using namespace offtest;

constexpr off::RecordKind kKind = off::RecordKind::PolicySet;

/// Commits one-byte records with these values.
void commit_values(const std::filesystem::path& directory, std::initializer_list<off::u8> values) {
  OpenedStore opened = open_store(directory);
  OFF_REQUIRE(opened.store.has_value());
  for (const off::u8 value : values) {
    OFF_CHECK_REASON(commit(opened, kKind, {value}), off::Reason::Ok);
  }
}

/// The values a store gives back, or nothing when it refuses to open.
std::optional<std::vector<off::u8>> values_of(const std::filesystem::path& directory) {
  const OpenedStore opened = open_store(directory);
  if (!opened.store.has_value()) {
    return std::nullopt;
  }
  std::vector<off::u8> out;
  for (const off::Record& record : opened.records) {
    out.push_back(record.payload.at(0));
  }
  return out;
}

OFF_TEST(contract, a_damaged_length_cuts_no_later_commit) {
  const std::filesystem::path directory = unique_directory("contract-length");
  commit_values(directory, {1, 2, 3});
  const std::filesystem::path journal = directory / off::journal_file_name(1);
  std::vector<off::u8> bytes = bytes_of(journal);
  bytes.at(10) = 0x20;  // the first frame now claims 8 KiB
  write_bytes(journal, bytes);
  OFF_CHECK(!values_of(directory).has_value());
  OFF_CHECK(bytes_of(journal) == bytes);
}

OFF_TEST(contract, a_damaged_last_frame_is_a_torn_tail) {
  const std::filesystem::path directory = unique_directory("contract-last");
  commit_values(directory, {1, 2});
  const std::filesystem::path journal = directory / off::journal_file_name(1);
  std::vector<off::u8> bytes = bytes_of(journal);
  bytes.at(bytes.size() - 6) ^= 0xFFU;
  write_bytes(journal, bytes);
  const OpenedStore opened = open_store(directory);
  OFF_REQUIRE(opened.store.has_value());
  OFF_CHECK(opened.report.truncated_tail_repaired);
  OFF_REQUIRE(opened.records.size() == 1);
  OFF_CHECK_EQ(static_cast<int>(opened.records.front().payload.at(0)), 1);
}

OFF_TEST(contract, a_dropped_transaction_makes_room_for_the_next_one) {
  const std::filesystem::path directory = unique_directory("contract-dropped");
  commit_values(directory, {1, 2});
  const std::filesystem::path journal = directory / off::journal_file_name(1);
  std::vector<off::u8> bytes = bytes_of(journal);
  // Without its commit frame, 24 + 8 + 4 bytes, the second transaction is open.
  bytes.resize(bytes.size() - 36);
  write_bytes(journal, bytes);
  {
    OpenedStore opened = open_store(directory);
    OFF_REQUIRE(opened.store.has_value());
    OFF_CHECK_EQ(opened.report.transactions_dropped, 1ULL);
    OFF_CHECK_REASON(commit(opened, kKind, {3}), off::Reason::Ok);
  }
  const std::optional<std::vector<off::u8>> values = values_of(directory);
  OFF_REQUIRE(values.has_value());
  OFF_CHECK(*values == (std::vector<off::u8>{1, 3}));
}

OFF_TEST(contract, a_journal_without_its_snapshot_is_refused) {
  const std::filesystem::path directory = unique_directory("contract-missing");
  {
    OpenedStore opened = open_store(directory);
    OFF_REQUIRE(opened.store.has_value());
    const std::vector<off::u8> state{7};
    OFF_CHECK_REASON(opened.store->compact(state.data(), state.size()), off::Reason::Ok);
    OFF_CHECK_REASON(commit(opened, kKind, {1}), off::Reason::Ok);
  }
  std::filesystem::remove(directory / off::snapshot_file_name(2));
  const OpenedStore opened = open_store(directory);
  OFF_CHECK(!opened.store.has_value());
  OFF_CHECK_REASON(opened.report.reason, off::Reason::SnapshotMissing);
}

OFF_TEST(contract, a_store_has_one_writer) {
  const std::filesystem::path directory = unique_directory("contract-writer");
  {
    OpenedStore first = open_store(directory);
    OFF_REQUIRE(first.store.has_value());
    OFF_CHECK_REASON(commit(first, kKind, {1}), off::Reason::Ok);
    OFF_CHECK(!open_store(directory).store.has_value());
    OFF_CHECK_REASON(commit(first, kKind, {2}), off::Reason::Ok);
  }
  const std::optional<std::vector<off::u8>> values = values_of(directory);
  OFF_REQUIRE(values.has_value());
  OFF_CHECK(*values == (std::vector<off::u8>{1, 2}));
}

OFF_TEST(contract, a_directory_may_have_any_name) {
  const std::filesystem::path directory =
      unique_directory("contract-name") / std::filesystem::path(u8"st\u00f6re-\u4e16\u754c");
  commit_values(directory, {1});
  const std::optional<std::vector<off::u8>> values = values_of(directory);
  OFF_REQUIRE(values.has_value());
  OFF_CHECK_EQ(values->size(), 1);
}

OFF_TEST(contract, a_failed_compaction_keeps_the_current_journal) {
  const std::filesystem::path directory = unique_directory("contract-rotation");
  {
    OpenedStore opened = open_store(directory);
    OFF_REQUIRE(opened.store.has_value());
    OFF_CHECK_REASON(commit(opened, kKind, {1}), off::Reason::Ok);
    // The next journal cannot be created while a directory has its name.
    std::filesystem::create_directory(directory / off::journal_file_name(2));
    const std::vector<off::u8> state{7};
    OFF_CHECK(opened.store->compact(state.data(), state.size()) != off::Reason::Ok);
    OFF_CHECK_REASON(commit(opened, kKind, {2}), off::Reason::Ok);
  }
  const std::optional<std::vector<off::u8>> values = values_of(directory);
  OFF_REQUIRE(values.has_value());
  OFF_CHECK(*values == (std::vector<off::u8>{1, 2}));
}

OFF_TEST(contract, a_journal_never_outgrows_what_open_reads) {
  const std::filesystem::path directory = unique_directory("contract-growth");
  constexpr off::u64 kBound = 4096;
  std::size_t committed = 0;
  {
    OpenedStore opened = open_store(directory, kBound);
    OFF_REQUIRE(opened.store.has_value());
    const std::vector<off::u8> payload(512U << 10U, 5);
    while (committed < 16 && commit(opened, kKind, payload) == off::Reason::Ok) {
      ++committed;
    }
  }
  OFF_CHECK(committed > 0);
  const OpenedStore again = open_store(directory, kBound);
  OFF_REQUIRE(again.store.has_value());
  OFF_CHECK_EQ(again.records.size(), committed);
}

}  // namespace
