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

#include "cuttlefish/process/parent_death_helper.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

#include <mutex>

#include "cuttlefish/posix/strerror.h"
#include "cuttlefish/process/parent_death_watch.h"
#include "cuttlefish/result/result.h"

namespace cuttlefish {
namespace {

struct Registration {
  pid_t pid;
  int32_t sig;  // 0 forgets the pid
};

// How long the helper waits for the pipe to reach EOF once the spawner
// is dead before it signals anyway (a non-exec'd child that never
// closes its inherited write end would otherwise hold it up forever).
constexpr int kDrainTimeoutMs = 5000;

// The write end of the helper's pipe and the pid of the process that
// forked the helper. A child forked without exec inherits both and
// must not mistake them for its own.
int helper_fd = -1;
pid_t helper_owner = -1;
std::mutex ensure_mutex;

/*
 * Everything below runs in the helper: a fork of a multithreaded
 * process that never execs, so only async-signal-safe calls and no
 * allocation.
 */
struct Helper {
  ParentDeathWatch watch;
  Registration partial;
  size_t partial_bytes;
};

void Apply(ParentDeathWatch& w, const Registration& r) {
  if (r.sig == 0) {
    w.Remove(r.pid);
    return;
  }
  if (w.count == ParentDeathWatch::kMaxEntries) {
    return;
  }
  ParentDeathWatch::Entry& e = w.entries[w.count];
  e.pid = r.pid;
  e.sig = r.sig;
  // Failure means the child is already gone (ESRCH): nothing to signal.
  if (w.WatchChild(e)) {
    w.count++;
  }
}

// Applies what the pipe has; false at EOF.
bool ReadRegistrations(Helper& h) {
  Registration buf[64];
  char* base = reinterpret_cast<char*>(buf);
  // A write below PIPE_BUF is atomic but a read may still split it.
  memcpy(base, &h.partial, h.partial_bytes);
  ssize_t n;
  do {
    // NOLINTNEXTLINE(clang-analyzer-unix.BlockInCriticalSection): see Ensure
    n = read(h.watch.pipe_fd, base + h.partial_bytes,
             sizeof(buf) - h.partial_bytes);
  } while (n < 0 && errno == EINTR);
  if (n <= 0) {
    return false;
  }
  const size_t have = h.partial_bytes + n;
  const size_t whole = have / sizeof(Registration);
  for (size_t i = 0; i < whole; i++) {
    Apply(h.watch, buf[i]);
  }
  h.partial_bytes = have - whole * sizeof(Registration);
  memcpy(&h.partial, base + whole * sizeof(Registration), h.partial_bytes);
  return true;
}

/*
 * Inherited descriptors must not outlive the spawner in the helper:
 * a pipe the spawner's own parent reads to EOF would never close.
 */
void DropInheritedFds(int keep) {
  const int null = open("/dev/null", O_RDWR);
  if (null >= 0) {
    dup2(null, 0);
    dup2(null, 1);
    dup2(null, 2);
    close(null);
  }
  dup2(keep, 3);
  long max = sysconf(_SC_OPEN_MAX);
  if (max < 0 || max > 65536) {
    max = 65536;
  }
  for (int fd = 4; fd < max; fd++) {
    close(fd);
  }
}

[[noreturn]] void HelperMain(int pipe_fd, pid_t parent) {
  // The helper shares the spawner's process group; a signal aimed at
  // the group must not take it out before it has acted.
  sigset_t block;  // NOLINT(misc-include-cleaner): <signal.h>
  sigemptyset(&block);
  sigaddset(&block, SIGHUP);
  sigaddset(&block, SIGINT);
  sigaddset(&block, SIGTERM);
  sigprocmask(SIG_BLOCK, &block, nullptr);
  DropInheritedFds(pipe_fd);

  static Helper h;  // zero-initialised, and too big for the stack
  ParentDeathWatch& w = h.watch;
  w.pipe_fd = 3;
  w.parent = parent;
  // Failure means the spawner is already gone (ESRCH): go straight to
  // the drain.
  w.parent_alive = w.WatchParent();
  while (w.parent_alive) {
    if (w.WaitOnce(-1) == 0 && !ReadRegistrations(h)) {
      break;  // EOF: only possible once the spawner is dead
    }
  }
  // Drain late registrations until every write end is closed.
  for (;;) {
    const int r = w.WaitOnce(kDrainTimeoutMs);
    if (r < 0 || (r == 0 && !ReadRegistrations(h))) {
      break;
    }
  }
  for (int i = 0; i < w.count; i++) {
    kill(w.entries[i].pid, w.entries[i].sig);
  }
  _exit(0);
}

void Write(const Registration& r) {
  // A dead helper must not kill the writer with SIGPIPE.
  sigset_t sigpipe;
  sigset_t old;
  sigemptyset(&sigpipe);
  sigaddset(&sigpipe, SIGPIPE);
  pthread_sigmask(SIG_BLOCK, &sigpipe, &old);
  ssize_t n;
  do {
    n = write(helper_fd, &r, sizeof(r));
  } while (n < 0 && errno == EINTR);
  if (n < 0 && errno == EPIPE && !sigismember(&old, SIGPIPE)) {
    sigset_t pending;
    sigpending(&pending);
    if (sigismember(&pending, SIGPIPE)) {
      int sig;
      sigwait(&sigpipe, &sig);
    }
  }
  pthread_sigmask(SIG_SETMASK, &old, nullptr);
}

}  // namespace

bool ParentDeathHelper::Enabled() {
#ifdef __linux__
  return getenv("CUTTLEFISH_PARENT_DEATH_HELPER") != nullptr;
#else
  return true;
#endif
}

Result<void> ParentDeathHelper::Ensure() {
  std::lock_guard lock(ensure_mutex);
  const pid_t self = getpid();
  if (helper_fd >= 0 && helper_owner == self) {
    return {};
  }
  if (helper_fd >= 0) {
    // Inherited across a fork without exec. That process's helper must
    // see EOF once we are done registering with it, so let go now.
    close(helper_fd);
    helper_fd = -1;
  }
  int fds[2];
  CF_EXPECTF(pipe(fds) == 0, "pipe failed: {}", StrError());
  fcntl(fds[0], F_SETFD, FD_CLOEXEC);
  fcntl(fds[1], F_SETFD, FD_CLOEXEC);
  const pid_t pid = fork();
  if (pid == 0) {
    // The analyzer follows this into the helper's blocking reads and
    // believes they happen under ensure_mutex; the child is alone.
    HelperMain(fds[0], self);
  }
  close(fds[0]);
  if (pid < 0) {
    close(fds[1]);
    return CF_ERRF("fork failed: {}", StrError());
  }
  helper_fd = fds[1];
  helper_owner = self;
  return {};
}

void ParentDeathHelper::RegisterSelfPreExec(int sig) {
  if (helper_fd >= 0) {
    Write({getpid(), sig});
  }
}

void ParentDeathHelper::Forget(pid_t pid) {
  if (helper_fd >= 0 && helper_owner == getpid()) {
    Write({pid, 0});
  }
}

}  // namespace cuttlefish
