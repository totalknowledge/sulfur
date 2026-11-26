# Agent Instructions

## Project workflow

Use `.agents/` as the canonical project agent-guidance directory. Do not create or use a parallel `.agent/` directory.

Before making code changes, read and follow the applicable project rules in `.agents/context/`.

When the task involves a specific area, also read and follow the relevant task guide or skill in `.agents/skills/`, including any references it requires.

For work involving Wardrobe database usage, read and apply `.agents/skills/wardrobe-database/SKILL.md` and its required references.

Before completing code changes, state which files from `.agents/context/` and `.agents/skills/` were applied.

Do not create files, rename symbols, add comments, or broaden scope unless the user explicitly asks.

## Windows shell preference

I am familiar with Git Bash / Unix-style commands.

Prefer commands like:

- ls
- rm
- cp
- mv
- cat
- grep
- find
- sed
- mkdir
- cd
- pwd

Avoid PowerShell-native commands unless absolutely necessary, such as:

- Get-ChildItem
- Remove-Item
- Copy-Item
- Move-Item
- Select-String
- New-Item

When running commands on Windows, prefer Git Bash syntax and tools.

Use:
C:\Program Files\Git\bin\bash.exe -lc "<command>"

Examples:
C:\Program Files\Git\bin\bash.exe -lc "find . -name '*.rs'"
C:\Program Files\Git\bin\bash.exe -lc "cargo test"

## Node

Use fnm to manage node version changes if necessary.  fnm is installed already.
- default should be node 26.

## C

Use C23 for projects. Use the C skill in the skills folder.

## Build System

Use Bazel as the sole build, test, example and dependency management system. Do not add CMake, Ninja or CTest configuration.

Use Bzlmod and modern `rules_cc` targets. GCC or Clang may provide the C toolchain. Run `bazel build //...` and `bazel test //...`.

## Vulkan

Follow the official Khronos Vulkan specification.