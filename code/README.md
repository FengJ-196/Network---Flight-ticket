# Flight Ticket Booking in C

## Start the server and client on Windows

Open two PowerShell terminals in the repository root (the folder containing `code`). After pulling code changes or when the executables are missing, follow [Build on Windows](#build-on-windows) first.

**Terminal 1 — server**

```powershell
Set-Location -LiteralPath (git rev-parse --show-toplevel)
New-Item -ItemType Directory -Force .\code\runtime | Out-Null
cd .\code\runtime
..\build\shared-demo\flight_server.exe 127.0.0.1 9000 flight.db
```

Keep this terminal open. When it prints `Flight server listening on 127.0.0.1:9000`, start the client.

**Terminal 2 — client**

```powershell
.\code\build\shared-demo\flight_client.exe 127.0.0.1 9000
```

Choose an action from the numbered menu. Enter `0` at the main menu to exit the client. Press Ctrl+C in Terminal 1 to stop the server. The commands above put the database and server log in `code/runtime/`.

### Demo accounts

Choose **3. Log in** in the guest menu. The SQL migration creates these accounts on every fresh local demo installation.

| Menu | Username | Password | Starting balance |
| --- | --- | --- | ---: |
| Customer | `testuser` | `TestUser123!` | 5,000,000 VND |
| Admin | `demo_admin` | `DemoAdmin123!` | 0 VND |

Use `testuser` to book and manage tickets and `demo_admin` to update flights. The test customer's email is `testuser@example.invalid`. For the real email delivery demo, register a customer with an inbox you can open.

Follow the 14 use cases in the [illustrated terminal walkthrough](../Docs/terminal-walkthrough/Flight%20Ticket%20User%20Flow.docx). The [capture archive](../Docs/terminal-walkthrough/terminal-captures.zip) pairs each image with searchable output from the same run.

The TCP server implements 13 requests and the live `NOTIFY` message. The ticket operations below describe the current protocol. The TCP lifecycle follows `02-SocketAPIIntroduction.pdf` and `03-BasicTCPSocket.pdf`. The concurrency lecture's forking example assigns one worker to each connection. This implementation gives each connection a thread so workers can share the SQLite store on Windows and POSIX. The line reader uses `select()` to wait for input while allowing each worker to check for notifications.

| Directory | Contents |
| --- | --- |
| `client/` | Interactive prompts, request correlation, live notifications, and on-screen tickets |
| `server/` | TCP listener, request handlers, SQLite storage, traffic logging, and Gmail delivery worker |
| `common/` | TCP framing, JSON, timestamps, and password and token primitives |

## Ticket operations

Booking is the purchase action. `BOOK_FLIGHT` issues one `ticketCode` covering the passengers on the ticket, for example `T-a4189e8fa3a12a8c`. Use that code for `GET_TICKET`, `CHANGE_TICKET`, `CANCEL_TICKET` and `PRINT_TICKET`. `LIST_TICKETS` returns a `tickets` array. Notifications and ticket emails identify the same ticket. The JSON envelope's `id` identifies a request for correlation and retry.

## SQLite database and demo data

The server creates `flight.db` at startup. With the quick-start commands above, the file is `code/runtime/flight.db`. The third server argument selects a different database file. The [versioned SQL migrations](db/migrations/) supply the schema and initial data. Follow [Reproduce the FlightTicket demo](db/README.md) to set up another machine and verify the results.

### Schema

Money is stored as integer VND. Flight and notification timestamps are Unix seconds. In the table below, **PK** means primary key and **FK** means foreign key.

| Table | Primary key | Other columns and relationships |
| --- | --- | --- |
| `users` | `id` INTEGER | `username` TEXT UNIQUE, `email` TEXT, `salt` TEXT, `hash` TEXT, `role` TEXT, `balance` INTEGER. Each customer owns a balance and can have multiple tickets. |
| `flights` | `id` TEXT | `number`, `airline`, `origin`, `destination`, and `status` are TEXT. `depart` and `arrive` are INTEGER. Each row represents one dated departure. The public flight number can repeat across dates. |
| `inventory` | (`flight` TEXT, `class` TEXT) | `flight` is an FK to `flights.id`. `price`, `seats`, and `capacity` are INTEGER. Each row holds one class's per-passenger fare and remaining seats on one departure. |
| `tickets` | `code` TEXT | The sole identifier is `T-` plus 16 lowercase hex digits. `user` references `users.id`. The ticket stores `class`, `passengers` (JSON), `pax`, `status`, and `paid`. |
| `legs` | (`ticket_code`, `kind`) | `ticket_code` references `tickets.code`. `flight` references `flights.id`. `accepted_depart` records the accepted departure time. New one-way tickets use kind 0. |
| `notifications` | `id` INTEGER | `user` INTEGER FK to `users.id`, `date` INTEGER, `payload` TEXT (JSON). Stores flight changes for the customer's notification history. |
| `receipts` | (`user` INTEGER, `id` TEXT) | `user` is an FK to `users.id`. `id` is the client's request ID. `type`, `request`, and `reply` are TEXT. Retrying a successful purchase, booking change, cancellation, or admin update with the same request ID and payload can replay its result. |
| `mail_jobs` | `id` INTEGER | `ticket_code` uniquely references `tickets.code`. The job stores `recipient`, `status`, `attempts`, and `next_attempt`. |
| `demo_days` | `day` INTEGER | Vietnam calendar day for which the expanded timetable was generated. |
| `schema_migrations` | `version` INTEGER | Applied migration filename and SHA-256 checksum. |

The server enables foreign keys on its SQLite connection. Database checks keep balances and paid fares nonnegative and enforce `0 <= seats <= capacity`. Indexes cover searches by route and departure date, tickets by user, legs by flight, and notifications by user and ID. A purchase inserts the ticket, legs, and delivery job and updates balance and inventory in one transaction.

### Demo dates, airports and cabin classes

The fixed timetable runs from **2027-01-01 through 2027-02-28** in Vietnam time. It has **9,912 simulated departures**, with two flights in each direction every day on 42 airport pairs. Every listed airport has service to and from Hanoi. Ho Chi Minh City also serves every listed airport except Long Thanh. For a search between two regional airports, choose a route through one of those hubs and search each leg separately. Flights, fares and inventory are demo data.

The full baseline starts on December 5, 2026. It includes six additional daily Hanoi and Ho Chi Minh City services through January 3, 2027. Everyone who builds the same migrations starts with the same dates, flight IDs, fares and seats. Restarts preserve sales and flight updates.

The terminal client uses a [catalog of 23 passenger airports](common/airports.c). It covers Vietnam's 22 established passenger airports plus Long Thanh (LTH) for the upcoming schedule. Long Thanh demo service to Hanoi starts on December 24, 2026, its announced opening date. [Vietnam aeronautical information publication](https://aim.vatm.vn/images/stories/vnaic.vn/SanPhamDichVu/AIPVietNam/AIP/2025-10-02-AIRAC/pdf/VV-amdt-en-GB.pdf#page=86) and [Vietnam Airlines Long Thanh operating plan](https://spirit.vietnamairlines.com/bay-cao-khat-vong/chuyen-dong-24-7/vietnam-airlines-chu-dong-chuan-bi-cac-dieu-kien-khai-thac-tai-san-bay-long-thanh.html)

Vietnam Airlines offers **Economy, Premium Economy and Business** on domestic services. Cabin availability depends on aircraft configuration. In the demo, morning HAN to SGN and SGN to HAN services have all three cabins. Afternoon and regional Demo Air flights offer Economy. [Vietnam Airlines domestic cabin announcement](https://enews.vietnamairlines.com/2025/01/san-pham-premium-economy-noi-dia-en/) and [Vietnam Airlines aircraft and cabin guide](https://www.vietnamairlines.com/vn/en/experience)

| Example flight ID | Route | Departure | Economy fare per traveler | Starting Economy seats |
| --- | --- | --- | ---: | ---: |
| `HAN-SGN-AM-2027-01-15` | Hanoi to Ho Chi Minh City | 08:00 | 1,650,000 VND | 32 |
| `HAN-SGN-PM-2027-01-15` | Hanoi to Ho Chi Minh City | 15:00 | 1,250,000 VND | 32 |
| `SGN-HAN-PM-2027-01-15` | Ho Chi Minh City to Hanoi | 19:00 | 1,250,000 VND | 32 |

Tickets start empty. You can log in with the seeded demo accounts or register another customer with **5,000,000 VND**. Setting `FLIGHT_ADMIN_PASSWORD` can also provision a separate account named `admin`.

A customer or admin password can be a single character, such as `a`. It must contain at least one non-whitespace character. Leading and trailing spaces are part of the password and must match at login.

For each new account, the server generates a random 16-byte salt and derives a 32-byte PBKDF2-HMAC-SHA256 hash using 120,000 iterations. SQLite stores their hex encodings in `users.salt` and `users.hash`. Login repeats the derivation using the saved salt and compares the hashes.

## Build on Windows

From the repository root, compile the build driver with MinGW-w64 GCC and run it. Recompile the driver when `code/build.c` or its checksum header changes.

```powershell
New-Item -ItemType Directory -Force .\code\build | Out-Null
gcc -std=c11 -Wall -Wextra code/build.c -o code/build/flight_build.exe -lbcrypt
.\code\build\flight_build.exe
```

On subsequent builds run `.\code\build\flight_build.exe`. To rebuild and run all offline C integration tests, append `test`. Windows uses Winsock, BCrypt, WinHTTP and the system SQLite library.

On POSIX, install a C11 compiler and the development libraries for SQLite, OpenSSL and libcurl. From the repository root run

```sh
mkdir -p code/build
cc -std=c11 -Wall -Wextra code/build.c -o code/build/flight_build -lcrypto
./code/build/flight_build
./code/build/flight_build test
```

The POSIX executables are in `code/build/posix`.

## Initialize or reset the demo database

Open PowerShell in the **repository root** (the folder containing `code`). These commands target the standard demo database in `code/runtime`. If you started the server with another database, use that file's path.

**Initialize or upgrade** a database and keep its existing users, tickets and balances. Stop the demo server first, then run:

```powershell
Set-Location -LiteralPath (git rev-parse --show-toplevel)
New-Item -ItemType Directory -Force .\code\runtime | Out-Null
.\code\build\shared-demo\flight_server.exe --init-db .\code\runtime\flight.db
```

**Clean and initialize from scratch.** This deletes the selected demo database, including ticket purchases and registered accounts, then recreates the seeded flights, full inventory, `testuser` and `demo_admin`. Exit the client and stop the server with Ctrl+C before running it. If building on a fresh checkout, use the build commands at the top of the database walkthrough.

```powershell
$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath (git rev-parse --show-toplevel)
New-Item -ItemType Directory -Force .\code\runtime | Out-Null
$server = (Resolve-Path -LiteralPath '.\code\build\shared-demo\flight_server.exe').Path
$db = Join-Path (Resolve-Path -LiteralPath '.\code\runtime').Path 'flight.db'
foreach ($file in @($db, "${db}-wal", "${db}-shm", "${db}-journal")) {
    if (Test-Path -LiteralPath $file -PathType Leaf) { Remove-Item -LiteralPath $file }
}
& $server --init-db $db
```

To run the newly initialized database, open two terminals at the repository root:

```powershell
# Terminal 1
Set-Location -LiteralPath (git rev-parse --show-toplevel)
cd .\code\runtime
..\build\shared-demo\flight_server.exe 127.0.0.1 9000 flight.db
```

```powershell
# Terminal 2
.\code\build\shared-demo\flight_client.exe 127.0.0.1 9000
```

## Seeded flights to test

Choose **1. Search flights**. Enter **HAN**, **SGN**, **2027-01-02**, **23** passengers, then **1. Economy**. With freshly initialized inventory, exactly five flights qualify. Times are local to Vietnam and fares are per passenger.

| Flight ID | Flight | Departure | Fare (VND) | Starting seats |
| --- | --- | --- | ---: | ---: |
| `F1001-2027-01-02` | VN213 | 06:00 | 1,850,000 | 40 |
| `F1002-2027-01-02` | VJ131 | 07:30 | 1,290,000 | 35 |
| `HAN-SGN-AM-2027-01-02` | DM104 | 08:00 | 1,650,000 | 32 |
| `F1003-2027-01-02` | QH201 | 09:15 | 1,590,000 | 28 |
| `HAN-SGN-PM-2027-01-02` | DM105 | 15:00 | 1,250,000 | 32 |

Repeat the search with **22** passengers to include the 14:00 flight, `F1004-2027-01-02`. For a purchase test, log in as `testuser` and book **one** Economy seat on `HAN-SGN-PM-2027-01-02`. The ticket costs 1,250,000 VND, leaving 3,750,000 VND from the starting balance and 31 seats on the flight.

## Run a demo

For a teammate setup and verification script, follow the [database initialization walkthrough](db/README.md).

Choose an action by number. The menu appears after each action and changes when you sign in. Enter `0` to exit. The original command names also work.

A rejected login displays the server's message and returns to the guest menu. The server closes idle connections after ten minutes. The client can reconnect for a guest operation that has yet to be sent. If a signed-in connection expires, the client returns to the guest menu for a fresh login. If the connection drops after sending a booking request, the client shows its request ID. Check **My tickets** after signing back in before making another purchase.

Search and booking use the same seat selector. Type the number and press Enter. An invalid choice repeats the current prompt, keeping the details already entered.

```text
Cabin class (availability varies by flight):
  1. Economy
  2. Business
  3. Premium Economy
Press Enter for Economy.
Your input:
```

**My tickets** immediately lists all your tickets with their status: `TICKETED` (active), `CANCELLED` (cancelled by the customer), or `FLIGHT_CANCELLED` (flight cancelled by the airline). Flight updates and confirmation prompts accept numbered choices. At a confirmation, choose `1` for Yes or press Enter for No.

Press **Esc** to edit the previous field. At the first field, Esc returns to the menu. Search lists the passenger airports by number and also accepts three-letter codes. The latest successful search on this connection supplies flight choices for purchase, itinerary changes, and admin updates. Each new booking covers one flight.

New purchases and the most recent **My tickets** result supply numbered ticket codes for viewing, changing, or cancelling. View ticket details fetches the signed-in account's saved tickets from the server each time it opens. Select a numbered row to view its details. After signing back in, My tickets also populates the choices for changing, cancelling, and printing tickets. You can also type a known flight ID or ticket code directly. If a code consists entirely of digits and a list is displayed, prefix it with `=` to enter it literally.

1. Choose **Search flights**. Enter `HAN`, `SGN`, and `2027-01-15`. Enter `1` passenger and choose Economy. Each result shows its flight ID, departure, fare and seats.
2. Choose **Log in** and use the test customer from [Demo accounts](#demo-accounts).
3. Choose **Book a ticket** and enter `HAN-SGN-PM-2027-01-15`, Economy and one passenger. Try `2001-02-29` at the birth-date prompt, then enter `2000-02-29`. Submitting the final identity number purchases the ticket immediately. A fresh account pays 1,250,000 VND and has 3,750,000 VND left. The client displays the e-ticket immediately. Choose **Print ticket** and the ticket code to display it again.
4. Keep the customer terminal open. Start another client, choose **3. Log in** as `demo_admin`, then **2. Update a flight** to delay, reschedule, or cancel a booked flight. The customer receives a live notification and can retrieve it from **View notifications**.

To demonstrate insufficient funds on a fresh account, book the morning Hanoi to Ho Chi Minh City flight above for four Economy travelers with distinct identity numbers. The total is 6,600,000 VND, a shortfall of 1,600,000 VND. To demonstrate an unavailable cabin, request Business on the afternoon outbound. To demonstrate limited seats, request five Business seats on the morning outbound (four initially available). A failed purchase leaves the balance and seats intact.

The terminal client places server responses and live notifications between `------------------` lines to separate them from your input. The server terminal displays requests, responses and outgoing notifications in dashed blocks with indented JSON. The header shows the actual endpoints of the accepted TCP socket. For example, `<client> 127.0.0.1:53142 -> <server> 127.0.0.1:9000 type=SEARCH_FLIGHTS` identifies a request from client port 53142 to server port 9000. Replies and outgoing notifications show the reverse direction. The operating system normally chooses the client port when it connects. The JSON `id` pairs a request with its reply.

Replies use the request type followed by `_RESP`, for example `SEARCH_FLIGHTS_RESP`. Server-initiated notifications use `NOTIFY`. Both the terminal and `flight.log` show all field values from parsed messages, including passwords and session IDs. The file stores one line per event. Malformed or incomplete frames have metadata only. The byte count describes the original frame before formatting.

For a two-PC demo, pass `0.0.0.0` as the server bind address and connect the client to the server PC's LAN IPv4 address. Allow the chosen TCP port through the server firewall. The protocol uses plain TCP with UTF-8 JSON lines, including the login request fields. Use demo accounts on the lab network. Run one server process per database.

## E-ticket email with Gmail OAuth

The C server stores an email job in the purchase transaction. Its C mail worker sends mail through the Gmail API using the `gmail.send` scope. Google also supplies the authorized account's verified email address for the sender field.

OAuth authorization is stored outside the checkout in `%LOCALAPPDATA%\FlightTicket\gmail-oauth.json` on Windows, or `$XDG_CONFIG_HOME/FlightTicket/gmail-oauth.json` on POSIX (`~/.config/FlightTicket/gmail-oauth.json` by default). You can override the path with `FLIGHT_GMAIL_PROFILE` in the environment used by the server and server. Point it to a private location outside the checkout. Each developer authorizes their own sending account locally.

1. Enable the [Gmail API](https://console.cloud.google.com/apis/library/gmail.googleapis.com) for the same Google Cloud project as the [Desktop app OAuth client](https://console.cloud.google.com/auth/clients). If the app is External and in Testing, add the sending Gmail account under [Audience → Test users](https://console.cloud.google.com/auth/audience). Google expires this testing authorization after seven days. [Google Auth Platform audience settings](https://support.google.com/cloud/answer/15549945)
2. Download the Desktop client's JSON and keep it outside the checkout. From the repository root, pass its local path to the server.

```powershell
.\code\build\shared-demo\flight_server.exe --gmail-authorize 'C:\path\to\client_secret.json' --open
```

3. Choose the intended sending Gmail account in the browser. On Google's consent screen, select the permission to **send email on your behalf**, then continue. The server saves the authorization in your user profile. PowerShell prints the link if you need to open it manually.
4. Start the server using the commands under [Start the server and client on Windows](#start-the-server-and-client-on-windows).

The worker refreshes its access token as needed and picks up pending jobs once the initial authorization is saved. Expired or rejected authorization pauses delivery and leaves the current job queued. To renew authorization, run `.\code\build\shared-demo\flight_server.exe --gmail-authorize --open` from the repository root and restart the server. Other delivery failures are retried up to five total attempts.

To migrate an existing authorization, run the server executable with `--gmail-migrate` from the working directory containing `google-oauth-client.json` and `gmail-oauth-token.json`. The command preserves an existing user profile. After moving the authorization to the profile, you can remove the old copies. The repository also ignores the expected credential filenames and the entire `code/runtime/` directory.

A `SENT` job means Gmail returned a message ID. Verify actual receipt in the destination inbox by searching for the ticket code shown by the client.

## Protocol decisions

- `BOOK_FLIGHT` reserves seats, debits the balance, and issues the ticket as a single transaction. The final catalog's requests use the `type`, `id`, `sessionId`, `date`, and `data` envelope. Keep the request `id` and payload when retrying a successful mutation whose reply may have been lost. The server can replay its saved result after reauthentication with the same account.
- Economy is the default for search and comparison. An itinerary change keeps the ticket code and charges or credits the per-passenger fare difference. It uses the original route and seat class.
- Customer cancellation refunds the fare at least two hours before departure, or before departure after a schedule shift of at least two hours from the accepted departure. An admin cancellation refunds the whole affected itinerary. `affectedTickets` is a count.
- Traffic entries include a timestamp, client and server socket endpoints, direction, message type and result code when available, plus the byte count. For requests whose bodies are logged, match the JSON `id` to the reply.

## Server error codes

The server puts the error identifier in the top-level JSON field `code`. [Frame parsing](server/main.c) assigns framing and envelope errors. [Command handlers](server/handlers.c) assign operation errors and attach details to `data`. A successful reply uses `OK`.

| Code | When the server returns it |
|---|---|
| `E_BAD_JSON` | A frame contains malformed JSON or invalid UTF-8. |
| `E_VALIDATION` | An envelope or command field fails validation, the frame exceeds the size limit, or a saved request ID is reused for a different operation or payload. Check `data.field` when present. |
| `E_UNKNOWN_TYPE` | The command name is well formed but has no handler. |
| `E_USERNAME_TAKEN` | Registration requests an existing or reserved username. |
| `E_BAD_CREDENTIALS` | The username or password fails verification. |
| `E_ALREADY_LOGGED_IN` | An authenticated connection attempts login or registration. |
| `E_NOT_AUTHENTICATED` | The operation needs a valid session for this connection. |
| `E_FORBIDDEN` | The authenticated role cannot perform the operation. |
| `E_NOT_FOUND` | The requested flight, inventory entry, or accessible ticket cannot be found. |
| `E_SEATS_UNAVAILABLE` | The selected flight or cabin cannot accommodate the request. For a purchase, inspect `data.unavailableLegs`. |
| `E_INSUFFICIENT_BALANCE` | The balance cannot cover the fare or change. Inspect `required`, `balance`, and `shortfall` in `data`. |
| `E_CANCEL_NOT_ALLOWED` | The ticket status or departure deadline prevents cancellation. |
| `E_INTERNAL` | The server could not complete the operation, for example because a database write failed. |
