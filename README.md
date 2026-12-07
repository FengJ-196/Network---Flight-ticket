# Flight Search and Booking

[Demonstrate the server and client on separate Windows systems](Docs/two-machine-demo.md) using one laptop and a VM, or two physical laptops.

For a fresh checkout, follow [Reproduce the FlightTicket demo](code/db/README.md). The server initializes SQLite from the versioned SQL shipped with the project.

## Run from the project root on Windows

Open two PowerShell terminals in `FlightTicket`, the folder containing `code`. On a fresh checkout, [build the executables first](code/README.md#build-on-windows).

**Terminal 1 (server)** Change into the runtime directory so the database and log are created there.

```powershell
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
