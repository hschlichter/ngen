# Process

`process` starts the programs a tool runs and sees them end, without waiting for them: `ChildProcess` (`childprocess.h`). Standard library
and the OS only: no RPC, no engine code. ngen-editor starts its hosted view and, when the directory has none, an asset server with it
(`src/editor/README.md`); `ngen-test` starts the headless view its tests run in (`src/testrunner/README.md`).

## Rules

- **A session of its own.** The program is started with `posix_spawn` in a new session, so Ctrl-C in the tool's terminal reaches the tool,
  which decides what its programs get, and not them.
- **Its output in a file.** stdout and stderr go to `logPath`; the program's log is its own (an endpoint streams it), the file holds what it
  printed before one existed.
- **One fd passed.** `passFd` reaches the program as `passAs` (3 by default): the editor's shared frames' memfd.
- **Its end polled, never waited for.** A pidfd says when it ended; `poll()` reaps it and says how ("exit 0", "signal 9 (Killed)"), at the
  tool's pace, once a frame or once a loop. `terminate()` sends SIGTERM and then SIGKILL to a program that doesn't quit.
- **Let go, not killed.** A `ChildProcess` that goes away leaves a running program running: the editor's asset server outlives the editor.
- **Platform code by suffix.** `childprocess.h` is the interface; `childprocesslinux.cpp` is Linux's (`posix_spawn`, `pidfd_open`).
