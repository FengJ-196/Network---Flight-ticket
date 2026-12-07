"""Exercise the rebuilt terminal client and server: python code/tests/demo.py code/build/shared-demo"""
import json
import os
import re
from pathlib import Path
import socket
import sqlite3
import subprocess
import sys
import tempfile
import time
from contextlib import closing, contextmanager
from datetime import datetime, timedelta, timezone
from uuid import uuid4


@contextmanager
def server(build, directory, port):
    env = dict(os.environ, FLIGHT_GMAIL_PROFILE=str(directory / "unused-profile"))
    process = subprocess.Popen([build / "flight_server", "127.0.0.1", str(port), "test.db"],
                               cwd=directory, env=env, stdout=subprocess.DEVNULL)
    try:
        deadline = time.monotonic() + 30
        while True:
            try:
                peer = socket.create_connection(("127.0.0.1", port), timeout=2)
                break
            except OSError:
                if process.poll() is not None or time.monotonic() > deadline:
                    raise
                time.sleep(.05)
        with peer, peer.makefile("rwb") as wire:
            session = None

            def request(kind, data, request_id=None):
                nonlocal session
                frame = dict(type=kind, id=request_id or uuid4().hex, sessionId=session,
                             date=datetime.now(timezone.utc).isoformat(), data=data)
                wire.write(json.dumps(frame).encode() + b"\n")
                wire.flush()
                reply = json.loads(wire.readline())
                session = reply["sessionId"]
                return reply

            yield request
    finally:
        process.terminate()
        process.wait(timeout=10)


