# minidock V5 — cgroups v2 design (decided Dec 11, 2026)

## Structs
- **config** (created in main, passed by pointer): name (random ID generated at parse time if no --name; validate length + no `/` or `..`), limits. Unset limit = -1 (int64_t). Parser initializes defaults, then parses options; memory already converted to bytes, cpus to quota.
- **runtime**: root_fd (minidocker/), leaf_fd, name. All fds opened with O_CLOEXEC.

## Flow (parent)
1. Parse + validate config (reject memory.high > memory.max) — nothing touches /sys/fs/cgroup before this succeeds.
2. **setup_root** — mkdir minidocker/ (EEXIST ok), enable `+memory +cpu +pids` in root and minidocker/ subtree_control, open minidocker/ → root_fd. Idempotent, nothing to clean on failure.
3. **create_leaf** — mkdirat(root_fd, name). On EEXIST read cgroup.events: populated 1 → fail ("name in use"); populated 0 → cleanup stale leaf, mkdirat once more (fail if EEXIST again; rmdir EBUSY = in use; ENOENT = someone removed it, retry mkdir once). Then openat(root_fd, name, O_RDONLY|O_DIRECTORY|O_CLOEXEC) → leaf_fd. Returns error code, fd via out-param.
4. **write_limits(leaf_fd, config)** — for each set limit: openat(leaf_fd, file, O_WRONLY|O_CLOEXEC), write, close. Skip -1 (fresh leaf defaults to max). Order irrelevant. On failure: print which file + strerror, return error; does NOT clean up itself.
5. **Start child**, limits already written:
   - clone3 with CLONE_INTO_CGROUP + leaf_fd (kernel 5.7+) — child born inside the leaf.
   - Fallback: clone (with namespace flags) + pipe2(O_CLOEXEC). Child closes write end, blocks on read. Parent writes host PID (from clone) to cgroup.procs, then writes 1 byte. Byte → child continues; EOF → child _exit(1).
6. **wait + cleanup** — waitpid (reap, keep exit code as minidock's exit code) → write 1 to cgroup.kill → add inotify watch (IN_MODIFY) on cgroup.events (path or /proc/self/fd/<leaf_fd>/cgroup.events) → read cgroup.events; if not populated 0, block on inotify + re-read → close leaf_fd → unlinkat(root_fd, name, AT_REMOVEDIR) → close inotify fd, root_fd.
- Any failure: main uses `goto` cleanup, undoing only what was created. Cleanup is the same function used for stale leaves.

## Optional later
- Child→parent O_CLOEXEC pipe to report exec failure (EOF = exec succeeded).
- PID 1 / minimal init (reaping, signal forwarding) — still open.
- OCI-style JSON config filling the same config struct.