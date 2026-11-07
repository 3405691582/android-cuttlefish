//
// Copyright (C) 2025 The Android Open Source Project
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//      http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#pragma once

#include <sys/types.h>

#include "cuttlefish/result/result.h"

namespace cuttlefish {

/*
 * Emulates PR_SET_PDEATHSIG: a helper process forked by the spawner
 * signals the registered children when the spawner exits.
 */
class ParentDeathHelper {
 public:
  // On Linux, only when CUTTLEFISH_PARENT_DEATH_HELPER is set.
  static bool Enabled();

  // Call before forking a child that will register.
  static Result<void> Ensure();

  // Call in the child between fork and exec. Async-signal-safe.
  static void RegisterSelfPreExec(int sig);

  // Call in the spawner after reaping `pid`.
  static void Forget(pid_t pid);
};

}  // namespace cuttlefish
