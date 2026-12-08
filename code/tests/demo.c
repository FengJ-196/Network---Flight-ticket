#include "test.h"
#include "timeutil.h"
#include "demo.h"
#include <dirent.h>

static Socket peer;
static LineReader reader;
static Json reply;
static char session[128];
static unsigned sequence;
static void connect_session(void)
{
    start_server();
    peer = net_connect("127.0.0.1", port);
    CHECK(peer != BAD_SOCKET);
    session[0] = 0;
}
static void disconnect(void)
{
    json_free(&reply);
    reply = (Json){0};
    net_close(peer);
    buffer_free(&reader.line);
    reader = (LineReader){0};
    stop_server();
}
static int request(const char *type, const char *id, const char *expected, const char *fmt, ...)
{
    char body[8192], generated[32], date[TIMESTAMP_SIZE];
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(body, sizeof(body), fmt, args);
    va_end(args);
    CHECK(n >= 0 && (size_t)n < sizeof(body));
    format(generated, sizeof(generated), "request-%u", ++sequence);
    time_format(time_now(), date);
    Buffer frame = {0};
    buffer_format(&frame, "{\"type\":\"%s\",\"id\":\"%s\",\"sessionId\":", type, id ? id : generated);
    if (session[0]) buffer_string(&frame, session);
    else buffer_add(&frame, "null");
    buffer_format(&frame, ",\"date\":\"%s\",\"data\":%s}\n", date, body);
    CHECK(!frame.failed && net_send(peer, frame.text, frame.length));
    buffer_free(&frame);
    json_free(&reply);
    net_line_clear(&reader);
    CHECK(net_line(peer, &reader, 5000) == LINE_READY);
    CHECK(json_parse(&reply, reader.line.text, reader.line.length));
    const char *code = json_text_field(&reply, 0, "code"), *sid = json_text_field(&reply, 0, "sessionId");
    if (sid) format(session, sizeof(session), "%s", sid);
    if (!code || strcmp(code, expected)) fail(__FILE__, __LINE__, reader.line.text);
    return json_get(&reply, 0, "data");
}
static void text_is(int obj, const char *key, const char *s)
{
    const char *actual = json_text_field(&reply, obj, key);
    CHECK(actual && !strcmp(actual, s));
}
static void number_is(int obj, const char *key, long long expected)
{
    long long n;
    CHECK(json_integer(&reply, json_get(&reply, obj, key), &n) && n == expected);
}
static Buffer canonical(int token)
{
    Buffer result = {0};
    buffer_token(&result, &reply, token);
    CHECK(!result.failed);
    return result;
}
static Buffer client(const char *input)
{
    write_text("client.in", input);
    const char *args[] = {client_path, "127.0.0.1", port, NULL};
    CHECK(finish(launch(args, "client.in", "client.out", "client.err"), 30000) == 0);
    return read_text("client.out");
}
static unsigned occurrences(const char *haystack, const char *needle)
{
    unsigned n = 0;
    while ((haystack = strstr(haystack, needle))) { ++n; haystack += strlen(needle); }
    return n;
}
static void timetable(char date[11])
{
    char stamp[TIMESTAMP_SIZE];
    time_format(time_now() + DAY_SECONDS, stamp);
    stamp[10] = 0;
    strcpy(date, strcmp(stamp, "2027-01-15") > 0 ? stamp : "2027-01-15");
    expect_sql("SELECT count(DISTINCT origin) FROM flights WHERE id LIKE '%-2027-01-15'", "23");
    expect_sql("SELECT count(*) FROM flights WHERE airline='Demo Air' AND substr(id,-10) BETWEEN '2027-01-01' AND '2027-02-28'", "9912");
    if (strcmp(date, "2027-02-28") <= 0) return;
    long long current, base;
    CHECK(time_date(date, &current) && time_date("2027-01-15", &base));
    const char *routes[] = {"HAN-SGN-AM","HAN-SGN-PM","SGN-HAN-PM"};
    for (size_t i = 0; i < 3; ++i) {
        long long delta = (current-base)*DAY_SECONDS;
        sqlf("INSERT INTO flights SELECT '%s-%s',number,airline,origin,destination,depart+(%lld),arrive+(%lld),status "
             "FROM flights WHERE id='%s-2027-01-15';"
             "INSERT INTO inventory SELECT '%s-%s',class,price,seats,capacity FROM inventory WHERE flight='%s-2027-01-15'",
             routes[i], date, delta, delta, routes[i], routes[i], date, routes[i]);
    }
}
#define PERSON "{\"fullName\":\"Demo Traveler\",\"dob\":\"2000-02-29\",\"idNumber\":\"DEMO\"}"
void run_demo(void)
{
    connect_session();
    db_open("test.db");
    char date[11], am[64], pm[64], back[64], input[2048];
    timetable(date);
    format(am,sizeof(am),"HAN-SGN-AM-%s",date);
    format(pm,sizeof(pm),"HAN-SGN-PM-%s",date);
    format(back,sizeof(back),"SGN-HAN-PM-%s",date);
    format(input,sizeof(input),"search\n\x1b\nsearch\nDAD\n\x1b\nHAN\nSGN\n%s\n0\n1001\n\n"
        "search\nHAN\nSGN\n%s\n1\n\nregister\nunused\n\x1b\nterminal_user\na\nt@example.invalid\nbook\n%s\n\n1\n"
        "Wrong name\n\x1b\nDemo Traveler\n123123213\n2001-02-29\n2099-01-01\n2000-02-29\nDEMO1\nprint\n1\n0\n", date, date, pm);
    Buffer out = client(input), errors = read_text("client.err");
    CHECK(strstr(errors.text, "Enter a positive whole number."));
    buffer_free(&errors);
    const char *labels[] = {"No matching flights.", "\n------------------\nServer response\n",
        "Remaining balance: 3750000 VND\n------------------\n", "+----------------------------------+\n| Flight Ticket | Guest menu",
        "+----------------------------------+\n| Flight Ticket | Customer menu", "Book a ticket", "My tickets", "View ticket details",
        "Change ticket", "Cancel ticket", "Print ticket"};
    for (size_t i = 0; i < sizeof(labels)/sizeof(*labels); ++i) CHECK(strstr(out.text, labels[i]));
    CHECK(occurrences(out.text,"Enter a real date") == 3 && occurrences(out.text,"FLIGHT TICKET") == 2);
    CHECK(occurrences(out.text,"Passenger: Demo Traveler") == 2 && occurrences(out.text,"Total paid: 1250000 VND") == 2);
    CHECK(!strstr(out.text,"Compare flights") && !strstr(out.text,"Return flight ID") && !strstr(out.text,"Return date"));
    buffer_free(&out);
    DIR *dir = opendir(".");
    CHECK(dir);
    struct dirent *e;
    while ((e = readdir(dir))) {
        size_t n = strlen(e->d_name);
        CHECK(n < 4 || strcmp(e->d_name + n - 4, ".txt"));
    }
    closedir(dir);
    expect_sql("SELECT json_extract(passengers,'$[0].fullName') FROM tickets","Demo Traveler");
    request("REGISTER",NULL,"OK","{\"username\":\"wire_user\",\"password\":\"a\",\"email\":\"w@example.invalid\"}");
    const char *search = "{\"origin\":\"HAN\",\"destination\":\"SGN\",\"departDate\":\"%s\",\"passengers\":%s%s}";
    int data = request("SEARCH_FLIGHTS",NULL,"OK",search,date,"1","");
    CHECK(json_get(&reply, data, "inbound") == JSON_NONE);
    const char *invalid[] = {"0","-1","1.5"};
    for (int i = 0; i < 3; ++i)
        text_is(request("SEARCH_FLIGHTS",NULL,"E_VALIDATION",search,date,invalid[i],""),"field","passengers");
    data = request("SEARCH_FLIGHTS",NULL,"OK",search,date,"4",",\"seatClass\":\"BUSINESS\"");
    int leg = json_first(&reply, json_get(&reply,data,"outbound"));
    text_is(leg,"flightId",am);
    CHECK(json_next(&reply, leg) == JSON_NONE);
    const char *large[] = {"5","1001","4294967297"};
    for (int i = 0; i < 3; ++i) {
        data = request("SEARCH_FLIGHTS",NULL,"OK",search,date,large[i],",\"seatClass\":\"BUSINESS\"");
        CHECK(json_first(&reply,json_get(&reply,data,"outbound")) == JSON_NONE);
    }
    request("SEARCH_FLIGHTS",NULL,"E_VALIDATION","{\"origin\":\"HAN\",\"destination\":\"SGN\",\"departDate\":\"%s\",\"returnDate\":\"%s\",\"passengers\":1}",date,date);
    const char *booking = "{\"outboundFlightId\":\"%s\",\"seatClass\":\"%s\",\"passengers\":[%s]%s}";
    char extra[128];
    format(extra,sizeof(extra),",\"returnFlightId\":\"%s\"",back);
    text_is(request("BOOK_FLIGHT",NULL,"E_VALIDATION",booking,am,"ECONOMY",PERSON,extra),"field","returnFlightId");
    request("BOOK_FLIGHT",NULL,"E_VALIDATION",booking,am,"ECONOMY","{\"fullName\":\"Demo Traveler\",\"dob\":\"2001-02-29\",\"idNumber\":\"DEMO\"}","");
    data = request("BOOK_FLIGHT",NULL,"E_NOT_FOUND",booking,"UNKNOWN","BUSINESS",PERSON,"");
    leg = json_first(&reply,json_get(&reply,data,"unavailableLegs"));
    text_is(leg,"legType","OUTBOUND"); text_is(leg,"reason","Unknown flight ID");
    CHECK(json_next(&reply,leg) == JSON_NONE);
    Buffer group = {0};
    for (int i = 0; i < 5; ++i) {
        buffer_format(&group,"%s{\"fullName\":\"Demo Traveler\",\"dob\":\"2000-02-29\",\"idNumber\":\"%d\"}",i ? "," : "",i);
        if (i == 3) {
            data = request("BOOK_FLIGHT",NULL,"E_INSUFFICIENT_BALANCE",booking,am,"ECONOMY",group.text,"");
            number_is(data,"required",6600000); number_is(data,"balance",5000000); number_is(data,"shortfall",1600000);
        }
    }
    data = request("BOOK_FLIGHT",NULL,"E_SEATS_UNAVAILABLE",booking,am,"BUSINESS",group.text,"");
    leg = json_first(&reply,json_get(&reply,data,"unavailableLegs"));
    text_is(leg,"reason","Too few seats"); number_is(leg,"requested",5); number_is(leg,"seatsLeft",4);
    buffer_free(&group);
    data = request("BOOK_FLIGHT","repeat-id","OK",booking,am,"ECONOMY",PERSON,"");
    number_is(data,"balanceAfter",3350000);
    leg = json_first(&reply,json_get(&reply,data,"legs"));
    text_is(leg,"flightId",am); CHECK(json_next(&reply,leg) == JSON_NONE);
    const char *ticket = json_text_field(&reply,data,"ticketCode");
    CHECK(ticket && strlen(ticket) == 18 && !strncmp(ticket,"T-",2) && strspn(ticket+2,"0123456789abcdef") == 16);
    char code[19]; strcpy(code,ticket);
    const char *keys[] = {"ticketCode","status","paid","balanceAfter","legs","lines"};
    for (size_t i = 0; i < 6; ++i) CHECK(json_get(&reply,data,keys[i]) != JSON_NONE);
    int fields = 0;
    for (int i = json_first(&reply,data); i != JSON_NONE; i = json_next(&reply,i)) ++fields;
    CHECK(fields == 6);
    Buffer bought = canonical(data), lines = canonical(json_get(&reply,data,"lines"));
    data = request("LIST_TICKETS",NULL,"OK","{}");
    text_is(json_first(&reply,json_get(&reply,data,"tickets")),"ticketCode",code);
    const char *by_code = "{\"ticketCode\":\"%s\"}";
    text_is(request("GET_TICKET",NULL,"OK",by_code,code),"ticketCode",code);
    data = request("PRINT_TICKET",NULL,"OK",by_code,code);
    Buffer printed = canonical(json_get(&reply,data,"lines"));
    CHECK(!strcmp(printed.text, lines.text));
    data = request("BOOK_FLIGHT","repeat-id","OK",booking,am,"ECONOMY",PERSON,"");
    Buffer replay = canonical(data);
    CHECK(!strcmp(replay.text,bought.text));
    buffer_free(&bought); buffer_free(&lines); buffer_free(&printed); buffer_free(&replay);
    db_close();
    disconnect();
    connect_session();
    out = client("login\nwire_user\na\ntickets\nticket\n1\n0\n");
    char match[128];
    format(match,sizeof(match),"Ticket code: %s | Status: TICKETED",code); CHECK(strstr(out.text,match));
    format(match,sizeof(match),"1. %s",code); CHECK(strstr(out.text,match));
    format(match,sizeof(match),"\"ticketCode\": \"%s\"",code); CHECK(strstr(out.text,match));
    CHECK(!strstr(out.text,"Ticket status:") && !strstr(out.text,pm) && strstr(out.text,"Demo Traveler"));
    buffer_free(&out);
    out = client("register\nempty_user\na\ne@example.invalid\n4\n0\n");
    CHECK(strstr(out.text,"This account has no saved tickets.") && !strstr(out.text,code));
    buffer_free(&out);
    db_open("test.db");
    const char *ids[] = {am,pm,back};
    for (int i = 0; i < 3; ++i) {
        char query[256]; format(query,sizeof(query),"SELECT seats FROM inventory WHERE flight='%s' AND class='ECONOMY'",ids[i]);
        expect_sql(query,i == 2 ? "32" : "31");
    }
    expect_sql("SELECT count(*) FROM tickets","2");
    expect_sql("SELECT count(*) FROM mail_jobs","2");
    expect_sql("SELECT balance FROM users WHERE username='wire_user'","3350000");
    db_close();
    disconnect();
    connect_session();
    request("LOGIN",NULL,"OK","{\"username\":\"wire_user\",\"password\":\"a\"}");
    data = request("CHANGE_TICKET",NULL,"OK","{\"ticketCode\":\"%s\",\"legType\":\"OUTBOUND\",\"newFlightId\":\"%s\"}",code,pm);
    text_is(data,"ticketCode",code); number_is(data,"balanceAfter",3750000);
    data = request("CANCEL_TICKET",NULL,"OK",by_code,code);
    text_is(data,"ticketCode",code); number_is(data,"balanceAfter",5000000);
    text_is(request("GET_TICKET",NULL,"OK",by_code,code),"status","CANCELLED");
    db_open("test.db");
    char query[256]; format(query,sizeof(query),"SELECT status FROM mail_jobs WHERE ticket_code='%s'",code);
    expect_sql(query,"CANCELLED"); expect_sql("PRAGMA foreign_key_check",NULL);
    db_close();
    disconnect();
    Buffer log = read_text("flight.log"), console = read_text("server.out");
    format(match, sizeof(match), "-> <server> 127.0.0.1:%s type=LOGIN ", port);
    CHECK(strstr(log.text, match) && strstr(console.text, match));
    CHECK(strstr(log.text, " type=LOGIN_RESP ") && strstr(console.text, " type=LOGIN_RESP "));
    CHECK(!strstr(log.text, " TX type=") && !strstr(console.text, " TX type="));
    CHECK(session[0]);
    format(match, sizeof(match), "\"sessionId\":\"%s\"", session);
    CHECK(strstr(log.text, match) && strstr(log.text, "\"password\":\"a\""));
    format(match, sizeof(match), "\"sessionId\": \"%s\"", session);
    CHECK(strstr(console.text, match) && strstr(console.text, "\"password\": \"a\""));
    buffer_free(&log);
    buffer_free(&console);
    puts("Passed terminal, protocol, booking, inventory, replay, restart and cancellation.");
}
