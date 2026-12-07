# Reproduce the FlightTicket demo

Build the same Git revision on both machines. The server embeds the [versioned SQL migrations](migrations/) and applies them automatically when it opens SQLite. Each teammate gets a local database. Share the code and migrations through Git. The generated database, accounts, tickets and logs belong to the local run.

## Start from a fresh checkout

On Windows, open PowerShell in the repository root (the directory containing `code`). Have CMake, MinGW-w64 GCC and `mingw32-make` on your PATH.

**Terminal 1 — build and start the server**

```powershell
cmake -S code -B code/build/shared-demo -G 'MinGW Makefiles' -DCMAKE_BUILD_TYPE=Release
cmake --build code/build/shared-demo --parallel
New-Item -ItemType Directory -Force .\code\runtime | Out-Null
cd .\code\runtime
..\build\shared-demo\flight_server.exe 127.0.0.1 9000 flight.db
```

**Terminal 2 — start the client from the repository root**

```powershell
.\code\build\shared-demo\flight_client.exe 127.0.0.1 9000
```

Use this runtime directory and database filename on every restart. For a clean demo, follow the [database reset instructions](../README.md#initialize-or-reset-the-demo-database). A fresh database includes the [customer and admin demo logins](../README.md#demo-accounts) and starts with zero tickets.

To initialize a database before opening the socket server, create `code/runtime` as shown above, then run `.\code\build\shared-demo\flight_server.exe --init-db .\code\runtime\flight.db` from the project root. This runs the same migrations as normal startup.

## What gets initialized

| Migration | Starting data |
| --- | --- |
| [V001 — schema](migrations/V001__schema.sql) | Application tables, foreign keys and indexes |
| [V002 — Hanoi and Ho Chi Minh City services](migrations/V002__hanoi_saigon_flights.sql) | Six daily services from December 5, 2026 through January 3, 2027, with cabin-specific fares and capacity |
| [V003 — domestic timetable](migrations/V003__domestic_timetable.sql) | Morning and afternoon services across the 23-airport catalog, December 5, 2026 through February 28, 2027. Long Thanh demo service begins December 24. |
| [V004 - single ticket code](migrations/V004__single_ticket_code.sql) | One `T-` code per ticket. Flight legs, notifications and email jobs refer to this code. |
| [V005 — demo accounts](migrations/V005__demo_accounts.sql) | Test customer with 5,000,000 VND and an admin for flight updates. |

Together these yield **14,552 flights** and **15,016 cabin inventory rows** on a fresh installation. Dates use Vietnam time. Searches and purchases still check the real clock, so run the example before its departures. Add a new dated migration when a future demonstration needs another timetable.

## Test the setup

1. In the guest menu, choose **Search flights**. Enter `HAN`, `SGN`, `2027-01-02`, **23** passengers, and **Economy**. On a fresh database the five flights below qualify.

   | Flight ID | Local departure | Economy fare per person | Seats |
   | --- | --- | ---: | ---: |
   | `F1001-2027-01-02` | 06:00 | 1,850,000 VND | 40 |
   | `F1002-2027-01-02` | 07:30 | 1,290,000 VND | 35 |
   | `HAN-SGN-AM-2027-01-02` | 08:00 | 1,650,000 VND | 32 |
   | `F1003-2027-01-02` | 09:15 | 1,590,000 VND | 28 |
   | `HAN-SGN-PM-2027-01-02` | 15:00 | 1,250,000 VND | 32 |

2. Repeat the search with **22** passengers. The 14:00 departure now qualifies with 22 Economy seats.
3. Register a customer, then book one Economy seat on `HAN-SGN-PM-2027-01-02`. A new customer pays **1,250,000 VND** and has **3,750,000 VND** left. Repeat the search to see **31 seats** on that flight.
4. Exit the client, stop the server, and restart it against the same `flight.db`. Sign in, select **View ticket details**, and verify the same code. Search again to verify the seat count remains **31**.

From the repository root, you can also inspect a local installation with Python 3 and a read-only query:

```powershell
python -c "import sqlite3; db=sqlite3.connect('file:code/runtime/flight.db?mode=ro', uri=True); print(db.execute('SELECT version,name FROM schema_migrations ORDER BY version').fetchall()); print(db.execute('SELECT (SELECT count(*) FROM flights),(SELECT count(*) FROM inventory)').fetchone())"
```

To run the automated clean-install, upgrade and booking checks, use these commands from the repository root. The tests create their own temporary databases.

```powershell
python -B code/tests/migrations.py code/build/shared-demo
python -B code/tests/demo.py code/build/shared-demo
```

## Add a migration

Create the next file, for example `migrations/V006__new_departures.sql`, and rebuild the server. Use consecutive three-digit versions. The server verifies each applied filename and its SHA-256 checksum before running pending SQL. Put corrections in the next version. The server manages the transaction and commits the scripts and their history together.

Existing databases from earlier builds can be opened directly. Existing flight IDs, fares, seats, accounts and tickets are retained, so their totals can differ from a clean installation. A checksum mismatch or a SQL error stops startup and rolls back the pending changes.
