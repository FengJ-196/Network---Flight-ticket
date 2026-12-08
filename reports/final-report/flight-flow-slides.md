# Online Air Ticket Booking System

Nguyễn Ngọc Minh Hiếu · 20235933

Phạm Thanh Phong · 20235987

## A request on the wire

- Each request carries type, id, sessionId, date and data.
- A reply echoes the request ID and timestamp, including its UTC offset. A live notification has a null ID.
- The log shows both endpoints and all parsed fields, including passwords and session IDs.

Presenter note: Match SEARCH_FLIGHTS to SEARCH_FLIGHTS_RESP by their shared id. A request date ending in Z comes back with the same Z. The server uses +07:00 for timestamps it generates, including notification dates. Source: code/server/main.c.

## UC01  Register an account

- Choose Register an account and enter a username, password and email.
- A new customer starts with 5,000,000 VND.
- SQLite stores a random salt and a PBKDF2-HMAC-SHA256 hash for each password.

Presenter note: Try the same username again to see E_USERNAME_TAKEN. Source: code/server/handlers.c and code/common/crypto.c.

## UC02  Log in and log out

- Choose Log in as testuser or demo_admin.
- The server checks the password and opens the menu for the stored role.
- Logout closes the connection. A new connection needs a fresh login.

Presenter note: A wrong password and an unknown username both produce E_BAD_CREDENTIALS. Source: code/server/handlers.c.

## UC03  Search the timetable

- Search HAN to SGN on 2027-01-15 for one Economy seat.
- The 08:00 flight costs 1,650,000 VND. The 15:00 flight costs 1,250,000 VND.
- Search results show the flight IDs and remaining seats for that cabin.

Presenter note: A valid search with zero matches returns OK with an empty outbound array. Source: code/server/handlers.c and code/db/migrations.

## UC04  Compare flights over TCP

- Protocol clients can send COMPARE_FLIGHTS with two to five distinct IDs.
- Both Hanoi departures take 130 minutes. The afternoon fare is 400,000 VND lower.
- The first ID wins a tie. The terminal offers flight search without a comparison menu.

Presenter note: Show the COMPARE_FLIGHTS request and reply in the wire examples. Use Search flights for the live terminal demo. Source: reports/final-report/message-examples.jsonl.

## UC05  Enter the passengers

- Choose Book a ticket for one flight and cabin. The server rejects a returnFlightId on a new purchase.
- Enter each full name, birth date in YYYY-MM-DD format and a distinct ID.
- The final passenger field submits the purchase. Esc moves back while entering data.

Presenter note: Try 2001-02-29 to demonstrate date validation, then enter 2000-02-29. Source: code/client/forms.c.

## UC06  Pay from the account balance

- One Economy passenger on the afternoon flight pays 1,250,000 VND.
- The server checks seats and funds before issuing the ticket and debiting the account.
- A fresh customer has 3,750,000 VND left after purchase.

Presenter note: Four morning fares total 6,600,000 VND. The error reports a 1,600,000 VND shortfall on a fresh account. Source: code/server/handlers.c.

## UC07  Receive the ticket code

- BOOK_FLIGHT returns one T- code followed by 16 lowercase hex digits.
- The terminal displays the issued ticket immediately.
- The purchase queues an email containing the same code.

Presenter note: Gmail delivery requires an authorized sender. Inspect the ticket in the terminal even if delivery is queued. Source: code/server/handlers.c and code/server/mail.c.

## UC08  Find and view a ticket

- Choose My tickets to list the signed-in customer?s tickets.
- Choose View ticket details to see the passengers, flight and total paid.
- After a restart, sign in to the same account and database to retrieve the ticket.

Presenter note: A code owned by another customer returns E_NOT_FOUND. Source: code/server/handlers.c.

## UC09  Cancel a ticket

- Choose Cancel ticket and confirm. The normal deadline is two hours before departure.
- A schedule shift of at least two hours also permits cancellation before departure.
- Cancellation restores the seats and refunds the paid fare.

Presenter note: Compare the refundAmount and balanceAfter fields in the reply. Source: code/server/handlers.c.

## UC10  Change a ticket

- Choose Change ticket and select a replacement on the original route and in the same cabin.
- Moving one passenger from the afternoon flight to the morning flight costs 400,000 VND.
- The ticket keeps its code. The terminal changes the outbound leg.

Presenter note: A cheaper flight credits the difference. A protocol client can also change an existing RETURN leg on a migrated ticket. Source: code/server/handlers.c.

## UC11  Print a ticket

- Choose Print ticket and select an active ticket code.
- PRINT_TICKET returns printable lines. The client displays them on screen.
- Trying to print a cancelled ticket returns E_VALIDATION.

Presenter note: Print again after a flight change to show the updated itinerary. Source: code/client/main.c and code/server/handlers.c.

## UC12  Review flight notifications

- Keep the customer connected while an admin updates the flight.
- The server pushes NOTIFY with the affected ticket code.
- View notifications retrieves the saved history after login.

Presenter note: Compare the live delay with the entry in GET_NOTIFICATIONS_RESP. Source: code/server/handlers.c.

## UC13  Delay or reschedule a flight

- From the admin menu choose Update a flight.
- DELAY takes minutes. RESCHEDULE takes new departure and arrival timestamps.
- The reply includes the updated flight and affectedTickets count.

Presenter note: Use separate admin and customer terminals to show the live update. Source: code/server/handlers.c.

## UC14  Cancel a flight

- An admin can cancel an upcoming active flight.
- Each affected active ticket becomes FLIGHT_CANCELLED.
- The customer receives the paid fare back and a cancellation notice.

Presenter note: Inspect the customer ticket status and balance after the cancellation. Source: code/server/handlers.c.

## Reading errors and recovering a result

- The reply code identifies the failure. Check data.field, seat availability or the fare shortfall.
- After a lost purchase reply, sign in and check My tickets. Booking again creates a fresh request ID.
- A protocol client can recover a saved result by repeating the same command, request ID and data on the same account.

Presenter note: The server saves successful purchases, ticket changes, cancellations and admin flight updates. Changing the command or data for a saved ID returns E_VALIDATION. Source: code/server/main.c and code/server/handlers.c.
