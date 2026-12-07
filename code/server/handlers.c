#include "handlers.h"
#include "protocol.h"
#include "crypto.h"
#include "timeutil.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PASSENGER_LIMIT 9
#define INITIAL_BALANCE 5000000
#define CANCELLATION_WINDOW (2 * 3600)

typedef struct {
    Store *store;
    const Json *doc;
    int data;
    Session *session;
    Reply *reply;
    long long now;
} Request;

typedef struct {
    char id[ID_SIZE], number[16], airline[64], origin[4], destination[4], status[20];
    const char *seat_class;
    int price, seats;
    long long depart, arrive;
} Flight;

typedef struct {
    char code[ID_SIZE], status[20], seat_class[20];
    int pax, legs;
    long long user, paid, accepted_depart[2];
    Flight flights[2];
} Ticket;

static const char *const class_names[] = {"ECONOMY", "PREMIUM_ECONOMY", "BUSINESS"};
static const char *const ticket_states[] = {"TICKETED", "CANCELLED", "FLIGHT_CANCELLED"};

static void fail(Request *request, const char *code, const char *message)
{
    request->reply->code = code;
    request->reply->message = message;
}

static void invalid(Request *request, const char *field)
{
    fail(request, "E_VALIDATION", "Missing or invalid field.");
    request->reply->field = field;
}

static void missing(Request *request)
{
    fail(request, "E_NOT_FOUND", "Flight or ticket not found.");
}

static void insufficient(Request *request, long long required, long long balance)
{
    fail(request, "E_INSUFFICIENT_BALANCE", "Account balance is below the required fare.");
    buffer_format(&request->reply->data, "{\"required\":%lld,\"balance\":%lld,\"shortfall\":%lld}",
                  required, balance, required - balance);
}

static const char *text_field(Request *request, const char *name, size_t max, bool optional)
{
    int token = json_get(request->doc, request->data, name);
    if (token == JSON_NONE && optional) return NULL;
    const char *value = json_text(request->doc, token);
    if (!protocol_text(value, 1, max)) {
        invalid(request, name);
        return NULL;
    }
    return value;
}

static bool integer_field(Request *request, const char *name, int min, int max, int *value)
{
    long long number;
    if (!json_integer(request->doc, json_get(request->doc, request->data, name), &number) ||
        number < min || number > max) {
        invalid(request, name);
        return false;
    }
    *value = (int)number;
    return true;
}

static const char *seat_class(Request *request, bool optional)
{
    const char *value = text_field(request, "seatClass", 19, optional);
    if (!value) return optional && !request->reply->message ? class_names[0] : NULL;
    for (size_t i = 0; i < sizeof(class_names) / sizeof(class_names[0]); ++i) {
        if (strcmp(value, class_names[i]) == 0) return class_names[i];
    }
    invalid(request, "seatClass");
    return NULL;
}

static void time_member(Buffer *out, const char *name, long long epoch)
{
    char timestamp[TIMESTAMP_SIZE];
    time_format(epoch, timestamp);
    buffer_string_member(out, name, timestamp);
}

static void flight_json(Buffer *out, const Flight *flight, bool comparison, const char *leg)
{
    buffer_add(out, "{");
    if (leg) buffer_string_member(out, "legType", leg);
    buffer_string_member(out, "flightId", flight->id);
    buffer_string_member(out, "airline", flight->airline);
    time_member(out, "departAt", flight->depart);
    time_member(out, "arriveAt", flight->arrive);
    buffer_format(out, ",\"durationMin\":%lld,\"price\":%d", (flight->arrive - flight->depart) / 60,
                  flight->price);
    if (!comparison) {
        buffer_string_member(out, "flightNo", flight->number);
        buffer_string_member(out, "origin", flight->origin);
        buffer_string_member(out, "destination", flight->destination);
        buffer_string_member(out, "seatClass", flight->seat_class);
        buffer_format(out, ",\"seatsLeft\":%d", flight->seats);
        buffer_string_member(out, "status", flight->status);
    }
    buffer_add(out, "}");
}

#define FLIGHT_COLUMNS "f.id,f.number,f.airline,f.origin,f.destination,f.depart,f.arrive,f.status,i.price,i.seats"
#define FLIGHT_JOIN " flights f JOIN inventory i ON i.flight=f.id "

static Flight flight_row(Statement *row, const char *class_name, long long now)
{
    Flight flight = {.seat_class = class_name};
    snprintf(flight.id, sizeof(flight.id), "%s", store_text(row, 0));
    snprintf(flight.number, sizeof(flight.number), "%s", store_text(row, 1));
    snprintf(flight.airline, sizeof(flight.airline), "%s", store_text(row, 2));
    snprintf(flight.origin, sizeof(flight.origin), "%s", store_text(row, 3));
    snprintf(flight.destination, sizeof(flight.destination), "%s", store_text(row, 4));
    flight.depart = store_int(row, 5);
    flight.arrive = store_int(row, 6);
    const char *status = store_text(row, 7);
    if (flight.depart <= now && strcmp(status, "CANCELLED") != 0) status = "DEPARTED";
    snprintf(flight.status, sizeof(flight.status), "%s", status);
    flight.price = (int)store_int(row, 8);
    flight.seats = (int)store_int(row, 9);
    return flight;
}

static bool flight_find(Request *request, const char *id, const char *class_name, Flight *flight)
{
    Store *store = request->store;
    Statement *row = store_query(store, "SELECT " FLIGHT_COLUMNS " FROM " FLIGHT_JOIN
                                 "WHERE f.id=? AND i.class=?", "ss", id, class_name);
    bool found = store_row(store, row);
    if (found) *flight = flight_row(row, class_name, request->now);
    store_end(store, row);
    return found;
}

