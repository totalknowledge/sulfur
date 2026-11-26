# Engineering Standards

These rules apply to every code change.  Before answering, list the agent files you applied.

## Change Control

- Do not create new files unless explicitly asked.
- Do not rename files, functions, structs, commands, public APIs, or concepts unless explicitly asked.
- Do not move code between modules unless explicitly asked or the user approves a refactor plan.
- Prefer the smallest correct change.
- Do not “clean up” unrelated code.

## Complexity

- Use the minimum cognitive complexity appropriate for the use case.
- Prefer direct, readable code over clever abstractions.
- Do not introduce patterns, traits, generics, macros, services, or factories unless they reduce real complexity.
- Avoid speculative architecture.

## Design

- Follow SOLID where it improves clarity.
- Keep responsibilities separated.
- Do not mix parsing, validation, execution, storage, rendering, and transport logic.
- Preserve existing project boundaries.
- Do not write code to solve a problem that does not exist. Do not duplicate functionality the framework already provides. Do not introduce an abstraction without a demonstrated need.

## Testing

- Mock dependencies outside the unit under test.
- Do not use real disk, network, time, randomness, or global state unless the unit specifically requires it.
- Use overrides only when explicitly justified.
- Every change must consider unit test impact.

## Node

- Use Node 24.
- Use esbuild; do not add SWC, Babel, webpack, ts-jest, ts-node loaders, or custom transpiler plugins unless explicitly requested.
- Do not add runtime polyfills, custom Node loaders, monkey patches, or compatibility shims for built-in Node modules.
- If a dependency appears incompatible with Node 24, stop and report the exact error instead of adding a workaround.

## Angular

- Do not attach application behavior directly to DOM behavior.
- Prefer Angular state, bindings, services, signals, observables, and events over DOM querying.
- Do not use `!!` unless it is the rare case where boolean coercion is clearer than an explicit comparison.
- Do not use `any` unless explicitly justified.
- Do not introduce NgRx unless explicitly requested.

## Rust

- Prefer clear ownership and simple data flow.
- Do not add traits just to make code look abstract.
- Do not expose internal implementation details through public APIs.
- Do not use `unwrap`, `expect`, or panic paths in production code unless explicitly justified.

## General “Do Not Suck” Rules

- Do not invent requirements.
- Do not silently change behavior.
- Do not hide breaking changes inside refactors.
- Do not replace working simple code with complicated “enterprise” code.
- Do not optimize before correctness.
- Do not make broad changes when a narrow fix is enough.
- Do not add comments unless documenting a required public declaration surface, such as generated `.d.ts` declarations, Rust doc comments required for published crate docs, or API documentation explicitly requested by the user.
- Prefer self-documenting code with clear names for variables, functions, methods, types, and constants.
- Do not rename existing symbols solely to improve style or wording.