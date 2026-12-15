// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef COMPONENTS_MEMORY_PRESSURE_SYSTEM_MEMORY_PRESSURE_EVALUATOR_HAIKU_H_
#define COMPONENTS_MEMORY_PRESSURE_SYSTEM_MEMORY_PRESSURE_EVALUATOR_HAIKU_H_

#include <cstdint>
#include <memory>

#include "base/memory/memory_pressure_listener.h"
#include "base/sequence_checker.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "components/memory_pressure/memory_pressure_voter.h"
#include "components/memory_pressure/system_memory_pressure_evaluator.h"

namespace memory_pressure::haiku {

// Haiku has no memory pressure notification, so this polls
// get_system_info() and votes MODERATE or CRITICAL while the memory that is
// free or held only by the file cache falls below a share of the total. The
// voting and the cooldown follow the Windows evaluator.
//
// The shares come from --rch-memory-pressure=<moderate>,<critical> (percent
// of RAM; the launcher passes its settings this way), and
// --rch-memory-pressure=off turns the evaluator off. The same switch as the
// Chromium 154 port, so one launcher serves both.
class SystemMemoryPressureEvaluator
    : public memory_pressure::SystemMemoryPressureEvaluator {
 public:
  using MemoryPressureLevel = base::MemoryPressureListener::MemoryPressureLevel;

  static constexpr base::TimeDelta kPeriod = base::Seconds(5);
  // A sustained MODERATE level is announced again every this many periods
  // (10 s).
  static constexpr int kModerateRepeatPeriods = 2;
  static constexpr int kDefaultModeratePercent = 25;
  static constexpr int kDefaultCriticalPercent = 12;
  static constexpr char kSwitch[] = "rch-memory-pressure";

  // Null when the command line turns it off.
  static std::unique_ptr<SystemMemoryPressureEvaluator> CreateFromCommandLine(
      std::unique_ptr<MemoryPressureVoter> voter);

  SystemMemoryPressureEvaluator(int moderate_percent,
                                int critical_percent,
                                std::unique_ptr<MemoryPressureVoter> voter);
  ~SystemMemoryPressureEvaluator() override;

  SystemMemoryPressureEvaluator(const SystemMemoryPressureEvaluator&) = delete;
  SystemMemoryPressureEvaluator& operator=(
      const SystemMemoryPressureEvaluator&) = delete;

 private:
  void CheckMemoryPressure();
  MemoryPressureLevel CalculateCurrentPressureLevel();

  const int moderate_percent_;
  const int critical_percent_;
  int moderate_pressure_repeat_count_ = 0;
  base::RepeatingTimer timer_;

  SEQUENCE_CHECKER(haiku_sequence_checker_);
};

}  // namespace memory_pressure::haiku

#endif  // COMPONENTS_MEMORY_PRESSURE_SYSTEM_MEMORY_PRESSURE_EVALUATOR_HAIKU_H_
