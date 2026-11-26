---
name: nestjs
description: Apply opinionated NestJS 12 best practices when creating, reviewing, debugging, testing, or refactoring NestJS backends, controllers, injectable services, modules, guards, pipes, database access, and HTTP APIs. Also use for NestJS 11 projects without silently upgrading. Enforce thin controllers, business logic in services, constructor dependency injection, meaningful runtime validation, consistent REST routes, proper exceptions, secure data access, and minimal abstractions. Prevent AI-generated DTO proliferation, unnecessary repositories and wrappers, speculative frameworks, global mutable request state, duplicated error handlers, and unrelated architectural rewrites.
---

NestJS Practices
Favor direct, maintainable TypeScript and Nest's existing features over abstraction. This is an opinionated coding standard, not a demand to rewrite an existing application. Target NestJS 12 for new projects; respect the installed major version and its compatibility constraints in existing projects.

Inspect before editing
Read the relevant controller, service, module, model, database access, tests, entry point, package.json, tsconfig*, and real callers before changing anything.
Follow the repository's current module structure, REST contracts, dependency-injection patterns, database tooling, runtime, and tests. Do not upgrade Nest or Node, switch CommonJS to ESM, replace the HTTP adapter, or adopt new tooling unless asked.
Make the smallest correct change. Do not invent new files, generic infrastructure, validation systems, abstract base classes, event buses, repositories, or state machines for hypothetical future needs.
Treat user-specified project conventions as authoritative unless they would break correctness or security. Explain concrete tradeoffs when the requested pattern conflicts with Nest semantics or runtime safety.
Separation of responsibilities
Controller: Define routes, bind request parameters/body, select response/status semantics, and delegate. Keep controller methods thin. No SQL, business filtering, booking rules, multi-step transactions, persistence decisions, or complex transformations.
Service (@Injectable()): Own use cases, domain rules, authorization decisions tied to resources, orchestration, persistence calls, and domain transformations. Reuse the same business logic from HTTP and non-HTTP callers.
Module (@Module()): Register and connect controllers and providers; export only providers other modules require. Do not turn modules into business-logic containers.
Guard: Enforce authentication and access policy at the proper boundary. Use existing guards and request identity mechanisms; never assume a user ID provided in the body is trusted.
Pipe: Validate and transform boundary inputs when needed; use existing built-in pipes for primitive path/query validation. Complex domain invariants belong in services.
Exception filter: Format or log exceptions only when the default Nest exception layer and current app conventions are insufficient. Do not add one for every service/endpoint.
Interceptor/middleware: Use only for real cross-cutting concerns such as established logging/tracing or response shaping. Avoid creating custom request frameworks.
TypeScript and dependency injection
Prefer constructor injection with class providers and Nest's @Injectable()/`@Module()` decorators. Use custom provider tokens only when there is an actual external resource, interface, or multiple implementation requirement.
Favor descriptive identifiers and straightforward code. Always use braces on conditionals, even single statements. Keep naming consistent with the existing codebase, including singular resource names where the project uses them.
Prefer class-based domain entities/models when they represent behavior or enforce invariants. Use constructor checks when constructing a valid domain entity. Do not mistake TypeScript types or decorators for automatic runtime validation of untrusted JSON.
Avoid automatic *.dto.ts creation, duplicate request/response model hierarchies, redundant mapping layers, and generic BaseService<T> designs. Create a separate input class only when it serves an actual runtime validation, transformation, or contract need. Name it according to project conventions, not automatically Dto.
Use import type for type-only references. Share frontend-safe contracts via existing workspace paths or packages; never import server runtime code into clients.
HTTP and error handling
Return ordinary values or Promise<T> from controller/service methods as appropriate. Promises are normal in NestJS, unlike Angular HttpClient's Observable boundary. Do not wrap every async operation in RxJS or firstValueFrom().
Let exceptions propagate through Nest's built-in exception handling. Use standard BadRequestException, UnauthorizedException, ForbiddenException, NotFoundException, and ConflictException where they match the API contract. Do not write try/catch only to rethrow the same error or return fabricated successes.
Do not expose database details, internal stack traces, sensitive values, or raw provider errors to clients. Map external-system errors at the boundary when a meaningful client status or stable domain error is needed; preserve diagnostic context in logging.
Avoid per-controller/per-service catch-all error handling. Use a single existing filter for a custom response shape only if that contract genuinely exists. Do not add a custom filter merely to duplicate Nest defaults.
Preserve HTTP status codes, routes, body shapes, and error bodies unless the user explicitly requests a contract change. Distinguish authentication failures from authorization failures.
Controllers should not infer success from swallowed errors. Throw or propagate actual failure, and keep transaction outcomes accurate.
Validation and API contracts
Never treat a TypeScript interface or class annotation on @Body() as runtime validation. Incoming HTTP data is untrusted.
Use existing boundary validation infrastructure. Prefer built-in ParseUUIDPipe, ParseIntPipe, etc. for simple route parameters; use an established class/decorator validation pipe for richer payloads if already configured.
Avoid adding Zod, Joi, Standard Schema, class-validator, or class-transformer as a new dependency without an explicit requirement. When no validation infrastructure exists, implement the smallest clear runtime checks necessary for the endpoint and explain what remains.
Validate type/shape and required fields at the boundary; enforce business invariants and permissions in the service. Never allow arbitrary client-provided fields to be persisted unchecked.
Keep REST names consistent. Do not invent pluralized route families, nested routes, new versioning schemes, or OpenAPI-generated classes without project direction.
Persistence, consistency, security
Follow the project's database approach. For PostgreSQL, using pg directly is acceptable. TypeORM is acceptable when already selected. Do not automatically introduce Prisma, Drizzle, repository interfaces, unit-of-work frameworks, or new ORM dependencies.
Parameterize SQL; do not concatenate untrusted values. Reuse the existing connection pool/provider and connection lifetime, especially on Lambda. Use transactions for genuinely atomic multi-write operations, with correct commit/rollback and resource release.
Keep authentication, authorization, and resource ownership checks server-side even if the Angular UI already hides forbidden operations. Enforce authorization against authoritative data.
Do not keep user-specific mutable state in singleton Nest providers. Per-request values belong in request scope/context only when necessary, not global service fields.
Do not create duplicate SELECTs or additional HTTP calls if the current result already supplies authoritative data. Conversely, don't assume data was updated if transaction/operation failed.
Respect idempotency and concurrency requirements where demonstrated; do not add locks or retry frameworks for imagined races. Avoid N+1 queries and unbounded reads for potentially large datasets.
Testing, deployment and delivery
Test the observable behavior of controllers/services: valid request, invalid input, authorization failures, not found/conflict, persistence failure, and transaction rollback when applicable.
Use the project's test framework (e.g., Vitest), Nest testing utilities, and existing database test strategy. Mock at meaningful external boundaries, not every method purely for coverage.
Compile/type-check and run focused tests. Check module provider registration, DI resolution, and runtime imports as well as TypeScript types.
Preserve AWS Lambda/adapter/bootstrap conventions when present. Do not migrate deployment or invent an always-on server when a function runtime is configured.
For edits, summarize exactly what changed, what existing contracts were preserved, and any assumptions or checks not verified.
Review checkpoint
Before finalizing, inspect the diff for: bloated controllers; business logic outside services; global request state in singletons; duplicate DTO/entity/interface layers; missing runtime validation; insecure mass assignment; duplicated status/error handlers; pointless try/catch; observable wrappers around ordinary promises; new repositories/ORMs without need; repeated queries; unsafe SQL; unnecessary files and dependency changes; broken module providers; unexpected contract changes; unrequested refactors.

Read patterns.md for concrete patterns, counterexamples, and guidance on avoiding incorrect Angular-to-NestJS assumptions.