static bool available_flight(Request *request, const char *id, const char *leg,
                             const char *class_name, int pax, Flight *flight)
{
    bool offered = flight_find(request, id, class_name, flight);
    bool exists = offered || flight_find(request, id, class_names[0], flight);
    const char *reason;
    int seats = 0;
    if (!exists) reason = "Unknown flight ID";
    else if (!strcmp(flight->status, "CANCELLED")) reason = "Flight cancelled";
    else if (flight->depart <= request->now) reason = "Flight departed";
    else if (!offered) reason = "Cabin not offered";
    else if (flight->seats < pax) { reason = "Too few seats"; seats = flight->seats; }
    else return true;

    fail(request, exists ? "E_SEATS_UNAVAILABLE" : "E_NOT_FOUND", "Requested flight is unavailable.");
    Buffer *out = &request->reply->data;
    buffer_add(out, "{\"unavailableLegs\":[{");
    buffer_string_member(out, "legType", leg);
    buffer_string_member(out, "flightId", id);
    buffer_string_member(out, "seatClass", class_name);
    buffer_string_member(out, "reason", reason);
    buffer_format(out, ",\"requested\":%d,\"seatsLeft\":%d}],\"seatsLeft\":%d}", pax, seats, seats);
    return false;
}

static long long scalar(Store *store, const char *sql, long long parameter)
{
    Statement *row = store_query(store, sql, "t", parameter);
    long long result = store_row(store, row) ? store_int(row, 0) : 0;
    store_end(store, row);
    return result;
}

static long long balance(Request *request, long long user)
{
    return scalar(request->store, "SELECT balance FROM users WHERE id=?", user);
}

static void adjust_balance(Request *request, long long user, long long delta)
{
    store_write(request->store, "UPDATE users SET balance=balance+? WHERE id=?", "tt", delta, user);
}

static void adjust_seats(Request *request, Flight *flight, int delta)
{
    store_write(request->store, "UPDATE inventory SET seats=seats+? WHERE flight=? AND class=?", "iss",
                delta, flight->id, flight->seat_class);
    flight->seats += delta;
}

static void start_session(Request *request, long long user, const char *username, bool admin)
{
    Session *session = request->session;
    if (!random_hex(session->token, (SESSION_SIZE - 1) / 2)) {
        fail(request, "E_INTERNAL", "Could not create a session.");
        return;
    }
    session->user = user;
    session->admin = admin;
    session->notification_cursor = scalar(request->store,
        "SELECT coalesce(max(id),0) FROM notifications WHERE user=?", user);
    Buffer *out = &request->reply->data;
    buffer_format(out, "{\"userId\":\"u-%lld\"", user);
    buffer_string_member(out, "username", username);
    buffer_string_member(out, "role", admin ? "ADMIN" : "USER");
    if (!admin) buffer_format(out, ",\"balance\":%lld", balance(request, user));
    buffer_add(out, "}");
}

static const char *password_field(Request *request)
{
    const char *value = json_text_field(request->doc, request->data, "password");
    if (password_has_text(value)) return value;
    fail(request, "E_VALIDATION", "Enter a password with at least one non-whitespace character.");
    request->reply->field = "password";
    return NULL;
}

static void register_user(Request *request)
{
    const char *username = text_field(request, "username", 32, false);
    if (!username) return;
    if (strlen(username) < 3 || strspn(username, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"
                                                  "0123456789_.-") != strlen(username)) {
        invalid(request, "username");
        return;
    }
    const char *password = password_field(request);
    if (!password) return;
    const char *email = text_field(request, "email", 254, false);
    if (!email_address(email)) {
        invalid(request, "email");
        return;
    }
    Store *store = request->store;
    Statement *row = store_query(store, "SELECT 1 FROM users WHERE username=?", "s", username);
    bool taken = store_row(store, row);
    store_end(store, row);
    if (taken || strcmp(username, "admin") == 0) {
        fail(request, "E_USERNAME_TAKEN", "Username already exists.");
        return;
    }
    char salt[2 * SALT_BYTES + 1], hash[2 * HASH_BYTES + 1];
    if (!random_hex(salt, SALT_BYTES) || !password_hash(password, salt, hash)) {
        fail(request, "E_INTERNAL", "Could not create the account.");
        return;
    }
    if (!store_write(store, "INSERT INTO users(username,email,salt,hash,role,balance)"
                           "VALUES(?,?,?,?,'USER',?)", "ssssi", username, email, salt, hash, INITIAL_BALANCE)) return;
    row = store_query(store, "SELECT id FROM users WHERE username=?", "s", username);
    long long user = store_row(store, row) ? store_int(row, 0) : 0;
    store_end(store, row);
    if (user) start_session(request, user, username, false);
    else fail(request, "E_INTERNAL", "Could not load the account.");
}

static void login(Request *request)
{
    const char *username = text_field(request, "username", 32, false);
    if (!username) return;
    const char *password = password_field(request);
    if (!password) return;
    Store *store = request->store;
    Statement *row = store_query(store, "SELECT id,salt,hash,role FROM users WHERE username=?", "s", username);
    bool found = store_row(store, row);
    long long user = found ? store_int(row, 0) : 0;
    bool admin = found && strcmp(store_text(row, 3), "ADMIN") == 0;
    const char *salt = found ? store_text(row, 1) : "00000000000000000000000000000000";
    char hash[2 * HASH_BYTES + 1];
    bool hashed = password_hash(password, salt, hash);
    bool valid = hashed && found && secure_equal(hash, store_text(row, 2), 2 * HASH_BYTES);
    store_end(store, row);
    if (!hashed) fail(request, "E_INTERNAL", "Could not verify credentials.");
    else if (!valid) fail(request, "E_BAD_CREDENTIALS", "Bad credentials.");
    else start_session(request, user, username, admin);
}

