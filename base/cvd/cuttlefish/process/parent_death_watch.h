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
#include <unistd.h>

namespace cuttlefish {

/*
 * The processes a parent death helper watches. The helper is a fork
 * that never execs, so only async-signal-safe calls and no allocation.
 */
struct ParentDeathWatch {
  struct Entry {
    pid_t pid;
    int sig;
    int fd;  // the entry's pidfd; unused with kqueue
  };
  static constexpr int kMaxEntries = 1024;

  bool WatchParent();
  bool WatchChild(Entry& entry);
  /*
   * Blocks until the pipe is readable (returns 0), a watched process
   * exits (applied in place, returns 1) or the timeout passes (-1).
   */
  int WaitOnce(int timeout_ms);

  void Remove(pid_t pid) {
    for (int i = 0; i < count; i++) {
      if (entries[i].pid != pid) {
        continue;
      }
      if (entries[i].fd >= 0) {
        close(entries[i].fd);
      }
      entries[i--] = entries[--count];
    }
  }

  int pipe_fd;
  int wait_fd;  // the kqueue, or the parent's pidfd
  pid_t parent;
  bool parent_alive;
  int count;
  Entry entries[kMaxEntries];
};

}  // namespace cuttlefish
