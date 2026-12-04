# Flight Search and Booking

For a fresh checkout, follow [Reproduce the FlightTicket demo](code/db/README.md). The server initializes SQLite from the versioned SQL shipped with the project.

To run the booking system, start the C server in one terminal and the numbered client menu in another. The server displays traffic and saves it to `flight.log`. [Build and run instructions](code/README.md)

For a repeatable demo, search **HAN to SGN on 2027-01-15** for one Economy passenger. The results include `HAN-SGN-AM-2027-01-15` and `HAN-SGN-PM-2027-01-15`. The fixed demo timetable covers January and February 2027. [Timetable and fares](code/README.md#demo-dates-airports-and-cabin-classes)

For the current demo, use the [presenter notes](reports/final-report/flight-flow-slides.md) and the [protocol report](reports/final-report/message-catalog.pdf). The [wire examples](reports/final-report/message-examples.jsonl) show actual request and response shapes with example session and ticket IDs.

The [earlier walkthrough](Docs/terminal-walkthrough/Flight%20Ticket%20User%20Flow.docx) and [terminal captures](Docs/terminal-walkthrough/terminal-captures.zip) document the previous interface, including round trips and file export.

See [ticket operations](code/README.md#ticket-operations) and [server error codes](code/README.md#server-error-codes) for the implemented protocol. The [project brief](Docs/topic.md) gives the original requirements.