static void logout(Request *request) { request->reply->close = true; }

static bool airport(const char *text)
{
    return text && strlen(text) == 3 && strspn(text, "ABCDEFGHIJKLMNOPQRSTUVWXYZ") == 3;
}

static void search_leg(Request *request, const char *origin, const char *destination, long long day,
                       long long passengers, const char *class_name)
{
    Store *store = request->store;
    Buffer *out = &request->reply->data;
    long long start = day * DAY_SECONDS - LOCAL_OFFSET;
    Statement *row = store_query(store, "SELECT " FLIGHT_COLUMNS " FROM " FLIGHT_JOIN
        "WHERE f.origin=? AND f.destination=? AND f.depart>=? AND f.depart<? "
        "AND f.depart>? AND f.status<>'CANCELLED' AND i.class=? AND i.seats>=? ORDER BY f.depart,f.id",
        "sstttst", origin, destination, start, start + DAY_SECONDS, request->now, class_name, passengers);
    buffer_add(out, "[");
    bool first = true;
    while (store_row(store, row)) {
        if (!first) buffer_add(out, ",");
        first = false;
        Flight flight = flight_row(row, class_name, request->now);
        flight_json(out, &flight, false, NULL);
    }
    store_end(store, row);
    buffer_add(out, "]");
}

static void search(Request *request)
{
    const char *origin = text_field(request, "origin", 3, false);
    if (!airport(origin)) { invalid(request, "origin"); return; }
    const char *destination = text_field(request, "destination", 3, false);
    if (!airport(destination) || strcmp(origin, destination) == 0) {
        invalid(request, "destination"); return;
    }
    const char *date = text_field(request, "departDate", 10, false);
    long long depart_day;
    if (!time_date(date, &depart_day)) { invalid(request, "departDate"); return; }
    long long count;
    if (!json_integer(request->doc, json_get(request->doc, request->data, "passengers"), &count) || count < 1) {
        invalid(request, "passengers");
        return;
    }
    const char *class_name = seat_class(request, true);
    if (!class_name) return;
    buffer_add(&request->reply->data, "{\"outbound\":");
    search_leg(request, origin, destination, depart_day, count, class_name);
    buffer_add(&request->reply->data, "}");
}

static void compare(Request *request)
{
    const char *class_name = seat_class(request, true);
    if (!class_name) return;
    int list = json_get(request->doc, request->data, "flightIds");
    if (json_type(request->doc, list) != JSON_ARRAY) { invalid(request, "flightIds"); return; }
    const char *ids[5];
    int count = 0;
    for (int item = json_first(request->doc, list); item != JSON_NONE; item = json_next(request->doc, item)) {
        const char *id = json_text(request->doc, item);
        if (count == 5 || !protocol_text(id, 1, ID_SIZE - 1)) { invalid(request, "flightIds"); return; }
        for (int i = 0; i < count; ++i) {
            if (strcmp(ids[i], id) == 0) { invalid(request, "flightIds"); return; }
        }
        ids[count++] = id;
    }
    if (count < 2) { invalid(request, "flightIds"); return; }
    Flight flights[5];
    int cheapest = 0, fastest = 0;
    for (int i = 0; i < count; ++i) {
        if (!flight_find(request, ids[i], class_name, &flights[i])) { missing(request); return; }
        if (flights[i].price < flights[cheapest].price) cheapest = i;
        if (flights[i].arrive - flights[i].depart < flights[fastest].arrive - flights[fastest].depart) fastest = i;
    }
    Buffer *out = &request->reply->data;
    buffer_add(out, "{\"rows\":[");
    for (int i = 0; i < count; ++i) {
        if (i) buffer_add(out, ",");
        flight_json(out, &flights[i], true, NULL);
    }
    buffer_add(out, "]");
    buffer_string_member(out, "cheapestFlightId", ids[cheapest]);
    buffer_string_member(out, "fastestFlightId", ids[fastest]);
    buffer_add(out, "}");
}

static int passengers(Request *request, Buffer *output)
{
    int array = json_get(request->doc, request->data, "passengers");
    if (json_type(request->doc, array) != JSON_ARRAY) { invalid(request, "passengers"); return 0; }
    const char *identities[PASSENGER_LIMIT];
    int count = 0;
    for (int row = json_first(request->doc, array); row != JSON_NONE; row = json_next(request->doc, row)) {
        const char *name = json_text_field(request->doc, row, "fullName");
        const char *dob = json_text_field(request->doc, row, "dob");
        const char *id = json_text_field(request->doc, row, "idNumber");
        int fields = 0;
        for (int field = json_first(request->doc, row); field != JSON_NONE; field = json_next(request->doc, field))
            ++fields;
        if (count == PASSENGER_LIMIT || json_type(request->doc, row) != JSON_OBJECT || fields != 3 ||
            !protocol_text(name, 1, 100) || strspn(name, " ") == strlen(name) ||
            !protocol_text(id, 1, 32) || strspn(id, " ") == strlen(id) || !time_birth_date(dob)) {
            invalid(request, "passengers");
            return 0;
        }
        for (int i = 0; i < count; ++i) {
            if (strcmp(identities[i], id) == 0) { invalid(request, "passengers"); return 0; }
        }
        identities[count++] = id;
    }
    if (!count) invalid(request, "passengers");
    else buffer_token(output, request->doc, array);
    return count;
}

