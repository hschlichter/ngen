#pragma once

#include <expected>
#include <optional>
#include <string>

// Runs shell commands on behalf of a process that holds a GPU device open. A child forked from such a process closes the device's file
// when it execs, and the kernel driver can block that close until the GPU's queue is empty, which it never is while the window keeps
// submitting frames. The spawner is a child forked before any device is opened: it runs each command and sends back its output.

// Forks the spawner. Call it first thing in main, before any thread or device exists. Returns false when it could not start; runCommand
// then runs commands from this process.
auto startSpawner() -> bool;

// Runs `command` with /bin/sh and returns what it wrote to stdout and its exit status; nullopt when it could not run. Blocks; any thread.
struct CommandResult {
    std::string output;
    int status = 0;
};
auto runCommand(const std::string& command) -> std::optional<CommandResult>;

// Runs `command` as runCommand does, its stderr kept apart in a file so a warning never reads as its output: what it wrote to stdout when
// it exits 0, else why not, with the start of what it wrote to stderr.
auto runCommandOutput(const std::string& command) -> std::expected<std::string, std::string>;

// `text` in single quotes for /bin/sh.
auto shellQuoted(const std::string& text) -> std::string;
