CREATE TABLE IF NOT EXISTS users (
    id INTEGER PRIMARY KEY,
    username TEXT UNIQUE NOT NULL,
    email TEXT NOT NULL,
    salt TEXT NOT NULL,
    hash TEXT NOT NULL,
    role TEXT NOT NULL,
    balance INTEGER NOT NULL CHECK (balance >= 0)
);

CREATE TABLE IF NOT EXISTS flights (
    id TEXT PRIMARY KEY,
    number TEXT NOT NULL,
    airline TEXT NOT NULL,
    origin TEXT NOT NULL,
    destination TEXT NOT NULL,
    depart INTEGER NOT NULL,
    arrive INTEGER NOT NULL,
    status TEXT NOT NULL
);
CREATE INDEX IF NOT EXISTS flights_route_date ON flights(origin, destination, depart);

CREATE TABLE IF NOT EXISTS inventory (
    flight TEXT REFERENCES flights(id),
    class TEXT,
    price INTEGER NOT NULL,
    seats INTEGER NOT NULL CHECK (seats >= 0 AND seats <= capacity),
    capacity INTEGER NOT NULL,
    PRIMARY KEY (flight, class)
);

CREATE TABLE IF NOT EXISTS bookings (
    code TEXT PRIMARY KEY,
    user INTEGER NOT NULL REFERENCES users(id),
    class TEXT NOT NULL,
    passengers TEXT NOT NULL,
    pax INTEGER NOT NULL,
    ticket TEXT UNIQUE NOT NULL,
    status TEXT NOT NULL,
    paid INTEGER NOT NULL CHECK (paid >= 0)
);
CREATE INDEX IF NOT EXISTS bookings_user ON bookings(user);

CREATE TABLE IF NOT EXISTS legs (
    booking TEXT REFERENCES bookings(code),
    kind INTEGER,
    flight TEXT NOT NULL REFERENCES flights(id),
    accepted_depart INTEGER NOT NULL,
    PRIMARY KEY (booking, kind)
);
CREATE INDEX IF NOT EXISTS legs_flight ON legs(flight);

CREATE TABLE IF NOT EXISTS notifications (
    id INTEGER PRIMARY KEY,
    user INTEGER NOT NULL REFERENCES users(id),
    date INTEGER NOT NULL,
    payload TEXT NOT NULL
);
CREATE INDEX IF NOT EXISTS notifications_user ON notifications(user, id);

CREATE TABLE IF NOT EXISTS receipts (
    user INTEGER REFERENCES users(id),
    id TEXT,
    type TEXT NOT NULL,
    request TEXT NOT NULL,
    reply TEXT NOT NULL,
    PRIMARY KEY (user, id)
);

CREATE TABLE IF NOT EXISTS mail_jobs (
    id INTEGER PRIMARY KEY,
    booking TEXT UNIQUE NOT NULL REFERENCES bookings(code),
    recipient TEXT NOT NULL,
    ticket TEXT NOT NULL,
    status TEXT DEFAULT 'QUEUED',
    attempts INTEGER DEFAULT 0,
    next_attempt INTEGER DEFAULT 0
);

CREATE TABLE IF NOT EXISTS demo_days (day INTEGER PRIMARY KEY);