static bool round_trip(const Flight *outbound, const Flight *inbound)
{
    return strcmp(outbound->origin, inbound->destination) == 0 &&
           strcmp(outbound->destination, inbound->origin) == 0 && inbound->depart >= outbound->arrive;
}

static void ticket_legs_json(Buffer *out, const Ticket *ticket)
{
    buffer_add(out, "[");
    for (int i = 0; i < ticket->legs; ++i) {
        if (i) buffer_add(out, ",");
        flight_json(out, &ticket->flights[i], false, i == 0 ? "OUTBOUND" : "RETURN");
    }
    buffer_add(out, "]");
}

static void ticket_lines(Buffer *out, const Ticket *ticket, const Json *people, int array)
{
    char line[256];
    buffer_add(out, "[\"FLIGHT TICKET\",");
    snprintf(line, sizeof(line), "Ticket code: %s | %s", ticket->code, ticket->seat_class);
    buffer_string(out, line);
    for (int row = json_first(people, array); row != JSON_NONE; row = json_next(people, row)) {
        snprintf(line, sizeof(line), "Passenger: %s", json_text_field(people, row, "fullName"));
        buffer_add(out, ",");
        buffer_string(out, line);
    }
    for (int i = 0; i < ticket->legs; ++i) {
        const Flight *leg = &ticket->flights[i];
        char depart[TIMESTAMP_SIZE], arrive[TIMESTAMP_SIZE];
        time_format(leg->depart, depart);
        time_format(leg->arrive, arrive);
        snprintf(line, sizeof(line), "%s %s %s-%s | %s to %s", leg->airline, leg->number,
                 leg->origin, leg->destination, depart, arrive);
        buffer_add(out, ",");
        buffer_string(out, line);
    }
    snprintf(line, sizeof(line), "Total paid: %lld VND", ticket->paid);
    buffer_add(out, ",");
    buffer_string(out, line);
    buffer_add(out, "]");
}

static void book(Request *request)
{
    const char *outbound = text_field(request, "outboundFlightId", ID_SIZE - 1, false);
    if (!outbound) return;
    if (json_get(request->doc, request->data, "returnFlightId") != JSON_NONE) {
        fail(request, "E_VALIDATION", "Each ticket is for one flight. Book a separate ticket for another flight.");
        request->reply->field = "returnFlightId";
        return;
    }
    const char *class_name = seat_class(request, false);
    if (!class_name) return;
    Buffer passenger_data = {0};
    Ticket ticket = {.user = request->session->user, .legs = 1};
    snprintf(ticket.seat_class, sizeof(ticket.seat_class), "%s", class_name);
    ticket.pax = passengers(request, &passenger_data);
    if (passenger_data.failed) {
        fail(request, "E_INTERNAL", "Could not encode the passenger list.");
        goto done;
    }
    if (!ticket.pax) goto done;
    Flight *flight = &ticket.flights[0];
    if (!available_flight(request, outbound, "OUTBOUND", class_name, ticket.pax, flight)) goto done;
    ticket.paid = (long long)flight->price * ticket.pax;
    long long before = balance(request, ticket.user);
    if (before < ticket.paid) { insufficient(request, ticket.paid, before); goto done; }

    memcpy(ticket.code, "T-", 2);
    if (!random_hex(ticket.code + 2, 8)) {
        fail(request, "E_INTERNAL", "Could not issue a ticket.");
        goto done;
    }
    Store *store = request->store;
    if (!store_write(store, "INSERT INTO tickets VALUES(?,?,?,?,?,'TICKETED',?)", "stssit",
                     ticket.code, ticket.user, class_name, passenger_data.text, ticket.pax,
                     ticket.paid)) goto done;
    adjust_balance(request, ticket.user, -ticket.paid);
    adjust_seats(request, flight, -ticket.pax);
    store_write(store, "INSERT INTO legs VALUES(?,0,?,?)", "sst", ticket.code, flight->id, flight->depart);
    store_write(store, "INSERT INTO mail_jobs(ticket_code,recipient) SELECT ?,email FROM users WHERE id=?",
                "st", ticket.code, ticket.user);
    Buffer *out = &request->reply->data;
    buffer_add(out, "{");
    buffer_string_member(out, "ticketCode", ticket.code);
    buffer_format(out, ",\"status\":\"TICKETED\",\"paid\":%lld,\"balanceAfter\":%lld",
                  ticket.paid, before - ticket.paid);
    buffer_add(out, ",\"legs\":");
    ticket_legs_json(out, &ticket);
    buffer_add(out, ",\"lines\":");
    ticket_lines(out, &ticket, request->doc, json_get(request->doc, request->data, "passengers"));
    buffer_add(out, "}");

done:
    buffer_free(&passenger_data);
}

