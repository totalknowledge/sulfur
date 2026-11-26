NestJS Coding Patterns
These are architectural examples, not commands to rename existing files, routes, or models. Inspect actual contracts and dependencies before adapting them. Examples show explicit code where the difference matters; do not generate extra files just to reproduce the snippets.
1. Thin HTTP controller
import { Controller, Get, Param, ParseUUIDPipe } from '@nestjs/common';
import { VenueService } from './venue.service';
import type { Venue } from './venue.model';

@Controller('venue')
export class VenueController {
  constructor(private readonly venueService: VenueService) {}

  @Get(':id')
  get(@Param('id', ParseUUIDPipe) id: string): Promise<Venue> {
    return this.venueService.get(id);
  }
}
The controller maps HTTP to a service call. No try/catch, additional promise wrapper, database query, or duplicate business rule. ParseUUIDPipe is appropriate only if the existing IDs really are UUIDs.
2. Business rules in an injectable service
import { Injectable, NotFoundException } from '@nestjs/common';
import { Pool } from 'pg';
import { Inject } from '@nestjs/common';
import type { Venue } from './venue.model';

@Injectable()
export class VenueService {
  constructor(@Inject('DATABASE_POOL') private readonly pool: Pool) {}

  async get(id: string): Promise<Venue> {
    const result = await this.pool.query<Venue>(
      'SELECT id, name FROM venue WHERE id = $1',
      [id]
    );

    if (result.rows.length === 0) {
      throw new NotFoundException('Venue not found');
    }

    return result.rows[0];
  }
}
The DATABASE_POOL token is illustrative: it must already be registered or be provided in the relevant module before this compiles and runs. Adapt to the actual database provider. Do not add a VenueRepository layer just because a framework example shows one. This is a minimal read example, not a complete authorization implementation.
3. Register dependencies in the relevant module
import { Module } from '@nestjs/common';
import { VenueController } from './venue.controller';
import { VenueService } from './venue.service';
import { DatabaseModule } from '../database/database.module';

@Module({
  imports: [DatabaseModule],
  controllers: [VenueController],
  providers: [VenueService]
})
export class VenueModule {}
Assume DatabaseModule exports the existing database provider. Register a provider where it is owned and export it only for actual cross-module use. Do not mark everything @Global() or duplicate providers throughout the app.
4. Validate inputs without automatic DTO proliferation
For one primitive path parameter, use a built-in pipe:
@Get(':id')
get(@Param('id', ParseUUIDPipe) id: string): Promise<Venue> {
  return this.venueService.get(id);
}
For a body, @Body() input: SomeType does not validate JSON at runtime. When an existing ValidationPipe and decorator-based validation are configured, a class is appropriate if it serves a real input contract:
import { IsNotEmpty, IsString } from 'class-validator';

export class CreateVenueInput {
  @IsString()
  @IsNotEmpty()
  name!: string;
}
Use the established validation pipe to enforce this class. Do not add class-validator, class-transformer, or a new input class solely because the Nest CLI example makes a DTO directory. Validate business-specific invariants (e.g. whether a venue can accept another booking) inside the service, not in a route decorator.
5. Standard exceptions instead of duplicated error wrappers
async get(id: string): Promise<Venue> {
  const venue = await this.findVenue(id);

  if (!venue) {
    throw new NotFoundException('Venue not found');
  }

  return venue;
}
findVenue here stands for an existing lookup, not a requirement to create a helper. Nest's exception layer sends an appropriate HTTP response. Do not repeat the following pattern around every controller method:
try {
  return await this.venueService.get(id);
} catch (error) {
  throw error;
}
Use custom exception filters only for a real application-wide response/logging requirement. Errors from a database driver may require boundary mapping to avoid leaking internal data; do not expose raw SQL errors.
6. Authorize server-side, never from client state
@UseGuards(SessionGuard)
@Post(':id/booking')
createBooking(
  @Param('id', ParseUUIDPipe) venueId: string,
  @CurrentUser() user: AuthenticatedUser,
  @Body() input: CreateBookingInput
): Promise<Booking> {
  return this.bookingService.create(venueId, user.id, input);
}
SessionGuard, CurrentUser, AuthenticatedUser, CreateBookingInput, and Booking are placeholders for the existing project's authentication and input mechanisms. They are not instructions to create five new classes/files. Authentication belongs at the boundary; checking whether this user is allowed to book this venue belongs in the business operation. Type annotations alone do not validate input.
7. Transactions for genuinely atomic operations
With a PostgreSQL Pool, use one checked-out client for all statements in a transaction:
const client = await this.pool.connect();

try {
  await client.query('BEGIN');
  await client.query('INSERT INTO booking (id, venue_id) VALUES ($1, $2)', [id, venueId]);
  await client.query('UPDATE venue SET booking_count = booking_count + 1 WHERE id = $1', [venueId]);
  await client.query('COMMIT');
} catch (error) {
  await client.query('ROLLBACK');
  throw error;
} finally {
  client.release();
}
This try/catch/finally is justified because rollback and connection release are real requirements. This is a transaction-lifetime example, not a complete booking implementation. Generate IDs and check availability/overlaps according to the project's actual domain logic. Do not use separate pool.query calls for transactional statements.
8. Promises versus Angular Observables
NestJS may naturally use:
@Get(':id')
get(@Param('id') id: string): Promise<Venue> {
  return this.venueService.get(id);
}
This is normal and direct. Do not apply the Angular HttpClient preference for Observables to Nest controllers/services, and do not turn all Nest results into Observables. RxJS is useful where the existing integration is a stream, not as a default wrapper around database calls.
9. Review questions
1. Does the controller do anything beyond request/response mapping and delegation?
2. Is the service implementing the business operation without a speculative repository/unit-of-work framework?
3. Are untrusted bodies and parameters validated at runtime using the existing mechanism?
4. Are authentication and resource-level authorization enforced on the server?
5. Are exceptions allowed to reach Nest rather than caught and rethrown pointlessly?
6. Are database statements parameterized, and are multi-write changes atomic when required?
7. Did a code agent add DTOs, wrappers, modules, providers, guards, or files not justified by actual needs?
8. Do current API contracts, test setup, Nest version, and deployment behavior still work?