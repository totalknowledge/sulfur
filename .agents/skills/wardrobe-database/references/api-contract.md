# Wardrobe API contract

## Table of contents

- Object model
- Upsert
- Read
- Delete and count
- Pointers and drawers
- Arrays and JavaScript Map values
- Return-shape rules
- NestJS service examples
- Prohibited assumptions

## Object model

Wardrobe persists JSON object records. The application model is not required to be flattened into separate records. Nested objects and arrays are valid fields of a record.

The payload boundary matters:

- Top-level object: one record
- Top-level array: many records for bulk upsert
- Nested array: one field inside its parent record
- Nested object: one field inside its parent record

A nested object with `_id` is still nested data. It does not automatically route itself to another drawer merely because its `_id` resembles a pointer.

## Upsert

Rust client contract:

```rust
pub fn upsert<P, F, O>(
    &self,
    payload: P,
    filter: F,
    options: O,
) -> Result<UpsertResult>
```

The engine accepts either an object or a top-level array. A drawer, pointer, full-pointer `_id`, or drawer-only `_id` determines the target according to the engine rules.

Typical TypeScript binding usage:

```ts
await client.upsert(record, { drawer: 'spell' });
await client.upsert(record, { pointer: `@spell:${id}` });
await client.upsert(records, { drawer: 'spell' });
```

The Rust engine currently returns `UpsertResult::Pointers`, meaning upsert reports affected pointers rather than returning a rewritten application entity unless the binding deliberately transforms that contract.

Do not claim that upsert returns the saved object without checking the binding.

## Read

Rust client contract:

```rust
pub fn read<F, O>(
    &self,
    filter: F,
    options: O,
) -> Result<ReadResult>
```

The engine resolves default read shape as follows:

- Exactly one pointer and no query: `ReadResult::Record(Option<Value>)`
- Drawer read, query read, multiple pointers, or structural read: `ReadResult::Records(Vec<Value>)`
- Explicit pointer return shape: `ReadResult::Pointers(Vec<String>)`
- Explicit exists return shape: `ReadResult::Exists(bool)`

A TypeScript binding intended for application use should expose these natural values:

```ts
read(pointer)       // object | null
read(drawer/query)  // object[]
read pointers       // string[]
read exists         // boolean
```

Application services must not compensate with imagined shapes such as:

```ts
result.Record
result.Records
```

If a binding exposes tagged enum objects instead of natural values, normalize once in the binding itself, not in every feature service.

## Delete and count

Delete uses a pointer or drawer query and returns a delete result containing the number deleted. Pointer deletion is idempotent by design at the application boundary.

Count returns a number directly.

```ts
await client.delete({ pointer: `@spell:${id}` });
await client.count({ drawer: 'spell' });
```

Use the actual binding's options argument where required.

## Pointers and drawers

Canonical pointer form:

```text
@drawer:record-id
```

Examples:

```text
@game:game-1
@character:player-1
@item:sword-12
```

A drawer filter targets a collection of records:

```ts
{ drawer: 'character' }
```

A pointer targets one record:

```ts
{ pointer: '@character:player-1' }
```

Do not invent REST- or Mongo-style wrappers around these filters.

## Arrays and JavaScript Map values

Ordinary arrays are valid JSON and should remain arrays:

```ts
class Character {
  items: Item[] = [];
  spells: Spell[] = [];
}
```

Persist directly:

```ts
await client.upsert(character, { drawer: 'character' });
```

Do not convert them to `itemsJson` or `spellsJson`.

JavaScript `Map` is different. `JSON.stringify(new Map(...))` produces `{}` unless converted. Decide the persistent representation explicitly:

```ts
const persisted = {
  ...gameMap,
  featureIdsByRoom: Object.fromEntries(gameMap.featureIdsByRoom),
};
```

or model the field as a plain object from the beginning:

```ts
featureIdsByRoom: Record<string, string[]> = {};
```

Do not recursively convert every object merely because one field is a `Map`. Convert only the known runtime-only field at the entity/factory boundary.

The suspicious files named `-1,-1,0.drw`, `left-hand.drw`, `body.drw`, and similar strongly suggest that object keys or map entries were passed as top-level records or drawer targets. That is a caller-shape or binding bug to investigate, not expected Wardrobe behavior.

## Return-shape rules

The engine has four read result variants:

```rust
ReadResult::Record(Option<Value>)
ReadResult::Records(Vec<Value>)
ReadResult::Pointers(Vec<String>)
ReadResult::Exists(bool)
```

The engine chooses `Record` automatically for one pointer. It chooses `Records` for drawer and query operations unless explicitly overridden.

No `Record` or `Records` JSON property is part of the intended high-level application contract.

## NestJS service examples

Direct service:

```ts
@Injectable()
export class SpellService {
  constructor(
    @Inject(WARDROBE_CLIENT)
    private readonly wardrobeClient: WardrobeClient,
  ) {}

  create(spell: Spell) {
    return this.wardrobeClient.upsert(spell, { drawer: 'spell' });
  }

  findAll(): Promise<Spell[]> {
    return this.wardrobeClient.read(
      { drawer: 'spell' },
      { multi: true },
    );
  }

  findOne(id: string): Promise<Spell | null> {
    return this.wardrobeClient.read({ pointer: `@spell:${id}` });
  }

  update(id: string, spell: Spell) {
    return this.wardrobeClient.upsert(spell, {
      pointer: `@spell:${id}`,
    });
  }

  remove(id: string) {
    return this.wardrobeClient.delete({ pointer: `@spell:${id}` });
  }
}
```

Use the real exported TypeScript client type. Do not leave the client as `any` when its binding types are available.

## Prohibited assumptions

Do not assume Wardrobe behaves like MongoDB, Mongoose, TypeORM, Prisma, DynamoDB, or a relational database.

Do not:

- split every nested property into a drawer
- create one drawer per object key or map entry
- build aggregate serializers around already-valid objects
- duplicate nested objects plus ID arrays automatically
- stringify normal JSON fields
- invent `Record` and `Records` wrappers
- probe the database contract during unrelated feature implementation
- create DTOs merely because Nest scaffolding usually does
- introduce repositories or adapters that only forward calls
