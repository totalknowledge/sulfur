# Testing Standards

This document defines the preferred testing style for Wardrobe code.

These rules apply to every code change. Testing impact should be considered even when the task is not explicitly described as a testing task.

---

## Default Testing Style

The default test style is isolated unit testing.

A unit test should focus on the function, method, struct, or module behavior under test.

Dependencies outside the unit under test should be mocked, faked, stubbed, or replaced with in-memory equivalents when practical.

Do not turn a unit test into an integration test just because calling the real dependency is easy.

---

## Coverage Expectations

Wardrobe should aim for at least 80/80/80 coverage:

- 80% line coverage
- 80% function coverage
- 80% region coverage

When modifying a file, try to improve or preserve that file's individual coverage.

Do not consume excessive tokens trying to exhaustively design coverage for unrelated code.

Focus coverage effort on the files and behavior directly touched by the change.

If coverage cannot reasonably be improved in the current task, state why briefly.

---

## Branch Coverage Note

If `llvm-cov` reports branch coverage as `0`, do not automatically treat that as a Wardrobe test failure.

Branch coverage depends on compiler instrumentation, coverage flags, Rust version, `cargo llvm-cov` settings, and whether branch/MC/DC-style coverage is enabled and supported for the build.

Use line, function, and region coverage as the primary 80/80/80 targets unless branch coverage has been explicitly configured and validated for the project.

Do not spend tokens debugging branch coverage unless the user specifically asks for coverage tooling help.

---

## Public Surface Tests

Public surfaces must be tested, but they are not the only valid test boundary.

Use public API tests to verify:

- exported API behavior
- client-facing method contracts
- CLI behavior
- protocol compatibility
- end-to-end command routing
- cross-layer integration

Do not force all coverage through the public API when the behavior being tested lives deeper in the stack.

Lower-level modules should have direct tests when direct tests make the behavior clearer, faster, or better isolated.

---

## Internal Unit Tests

Internal functions and modules may be tested directly when they contain meaningful behavior.

Direct internal tests are appropriate for:

- parsers
- validators
- routing resolution
- filter normalization
- pointer handling
- command/result translation
- storage format helpers
- WAL entry encoding/decoding
- query matching
- error handling branches

Do not hide important lower-level behavior behind only broad integration tests.

---

## Mocking and Fakes

Prefer mocking dependencies that are not the subject of the test.

Use mocks, fakes, stubs, or small test-only implementations to isolate:

- filesystem access
- network transport
- server connections
- clocks
- randomness
- command executors
- storage backends
- external processes

Mocks should verify interaction only when interaction is the behavior being tested.

Avoid over-mocking simple value transformations.

---

## Disk I/O

Tests should avoid creating real on-disk files by default.

Prefer:

- in-memory buffers
- fake storage adapters
- temporary in-memory structures
- mocked filesystem boundaries
- test doubles around file access

Use real disk only when the feature being tested is specifically about physical storage behavior, file format compatibility, recovery, backup, restore, locking, or filesystem failure handling.

When disk is required, use isolated temporary locations and clean them up.

Do not depend on existing local filesystem state.

---

## Integration Tests

Integration tests are still required where behavior crosses boundaries.

Use integration tests for:

- client to engine behavior
- CLI command parsing and dispatch
- protocol serialization/deserialization
- embedded vs remote consistency
- storage recovery
- backup and restore
- WAL replay
- lock behavior

Integration tests should be fewer, broader, and clearly separated from isolated unit tests.

Do not use integration tests as a substitute for precise unit tests.

---

## CLI Tests

CLI tests should focus on CLI responsibilities:

- argument parsing
- command selection
- request construction
- JSON parsing errors
- output formatting
- exit/error behavior

CLI tests should not re-test engine storage behavior except in explicit integration coverage.

If possible, mock the client boundary when testing CLI command construction.

Do not run or recommend shell-based CLI functional tests unless the user explicitly asks for functional testing, CLI release validation, or script-based test workflows.

---

## Client Tests

Client tests should verify that `WardrobeClient`:

- selects the correct driver from the connection target
- delegates to the driver correctly
- preserves the public API contract
- returns expected typed results
- handles protocol result mismatches correctly

Client tests should not duplicate full engine behavior unless the test is intentionally integration-level.

---

## Engine Tests

Engine tests may use direct internal boundaries when testing lower-level behavior.

Prefer isolated tests for:

- operation filter resolution
- operation option normalization
- pointer parsing
- command dispatch routing
- validation
- result conversion

Use broader engine integration tests only when the behavior depends on several engine layers working together.

---

## Storage Tests

Storage tests should avoid real files unless file behavior is the subject of the test.

Use real disk for:

- binary storage format compatibility
- reader/writer offset behavior
- WAL persistence and replay
- recovery after interrupted writes
- backup archive materialization
- restore behavior
- lock files
- catalog persistence

Do not use real disk merely to avoid creating a mockable boundary.

---

## Regression Tests

Every bug fix should include a regression test when practical.

The regression test should target the smallest meaningful boundary that reproduces the bug.

Do not write a broad integration test when a focused unit test would catch the regression.

---

## Determinism

Tests must be deterministic.

Avoid hidden dependence on:

- test order
- wall-clock timing
- existing files
- random values
- network availability
- global mutable state

Where unavoidable, isolate and control the dependency.

---

## Test File Creation

Do not create new test files or reorganize test modules unless explicitly requested.

Prefer extending the nearest existing test module.

If new files are needed, propose the file plan first.

---

## Before Completing Code Changes

For any code change, state the test impact briefly:

- whether tests should be added or updated
- which existing test module or file should be touched
- whether the change should preserve or improve coverage for modified files

Do not consume excessive tokens designing unrelated tests.

---

## Before Completing Test Changes

Verify:

- the function under test is isolated where practical
- dependencies are mocked or faked unless intentionally under test
- real disk I/O is avoided unless required by the behavior
- lower-level logic is not only covered through broad public-surface tests
- public API behavior still has explicit coverage
- regression coverage targets the smallest useful boundary
- tests are deterministic
- modified files preserve or improve their individual coverage when practical
- no new files were created without approval
