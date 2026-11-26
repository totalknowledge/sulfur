---
name: wardrobe-cli-behavior
description: apply when modifying wardrobe CLI commands, argument parsing, output formatting, connection handling, or error behavior. enforces the thin-wrapper principle — CLI must delegate to WardrobeClient, never duplicate engine logic. preserves canonical command vocabulary and prevents introduction of prohibited aliases.
---

# CLI Behavior

This document defines the invariants of the Wardrobe CLI. Any modification to the CLI must preserve these rules.

---

## Canonical Purpose

The CLI is a thin wrapper around the public Wardrobe API.

It is responsible for:

- parsing arguments
- validating CLI syntax
- constructing request objects
- invoking the appropriate `WardrobeClient` API
- rendering results

The CLI must never contain storage logic, business logic, routing logic, or duplicate implementation that belongs in the engine.

---

## Public Vocabulary

The CLI must use the same canonical operation names as the Rust API.

Approved operations:

- read
- upsert
- delete
- inspect
- count
- clean
- create
- alter
- drop
- backup
- restore
- grant
- revoke
- status

Do not introduce aliases unless explicitly approved.

Examples of prohibited aliases include:

- find
- query
- list
- show
- get
- insert
- update
- remove
- destroy
- compact
- vacuum

---

## Structural Vocabulary

The CLI must consistently use the public structural model.

Approved terms:

- wardrobe
- bay
- drawer
- tenant

Do not expose internal terminology.

---

## API Delegation

Every command should translate directly into a corresponding `WardrobeClient` method.

The CLI should never duplicate logic already implemented in the client or engine.

---

## Request Objects

When an operation has a request type, construct the request object and pass it directly.

Do not manually reproduce engine behavior.

---

## Output

The CLI is responsible only for presentation.

Business decisions belong in the engine.

Do not compute alternate interpretations of returned values.

---

## Errors

Return engine errors whenever possible.

Avoid inventing CLI-specific error semantics unless the failure occurs before reaching the client (argument parsing, malformed JSON, missing required parameters, etc.).

---

## JSON

Accept JSON exactly once.

Deserialize once.

Pass typed request objects or canonical values into the client.

Avoid repeated parsing.

---

## Connection Handling

The CLI determines the connection target.

The client determines the transport.

The engine determines execution.

Do not bypass this layering.

---

## Logging

Logging should describe CLI activity.

Do not emit duplicate engine diagnostics.

---

## File Creation

Do not create new modules, files, or command handlers unless explicitly requested.

Prefer extending existing command routing.

---

## Compatibility

Changes to CLI syntax must remain consistent with:

- public Rust API
- network protocol
- server implementation

If one changes, verify the others remain synchronized.

---

## Before Completing CLI Changes

Verify:

- no new aliases were introduced
- canonical command names remain unchanged
- request objects are used correctly
- delegation remains client → engine
- output formatting is unchanged unless requested
- no business logic migrated into the CLI
- no files were created without explicit approval
