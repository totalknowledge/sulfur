---
name: wardrobe-api-consistency
description: apply when changing wardrobe public APIs, command models, CLI behavior, client behavior, protocol routing, or language-binding-facing surfaces. ensures operation vocabulary, filter shapes, pointer rules, return types, and CLI commands stay aligned across WardrobeClient, WardrobeEngine, server, and CLI. prevents reintroduction of removed operation names and vocabulary drift between surfaces.
---

# Wardrobe API Consistency Rules

Use this reference when changing Wardrobe public APIs, command models, CLI behavior, client behavior, protocol routing, or language-binding-facing surfaces.

## Core Principle

Wardrobe must preserve one storage model, one command model, and one client-facing programming model across embedded, TCP server-backed, and Unix socket-backed execution.

Any API change must be evaluated against all public surfaces:

- `WardrobeEngine`
- `WardrobeClient`
- command protocol types
- CLI commands
- server execution path
- future language bindings

Do not make a public API change that only works for one surface unless the user explicitly approves a temporary divergence.

## Canonical Operation Vocabulary

The public operation vocabulary is:

```text
read
upsert
delete
inspect
count
clean
create
alter
drop
backup
restore
grant
revoke
status
```

Public-facing Rust methods, CLI commands, serialized command variants, server dispatch, and language binding APIs should use these names.

Do not reintroduce removed or legacy public names such as:

```text
FindAll
FindById
FindByFilter
DeleteByFilter
BulkUpsert
Vacuum
Migrate
records
compact
show
```

Internal helper functions may use more specific names when they are not exposed as public API or protocol vocabulary.

## Shared Data Operation Shape

The canonical data-operation shape is:

```text
read(filter, options)
upsert(payload, filter, options)
delete(filter, options)
inspect(filter, options)
count(filter, options)
```

Rules:

- `upsert` is the only RUDIC operation whose first argument is payload.
- `read`, `delete`, `inspect`, and `count` use filter first.
- `options` is always optional.
- Bulk upsert is represented by passing a JSON array payload to `upsert`; do not expose a separate public `bulk_upsert` method.
- A single-object upsert still returns a pointer list with one pointer.

## Terminology Mapping

The user-facing CLI language and Rust API language currently differ.

Use this mapping consistently:

```text
CLI wardrobe = API database
CLI bay      = API schema
CLI drawer   = API drawer
```

Rules:

- Do not mix `wardrobe` and `database` randomly in the same public surface.
- CLI help, CLI docs, and end-user examples should prefer `wardrobe`, `bay`, and `drawer`.
- Rust engine internals may continue using `database`, `schema`, and `drawer` where that is already established.
- Treat this vocabulary split as presentation-level only. Do not create separate storage concepts for them.

## Entry Point Consistency

`WardrobeEngine` is the embedded engine entry point.

`WardrobeClient` is the deployment-neutral facade that selects embedded, TCP, or Unix socket transport from a connection string.

A client-facing feature should normally exist through `WardrobeClient` unless it is intentionally engine-only infrastructure for server integration.

When adding or changing an operation, check whether these layers remain aligned:

```text
WardrobeClient method
ClientDriver method
Command variant
CommandResult variant
WardrobeEngine method
server dispatch
CLI command, when applicable
result expectation helper, when applicable
```

## Connection Consistency

Connection handling must preserve the same public client API across deployment modes.

Supported connection shapes include:

```text
./data
wardrobe://local/path/to/data
wardrobe+file://path/to/data
file://path/to/data
wardrobe://localhost:24842
wardrobe://localhost
wardrobe+unix:///tmp/wardrobe.sock
```

Rules:

- Direct filesystem paths and file-oriented URIs select embedded behavior.
- TCP and Unix socket URIs select network/socket behavior.
- Language bindings should expose one public package and one public client API where possible.
- Binding packages may have separate internal drivers, but should not force users into different public package names just to switch embedded vs network mode.

## OperationFilter Rules

`OperationFilter` is the canonical target/filter input for `read`, `upsert`, `delete`, `inspect`, and `count`, but this reference must not invent or freeze its Rust enum shape.

Rules:

- Treat the implementation in `core/src/wrdb_lib/command/model.rs` as the source of truth for the current concrete `OperationFilter` shape.
- Do not copy a suggested or speculative enum shape from old API notes into implementation plans.
- Document behavior and conversion semantics unless the user specifically asks for the concrete type definition.
- Preserve support for drawer targets, record pointer targets, query/candidate filters, no-filter/default behavior, and combined filters according to the current command model.
- Keep pointer and drawer inference centralized. Do not duplicate ad hoc parsing rules across client, engine, CLI, and server paths.
- If the current concrete shape is missing from context, ask for or inspect `core/src/wrdb_lib/command/model.rs` before making API claims.

Supported equivalent input behaviors to preserve where present:

```json
"@book:123"
"@book"
"book"
{ "_id": "@book:123" }
{ "drawer": "book" }
{ "isbn": "9780000000000" }
{}
[]
```

## Pointer and ID Resolution

Pointer parsing must distinguish:

```text
@book      drawer-only pointer
@book:123  fully qualified record pointer
123        local record id
```

Rules:

