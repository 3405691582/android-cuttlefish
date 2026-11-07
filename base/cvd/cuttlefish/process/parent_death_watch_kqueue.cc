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
#include <sys/event.h>
#include <sys/time.h>
#include <sys/types.h>

#include "cuttlefish/process/parent_death_watch.h"

namespace cuttlefish {
namespace {

bool WatchProc(int kq, pid_t pid) {
  struct kevent change;
  EV_SET(&change, pid, EVFILT_PROC, EV_ADD | EV_ONESHOT, NOTE_EXIT, 0, nullptr);
  return kevent(kq, &change, 1, nullptr, 0, nullptr) >= 0;
}

}  // namespace

bool ParentDeathWatch::WatchParent() {
  wait_fd = kqueue();
  if (wait_fd < 0) {
    return false;
  }
  struct kevent change;
  EV_SET(&change, pipe_fd, EVFILT_READ, EV_ADD, 0, 0, nullptr);
  if (kevent(wait_fd, &change, 1, nullptr, 0, nullptr) < 0) {
    return false;
  }
  return WatchProc(wait_fd, parent);
}

bool ParentDeathWatch::WatchChild(Entry& entry) {
  entry.fd = -1;
  return WatchProc(wait_fd, entry.pid);
}

int ParentDeathWatch::WaitOnce(int timeout_ms) {
  struct kevent out[16];
  struct timespec ts = {timeout_ms / 1000, (timeout_ms % 1000) * 1000000L};
  int n;
  do {
    n = kevent(wait_fd, nullptr, 0, out, 16, timeout_ms < 0 ? nullptr : &ts);
  } while (n < 0 && errno == EINTR);
  if (n <= 0) {
    return -1;
  }
  int rval = 1;
  for (int i = 0; i < n; i++) {
    if (out[i].filter == EVFILT_READ) {
      rval = 0;
    } else if (static_cast<pid_t>(out[i].ident) == parent) {
      parent_alive = false;
    } else {
      Remove(out[i].ident);
    }
  }
  return rval;
}

}  // namespace cuttlefish
