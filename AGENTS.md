# Cataclysm-DDA — working notes

## Running tests

Use the sharded runner, not `tests/cata_test` directly. The suite is
single-threaded, so a sequential full run takes ~40 minutes on a 12-core box;
sharded it is a few minutes.

```bash
python3 tools/run_tests_parallel.py -j $(nproc)                 # whole suite
python3 tools/run_tests_parallel.py "[coop]" -j 4               # by tag or name
python3 tools/run_tests_parallel.py -b tests/mpserver-cata_test "[mp]"
python3 tools/run_tests_parallel.py -j 12 -- --rng-seed 1234    # after --, args go to every shard
```

It exits 0 only when nothing real failed. Where a plan or a task says
`tests/cata_test --user-dir=...`, run this instead — the intent is "run the
regression", not that exact command line.

- **Every shard gets its own `--user-dir`.** This is required, not tidiness: a
  reused user-dir accumulates `past_games_info` and breaks `stats_tracker`.
  The runner handles this; if you ever invoke the binary by hand, use a fresh
  directory under `.data/` each time.
- **Known pre-existing flakes**, reported in their own section and not to be
  blamed on a change: `default_overmap_generation_has_non_mandatory_specials_at_origin`,
  `highway_neighbor_missing_connections_no_crash` and
  `weary_recovery_mutations`. They pass standalone (the last one with 142
  assertions). The runner still exits nonzero on them unless you pass
  `--allow-known-flakes`, so a real regression cannot hide among them. Each
  entry says what it blocks and who fixes it: all three block nothing but a
  clean exit code from a full sharded run, and nobody owns a fix yet -- the
  multiplayer phase work does not touch them, so do not spend a task on them.
- **Known hangs are skipped, and every shard has a time limit.**
  `overmap_terrain_coverage` spins forever when alone on a shard with seed 1
  (41 and 33 minutes in two runs) but passes standalone in ~295 s, so the runner
  leaves out everything in its `KNOWN_HANGS` unless a spec names the test exactly
  (or `--include-hangs`), and says so in its header. Like the flakes, it blocks
  only a clean full run, and nobody owns a fix. Any shard still running after
  `--shard-timeout` seconds (default 900; a healthy full run's longest shard
  takes a few minutes) is killed by PID and reported as TIMED OUT, with the
  tests it never finished. So a new hang costs at most 15 minutes, never a
  whole session. One that hangs reproducibly goes into `KNOWN_HANGS`, with a
  note on what it blocks.
- Balancing improves after the first run: durations are cached per binary in
  `~/.cache/cata-test-par/<binary>.tsv`. The first full run is lumpy.
- Sharding is by test name because the vendored Catch2 is v2.13.10
  (`tests/catch/catch.hpp:2`), which has no `--shard-count` — that is v3 only.

## Artifacts and scratch

Everything transient belongs under `.data/` at the repo root — test user-dirs,
session logs, screenshots, throwaway scripts, manual-gate profiles, downloaded
fixtures. Never `/tmp`, never loose in the working tree.

```bash
tests/cata_test "[mp]" --user-dir=.data/cata-mp-p5/
./mpserver-cataclysm-server --server 4321 --world coop-manual --players 2 \
    --userdir .data/mp-srv 2>&1 | tee .data/mp-srv.log
python3 tools/run_tests_parallel.py -j $(nproc) --outdir .data/par-run
```

`.data/` is ignored by `.gitignore` line 3 (`/.*`), so nothing in it can be
committed by accident — and nothing in it may be committed on purpose either.
A file that must survive a reboot does not belong there; name it in the plan.
The runner already gives every shard its own user-dir; `--outdir` is what points
the scratch tree at `.data/`.

## Waiting for a long build or test run

Builds and full test runs take minutes. Start them with the Bash tool's
`run_in_background`, which notifies on exit — that is the primary mechanism and
needs no waiter at all. A separate waiter is only for work started some other
way, and it has one trap worth knowing.

**Never match a process by a pattern that also appears in the waiter's own
command line.** `pgrep -f` and `pkill -f` scan full command lines, including
the very shell you are running them from, so the waiter finds itself and never
finishes — and `pkill -f` kills its own wrapper shell, which comes back as a
non-zero exit (144 was observed) with the target still alive. Both happened in
practice here: a `pkill -f 'cata_test --user-dir=/tmp/cata-mp-t3-full'` killed
the caller and left the test running, and an `until ! pgrep -f 'cata-sd10|cata-sd03'`
loop "waited" 24 minutes for runs that had finished in 6.

Wait on a **marker in a file**, not on a process:

```bash
# launcher writes a terminal marker no matter how the command exits
( ./long-thing > run.log 2>&1; echo "EXIT:$?" >> run.log ) &

# waiter looks for the marker, so it cannot match itself
until grep -q '^EXIT:' run.log; do sleep 10; done
tail -20 run.log
```

