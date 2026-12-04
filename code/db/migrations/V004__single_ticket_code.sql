-- Keep the unique suffix already used by the customer-facing BK reference.
CREATE TABLE tickets (
    code TEXT NOT NULL PRIMARY KEY CHECK (
        length(code) = 18 AND substr(code,1,2) = 'T-' AND substr(code,3) NOT GLOB '*[^0-9a-f]*'
    ),
    user INTEGER NOT NULL REFERENCES users(id),
    class TEXT NOT NULL,
    passengers TEXT NOT NULL,
    pax INTEGER NOT NULL,
    status TEXT NOT NULL,
    paid INTEGER NOT NULL CHECK (paid >= 0)
);
INSERT INTO tickets (rowid,code,user,class,passengers,pax,status,paid)
SELECT rowid,'T-' || substr(code,4),user,class,passengers,pax,status,paid FROM bookings;
CREATE INDEX tickets_user ON tickets(user);

CREATE TABLE ticket_legs (
    ticket_code TEXT NOT NULL REFERENCES tickets(code),
    kind INTEGER NOT NULL,
    flight TEXT NOT NULL REFERENCES flights(id),
    accepted_depart INTEGER NOT NULL,
    PRIMARY KEY (ticket_code,kind)
);
INSERT INTO ticket_legs SELECT 'T-' || substr(booking,4),kind,flight,accepted_depart FROM legs;
DROP TABLE legs;
ALTER TABLE ticket_legs RENAME TO legs;
CREATE INDEX legs_flight ON legs(flight);

CREATE TABLE ticket_mail (
    id INTEGER PRIMARY KEY,
    ticket_code TEXT UNIQUE NOT NULL REFERENCES tickets(code),
    recipient TEXT NOT NULL,
    status TEXT DEFAULT 'QUEUED',
    attempts INTEGER DEFAULT 0,
    next_attempt INTEGER DEFAULT 0
);
INSERT INTO ticket_mail SELECT id,'T-' || substr(booking,4),recipient,status,attempts,next_attempt FROM mail_jobs;
DROP TABLE mail_jobs;
ALTER TABLE ticket_mail RENAME TO mail_jobs;

UPDATE notifications SET payload = json_set(json_remove(payload,'$.bookingCode'),
    '$.ticketCode','T-' || substr(json_extract(payload,'$.bookingCode'),4))
WHERE json_type(payload,'$.bookingCode') = 'text';

-- Preserve request IDs and the original outcome, including the historical fare and balance.
UPDATE receipts SET reply = json_set(reply,'$.lines[0]','FLIGHT TICKET','$.lines[1]',
    'Ticket code: T-' || substr(json_extract(reply,'$.bookingCode'),4) || ' | ' ||
    json_extract(request,'$.seatClass'))
WHERE type = 'BOOK_FLIGHT' AND json_type(reply,'$.lines[1]') = 'text';
UPDATE receipts SET reply = json_set(json_remove(reply,'$.bookingCode','$.eTicketCode'),
    '$.ticketCode','T-' || substr(json_extract(reply,'$.bookingCode'),4))
WHERE json_type(reply,'$.bookingCode') = 'text';
UPDATE receipts SET reply = json_set(json_remove(reply,'$.affectedBookings'),
    '$.affectedTickets',json_extract(reply,'$.affectedBookings'))
WHERE type = 'ADMIN_UPDATE_FLIGHT' AND json_type(reply,'$.affectedBookings') = 'integer';
-- ticketCode sorts last in both change and cancel requests, matching the canonical wire encoder.
UPDATE receipts SET request = json_set(json_remove(request,'$.bookingCode'),
    '$.ticketCode','T-' || substr(json_extract(request,'$.bookingCode'),4)),
    type = CASE type WHEN 'CHANGE_BOOKING' THEN 'CHANGE_TICKET' ELSE 'CANCEL_TICKET' END
WHERE type IN ('CHANGE_BOOKING','CANCEL_BOOKING');

DROP TABLE bookings;