static bool load_ticket(Request *request, const char *code, long long owner, Ticket *ticket, Buffer *passenger_data)
{
    Store *store = request->store;
    Statement *row = store_query(store, "SELECT user,class,passengers,pax,status,paid FROM tickets "
                                       "WHERE code=? AND user=?", "st", code, owner);
    bool found = store_row(store, row);
    if (found) {
        *ticket = (Ticket){.user = store_int(row, 0), .pax = (int)store_int(row, 3), .paid = store_int(row, 5)};
        snprintf(ticket->code, sizeof(ticket->code), "%s", code);
        snprintf(ticket->seat_class, sizeof(ticket->seat_class), "%s", store_text(row, 1));
        snprintf(ticket->status, sizeof(ticket->status), "%s", store_text(row, 4));
        if (passenger_data) buffer_add(passenger_data, store_text(row, 2));
    }
    store_end(store, row);
    if (!found) return false;
    row = store_query(store, "SELECT " FLIGHT_COLUMNS ",l.accepted_depart FROM " FLIGHT_JOIN
                            "JOIN legs l ON l.flight=f.id WHERE l.ticket_code=? AND i.class=? ORDER BY l.kind",
                      "ss", code, ticket->seat_class);
    while (store_row(store, row)) {
        int leg = ticket->legs++;
        if (leg >= 2) break;
        ticket->flights[leg] = flight_row(row, ticket->seat_class, request->now);
        ticket->accepted_depart[leg] = store_int(row, 10);
    }
    store_end(store, row);
    if (ticket->legs >= 1 && ticket->legs <= 2) return true;
    fail(request, "E_INTERNAL", "Could not load the flights on this ticket.");
    return false;
}

static bool own_ticket(Request *request, Ticket *ticket, Buffer *passenger_data)
{
    const char *code = text_field(request, "ticketCode", ID_SIZE - 1, false);
    if (!code) return false;
    if (load_ticket(request, code, request->session->user, ticket, passenger_data)) return true;
    if (!request->reply->message) missing(request);
    return false;
}

static void list_tickets(Request *request)
{
    const char *status = text_field(request, "status", 19, true);
    if (request->reply->message) return;
    if (status && strcmp(status, ticket_states[0]) && strcmp(status, ticket_states[1]) &&
        strcmp(status, ticket_states[2])) { invalid(request, "status"); return; }
    Store *store = request->store;
    Statement *row = store_query(store, "SELECT code,status,class,paid FROM tickets "
                                       "WHERE user=? AND (? IS NULL OR status=?) ORDER BY rowid DESC",
                                 "tss", request->session->user, status, status);
    Buffer *out = &request->reply->data;
    buffer_add(out, "{\"tickets\":[");
    bool first = true;
    while (store_row(store, row)) {
        buffer_add(out, first ? "{" : ",{");
        first = false;
        buffer_string_member(out, "ticketCode", store_text(row, 0));
        buffer_string_member(out, "status", store_text(row, 1));
        buffer_string_member(out, "seatClass", store_text(row, 2));
        buffer_format(out, ",\"totalPaid\":%lld", store_int(row, 3));
        buffer_add(out, "}");
    }
    store_end(store, row);
    buffer_add(out, "]}");
}

static void get_ticket(Request *request)
{
    Ticket ticket;
    Buffer passenger_data = {0};
    Buffer *out = &request->reply->data;
    if (own_ticket(request, &ticket, &passenger_data) && !passenger_data.failed) {
        buffer_add(out, "{");
        buffer_string_member(out, "ticketCode", ticket.code);
        buffer_string_member(out, "status", ticket.status);
        buffer_string_member(out, "seatClass", ticket.seat_class);
        buffer_add(out, ",\"passengers\":");
        buffer_add(out, passenger_data.text);
        buffer_add(out, ",\"legs\":");
        ticket_legs_json(out, &ticket);
        buffer_format(out, ",\"totalPaid\":%lld", ticket.paid);
        buffer_add(out, "}");
    }
    if (passenger_data.failed) out->failed = true;
    buffer_free(&passenger_data);
}

static bool is_ticketed(const Ticket *ticket) { return strcmp(ticket->status, ticket_states[0]) == 0; }

static void refund_ticket(Request *request, Ticket *ticket, const char *status)
{
    Store *store = request->store;
    adjust_balance(request, ticket->user, ticket->paid);
    for (int i = 0; i < ticket->legs; ++i) adjust_seats(request, &ticket->flights[i], ticket->pax);
    store_write(store, "UPDATE tickets SET status=? WHERE code=?", "ss", status, ticket->code);
    store_write(store, "UPDATE mail_jobs SET status='CANCELLED' WHERE ticket_code=? AND status IN ('QUEUED','FAILED')",
                "s", ticket->code);
}

static void cancel_ticket(Request *request)
{
    Ticket ticket;
    if (!own_ticket(request, &ticket, NULL)) return;
    bool departed = false, within_window = false, disrupted = false;
    for (int i = 0; i < ticket.legs; ++i) {
        long long departure = ticket.flights[i].depart;
        if (departure <= request->now) departed = true;
        if (departure - request->now < CANCELLATION_WINDOW) within_window = true;
        if (llabs(departure - ticket.accepted_depart[i]) >= CANCELLATION_WINDOW) disrupted = true;
    }
    if (!is_ticketed(&ticket) || departed || (within_window && !disrupted)) {
        fail(request, "E_CANCEL_NOT_ALLOWED", "This ticket cannot be cancelled at its current status or departure time.");
        return;
    }
    refund_ticket(request, &ticket, ticket_states[1]);
    Buffer *out = &request->reply->data;
    buffer_add(out, "{");
    buffer_string_member(out, "ticketCode", ticket.code);
    buffer_format(out, ",\"status\":\"CANCELLED\",\"refundAmount\":%lld,\"balanceAfter\":%lld}",
                  ticket.paid, balance(request, ticket.user));
}

