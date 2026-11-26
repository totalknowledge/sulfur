---
name: angular
description: Apply opinionated Angular 22 coding standards while creating, reviewing, debugging, or refactoring Angular components, services, templates, routing, forms, signals, and HttpClient code. Use for Angular or TypeScript frontend work, code reviews, AI-generated changes, and instructions for coding agents, especially in an NgModule-based application with service-owned business logic and presentation-focused components. Enforce simple signal state, clear HTTP boundaries, constructor injection, current Angular template syntax, minimal dependencies, and evidence-based changes. Prevent unnecessary Observable-to-Promise conversions, global loading gates, busy locks, duplicate state, and speculative frameworks.
---

Angular 22 Practices
Use Angular 22 APIs and existing project conventions. Optimize for code a senior developer can understand at a glance, not maximum abstraction. Be especially skeptical of complexity introduced during refactoring.

First, inspect the project
Read relevant source, callers, routes, tests, angular.json, tsconfig*, and existing conventions before suggesting or editing code.
Preserve the application's architecture. If it uses standalone: false and NgModules, continue using NgModules. Do not create app.config.ts, convert components to standalone, or change bootstrapping without an explicit request. For new work in this user's projects, prefer NgModules unless told otherwise.
Prefer constructor injection. Do not introduce inject() solely for style consistency with newer examples. Preserve existing injection conventions during scoped edits.
Use dependencies already present. When Tailwind and DaisyUI are configured, use them; do not add a component library or CSS framework without approval.
Identify the exact problem to fix and the constraints that matter. Make the smallest correct change. Do not invent session restoration, initialization flows, app-wide gates, races, helper files, or state machines based on hypotheticals.
Do not silently change API contracts, routes, authentication flows, models, or unrelated files. Before changing a service signature, inspect and update its actual consumers.
Separation of responsibilities
HTTP transport service: Wrap the existing HttpClient endpoints when the project uses such a wrapper. Return typed Observable<T> values for callers to compose. Keep the transport wrapper stateless: no signals, application-specific derived values, user state, UI notices, or subscriptions.
Feature/domain service: Own business logic, HTTP operation orchestration, persistent feature state, data transformations, authorization decisions needed by the UI, and computed derived state. Use signals as the interface for component-consumed state.
Component class (controller): Coordinate UI events, input and form values, navigation, and small presentation-only state. Call service methods. Do not move business rules or backend response interpretation into components.
Template (view): Render component-exposed values and event handlers. Prefer @if, @for (with a stable track expression), and @switch. Do not call feature services directly from templates; expose a signal or relevant value through the component class. Avoid expensive calculations and complex expressions in templates.
Routing/guards: Check actual session and authorization requirements. Prefer synchronous boolean or UrlTree decisions when signals provide the necessary state. Never convert a signal to an Observable merely to wait on an invented ready signal.
Signal state rules
Default to signal() for mutable feature state and computed() for derived state. Put reusable business derivations in the service, not in components.
Use one source of truth. Do not mirror the same data in multiple signals, Observables, fields, or effects.
Do not pair every private signal with a public readonly wrapper automatically. Use private writable state plus .asReadonly() only when external writes must be prevented, such as authenticated-user state. Public writable signals are acceptable for intentionally writable UI-facing state.
readonly on a class field protects reassignment, not a signal's .set(). Use .asReadonly() where encapsulation is required. Treat objects held in readonly signals as immutable; .asReadonly() is not deep freezing.
Avoid effect() for derived state, request triggering, or copying one signal into another. Prefer computed() for derivation and explicit methods for actions. Use effects only for genuine synchronization with external imperative APIs.
Do not add a ready, busy, loading, completedAction, sessionVersion, or request counter reflexively. Each must correspond to an observed UI or concurrency requirement. Avoid app-wide busy() locks that silently drop unrelated actions.
Keep transient form submission state local to the form component when it is purely presentational. Put meaningful shared operation state in a service only when multiple consumers truly need it.
HTTP and RxJS boundaries
HttpClient already returns Observables. Do not routinely use firstValueFrom(), async/await, or Promise wrappers around ordinary HTTP operations.
Transport methods return Observables, not signals. Feature service action methods may return void and subscribe internally when their purpose is to update service signals. If a caller must compose, cancel, or await an operation, expose an Observable with an explicit, documented contract instead. Do not create global completedAction flags just to communicate completion.
Compose dependent requests with RxJS operators when the second request is genuinely necessary. Use switchMap() for cancel/replace semantics or one-shot HTTP sequencing; do not add switchMap, of(null), defer, shareReplay, or nested pipelines to single-request operations without a concrete need.
Keep subscriptions owned by the feature service for void actions. One-shot HttpClient response streams complete normally; long-lived streams need appropriate teardown, e.g. takeUntilDestroyed() for component-scoped subscriptions.
Centralize generic HTTP-specific parsing, status normalization, and global reporting at the established transport/interceptor boundary. A helper such as isUnauthorized() that every domain service must call is not centralized handling. Preserve errors as errors instead of swallowing with EMPTY or pretending success.
Domain services may react to normalized failures when the failure affects domain state or UI. A login 401 is not automatically the same as an expired authenticated session. Do not erase valid user state after transient GET failures.
Do not add a second GET just to refresh data if the mutation response already supplies what is needed. Conversely, do not invent response shapes or silently change backend contracts to remove a GET.
Avoid duplicate or competing loading/error state across layers. Use existing error display mechanisms; add new state only for a concrete UI requirement.
Authentication and routing
Follow the actual session contract. If the app has no startup user fetch, do not introduce a startup GET /user, ensureLoaded(), ready gate, or global @if (ready()) around <router-outlet>.
Do not assume that an in-memory user signal restores a server cookie session after a browser refresh. Add explicit session restoration only when required, and guard protected routes accordingly.
Public routes and landing content must remain usable without authentication. Keep protected-route authorization localized, not imposed as a global app-rendering blocker.
Do not modify userState in actions that only verify a token or send a notice, unless the endpoint contract and application behavior explicitly require it.
TypeScript, models, and style
Use import type for type-only imports. Configure shared model aliases in tsconfig where the repository already uses this pattern; avoid extra relative-import-only re-export files.
Do not pull server runtime implementations into the Angular build. Import shared types only when frontend-safe.
Keep resource names consistent with the repository, favor singular names where this project uses singular naming.
Prefer self-documenting names, meaningful types, constructor validation where relevant, and straightforward control flow.
Always use braces, including single-statement if blocks. Never compress conditionals into unreadable one-liners.
Do not introduce DTO layers, new helper classes, state containers, decorators, package dependencies, or generic wrappers merely to reduce a few repeated lines.
Do not create files unless required by the request or established project conventions. Avoid broad formatting-only edits.
Favor simple, testable code over clever reactive chains or incidental compatibility abstractions.
Forms and component presentation
Reuse the project's existing form approach, validators, and UI patterns. Do not migrate to Signal Forms or rewrite reactive forms just because the Angular 22 API is available.
Components may own form controls and transient UI state; services own validation involving business rules, persistence, and domain decisions.
Keep service interaction explicit through methods. Do not have component templates reach into a service instance or invoke business operations during rendering.
Do not use ViewChild, global document handlers, or a new event bus for ordinary display interactions when simple bindings and existing service state suffice. Use appropriate native Angular mechanisms when genuinely necessary.
Testing and delivery
Preserve behavior first: trace the request, response, state update, consumer, and error path before changing code.
Test observed scenarios and meaningful edge cases: successful requests, HTTP failures, route decisions, concurrent operations if supported, and cleanup for long-lived streams.
Use the project's existing test runner and lint/build commands; do not introduce a new harness. Run focused tests and Angular/TypeScript compilation where tooling is available.
For code reviews, identify actual defects, distinguish preference from Angular requirements, and give precise minimal fixes.
For code edits, summarize what changed and what did not change. State any unresolved API contract assumptions instead of silently inventing behavior.
Anti-pattern checkpoint
Before finalizing, explicitly inspect the diff for: unnecessary new files; redundant signal + readonly pairs; component business logic; computed signals placed in components; unrequested ready/`busy`/`completedAction` state; duplicated subscriptions; Promise-wrapped HttpClient calls; errors swallowed as success; needless second GETs; @if (ready()) around the whole app; custom request orchestration frameworks; unrelated edits.

For concrete before/after examples and the boundary between valid RxJS and signal usage, read patterns.md