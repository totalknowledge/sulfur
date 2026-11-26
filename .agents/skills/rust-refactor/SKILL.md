---
name: wardrobe-rust-refactor
description: use when modifying wardrobe rust code for modularity, file boundaries, public api consistency, command routing, storage lifecycle, or reducing oversized modules. do not create new files unless the user explicitly requests file creation or approves a proposed file plan.
---

# Wardrobe Rust Refactor

Before changing code:
1. Identify the exact module boundary involved.
2. List the files that must be read.
3. Do not read unrelated crates unless needed.
4. Do not create new files unless the user explicitly says to create files or approves a file plan.

Project rules:
- Preserve the shared command model across engine, client, server, and CLI.
- Public operation vocabulary must remain: read, upsert, delete, inspect, count, compact, create, alter, drop, backup, restore, grant, revoke, status.
- Do not reintroduce old command names like FindAll, FindById, BulkUpsert, Vacuum, or Migrate.
- CLI terms map to Rust terms:
  - wardrobe = database
  - bay = schema
  - drawer = drawer

Output:
- First give a short implementation plan.
- Then provide a focused diff.
- Then list tests to run.
