Angular 22 Coding Patterns
These examples are patterns, not commands to rename existing project APIs. Always inspect the actual signatures and contracts before adapting them.
Stateless HTTP transport
import { HttpClient } from '@angular/common/http';
import { Injectable } from '@angular/core';
import { Observable } from 'rxjs';

@Injectable({ providedIn: 'root' })
export class AppService {
  constructor(private readonly http: HttpClient) {}

  get<T>(path: string): Observable<T> {
    return this.http.get<T>(`/api${path}`);
  }

  post<T>(path: string, body: unknown): Observable<T> {
    return this.http.post<T>(`/api${path}`, body);
  }
}
Do not add signals or subscribe() to this class. If transport errors must be normalized, implement that in a shared HTTP pipeline or interceptor and rethrow a typed error. Do not merely add errorMessage() and ask all callers to interpret raw HttpErrorResponse.
Domain service owns state
import { computed, Injectable, signal } from '@angular/core';
import { AppService } from '../app.service';
import type { UserView } from '@api/user/user.model';

@Injectable({ providedIn: 'root' })
export class UserService {
  private readonly userState = signal<UserView | null>(null);
  readonly user = this.userState.asReadonly();
  readonly verified = computed(() => this.user()?.emailVerifiedAt != null);
  readonly error = signal<string | null>(null);

  constructor(private readonly appService: AppService) {}

  login(email: string, password: string): void {
    this.error.set(null);

    this.appService.post<UserView>('/user/login', { email, password }).subscribe({
      next: (user) => {
        this.userState.set(user);
      },
      error: (error: { message: string }) => {
        this.error.set(error.message);
      }
    });
  }
}
The example assumes AppService/an interceptor already normalizes errors into an object with a message. If that contract does not exist, establish it at the boundary, rather than silently assuming it does.

Use separate write-protected state only for signals that must not be externally mutated. There is no requirement to create errorState plus a second error alias when the UI may intentionally reset the error.
Component as presentation/controller
import { Component, Signal } from '@angular/core';
import { UserService } from './user.service';
import type { UserView } from '@api/user/user.model';

@Component({
  selector: 'app-user-header',
  standalone: false,
  template: `
    @if (user(); as currentUser) {
      <span>{{ currentUser.firstName }}</span>
    } @else {
      <a routerLink="/login">Log in</a>
    }
  `
})
export class UserHeaderComponent {
  readonly user: Signal<UserView | null>;

  constructor(private readonly userService: UserService) {
    this.user = userService.user;
  }
}
Template accesses component user, not userService. Domain filtering and authorization derivations stay inside services. Component-local input handling, focus and form state can stay in the component.
Simple verification request
verify(token: string): void {
  this.error.set(null);
  this.notice.set(null);

  this.appService.post<void>('/user/verify', { token }).subscribe({
    next: () => {
      this.notice.set('Email verified.');
    },
    error: (error: ApiRequestError) => {
      this.error.set(error.message);
    }
  });
}
Do not conditionally GET /user because a user might or might not exist in a local signal. Only refresh a server-derived user when the actual feature contract requires it. ApiRequestError is the project's normalized error type in this example, not an instruction to create a new type.
Sequential operations when required
createOrganization(input: OrganizationInput): void {
  this.appService.post<Organization>('/organization', input).pipe(
    switchMap(() => this.appService.get<UserView>('/user'))
  ).subscribe({
    next: (user) => {
      this.userState.set(user);
    },
    error: (error: ApiRequestError) => {
      this.error.set(error.message);
    }
  });
}
Use this only when the POST response cannot update the required client state and the GET is part of the defined workflow. Import switchMap from rxjs. Preserve actual endpoints and types.
Guard without invented readiness
export const verifiedGuard: CanActivateFn = () => {
  const userService = inject(UserService);
  const router = inject(Router);

  if (!userService.user()) {
    return router.createUrlTree(['/login']);
  }

  if (!userService.verified()) {
    return router.createUrlTree(['/verify']);
  }

  return true;
};
This pattern is correct when the application does not restore an authenticated session asynchronously on navigation. If it does, await that actual restoration on protected routes instead of inventing an application-wide readiness state.
Error flow principle
- Transport is responsible for HTTP mechanics and normalization of common errors.
- Domain service decides what a failed operation means to feature state, even when no HTTP-specific branching remains there.
- UI displays feature state, including failures relevant to the user.
- Do not replace failed POSTs with EMPTY, of(null), or of({}) just to keep a stream alive if it would lead a consumer to infer success.
Pragmatic review questions
1. Did the AI change the requested behavior or add an unrelated architectural feature?
2. Does an operation actually need two HTTP calls, a Promise, or a nested stream?
3. Does each signal have a consumer and a distinct reason to exist?
4. Are domain rules in services, with components limited to rendering and events?
5. Is a service subscribe() suitable for this specific action, or does a caller genuinely need an Observable completion contract?
6. Does any change accidentally blank the app, block unrelated operations, or reset authenticated state on transient failure?
7. Did the code compile and were affected tests updated without introducing new tooling?