static void change_ticket(Request *request)
{
    const char *leg_type = text_field(request, "legType", 8, false);
    if (!leg_type) return;
    int leg;
    if (strcmp(leg_type, "OUTBOUND") == 0) leg = 0;
    else if (strcmp(leg_type, "RETURN") == 0) leg = 1;
    else { invalid(request, "legType"); return; }
    const char *replacement = text_field(request, "newFlightId", ID_SIZE - 1, false);
    if (!replacement) return;
    Ticket ticket;
    if (!own_ticket(request, &ticket, NULL)) return;
    if (leg >= ticket.legs) { invalid(request, "legType"); return; }
    if (!is_ticketed(&ticket)) {
        fail(request, "E_VALIDATION", "Only an active ticket can be changed.");
        return;
    }
    for (int i = 0; i < ticket.legs; ++i) {
        if (ticket.flights[i].depart <= request->now) {
            fail(request, "E_VALIDATION", "The itinerary has already started.");
            return;
        }
    }
    Flight new_flight, *old = &ticket.flights[leg];
    if (strcmp(replacement, old->id) == 0) { invalid(request, "newFlightId"); return; }
    if (!available_flight(request, replacement, leg_type, ticket.seat_class, ticket.pax, &new_flight)) return;
    if (strcmp(new_flight.origin, old->origin) != 0 || strcmp(new_flight.destination, old->destination) != 0 ||
        (ticket.legs == 2 && !(leg ? round_trip(&ticket.flights[0], &new_flight)
                                   : round_trip(&new_flight, &ticket.flights[1])))) {
        invalid(request, "newFlightId");
        return;
    }
    long long difference = (long long)(new_flight.price - old->price) * ticket.pax;
    long long before = balance(request, ticket.user);
    if (before < difference) { insufficient(request, difference, before); return; }
    adjust_balance(request, ticket.user, -difference);
    adjust_seats(request, old, ticket.pax);
    adjust_seats(request, &new_flight, -ticket.pax);
    store_write(request->store, "UPDATE legs SET flight=?,accepted_depart=? WHERE ticket_code=? AND kind=?",
                "stsi", new_flight.id, new_flight.depart, ticket.code, leg);
    store_write(request->store, "UPDATE tickets SET paid=paid+? WHERE code=?", "ts", difference, ticket.code);
    Buffer *out = &request->reply->data;
    buffer_add(out, "{");
    buffer_string_member(out, "ticketCode", ticket.code);
    buffer_add(out, ",\"newFlight\":");
    flight_json(out, &new_flight, false, NULL);
    buffer_format(out, ",\"netAmount\":%lld,\"balanceAfter\":%lld}", difference, before - difference);
}

static void print_ticket(Request *request)
{
    Ticket ticket;
    Buffer saved = {0};
    if (!own_ticket(request, &ticket, &saved)) goto done;
    if (!is_ticketed(&ticket)) {
        fail(request, "E_VALIDATION", "Only a current ticket can be printed.");
        goto done;
    }
    if (saved.failed) {
        request->reply->data.failed = true;
        goto done;
    }
    Json people;
    if (!json_parse(&people, saved.text, saved.length)) {
        json_free(&people);
        fail(request, "E_INTERNAL", "Could not read ticket passengers.");
        goto done;
    }
    Buffer *out = &request->reply->data;
    buffer_add(out, "{\"lines\":");
    ticket_lines(out, &ticket, &people, 0);
    buffer_add(out, "}");
    json_free(&people);

done:
    buffer_free(&saved);
}

typedef struct {
    char code[ID_SIZE];
    long long owner;
} AffectedTicket;

static AffectedTicket *affected_tickets(Request *request, const char *flight, size_t *count)
{
    Store *store = request->store;
    Statement *rows = store_query(store, "SELECT b.code,b.user FROM legs l JOIN tickets b ON b.code=l.ticket_code "
        "WHERE l.flight=? AND b.status='TICKETED' ORDER BY b.rowid", "s", flight);
    AffectedTicket *result = NULL;
    size_t capacity = 0;
    *count = 0;
    while (store_row(store, rows)) {
        if (*count == capacity) {
            capacity = capacity ? capacity * 2 : 16;
            AffectedTicket *next = realloc(result, capacity * sizeof(*next));
            if (!next) {
                fail(request, "E_INTERNAL", "Could not load affected tickets.");
                break;
            }
            result = next;
        }
        AffectedTicket *entry = &result[(*count)++];
        snprintf(entry->code, sizeof(entry->code), "%s", store_text(rows, 0));
        entry->owner = store_int(rows, 1);
    }
    store_end(store, rows);
    return result;
}

static void record_notification(Request *request, const AffectedTicket *ticket, const Flight *flight,
                                const char *kind, const char *reason, int delay_minutes, bool cancelled)
{
    Buffer payload = {0};
    char message[384];
    const char *change = cancelled ? "was cancelled" : delay_minutes ? "was delayed" : "was rescheduled";
    if (reason) snprintf(message, sizeof(message), "Flight %s %s. %s", flight->number, change, reason);
    else snprintf(message, sizeof(message), "Flight %s %s.", flight->number, change);
    buffer_add(&payload, "{");
    buffer_string_member(&payload, "kind", kind);
    buffer_string_member(&payload, "ticketCode", ticket->code);
    buffer_string_member(&payload, "flightNo", flight->number);
    buffer_string_member(&payload, "message", message);
    if (!cancelled) {
        time_member(&payload, "newDepartAt", flight->depart);
        time_member(&payload, "newArriveAt", flight->arrive);
    }
    if (delay_minutes) buffer_format(&payload, ",\"delayMinutes\":%d", delay_minutes);
    buffer_add(&payload, "}");
    if (!payload.failed) store_write(request->store, "INSERT INTO notifications(user,date,payload) VALUES(?,?,?)",
                                     "tts", ticket->owner, request->now, payload.text);
    else fail(request, "E_INTERNAL", "Could not write the flight notification.");
    buffer_free(&payload);
}

