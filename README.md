# Flight Search and Booking

[Demonstrate the server and client on separate Windows systems](Docs/two-machine-demo.md) using one laptop and a VM, or two physical laptops.

For a fresh checkout, follow [Reproduce the FlightTicket demo](code/db/README.md). The server initializes SQLite from the versioned SQL shipped with the project.

## Set up Gmail for e-ticket delivery on Windows

Set this up on the machine that runs `flight_server.exe`. FlightTicket saves the sender’s Google authorization in a local profile. No `.env` file is required. If you have already authorized Gmail on this machine, start the server normally. Use the renewal command below if the server reports that Gmail authorization has expired.

1. In Google Cloud, select or create a project and enable the Gmail API. Configure the OAuth consent screen. For a personal Gmail account, choose **External**. While the app is in **Testing**, add the **sender’s** Gmail address under **Audience → Test users**. [Enable Gmail API](https://console.cloud.google.com/apis/library/gmail.googleapis.com) · [Configure consent and test users](https://developers.google.com/workspace/guides/configure-oauth-consent)
2. In the same project, open **Google Auth Platform → Clients → Create client**, choose **Desktop app**, and download the client JSON. Save it outside the repository. [Google Auth Platform clients](https://console.cloud.google.com/auth/clients)
3. Open PowerShell in the `FlightTicket` repository root. Build the server if needed, then run the following command with the actual path to your downloaded JSON. [Build instructions](code/README.md#build-on-windows)

   ```powershell
   .\code\build\shared-demo\flight_server.exe --gmail-authorize 'C:\path\to\client_secret.json' --open
   ```

4. In the browser, sign in as the sender and grant permission to **send email on your behalf**. PowerShell prints `Gmail operation completed.` after the server saves the profile. Its default location is `%LOCALAPPDATA%\FlightTicket\gmail-oauth.json`. Keep this file private because it contains the refresh token.
5. Start the server and client using the commands below. To check delivery, book a ticket with a customer account whose registered email you can access. Look for `result=SENT` in the server terminal, then search the recipient’s inbox for the ticket code. [Run the server and client](#run-from-the-project-root-on-windows)

**Renew an existing authorization.** From the repository root, run the command below, complete Google consent, and restart the server to resume queued deliveries.

```powershell
.\code\build\shared-demo\flight_server.exe --gmail-authorize --open
```

## Run from the project root on Windows

Open two PowerShell terminals in `FlightTicket`, the folder containing `code`. On a fresh checkout, [build the executables first](code/README.md#build-on-windows).

**Terminal 1 (server)** Run this block from any folder inside the Git checkout, including a terminal already in `code/runtime`. The first line returns PowerShell to the project root.

```powershell
Set-Location -LiteralPath (git rev-parse --show-toplevel)
New-Item -ItemType Directory -Force .\code\runtime | Out-Null
cd .\code\runtime
..\build\shared-demo\flight_server.exe 127.0.0.1 9000 flight.db
```

**Terminal 2 (client)** Stay in the project root and run:

```powershell
.\code\build\shared-demo\flight_client.exe 127.0.0.1 9000
```

For a repeatable demo, search **HAN to SGN on 2027-01-15** for one Economy passenger. The results include `HAN-SGN-AM-2027-01-15` and `HAN-SGN-PM-2027-01-15`. The fixed demo timetable covers January and February 2027. [Timetable and fares](code/README.md#demo-dates-airports-and-cabin-classes)

For the current demo, use the [presenter notes](reports/final-report/flight-flow-slides.md) and the [protocol report](reports/final-report/message-catalog.pdf). The [wire examples](reports/final-report/message-examples.jsonl) show actual request and response shapes with example session and ticket IDs.

The [earlier walkthrough](Docs/terminal-walkthrough/Flight%20Ticket%20User%20Flow.docx) and [terminal captures](Docs/terminal-walkthrough/terminal-captures.zip) document the previous interface, including round trips and file export.

See [ticket operations](code/README.md#ticket-operations) and [server error codes](code/README.md#server-error-codes) for the implemented protocol. The [project brief](Docs/topic.md) gives the original requirements.
