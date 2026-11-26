---
name: wardrobe-database
description: use the wardrobe object database correctly from typescript, nestjs, angular, node, bun, deno, rust, embedded clients, or server clients. apply when designing, reviewing, debugging, or generating wardrobe persistence code, especially reads, upserts, deletes, pointers, drawers, nested game objects, arrays, maps, return shapes, and service boundaries. prevent mongo-style decomposition, invented record wrappers, speculative normalization, duplicate dtos, json-string fields, and unnecessary repository or serializer layers.
---

# Wardrobe database

Treat Wardrobe as an object catalog database. Persist the object the application already owns. Do not redesign the object graph to resemble a relational database, MongoDB collection strategy, or ORM entity graph unless the user explicitly requests decomposition.

Read [references/api-contract.md](references/api-contract.md) before writing or reviewing Wardrobe persistence code.

## Core rules

1. Pass normal objects directly to `upsert`.
2. A top-level object is one record. A top-level array is a bulk upsert of records.
3. Nested objects and arrays remain fields inside their parent record. Do not create drawers from nested property names.
4. A JavaScript `Map` is not a JSON object. Convert it intentionally at the entity/factory boundary when it must be persisted.
5. Use a drawer filter to create or bulk-upsert records. Use a pointer to target one record.
6. Read one pointer as one object or `null`. Read a drawer/query as an array.
7. Do not invent `{ Record: ... }` or `{ Records: ... }` wrappers in application services.
8. Do not add `normalizeSingleRead`, `normalizeDrawerRead`, mappers, serializers, repositories, DTOs, or adapters unless the actual binding contract requires one and the user approves it.
9. Do not stringify nested arrays or objects into `itemsJson`, `structureJson`, or similar fields. Wardrobe stores JSON values directly.
10. Do not test whether Wardrobe follows its documented contract inside application feature work. Use the contract. Investigate Wardrobe itself only when observed behavior contradicts it.

## Persistence decisions

Persist the unit that changed.

- Whole aggregate changed and the application wants one saved aggregate: upsert the whole aggregate object once.
- Only a character changed: upsert the character into the `character` drawer.
- Only an item changed: upsert the item into the `item` drawer.
- Several records of the same kind changed: bulk-upsert the array into that drawer.

Do not crawl the entire game graph to rediscover nested items, spells, features, or characters. Do not duplicate nested records and ID lists in the same save unless the domain model itself intentionally contains both.

## Game example

If `Game` contains its map, character, rooms, features, items, and spells and the whole game must be saved:

```ts
await wardrobeClient.upsert(game, { drawer: 'game' });
```

If only the player changed:

```ts
await wardrobeClient.upsert(player, { drawer: 'character' });
```

If the player already has a stable record pointer:

```ts
await wardrobeClient.upsert(player, {
  pointer: `@character:${player._id}`,
});
```

Do not construct an artificial persistence aggregate around `game` when `game` is already the aggregate.

## Review workflow

When reviewing generated code:

1. Identify the application object being persisted.
2. Identify whether the operation targets a drawer, pointer, or query.
3. Confirm the payload is passed directly unless a real runtime-only value such as `Map` requires conversion.
4. Remove invented wrappers and defensive normalization.
5. Remove JSON stringification of ordinary objects and arrays.
6. Remove duplicated object-graph traversal.
7. Keep domain orchestration in the engine or specialty service; keep persistence calls simple.
8. Flag actual Wardrobe behavior that contradicts the contract as a Wardrobe bug instead of compensating silently in every consumer.

## Output expectations

When proposing code, prefer the smallest direct Wardrobe call that satisfies the request. Explain any transformation individually. Never introduce new files, DTOs, interfaces, wrappers, or architectural layers unless the user explicitly asks for them.