- `_id: "@book:123"` means update or create record `123` in drawer `book`.
- `_id: "@book"` means create a new record in drawer `book`.
- `_id: "123"` requires a drawer from the filter and means update or create record `123` in that drawer.
- Missing `_id` requires a drawer from the filter and means create a new record.
- Missing `_id` with no drawer context is invalid.
- Conflicting drawer information between payload and filter is invalid unless an explicit future option defines override behavior.
- Use a focused parser for pointer handling. Do not spread ad hoc string parsing through upsert/read/delete code.

## OperationOptions Rules

`OperationOptions` modifies execution without changing the operation verb.

Current expected option fields:

```rust
pub struct OperationOptions {
    pub multi: Option<bool>,
    pub atomic: Option<bool>,
    pub create_if_missing: Option<bool>,
    pub return_shape: Option<ReturnShape>,
    pub hydrate: Option<bool>,
    pub limit: Option<usize>,
    pub offset: Option<usize>,
    pub order_by: Option<String>,
    pub order_direction: Option<OrderDirection>,
    pub include_diagnostics: Option<bool>,
}
```

Rules:

- Missing options use documented defaults.
- `ReturnShape::Default` is a return-shape enum value, not an additional field on `OperationOptions`.
- Do not add a separate `default` field unless the actual command model changes.
- Unknown JSON options must produce clear invalid input errors.
- Options must be normalized before drawer-level execution.
- Do not add a new operation verb when an option can cleanly modify the behavior of an existing verb.

## Return Shape Rules

Return types should be predictable and stable.

Rules:

- `upsert` returns `UpsertResult::Pointers(Vec<String>)`.
- Single-object upsert still returns a one-item pointer list.
- `read` may return record, records, pointers, exists, or diagnostics depending on `ReturnShape` and filter shape.
- `count` returns `usize`.
- `inspect` returns inspection result types, not data records.
- `backup` returns `BackupArchive`.
- `restore` returns `RestoreReport`.
- Protocol result expectation helpers should reject unexpected `CommandResult` variants with clear errors.

## CLI Consistency

CLI commands should align with the canonical vocabulary.

Preferred current commands:

```text
status
create
drop
clean
upsert
count
inspect
read
delete
alter
backup
restore
grant
revoke
```

Rules:

- Do not reintroduce `show`, `records`, or `compact` as current documented commands unless the user explicitly asks for compatibility aliases.
- If aliases are added, document them as aliases, not canonical commands.
- CLI connection flags such as `--target`, `--connection`, and `--data-dir` are flags, not commands.
- CLI output should remain machine-readable JSON where applicable.
- Logging must not corrupt JSON stdout. Logs should go to stderr or configured destinations.

## Structural and Routing Rules

Wardrobe structural layers are:

```text
tenant
wardrobe/database
bay/schema
drawer
record
```

Rules:

- Tenant is a routing scope, not just a filesystem path.
- Bays/schemas are flat and cannot be nested.
- Drawer is the primary record container and may carry indexes, relationships, delete rules, and metadata.
- Cross-boundary traversal requires explicit fully qualified paths and appropriate clearance.
- Cross-tenant traversal must be rejected inside an explicitly scoped tenant context.
- Non-tenant structural inquiries such as inspect/count may aggregate across active tenant sibling files when that is the established behavior.

## Storage and Backup API Rules

Wardrobe uses the same storage format across embedded and server-backed execution. The current physical storage artifacts are files, but do not describe the product as merely "flat-file based" in public API guidance.

Primary storage artifacts include:

```text
*.drw
*_index.drw
*_meta.drw
.catalog.drw
logical WAL files
transaction WAL files
backup archives
```

Rules:

- Backup and restore should operate through the canonical `backup` and `restore` operations.
- Backup scope should be explicit: wardrobe, bay, or drawer.
- Restore should validate archive format and scope before replacing target storage.
- WAL behavior and checkpointing are durability concerns; do not bypass them from public mutation paths.

## File Creation and Reorganization Guard

Do not create, split, rename, move, or delete source files unless the user explicitly asks for file creation/reorganization or approves a proposed file plan.

When a change appears to require new files:

1. Propose the file plan first.
2. Explain why existing files are insufficient.
3. Wait for explicit approval unless the user already said to create files.

If the user says `do not create new files`, solve within existing files only.

## API Change Checklist

Before returning a patch or recommendation, verify:

- The canonical operation vocabulary is preserved.
- Public method names match CLI/server/protocol vocabulary where applicable.
- `WardrobeClient` and `WardrobeEngine` stay aligned unless divergence is intentional.
- `Command` and `CommandResult` variants are updated consistently.
- Protocol result expectation helpers are updated.
- CLI command names and docs do not contradict the Rust API.
- `OperationFilter` and `OperationOptions` semantics remain stable.
- Pointer parsing is centralized or remains consistent with the pointer rules.
- Tests cover embedded and, where applicable, protocol/server paths.
- No new source files were created unless explicitly requested or approved.

## Expected Agent Output

When using this reference, respond with:

1. A short consistency assessment.
2. The exact API surfaces affected.
3. A focused implementation plan.
4. A diff or concrete code changes.
5. Tests to run.
6. Any unresolved API risk.

Avoid broad architecture essays unless the user asks for design discussion.
