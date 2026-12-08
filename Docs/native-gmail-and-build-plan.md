# Native Gmail delivery and a simpler FlightTicket build

## Original design

- [mail.c](../code/server/mail.c) owns the SQLite mail queue, retries and cancellation. For each delivery it starts Node.js and pipes the recipient and ticket code to `gmail.mjs`. The script handles Google sign-in, the saved sender profile, token refresh and Gmail delivery.
- `CMakeLists.txt` generates Makefiles, converts 23 airport records into `airports.inc`, embeds the SQL migrations through `migrations.inc`, and archives common C code in `libflight_common.a`. The client and server each link that code. [store.c](../code/server/store.c) verifies saved migration filenames and checksums before applying pending SQL.
- The two Python integration suites exercise real executables. `demo.py` drives the terminal client and socket protocol across server restarts. `migrations.py` uses the same server launcher and independently inspects SQLite to check fresh installs, upgrades and rollback.

## Implementation

1. **Port Gmail to C first.** Add `code/server/gmail.c` and `gmail.h`. Call the delivery function directly from the existing worker. Keep the worker responsible for database updates and retry decisions. Expose the helper’s existing operations through the server executable as `--gmail-authorize [client.json] [--open]`, `--gmail-migrate` and `--gmail-send` (JSON on standard input). Preserve the existing OAuth profile format, paths, environment override and legacy import. Have both the worker and the command use the same send function.
2. **Preserve the Google authorization flow.** Port browser consent, the loopback callback, state validation, PKCE, sender verification, token refresh and the encoded ticket message. Reuse the project's JSON and cryptography facilities where applicable. Use Windows WinHTTP for verified HTTPS on Windows and libcurl on POSIX. Keep timeouts, protected profile writes, and distinct outcomes for delivery, temporary failure and authorization failure. Once the C path passes offline tests, retire the Node helper and its script-path build setting.
3. **Put the airport data in C and keep migrations portable.** Define the 23 code/name pairs once in `common/airports.c` with a header usable by the client and server. Preserve their order, names and compile-time array bound. Retire the CSV after checking all consumers. Keep [the versioned SQL](../code/db/migrations/) as the editable migration source. At build time, emit a temporary `migrations.c` containing the SQL, filenames and SHA-256 checksums. Match the current version-order checks and CRLF-to-LF normalization. Compile it directly into the server so a copied executable can initialize a database from any working directory.
4. **Build with a small C program.** Add `code/build.c`. Compile the driver directly with the system C compiler on a fresh checkout and whenever its source changes. The driver emits the temporary migration source from step 3, invokes the compiler with explicit source and library arguments for each executable, and reports compiler failures through its exit code. Compile common sources directly into both targets. Preserve C11 settings, warnings, platform libraries, executable names and documented output paths. Stage builds in a temporary directory so a failed compilation leaves the last working executable usable.
5. **Port both integration suites to C.** Replace `code/tests/demo.py` with `code/tests/demo.c` and `code/tests/migrations.py` with `code/tests/migrations.c`. Share only the test setup they both need, including launching the server on loopback, waiting for readiness, and stopping it on success, timeout or failure. Drive the real client with redirected input and capture its output. Query the temporary database directly through SQLite so an inspection cannot accidentally run a migration. Keep each existing assertion or map it to an equivalent C check. Test failures must remain active in release builds and identify the failed case.
6. **Switch the documented workflow.** The driver's default command builds the client and server. Its `test` command builds the programs and C suites, runs all offline checks and returns a failing exit code if any check fails. Once the C suites cover the old assertions and pass on Windows and POSIX, retire the Python test files, both CMake files and the obsolete build instructions. Update the database walkthrough, including its read-only inspection example, and the two-machine demo.

The [C build driver](../code/build.c) builds the [native Gmail integration](../code/server/gmail.c) and runs the [booking](../code/tests/demo.c), [migration](../code/tests/migrations.c) and [offline Gmail](../code/tests/gmail.c) suites.

First build from the repository root on Windows with MinGW GCC

```powershell
New-Item -ItemType Directory -Force .\code\build | Out-Null
gcc -std=c11 -Wall -Wextra code/build.c -o code/build/flight_build.exe -lbcrypt
.\code\build\flight_build.exe
.\code\build\flight_build.exe test
```

On POSIX, create `code/build`, compile the driver with `cc -std=c11 -Wall -Wextra code/build.c -o code/build/flight_build -lcrypto`, then use `./code/build/flight_build` or `./code/build/flight_build test`. The bootstrap links the platform crypto library for migration checksums. Ordinary edits to application or test sources only require rerunning the driver.

## Test specification

**Run all tests offline.** Write the Gmail test fixtures and simulated responses in C as well. Use fabricated credentials and a temporary profile and database for every run. Keep production Google endpoints and certificate validation fixed.

| Area | Test and expected result |
|---|---|
| Gmail authorization | Simulate consent and verify callback state and PKCE, the granted send scope and the verified sender. Reject invalid callbacks, missing scope, denied consent and timeouts. An existing-format profile can refresh a token. Failed authorization and legacy import preserve an existing profile. |
| Gmail delivery | Queue a ticket for `traveler@example.invalid`. Decode the captured message and check recipient and ticket code. A successful response with a message ID marks the job sent. A timeout or quota error uses the existing bounded retry policy. A rejected grant leaves the job queued and pauses delivery. Cancellation and restart retain the existing queue behavior. |
| Database compatibility | In `migrations.c`, derive expected filenames and SHA-256 values from the original SQL. Compare two fresh installs row for row, verify 14,552 flights and 15,016 inventory rows, and reject a changed history checksum. Force a late migration to fail, verify complete rollback, then retry. Check preservation of legacy tickets, legs, inventory, receipts, notifications and mail jobs. Open an old-build database copy and verify its bookings. |
| Terminal and protocol | In `demo.c`, drive the real client and send JSON requests over TCP. Preserve checks for menu navigation, Esc, invalid inputs, searches, seat limits, balances, repeated booking requests, ticket display, persistence, changes and cancellation. Verify inventory and mail jobs directly in SQLite. Keep the future-flight fixture so the suite still works after the demo timetable expires. |
| Build and portability | Start with an empty build directory on Windows and POSIX and run the documented bootstrap, build and test commands with Python, Node.js, CMake and Make absent. Compare all 23 airport records, inspect outputs for obsolete generated files, and initialize a database with a copied server from a separate directory. Confirm a failed compile or failed test reaches the caller as a nonzero exit code. |