static void admin_update(Request *request)
{
    const char *flight_id = text_field(request, "flightId", ID_SIZE - 1, false);
    if (!flight_id) return;
    const char *action = text_field(request, "action", 10, false);
    if (!action) return;
    const char *reason = text_field(request, "reason", 240, true);
    if (request->reply->message) return;
    bool delay = strcmp(action, "DELAY") == 0;
    bool reschedule = strcmp(action, "RESCHEDULE") == 0;
    bool cancel = strcmp(action, "CANCEL") == 0;
    if (!delay && !reschedule && !cancel) { invalid(request, "action"); return; }
    if (!delay && json_get(request->doc, request->data, "delayMinutes") != JSON_NONE) {
        invalid(request, "delayMinutes"); return;
    }
    if (!reschedule && json_get(request->doc, request->data, "newDepartAt") != JSON_NONE) {
        invalid(request, "newDepartAt"); return;
    }
    if (!reschedule && json_get(request->doc, request->data, "newArriveAt") != JSON_NONE) {
        invalid(request, "newArriveAt"); return;
    }
    Flight flight;
    if (!flight_find(request, flight_id, class_names[0], &flight)) { missing(request); return; }
    if (flight.depart <= request->now || strcmp(flight.status, "CANCELLED") == 0) {
        fail(request, "E_VALIDATION", "Only upcoming active flights can be updated.");
        return;
    }
    const char *kind, *status;
    int minutes = 0;
    if (delay) {
        if (!integer_field(request, "delayMinutes", 1, 10080, &minutes)) return;
        flight.depart += minutes * 60;
        flight.arrive += minutes * 60;
        status = "DELAYED";
        kind = "DELAY";
    } else if (reschedule) {
        const char *depart = text_field(request, "newDepartAt", 40, false);
        if (!time_timestamp(depart, &flight.depart) || flight.depart <= request->now) {
            invalid(request, "newDepartAt"); return;
        }
        const char *arrive = text_field(request, "newArriveAt", 40, false);
        if (!time_timestamp(arrive, &flight.arrive) || flight.arrive <= flight.depart) {
            invalid(request, "newArriveAt"); return;
        }
        status = "RESCHEDULED";
        kind = "SCHEDULE_CHANGE";
    } else {
        status = "CANCELLED";
        kind = "FLIGHT_CANCELLED";
    }
    char timestamp[TIMESTAMP_SIZE];
    time_format(flight.depart, timestamp);
    if (!*timestamp) { invalid(request, "newDepartAt"); return; }
    time_format(flight.arrive, timestamp);
    if (!*timestamp) { invalid(request, "newArriveAt"); return; }
    size_t count;
    AffectedTicket *affected = affected_tickets(request, flight.id, &count);
    Store *store = request->store;
    if (request->reply->message || store->failed) goto done;
    if (!store_write(store, "UPDATE flights SET depart=?,arrive=?,status=? WHERE id=?", "ttss",
                     flight.depart, flight.arrive, status, flight.id)) goto done;
    for (size_t i = 0; i < count; ++i) {
        if (cancel) {
            Ticket ticket;
            if (!load_ticket(request, affected[i].code, affected[i].owner, &ticket, NULL)) {
                fail(request, "E_INTERNAL", "Could not refund the affected ticket.");
                goto done;
            }
            refund_ticket(request, &ticket, ticket_states[2]);
        }
        record_notification(request, &affected[i], &flight, kind, reason, minutes, cancel);
        if (request->reply->message || store->failed) goto done;
    }
    if (!flight_find(request, flight_id, class_names[0], &flight)) {
        fail(request, "E_INTERNAL", "Could not load the updated flight.");
        goto done;
    }
    Buffer *out = &request->reply->data;
    buffer_add(out, "{\"flight\":");
    flight_json(out, &flight, false, NULL);
    buffer_format(out, ",\"affectedTickets\":%zu}", count);

done:
    free(affected);
}

static void inbox(Request *request)
{
    Store *store = request->store;
    Statement *row = store_query(store, "SELECT date,payload FROM notifications WHERE user=? ORDER BY id",
                                  "t", request->session->user);
    Buffer *out = &request->reply->data;
    buffer_add(out, "{\"notifications\":[");
    bool first = true;
    while (store_row(store, row)) {
        buffer_add(out, first ? "{" : ",{");
        first = false;
        time_member(out, "date", store_int(row, 0));
        buffer_add(out, ",");
        buffer_add(out, store_text(row, 1) + 1);
    }
    store_end(store, row);
    buffer_add(out, "]}");
}

void notifications_after(Store *store, Session *session, Buffer *frame)
{
    store_lock(store);
    Statement *row = store_query(store, "SELECT id,date,payload FROM notifications WHERE user=? AND id>? "
                                       "ORDER BY id LIMIT 1", "tt", session->user, session->notification_cursor);
    if (store_row(store, row)) {
        char date[TIMESTAMP_SIZE];
        time_format(store_int(row, 1), date);
        buffer_envelope(frame, "NOTIFY", NULL, session->token, date);
        buffer_member(frame, "data");
        buffer_add(frame, store_text(row, 2));
        buffer_add(frame, "}");
        if (!frame->failed) session->notification_cursor = store_int(row, 0);
    }
    store_end(store, row);
    store_unlock(store);
}

typedef enum { PUBLIC, GUEST, AUTHENTICATED, CUSTOMER, ADMIN } Access;
typedef struct {
    const char *type, *fields;
    Access access;
    bool transaction, receipt;
    void (*handle)(Request *);
} Operation;