If you must wait on a process, capture its PID at launch (shell state does not
survive between Bash tool calls, so put it in a file) and test that:

```bash
( ./long-thing > run.log 2>&1 ) & echo $! > run.pid
until ! kill -0 "$(cat run.pid)" 2>/dev/null; do sleep 10; done
```

To stop such a run, `kill "$(cat run.pid)"` — by PID, never by `pkill -f`.

Two more ways to mistake "finished" for "fine":

- `cmd | tail -4; echo $?` reports **tail's** status, not the command's. Redirect
  to a file and check `$?` directly, or read `${PIPESTATUS[0]}`.
- `tail -f log | grep -m1 done` can hang forever: if the log goes quiet after the
  match, `tail` never gets SIGPIPE. Poll the file instead.

## Building

```bash
make -j$(nproc) CCACHE=1 TILES=0 TESTS=1                        # normal test build
make -j$(nproc) CCACHE=1 TESTS=1 MULTIPLAYER=1 MP_SERVER=1 BUILD_PREFIX=mpserver-
make -j$(nproc) CCACHE=1 TILES=0 MULTIPLAYER=1 BUILD_PREFIX=mpclient-          # the client
```

- **Build all three before calling multiplayer work done.** The client
  (`MULTIPLAYER=1` without `MP_SERVER`) compiles every file in `src/mp/`,
  server ones included, so server-only code there needs `#if defined(MP_SERVER)`.
  Phase 3a built only the server and the plain game, and the client stayed
  broken from Task 9 to the end of the phase without anyone noticing.

- **The normal build and a `MULTIPLAYER=1` build without `BUILD_PREFIX` share
  `tests/obj`.** Switching defines without `make clean` mixes objects and
  produces ODR breakage that looks like unrelated nonsense (observed: a
  spurious "unknown debug_menu::debug_menu_index" in `[variant]`). Server and
  TSAN builds carry a `BUILD_PREFIX`, which isolates `obj/`.
- These build lines are **debug on purpose**: no `RELEASE=1` means
  `RELEASE = 0` (`Makefile:193-195`) → `-Og` (`Makefile:530-531`), `-g`
  (`Makefile:125`), and no `-DRELEASE`, so `cata_assert` stays live. The
  asserts are the safety net for refactoring work. Do not "speed up" a
  regression run with `RELEASE=1` — parallelism is the answer, not weaker
  checking.
- Tests that live inside `#if defined(MULTIPLAYER)` do **not** compile in the
  plain normal build. A change to such a region is unverified until a
  `MULTIPLAYER=1` build runs.
- `make json_formatter` is not a target; the binary is
  `tools/format/json_formatter.cgi`.

## Style

- `astyle` is **not installed on this machine** — `make astyle` fails with
  Error 127. Verify style by hand instead: 100-column limit, and match the
  conventions of the surrounding file.
- Comments in English.

## Manual MP gate: mouse view ownership (fix/mp-liveview)

Preconditions, in this order — the middle one is what the crash needed:

1. Single client: move the mouse over the map. The `< Mouse view >` hint appears
   and any key closes it. (The hint is owned by the player context, so it must
   still work with nobody else connected.)
2. Two clients: move the mouse over the map as Bo, leave the pointer still, and
   let the hint stay up. Ada moves her mouse and presses keys. Bo's hint stays
   up; Ada's screen never shows it.
3. With Bo's hint still up, close Bo's terminal. Ada keeps playing; the server
   logs `Player N (...) disconnected ...; the session continues` and does not
   abort.
4. Quit with the hint still open (last client leaves, or Escape → quit). The
   process exits without `Assertion 'owner == active_stack' failed`.

## Manual MP gate: baton watchdog (fix/mp-watchdog)

Use the same two-client setup as above (server with `--world coop-manual --players 2`), but
start the server with the trace mirror enabled:

```bash
MP_SCHED_TRACE=1 ./mpserver-cataclysm-server --server 4321 --world coop-manual --players 2 \
  --userdir .data/mp-srv 2>&1 | tee .data/mp-srv.log
```

Without `MP_SCHED_TRACE`, the log carries no `mp sched trace:` lines (the in-memory ring is
always on; the file mirror is opt-in). With it, the trace is written to
`.data/mp-srv/config/debug.log` as `mp sched trace: <gen> <holder> <phase>`; the server rotates
the log on start, so only the current run is in it.

1. Both clients continue their characters, then play for ~1 minute.
2. Move the mouse over the map as Bo and leave the hint up; Ada presses keys.
3. Close Bo's terminal (a real transport close). Ada keeps acting for 60-90 s.
4. `grep "held the baton" .data/mp-srv/config/debug.log` must print nothing while
   `grep -c "mp sched trace:" ...` keeps growing and the generation moves. A real stall (nobody
   acting, the world stuck in one phase for 30 s) must still print exactly one line naming the
   participant.
5. Quit Ada; the server saves and exits with `game ended` / `server stopped`.
