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

#include <errno.h>
#include <poll.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

#include "cuttlefish/process/parent_death_watch.h"

namespace cuttlefish {
namespace {

int PidFd(pid_t pid) {
#ifndef SYS_pidfd_open
  constexpr int SYS_pidfd_open = 434;
#endif
  return syscall(SYS_pidfd_open, pid, 0);
}

}  // namespace

bool ParentDeathWatch::WatchParent() {
  wait_fd = PidFd(parent);
  return wait_fd >= 0;
}

bool ParentDeathWatch::WatchChild(Entry& entry) {
  entry.fd = PidFd(entry.pid);
  return entry.fd >= 0;
}

int ParentDeathWatch::WaitOnce(int timeout_ms) {
  // NOLINTNEXTLINE(misc-include-cleaner)
  struct pollfd fds[kMaxEntries + 2];
  fds[0] = {pipe_fd, POLLIN, 0};  // NOLINT(misc-include-cleaner)
  fds[1] = {wait_fd, POLLIN, 0};  // -1 once the parent is gone
  for (int i = 0; i < count; i++) {
    fds[i + 2] = {entries[i].fd, POLLIN, 0};
  }
  int n;
  do {
    n = poll(fds, count + 2, timeout_ms);  // NOLINT(misc-include-cleaner)
  } while (n < 0 && errno == EINTR);
  if (n <= 0) {
    return -1;
  }
  if (fds[1].revents) {
    parent_alive = false;
    close(wait_fd);
    wait_fd = -1;
  }
  for (int i = count - 1; i >= 0; i--) {
    if (fds[i + 2].revents) {
      Remove(entries[i].pid);
    }
  }
  return fds[0].revents ? 0 : 1;
}

}  // namespace cuttlefish