static const Operation operations[] = {
    {"REGISTER", "username password email", GUEST, true, false, register_user},
    {"LOGIN", "username password", GUEST, false, false, login},
    {"LOGOUT", "", AUTHENTICATED, false, false, logout},
    {"SEARCH_FLIGHTS", "origin destination departDate passengers seatClass", PUBLIC, false, false, search},
    {"COMPARE_FLIGHTS", "flightIds seatClass", PUBLIC, false, false, compare},
    {"BOOK_FLIGHT", "outboundFlightId returnFlightId seatClass passengers", CUSTOMER, true, true, book},
    {"LIST_TICKETS", "status", CUSTOMER, false, false, list_tickets},
    {"GET_TICKET", "ticketCode", CUSTOMER, false, false, get_ticket},
    {"CANCEL_TICKET", "ticketCode", CUSTOMER, true, true, cancel_ticket},
    {"CHANGE_TICKET", "ticketCode legType newFlightId", CUSTOMER, true, true, change_ticket},
    {"PRINT_TICKET", "ticketCode", CUSTOMER, false, false, print_ticket},
    {"ADMIN_UPDATE_FLIGHT", "flightId action reason delayMinutes newDepartAt newArriveAt", ADMIN, true, true, admin_update},
    {"GET_NOTIFICATIONS", "", CUSTOMER, false, false, inbox}
};

bool command_name(const char *name)
{
    return name && *name && strlen(name) < TYPE_SIZE &&
           strspn(name, "ABCDEFGHIJKLMNOPQRSTUVWXYZ_") == strlen(name);
}

static bool allowed_field(const char *fields, const char *key)
{
    size_t length = strlen(key);
    if (!length) return false;
    for (const char *field = fields; *field;) {
        size_t chars = strcspn(field, " ");
        if (chars == length && strncmp(field, key, chars) == 0) return true;
        field += chars + (field[chars] == ' ');
    }
    return false;
}

static bool permitted(Request *request, Access access, const char *session_id)
{
    Session *session = request->session;
    if (access == GUEST) {
        if (session->user) fail(request, "E_ALREADY_LOGGED_IN", "This connection is already authenticated.");
        else if (session_id) invalid(request, "sessionId");
        return request->reply->message == NULL;
    }
    if (access == PUBLIC && !session_id) return true;
    if (!session->user || !session_id || strcmp(session->token, session_id) != 0) {
        fail(request, "E_NOT_AUTHENTICATED", "An authenticated session is required.");
        return false;
    }
    if ((access == ADMIN && !session->admin) || (access == CUSTOMER && session->admin)) {
        fail(request, "E_FORBIDDEN", "This account role cannot run that command.");
        return false;
    }
    return true;
}

static void apply_operation(Request *request, const Operation *operation, const char *id)
{
    if (!operation->receipt) {
        operation->handle(request);
        return;
    }
    Store *store = request->store;
    Buffer payload = {0};
    buffer_token(&payload, request->doc, request->data);
    if (payload.failed) {
        fail(request, "E_INTERNAL", "Could not prepare the request.");
        goto done;
    }
    long long user = request->session->user;
    Statement *row = store_query(store, "SELECT type,request,reply FROM receipts WHERE user=? AND id=?", "ts", user, id);
    bool replay = store_row(store, row);
    if (replay) {
        if (strcmp(operation->type, store_text(row, 0)) || strcmp(payload.text, store_text(row, 1))) invalid(request, "id");
        else buffer_add(&request->reply->data, store_text(row, 2));
    }
    store_end(store, row);
    if (replay || store->failed) goto done;

    operation->handle(request);
    Reply *reply = request->reply;
    if (!reply->message && !reply->data.failed && !store->failed) {
        store_write(store, "INSERT INTO receipts VALUES(?,?,?,?,?)", "tssss", user, id, operation->type,
                    payload.text, reply->data.text ? reply->data.text : "{}");
    }

done:
    buffer_free(&payload);
}

const char *handle_request(Store *store, Session *session, const Json *doc, const char *type,
                           const char *id, const char *session_id, int data, Reply *reply)
{
    Request request = {store, doc, data, session, reply, time_now()};
    const Operation *operation = NULL;
    for (size_t i = 0; i < sizeof(operations) / sizeof(operations[0]); ++i) {
        if (strcmp(type, operations[i].type) == 0) { operation = &operations[i]; break; }
    }
    if (!operation) {
        fail(&request, "E_UNKNOWN_TYPE", "Unrecognized command.");
        return session_id;
    }
    if (!permitted(&request, operation->access, session_id)) return session_id;
    for (int field = json_first(doc, data); field != JSON_NONE; field = json_next(doc, field)) {
        const char *key = json_key(doc, field);
        if (!allowed_field(operation->fields, key)) {
            invalid(&request, protocol_text(key, 1, 64) ? key : "data");
            return session_id;
        }
    }
    Session before = *session;
    store_lock(store);
    request.now = time_now();
    bool transaction = operation->transaction && store_write(store, "BEGIN IMMEDIATE", "");
    if (!operation->transaction || transaction) apply_operation(&request, operation, id);
    if (reply->data.failed || reply->data.length > FRAME_MAX - 600 || store->failed) {
        buffer_free(&reply->data);
        reply->field = NULL;
        fail(&request, "E_INTERNAL", "The server could not complete the request.");
    }
    if (transaction) {
        if (reply->message) store_write(store, "ROLLBACK", "");
        else if (!store_write(store, "COMMIT", "")) {
            store_write(store, "ROLLBACK", "");
            buffer_free(&reply->data);
            fail(&request, "E_INTERNAL", "The server could not save the request.");
        }
    }
    store_unlock(store);
    if (reply->message) {
        *session = before;
        reply->close = false;
    }
    return !before.user && session->user ? session->token : session_id;
}