def check(build, directory):
    with socket.socket() as allocator:
        allocator.bind(("127.0.0.1", 0))
        port = allocator.getsockname()[1]
    tomorrow = (datetime.now(timezone(timedelta(hours=7))) + timedelta(days=1)).date().isoformat()
    date = max(tomorrow, "2027-01-15")
    am, pm = [f"HAN-SGN-{slot}-{date}" for slot in ("AM", "PM")]
    back = f"SGN-HAN-PM-{date}"
    with server(build, directory, port) as request:
        with closing(sqlite3.connect(directory / "test.db")) as db:
            assert db.execute("SELECT count(DISTINCT origin) FROM flights WHERE id LIKE '%-2027-01-15'").fetchone() == (23,)
            fixed = db.execute("SELECT count(*) FROM flights WHERE airline='Demo Air' "
                               "AND substr(id,-10) BETWEEN '2027-01-01' AND '2027-02-28'").fetchone()[0]
            assert fixed == 168 * 59, fixed
            if date > "2027-02-28":
                # Keep the purchase test runnable after the fixed timetable expires.
                # Only the isolated test database receives these three future departures.
                delta = (datetime.fromisoformat(date) - datetime(2027, 1, 15)).days * 86400
                for flight in (am, pm, back):
                    original = flight[:-10] + "2027-01-15"
                    db.execute("INSERT INTO flights SELECT ?,number,airline,origin,destination,depart+?,arrive+?,status "
                               "FROM flights WHERE id=?", (flight, delta, delta, original))
                    db.execute("INSERT INTO inventory SELECT ?,class,price,seats,capacity FROM inventory WHERE flight=?",
                               (flight, original))
                db.commit()
        # Back across a menu, two airport fields, a password, and a passenger field.
        lines = ["search", "\x1b", "search", "DAD", "\x1b", "HAN", "SGN", date, "0", "1001", "",
                 "search", "HAN", "SGN", date, "1", "",
                 "register", "unused", "\x1b", "terminal_user", "a",
                 "t@example.invalid", "book", pm, "", "1", "Wrong name", "\x1b",
                 "Demo Traveler", "123123213", "2001-02-29", "2099-01-01", "2000-02-29", "DEMO1",
                 "print", "1", "0"]
        cli = subprocess.run([build / "flight_client", "127.0.0.1", str(port)], cwd=directory,
                             input="\n".join(lines) + "\n", capture_output=True, text=True, timeout=30)
        assert cli.returncode == 0, cli.stderr
        assert "Enter a positive whole number." in cli.stderr
        assert "No matching flights." in cli.stdout
        assert cli.stdout.count("Enter a real date") == 3
        assert "Compare flights" not in cli.stdout
        assert "\n------------------\nServer response\n" in cli.stdout
        assert "Remaining balance: 3750000 VND\n------------------\n" in cli.stdout
        assert "Remaining balance: 3750000 VND" in cli.stdout
        assert cli.stdout.count("FLIGHT TICKET") == 2
        assert cli.stdout.count("Passenger: Demo Traveler") == 2
        assert cli.stdout.count("Total paid: 1250000 VND") == 2
        assert "Return flight ID" not in cli.stdout and "Return date" not in cli.stdout
        assert not list(directory.glob("*.txt"))
        border = "+----------------------------------+"
        assert border + "\n| Flight Ticket | Guest menu" in cli.stdout
        assert border + "\n| Flight Ticket | Customer menu" in cli.stdout
        for label in ("Book a ticket", "My tickets", "View ticket details", "Change ticket", "Cancel ticket", "Print ticket"):
            assert label in cli.stdout
        with closing(sqlite3.connect(directory / "test.db")) as db:
            stored = db.execute("SELECT passengers FROM tickets").fetchone()[0]
            assert json.loads(stored)[0]["fullName"] == "Demo Traveler"
        assert request("REGISTER", dict(username="wire_user", password="a", email="w@example.invalid"))["code"] == "OK"
        passenger = dict(fullName="Demo Traveler", dob="2000-02-29", idNumber="DEMO")
        booking = dict(outboundFlightId=am, seatClass="ECONOMY", passengers=[passenger])
        search = dict(origin="HAN", destination="SGN", departDate=date, passengers=1)
        assert "inbound" not in request("SEARCH_FLIGHTS", search)["data"]
        for value in (0, -1, 1.5):
            invalid_count = request("SEARCH_FLIGHTS", dict(search, passengers=value))
            assert invalid_count["code"] == "E_VALIDATION" and invalid_count["data"]["field"] == "passengers"
        business = dict(search, seatClass="BUSINESS", passengers=4)
        assert [f["flightId"] for f in request("SEARCH_FLIGHTS", business)["data"]["outbound"]] == [am]
        for value in (5, 1001, 2**32 + 1):
            no_seats = request("SEARCH_FLIGHTS", dict(business, passengers=value))
            assert no_seats["code"] == "OK" and no_seats["data"]["outbound"] == []
        assert request("SEARCH_FLIGHTS", dict(search, returnDate=date))["code"] == "E_VALIDATION"
        refused = request("BOOK_FLIGHT", dict(booking, returnFlightId=back))
        assert refused["code"] == "E_VALIDATION" and refused["data"]["field"] == "returnFlightId"
        invalid = request("BOOK_FLIGHT", dict(booking, passengers=[dict(passenger, dob="2001-02-29")]))
        assert invalid["code"] == "E_VALIDATION"
        errors = request("BOOK_FLIGHT", dict(booking, outboundFlightId="UNKNOWN", seatClass="BUSINESS"))
        assert [(leg["legType"], leg["reason"]) for leg in errors["data"]["unavailableLegs"]] == [
            ("OUTBOUND", "Unknown flight ID")]
        group = [dict(passenger, idNumber=str(i)) for i in range(5)]
        errors = request("BOOK_FLIGHT", dict(booking, seatClass="BUSINESS", passengers=group))
        first = errors["data"]["unavailableLegs"][0]
        assert (first["reason"], first["requested"], first["seatsLeft"]) == ("Too few seats", 5, 4)
        funds = request("BOOK_FLIGHT", dict(booking, passengers=group[:4]))
        assert funds["code"] == "E_INSUFFICIENT_BALANCE"
        assert funds["data"] == dict(required=6600000, balance=5000000, shortfall=1600000)
        request_id = uuid4().hex
        bought = request("BOOK_FLIGHT", booking, request_id)
        assert bought["code"] == "OK" and bought["data"]["balanceAfter"] == 3350000
        assert [leg["flightId"] for leg in bought["data"]["legs"]] == [am]
        code = bought["data"]["ticketCode"]
        assert re.fullmatch(r"T-[0-9a-f]{16}", code)
        assert set(bought["data"]) == {"ticketCode", "status", "paid", "balanceAfter", "legs", "lines"}
        assert request("LIST_TICKETS", {})["data"]["tickets"][0]["ticketCode"] == code
        assert request("GET_TICKET", dict(ticketCode=code))["data"]["ticketCode"] == code
        ticket = request("PRINT_TICKET", dict(ticketCode=bought["data"]["ticketCode"]))
        assert ticket["data"]["lines"] == bought["data"]["lines"]
        assert request("BOOK_FLIGHT", booking, request_id)["data"] == bought["data"]
    with server(build, directory, port):
        reopened = subprocess.run([build / "flight_client", "127.0.0.1", str(port)], cwd=directory,
                                  input="login\nwire_user\na\ntickets\nticket\n1\n0\n", capture_output=True, text=True, timeout=30)
        assert reopened.returncode == 0, reopened.stderr
        code = bought["data"]["ticketCode"]
        assert "Ticket status:" not in reopened.stdout
        assert f"Ticket code: {code} | Status: TICKETED" in reopened.stdout
        assert "1. " + code in reopened.stdout and '"ticketCode": "' + code + '"' in reopened.stdout
        assert pm not in reopened.stdout and "Demo Traveler" in reopened.stdout
        empty = subprocess.run([build / "flight_client", "127.0.0.1", str(port)], cwd=directory,
                               input="register\nempty_user\na\ne@example.invalid\n4\n0\n",
                               capture_output=True, text=True, timeout=30)
        assert empty.returncode == 0 and "This account has no saved tickets." in empty.stdout
        assert code not in empty.stdout
        with closing(sqlite3.connect(directory / "test.db")) as db:
            for flight, seats in ((am, 31), (pm, 31), (back, 32)):
                assert db.execute("SELECT seats FROM inventory WHERE flight=? AND class='ECONOMY'", (flight,)).fetchone() == (seats,)
            assert db.execute("SELECT count(*) FROM tickets").fetchone() == (2,)
            assert db.execute("SELECT count(*) FROM mail_jobs").fetchone() == (2,)
            assert db.execute("SELECT balance FROM users WHERE username='wire_user'").fetchone() == (3350000,)
    with server(build, directory, port) as request:
        assert request("LOGIN", dict(username="wire_user", password="a"))["code"] == "OK"
        changed = request("CHANGE_TICKET", dict(ticketCode=code, legType="OUTBOUND", newFlightId=pm))
        assert changed["code"] == "OK" and changed["data"]["ticketCode"] == code
        assert changed["data"]["balanceAfter"] == 3750000
        cancelled = request("CANCEL_TICKET", dict(ticketCode=code))
        assert cancelled["code"] == "OK" and cancelled["data"]["ticketCode"] == code
        assert cancelled["data"]["balanceAfter"] == 5000000
        assert request("GET_TICKET", dict(ticketCode=code))["data"]["status"] == "CANCELLED"
        with closing(sqlite3.connect(directory / "test.db")) as db:
            assert db.execute("SELECT status FROM mail_jobs WHERE ticket_code=?", (code,)).fetchone() == ("CANCELLED",)
            assert db.execute("PRAGMA foreign_key_check").fetchall() == []
    print(f"Passed: {fixed} fixed-window flights, airport coverage, response separators, Esc, DOB, purchase, "
          "availability errors, funds, replay, on-screen tickets, one-way inventory and restart.")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as workspace:
        check(Path(sys.argv[1]).resolve(), Path(workspace))
