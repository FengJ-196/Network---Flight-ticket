"""Run with: python code/tests/migrations.py code/build/shared-demo"""

from contextlib import closing
from hashlib import sha256
import os
import json
from pathlib import Path
import socket
import sqlite3
import subprocess
import sys
import tempfile

from demo import server


def check(build, root):
    with socket.socket() as allocator:
        allocator.bind(("127.0.0.1", 0))
        port = allocator.getsockname()[1]
    scripts = sorted((Path(__file__).resolve().parents[1] / "db/migrations").glob("*.sql"))
    expected = [(i, sql.name, sha256(sql.read_text(encoding="utf-8").encode()).hexdigest())
                for i, sql in enumerate(scripts, 1)]
    for name in ("first", "second"):
        work = root / name
        work.mkdir()
        with server(build, work, port), closing(sqlite3.connect(work / "test.db")) as db:
            assert db.execute("SELECT * FROM schema_migrations ORDER BY version").fetchall() == expected
            assert db.execute("SELECT count(*) FROM flights").fetchone() == (14552,)
            assert db.execute("SELECT count(*) FROM inventory").fetchone() == (15016,)
            assert db.execute("PRAGMA foreign_key_check").fetchall() == []
    first = root / "first/test.db"
    with closing(sqlite3.connect(first)) as db:
        db.execute("ATTACH DATABASE ? AS other", (str(root / "second/test.db"),))
        for table in ("flights", "inventory", "demo_days"):
            for left, right in (("main", "other"), ("other", "main")):
                assert not db.execute(f"SELECT * FROM {left}.{table} EXCEPT SELECT * FROM {right}.{table}").fetchone()
        db.execute("UPDATE schema_migrations SET checksum='edited' WHERE version=2")
        db.commit()
    def failed_start(work, message):
        failed = subprocess.run([build / "flight_server", "127.0.0.1", str(port), "test.db"],
                                cwd=work, capture_output=True, text=True, timeout=15)
        assert failed.returncode != 0 and message in failed.stderr, failed.stderr
    failed_start(first.parent, "history differs at V002")

    # Exercise a pre-migration schema and a failure in the final pending script.
    work = root / "legacy"
    work.mkdir()
    old_code = "BK-0000000000000001"
    old_email_code = "ET-000000000000000000000001"
    code = "T-0000000000000001"
    with closing(sqlite3.connect(work / "test.db")) as db:
        db.executescript(scripts[0].read_text())
        db.executescript(scripts[1].read_text())
        db.execute("INSERT INTO users VALUES(1,'historical','a@example.invalid','salt','hash','USER',1000)")
        db.execute("INSERT INTO bookings VALUES(?,1,'ECONOMY','[]',1,?,'TICKETED',1850000)", (old_code, old_email_code))
        db.execute("INSERT INTO legs SELECT ?,0,id,depart FROM flights WHERE id='F1001'", (old_code,))
        db.execute("INSERT INTO mail_jobs(booking,recipient,ticket) VALUES(?,'a@example.invalid',?)", (old_code, old_email_code))
        db.execute("INSERT INTO notifications(user,date,payload) VALUES(1,0,?)", (json.dumps({"bookingCode":old_code}),))
        reply = dict(bookingCode=old_code, eTicketCode=old_email_code, paid=1850000, lines=["FLIGHT E-TICKET", old_code])
        db.execute("INSERT INTO receipts VALUES(1,'buy','BOOK_FLIGHT',?,?)",
                   (json.dumps({"seatClass":"ECONOMY"}), json.dumps(reply)))
        db.execute("INSERT INTO receipts VALUES(1,'edit','CHANGE_BOOKING',?,?)",
                   (json.dumps({"bookingCode":old_code,"legType":"OUTBOUND","newFlightId":"F1002"}), json.dumps({"bookingCode":old_code})))
        db.execute("UPDATE inventory SET seats=37 WHERE flight='F1001' AND class='ECONOMY'")
        db.execute("CREATE TRIGGER fail_seed BEFORE INSERT ON flights WHEN NEW.airline='Demo Air' "
                   "BEGIN SELECT RAISE(ABORT, 'test rollback'); END")
        db.commit()
    failed_start(work, "test rollback")
    with closing(sqlite3.connect(work / "test.db")) as db:
        assert db.execute("SELECT count(*) FROM flights").fetchone() == (180,)
        assert not db.execute("SELECT 1 FROM sqlite_master WHERE name='schema_migrations'").fetchone()
        db.execute("DROP TRIGGER fail_seed")
        db.commit()
    with server(build, work, port), closing(sqlite3.connect(work / "test.db")) as db:
        assert db.execute("SELECT code,paid FROM tickets").fetchall() == [(code,1850000)]
        assert db.execute("SELECT ticket_code FROM legs").fetchall() == [(code,)]
        assert db.execute("SELECT ticket_code,status FROM mail_jobs").fetchall() == [(code,"QUEUED")]
        assert json.loads(db.execute("SELECT payload FROM notifications").fetchone()[0]) == {"ticketCode":code}
        old_reply = json.loads(db.execute("SELECT reply FROM receipts WHERE id='buy'").fetchone()[0])
        assert old_reply == dict(ticketCode=code, paid=1850000, lines=["FLIGHT TICKET", "Ticket code: " + code + " | ECONOMY"])
        op, payload = db.execute("SELECT type,request FROM receipts WHERE id='edit'").fetchone()
        assert op == "CHANGE_TICKET" and payload == json.dumps(dict(legType="OUTBOUND",newFlightId="F1002",ticketCode=code),separators=(",",":"))
        assert not db.execute("SELECT 1 FROM sqlite_master WHERE name='bookings'").fetchone()
        assert db.execute("PRAGMA foreign_key_check").fetchall() == []
        assert db.execute("SELECT seats FROM inventory WHERE flight='F1001' AND class='ECONOMY'").fetchone() == (37,)
        assert db.execute("SELECT count(*) FROM flights").fetchone() == (14552,)
        assert db.execute("SELECT * FROM schema_migrations ORDER BY version").fetchall() == expected
    print("Passed matching fresh installations, checksums, rollback, legacy upgrade and retry.")


if __name__ == "__main__":
    os.environ.pop("FLIGHT_ADMIN_PASSWORD", None)
    with tempfile.TemporaryDirectory() as directory:
        check(Path(sys.argv[1]).resolve(), Path(directory))
