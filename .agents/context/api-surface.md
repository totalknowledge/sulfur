# Wardrobe Public API Surface
This document defines the canonical operation vocabulary. Any administrative tool (CLI, GUI, or Agent) must use these variants.

## Core Operations (RUDIC)
- `read(filter: OperationFilter, options: Option<OperationOptions>)`
- `upsert(payload: Value, filter: OperationFilter, options: Option<OperationOptions>)`
- `delete(filter: OperationFilter, options: Option<OperationOptions>)`
- `inspect(filter: OperationFilter, options: Option<OperationOptions>)`
- `count(filter: OperationFilter, options: Option<OperationOptions>)`

## Maintenance & Admin
- `compact(request: CompactRequest)`
- `create(request: CreateRequest)`
- `alter(request: AlterRequest)`
- `drop(request: DropRequest)`
- `backup(source_path: String)`
- `restore(destination_path: String, archive: BackupArchive)`
- `grant(request: PermissionRequest)`
- `revoke(request: PermissionRequest)`
- `status(request: StatusRequest)`

## Key Structs for Agents
- `WardrobeEngine`: Owned by the server for embedded execution.
- `WardrobeClient`: Used by clients (CLI/Network) to wrap `WardrobeEngine` or TCP Unix transports.
- `ConnectionTarget`: Defines if the engine is `EmbeddedPath`, `Network`, or `UnixSocket`.
