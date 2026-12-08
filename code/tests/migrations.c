#include "test.h"
#include "sha256.h"
#include <dirent.h>

static void initialize(const char *path, const char *error)
{
    const char *args[] = {server_path, "--init-db", path, NULL};
    int status = finish(launch(args, NULL, "init.out", "init.err"), 15000);
    if (!error) CHECK(!status);
    else {
        Buffer log = read_text("init.err");
        CHECK(status && strstr(log.text, error));
        buffer_free(&log);
    }
}

static void history(void)
{
    char directory[PATH_CAP];
    format(directory, sizeof(directory), "%s/db/migrations", source_dir);
    DIR *dir = opendir(directory);
    CHECK(dir);
    int count = 0;
    struct dirent *e;
    while ((e = readdir(dir))) {
        unsigned version;
        if (sscanf(e->d_name, "V%3u__", &version) != 1) continue;
        char path[PATH_CAP], query[768], expected[384];
        format(path, sizeof(path), "%s/%s", directory, e->d_name);
        Buffer file = read_text(path);
        size_t n = 0;
        for (size_t i = 0; i < file.length; ++i)
            if (!(file.text[i] == '\r' && file.text[i+1] == '\n')) file.text[n++] = file.text[i];
        unsigned char digest[32];
        char hex[65];
        CHECK(sha256_bytes(file.text, n, digest));
        for (size_t i = 0; i < sizeof(digest); ++i) sprintf(hex + i*2, "%02x", digest[i]);
        format(expected, sizeof(expected), "%s:%s", e->d_name, hex);
        format(query, sizeof(query), "SELECT name||':'||checksum FROM schema_migrations WHERE version=%u", version);
        expect_sql(query, expected);
        buffer_free(&file);
        ++count;
    }
    closedir(dir);
    char number[32];
    format(number, sizeof(number), "%d", count);
    expect_sql("SELECT count(*) FROM schema_migrations", number);
}

void run_migrations(void)
{
    const char *names[] = {"first.db", "second.db"};
    for (size_t i = 0; i < 2; ++i) {
        initialize(names[i], NULL);
        db_open(names[i]);
        history();
        expect_sql("SELECT count(*) FROM flights", "14552");
        expect_sql("SELECT count(*) FROM inventory", "15016");
        expect_sql("PRAGMA foreign_key_check", NULL);
        db_close();
    }
    db_open(names[0]);
    sql("ATTACH 'second.db' AS other");
    const char *tables[] = {"flights", "inventory", "demo_days"};
    for (size_t i = 0; i < 3; ++i) {
        char query[256];
        format(query, sizeof(query), "SELECT * FROM main.%s EXCEPT SELECT * FROM other.%s", tables[i], tables[i]);
        expect_sql(query, NULL);
        format(query, sizeof(query), "SELECT * FROM other.%s EXCEPT SELECT * FROM main.%s", tables[i], tables[i]);
        expect_sql(query, NULL);
    }
    sql("UPDATE schema_migrations SET checksum='edited' WHERE version=2");
    db_close();
    initialize(names[0], "history differs at V002");

    db_open("legacy.db");
    const char *scripts[] = {"V001__schema.sql", "V002__hanoi_saigon_flights.sql"};
    for (size_t i = 0; i < 2; ++i) {
        char path[PATH_CAP];
        format(path, sizeof(path), "%s/db/migrations/%s", source_dir, scripts[i]);
        Buffer text = read_text(path);
        sql(text.text);
        buffer_free(&text);
    }
    sql("INSERT INTO users VALUES(1,'historical','a@example.invalid','salt','hash','USER',1000);"
        "INSERT INTO bookings VALUES('BK-0000000000000001',1,'ECONOMY','[]',1,'ET-000000000000000000000001','TICKETED',1850000);"
        "INSERT INTO legs SELECT 'BK-0000000000000001',0,id,depart FROM flights WHERE id='F1001';"
        "INSERT INTO mail_jobs(booking,recipient,ticket) VALUES('BK-0000000000000001','a@example.invalid','ET-000000000000000000000001');"
        "INSERT INTO notifications(user,date,payload) VALUES(1,0,'{\"bookingCode\":\"BK-0000000000000001\"}');"
        "INSERT INTO receipts VALUES(1,'buy','BOOK_FLIGHT','{\"seatClass\":\"ECONOMY\"}',"
        "'{\"bookingCode\":\"BK-0000000000000001\",\"eTicketCode\":\"ET-000000000000000000000001\",\"paid\":1850000,\"lines\":[\"FLIGHT E-TICKET\",\"old\"]}');"
        "INSERT INTO receipts VALUES(1,'edit','CHANGE_BOOKING','{\"bookingCode\":\"BK-0000000000000001\",\"legType\":\"OUTBOUND\",\"newFlightId\":\"F1002\"}',"
        "'{\"bookingCode\":\"BK-0000000000000001\"}');"
        "UPDATE inventory SET seats=37 WHERE flight='F1001' AND class='ECONOMY';"
        "CREATE TRIGGER fail_seed BEFORE INSERT ON flights WHEN NEW.airline='Demo Air' BEGIN SELECT RAISE(ABORT,'test rollback'); END;");
    db_close();
    initialize("legacy.db", "test rollback");
    db_open("legacy.db");
    expect_sql("SELECT count(*) FROM flights","180");
    expect_sql("SELECT 1 FROM sqlite_master WHERE name='schema_migrations'", NULL);
    sql("DROP TRIGGER fail_seed");
    db_close();
    initialize("legacy.db", NULL);
    db_open("legacy.db");
    history();
    expect_sql("SELECT code||':'||paid FROM tickets","T-0000000000000001:1850000");
    expect_sql("SELECT ticket_code FROM legs","T-0000000000000001");
    expect_sql("SELECT ticket_code||':'||status FROM mail_jobs","T-0000000000000001:QUEUED");
    expect_sql("SELECT payload FROM notifications","{\"ticketCode\":\"T-0000000000000001\"}");
    expect_sql("SELECT reply FROM receipts WHERE id='buy'",
               "{\"paid\":1850000,\"lines\":[\"FLIGHT TICKET\",\"Ticket code: T-0000000000000001 | ECONOMY\"],\"ticketCode\":\"T-0000000000000001\"}");
    expect_sql("SELECT type||':'||request FROM receipts WHERE id='edit'",
               "CHANGE_TICKET:{\"legType\":\"OUTBOUND\",\"newFlightId\":\"F1002\",\"ticketCode\":\"T-0000000000000001\"}");
    expect_sql("SELECT 1 FROM sqlite_master WHERE name='bookings'", NULL);
    expect_sql("SELECT seats FROM inventory WHERE flight='F1001' AND class='ECONOMY'","37");
    expect_sql("SELECT count(*) FROM flights","14552");
    expect_sql("PRAGMA foreign_key_check",NULL);
    db_close();
    puts("Passed migration history, matching installations, rollback and legacy upgrade.");
}
