# Flight Ticket Booking in C

The server and terminal client implement the 13 requests and the live `NOTIFY` message in the [final message catalog](../reports/final-report/message-catalog.pdf). The TCP lifecycle follows `02-SocketAPIIntroduction.pdf` and `03-BasicTCPSocket.pdf`. The concurrency lecture's forking example assigns one worker to each connection. This implementation gives each connection a thread so workers can share the SQLite store on Windows and POSIX. The line reader uses `select()` to wait for input while allowing each worker to check for notifications.

| Directory | Contents |
| --- | --- |
| `client/` | Interactive prompts, request correlation, live notifications, and local ticket export |
| `server/` | TCP listener, request handlers, SQLite storage, TX/RX logging, and SMTP delivery worker |
| `common/` | TCP framing, JSON, timestamps, and password and token primitives |
| `frontend/` | Browser client and local HTTP-to-TCP bridge |

## Build on Windows

Run both commands from the repository root with CMake, MinGW-w64 GCC, and `mingw32-make` on `PATH`.

```powershell
cmake -S code -B code/build/make -G 'MinGW Makefiles' -DCMAKE_BUILD_TYPE=Release
cmake --build code/build/make --parallel
```

The executables use Windows Winsock, BCrypt, and `winsqlite3.dll` on Windows 10 or later. For a POSIX build, install a C compiler, CMake, and the SQLite and OpenSSL development libraries, then run `cmake -S code -B code/build/posix` and `cmake --build code/build/posix`.

## Run a demo

Start the server in a PowerShell terminal at the repository root. Set your own admin password before starting the server. The environment variable provisions the account the first time and the database keeps the account on future runs.

```powershell
New-Item -ItemType Directory -Force .\code\runtime | Out-Null
Set-Location .\code\runtime
$env:FLIGHT_ADMIN_PASSWORD = 'replace-with-your-demo-password'
..\build\make\flight_server.exe 127.0.0.1 9000 flight.db
```

Start a customer client in a second terminal. The client saves printed tickets in its working directory.

```powershell
Set-Location .\code\runtime
..\build\make\flight_client.exe 127.0.0.1 9000
```

1. Enter `search` and look up `HAN` to `SGN` using the first demo date printed at server startup. For a round-trip search, use that date as the return date as well. A new database seeds 30 days of flights starting tomorrow in Vietnam time.
2. Enter `compare` with two of the returned flight IDs. Enter `register` to create a customer account with 5,000,000 VND in demo balance. Registration signs you in immediately.
3. Enter `book` and select a flight, class, and passenger details. Use the returned booking code with `booking`, `print`, `change`, or `cancel`. Use `bookings` to see your booking codes again.
4. Keep the customer client open. Start another client, enter `login` as `admin`, then use `admin` to delay, reschedule, or cancel a flight in the booking. The customer receives a live push and can retrieve it with `notifications`.

For a two-PC demo, pass `0.0.0.0` as the server bind address and connect the client to the server PC's LAN IPv4 address. Allow the chosen TCP port through the server firewall. The protocol uses plain TCP with UTF-8 JSON lines, including the login request fields. Use demo accounts on the lab network. Run one server process per database.

## Browser client

With the C server running on `127.0.0.1:9000`, run the bridge from the repository root with Node.js 20 or later. It uses built-in Node modules.

```powershell
node .\code\frontend\bridge.mjs
```

Open [the browser client](http://127.0.0.1:8080/) to search and compare flights, book with your balance, download and manage tickets, or view notifications. Sign in as the configured admin to use **Flight updates**. For a live notification demo, keep the customer in a regular browser window and sign in as the admin in a private window so both sessions stay open. Set `FLIGHT_TCP_PORT` if the C server uses a different port, or `FLIGHT_WEB_PORT` if port `8080` is in use. The bridge listens on loopback and keeps the C session token on the server side.

### Browser banner image

The built-in ImageGen tool generated [the banner image](frontend/hero.png) with this prompt.

> Wide cinematic editorial travel photograph for the right half of a flight search dashboard hero. A single clean white commercial passenger airplane, three-quarter side view, in clear flight above the green karst islands and turquoise water of Ha Long Bay, Vietnam. The aircraft is in the upper-right center of the composition with its nose pointed right, framed far enough away to see both wings and the entire fuselage. Bright soft early morning sunlight, ivory cloud wisps, muted jade green and aquamarine water, airy pale cream sky. Beautiful natural film color, realistic aircraft anatomy and believable terrain, polished premium travel photography, horizontal landscape. Keep the main plane and the karst islands readable in a wide horizontal crop. No lettering, no logo or branding on the plane, no watermark, no typography.

## E-ticket email

The server stores an email job in the same transaction as the purchase. To enable delivery, put an SMTP configuration named `smtp.conf` in the server working directory, set `FLIGHT_SMTP_FROM` to the authorized sender, and restart the server. The worker uses `curl.exe` on Windows and `curl` on POSIX. This example uses provider placeholders.

```text
url = "smtp://smtp.your-provider.example:587"
ssl-reqd
user = "sender@your-domain.example:provider-app-password"
```

```powershell
$env:FLIGHT_SMTP_FROM = 'sender@your-domain.example'
..\build\make\flight_server.exe 127.0.0.1 9000 flight.db
```

Use an email address you can access when registering the demo customer. After booking, compare the email's booking and e-ticket codes with the client response. The SQLite email queue keeps pending jobs across restarts. The worker retries failed deliveries up to five total attempts. A `SENT` job means the SMTP server accepted it. Verify actual receipt in the destination inbox for the course demonstration.

## Protocol decisions

- `BOOK_FLIGHT` reserves seats, debits the balance, and issues the ticket as a single transaction. The final catalog's requests use the `type`, `id`, `sessionId`, `date`, and `data` envelope. Keep the request `id` and payload when retrying a successful mutation whose reply may have been lost. The server can replay its saved result after reauthentication with the same account.
- Economy is the default for search and comparison. An itinerary change keeps the booking and ticket codes and charges or credits the per-passenger fare difference. It uses the original route and seat class.
- Customer cancellation refunds the fare at least two hours before departure, or before departure after a schedule shift of at least two hours from the accepted departure. An admin cancellation refunds the whole affected itinerary. `affectedBookings` is a count.
- Server logs record timestamp, connection, direction, message type, result code, and byte count. Request and response payloads stay out of the logs.
