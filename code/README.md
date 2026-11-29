# Flight Ticket Booking in C

The server and terminal client implement the 13 requests and the live `NOTIFY` message in the [final message catalog](../reports/final-report/message-catalog.pdf). The TCP lifecycle follows `02-SocketAPIIntroduction.pdf` and `03-BasicTCPSocket.pdf`. The concurrency lecture's forking example assigns one worker to each connection. This implementation gives each connection a thread so workers can share the SQLite store on Windows and POSIX. The line reader uses `select()` to wait for input while allowing each worker to check for notifications.

| Directory | Contents |
| --- | --- |
| `client/` | Interactive prompts, request correlation, live notifications, and local ticket export |
| `server/` | TCP listener, request handlers, SQLite storage, TX/RX logging, and Gmail delivery worker |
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

## E-ticket email with Gmail OAuth

The C server stores an email job in the purchase transaction. Its Node.js 20+ helper sends mail through the Gmail API using the `gmail.send` scope. Google also supplies the authorized account's verified email address for the sender field.

OAuth authorization is stored outside the checkout in `%LOCALAPPDATA%\FlightTicket\gmail-oauth.json` on Windows, or `$XDG_CONFIG_HOME/FlightTicket/gmail-oauth.json` on POSIX (`~/.config/FlightTicket/gmail-oauth.json` by default). You can override the path with `FLIGHT_GMAIL_PROFILE` in the environment used by the server and authorization helper. Point it to a private location outside the checkout. Each developer authorizes their own sending account locally.

1. Enable the [Gmail API](https://console.cloud.google.com/apis/library/gmail.googleapis.com) for the same Google Cloud project as the [Desktop app OAuth client](https://console.cloud.google.com/auth/clients). If the app is External and in Testing, add the sending Gmail account under [Audience → Test users](https://console.cloud.google.com/auth/audience). Google expires this testing authorization after seven days. [Google Auth Platform audience settings](https://support.google.com/cloud/answer/15549945)
2. Download the Desktop client's JSON and keep it outside the checkout. From the repository root, pass its local path to the authorization helper.

```powershell
node .\code\server\gmail.mjs authorize 'C:\path\to\client_secret.json' --open
```

3. Choose the intended sending Gmail account in the browser. On Google's consent screen, select the permission to **send email on your behalf**, then continue. The helper saves the authorization in your user profile. PowerShell prints the link if you need to open it manually.
4. Start the rebuilt C server from the directory containing your demo database. For `code/runtime/local-demo/` on Windows, run the following commands from the repository root.

```powershell
Set-Location .\code\runtime\local-demo
..\..\build\make\flight_server.exe 127.0.0.1 9000 flight.db
```

The worker refreshes its access token as needed and picks up pending jobs once the initial authorization is saved. Expired or rejected authorization pauses delivery and leaves the current job queued. To renew authorization, run `node .\code\server\gmail.mjs authorize --open` from the repository root and restart the server. Other delivery failures are retried up to five total attempts.

To migrate an existing authorization, run the helper with `migrate` from the working directory containing `google-oauth-client.json` and `gmail-oauth-token.json`. The command preserves an existing user profile. After moving the authorization to the profile, you can remove the old copies. The repository also ignores the expected credential filenames and the entire `code/runtime/` directory.

A `SENT` job means Gmail returned a message ID. Verify actual receipt in the destination inbox by searching for the booking code and comparing the e-ticket code with the booking.

## Protocol decisions

- `BOOK_FLIGHT` reserves seats, debits the balance, and issues the ticket as a single transaction. The final catalog's requests use the `type`, `id`, `sessionId`, `date`, and `data` envelope. Keep the request `id` and payload when retrying a successful mutation whose reply may have been lost. The server can replay its saved result after reauthentication with the same account.
- Economy is the default for search and comparison. An itinerary change keeps the booking and ticket codes and charges or credits the per-passenger fare difference. It uses the original route and seat class.
- Customer cancellation refunds the fare at least two hours before departure, or before departure after a schedule shift of at least two hours from the accepted departure. An admin cancellation refunds the whole affected itinerary. `affectedBookings` is a count.
- Server logs record timestamp, connection, direction, message type, result code, and byte count. Request and response payloads stay out of the logs.
