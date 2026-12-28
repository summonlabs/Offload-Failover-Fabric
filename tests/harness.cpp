// Copyright 2026 Summon Software Labs.
// Licensed under the Apache License, Version 2.0.
#include "testing.hpp"

#include <algorithm>
#include <cstdio>
#include <string>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace offtest {

std::vector<Case>& registry() {
  static std::vector<Case> cases;
  return cases;
}

namespace {
Failure g_failure{};
bool g_has_failure = false;
}  // namespace

void record_failure(const char* file, int line, const std::string& message) {
  if (g_has_failure) {
    return;
  }
  g_has_failure = true;
  g_failure.file = file;
  g_failure.line = line;
  g_failure.message = message;
}

void clear_failure() {
  g_has_failure = false;
  g_failure = Failure{};
}

const Failure* current_failure() { return g_has_failure ? &g_failure : nullptr; }

Registrar::Registrar(const char* suite, const char* name, std::function<void()> body) {
  registry().push_back(Case{suite, name, std::move(body)});
}

namespace {

/// The processes a test starts end with the test program, however it ends.
void bind_children_to_this_process() {
#if defined(_WIN32)
  const HANDLE job = ::CreateJobObjectW(nullptr, nullptr);
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  ::SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
  ::AssignProcessToJobObject(job, ::GetCurrentProcess());
#endif
}

}  // namespace

int run_case(const std::string& name) {
  std::vector<Case>& cases = registry();
  cases.erase(std::remove_if(cases.begin(), cases.end(),
                             [&name](const Case& test) { return test.name != name; }),
              cases.end());
  return cases.empty() ? 2 : run_all({});
}

int run_all(const std::string& filter) {
  bind_children_to_this_process();
  int failures = 0;
  int executed = 0;
  for (const Case& test : registry()) {
    const std::string full = test.suite + "." + test.name;
    if (!filter.empty() && full.find(filter) == std::string::npos) {
      continue;
    }
    ++executed;
    clear_failure();
    std::printf("[run ] %s\n", full.c_str());
    std::fflush(stdout);
    test.body();
    const Failure* failure = current_failure();
    if (failure == nullptr) {
      std::printf("[ ok ] %s\n", full.c_str());
      std::fflush(stdout);
      continue;
    }
    ++failures;
    std::printf("[FAIL] %s\n        %s:%d: %s\n", full.c_str(), failure->file.c_str(),
                failure->line, failure->message.c_str());
    std::fflush(stdout);
  }
  std::printf("\n%d case(s) executed, %d failure(s)\n", executed, failures);
  std::fflush(stdout);
  return failures;
}

}  // namespace offtest
