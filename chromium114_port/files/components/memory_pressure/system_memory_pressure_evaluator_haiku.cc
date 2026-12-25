// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/memory_pressure/system_memory_pressure_evaluator_haiku.h"

#include <OS.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"

namespace memory_pressure::haiku {

namespace {

// What `sysinfo -mem` calls free, and what the launcher's low-memory warning
// reads: max_pages - used_pages. used_pages already leaves out the file
// cache (vm_page_get_stats() counts cached and modified non-temporary pages
// apart), which the kernel gives back under pressure. Read directly: 114
// declares base::GetSystemMemoryInfo() for Haiku but does not define it.
bool GetMemory(uint64_t* total, uint64_t* available) {
  system_info info;
  if (get_system_info(&info) != B_OK || info.max_pages == 0) {
    return false;
  }
  const uint64_t page = static_cast<uint64_t>(B_PAGE_SIZE);
  *total = static_cast<uint64_t>(info.max_pages) * page;
  const uint64_t used = static_cast<uint64_t>(info.used_pages) * page;
  *available = used < *total ? *total - used : 0;
  // What can still be committed. Haiku refuses an allocation when this runs
  // out, however many pages are free, and it runs out first without swap.
  *available = std::min<uint64_t>(*available, info.free_memory);
  return true;
}

}  // namespace

// static
std::unique_ptr<SystemMemoryPressureEvaluator>
SystemMemoryPressureEvaluator::CreateFromCommandLine(
    std::unique_ptr<MemoryPressureVoter> voter) {
  int moderate = kDefaultModeratePercent;
  int critical = kDefaultCriticalPercent;
  const base::CommandLine* command_line =
      base::CommandLine::ForCurrentProcess();
  if (command_line->HasSwitch(kSwitch)) {
    const std::string value = command_line->GetSwitchValueASCII(kSwitch);
    if (value == "off" || value == "0") {
      LOG(ERROR) << "[RCH] memory pressure monitor off";
      return nullptr;
    }
    const std::vector<std::string> parts = base::SplitString(
        value, ",", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY);
    int m = 0;
    int c = 0;
    if (parts.size() == 2 && base::StringToInt(parts[0], &m) &&
        base::StringToInt(parts[1], &c) && c > 0 && m >= c && m < 100) {
      moderate = m;
      critical = c;
    } else {
      LOG(ERROR) << "[RCH] --" << kSwitch << "=" << value
                 << ": want <moderate>,<critical> percent; using "
                 << moderate << "," << critical;
    }
  }
  return std::make_unique<SystemMemoryPressureEvaluator>(moderate, critical,
                                                         std::move(voter));
}

SystemMemoryPressureEvaluator::SystemMemoryPressureEvaluator(
    int moderate_percent,
    int critical_percent,
    std::unique_ptr<MemoryPressureVoter> voter)
    : memory_pressure::SystemMemoryPressureEvaluator(std::move(voter)),
      moderate_percent_(moderate_percent),
      critical_percent_(critical_percent) {
  uint64_t total = 0;
  uint64_t available = 0;
  if (GetMemory(&total, &available)) {
    LOG(ERROR) << "[RCH] memory pressure: moderate below "
               << total / 100 * moderate_percent_ / 1048576
               << " MB, critical below "
               << total / 100 * critical_percent_ / 1048576 << " MB of "
               << total / 1048576 << " MB (now " << available / 1048576
               << " MB free)";
  }
  // Unretained: the timer is a member and stops when this is destroyed.
  timer_.Start(
      FROM_HERE, kPeriod,
      base::BindRepeating(&SystemMemoryPressureEvaluator::CheckMemoryPressure,
                          base::Unretained(this)));
}

SystemMemoryPressureEvaluator::~SystemMemoryPressureEvaluator() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(haiku_sequence_checker_);
  timer_.Stop();
}

void SystemMemoryPressureEvaluator::CheckMemoryPressure() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(haiku_sequence_checker_);
  const MemoryPressureLevel old_vote = current_vote();
  SetCurrentVote(CalculateCurrentPressureLevel());

  bool notify = false;
  switch (current_vote()) {
    case base::MemoryPressureListener::MEMORY_PRESSURE_LEVEL_NONE:
      notify = old_vote != current_vote();
      break;
    case base::MemoryPressureListener::MEMORY_PRESSURE_LEVEL_MODERATE:
      if (old_vote != current_vote()) {
        moderate_pressure_repeat_count_ = 0;
        notify = true;
      } else if (++moderate_pressure_repeat_count_ == kModerateRepeatPeriods) {
        moderate_pressure_repeat_count_ = 0;
        notify = true;
      }
      break;
    case base::MemoryPressureListener::MEMORY_PRESSURE_LEVEL_CRITICAL:
      notify = true;
      break;
  }
  if (old_vote != current_vote()) {
    LOG(ERROR) << "[RCH] memory pressure " << static_cast<int>(old_vote)
               << " -> " << static_cast<int>(current_vote());
  }
  SendCurrentVote(notify);
}

SystemMemoryPressureEvaluator::MemoryPressureLevel
SystemMemoryPressureEvaluator::CalculateCurrentPressureLevel() {
  uint64_t total = 0;
  uint64_t available = 0;
  if (!GetMemory(&total, &available)) {
    return base::MemoryPressureListener::MEMORY_PRESSURE_LEVEL_NONE;
  }
  if (available <= total / 100 * critical_percent_) {
    return base::MemoryPressureListener::MEMORY_PRESSURE_LEVEL_CRITICAL;
  }
  if (available <= total / 100 * moderate_percent_) {
    return base::MemoryPressureListener::MEMORY_PRESSURE_LEVEL_MODERATE;
  }
  return base::MemoryPressureListener::MEMORY_PRESSURE_LEVEL_NONE;
}

}  // namespace memory_pressure::haiku
