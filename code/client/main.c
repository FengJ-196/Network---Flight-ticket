#include "crypto.h"
#include "forms.h"
#include "input.h"
#include "net.h"
#include "protocol.h"
#include "timeutil.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum { GUEST = 1, CUSTOMER = 2, ADMIN = 4 } MenuRole;

typedef struct {
    const char *command, *type, *label;
    Action action;
    int roles;
} Command;

static const Command commands[] = {
    {"search", "SEARCH_FLIGHTS", "Search flights", SEARCH, GUEST | CUSTOMER | ADMIN},
    {"register", "REGISTER", "Register an account", REGISTER, GUEST},
    {"login", "LOGIN", "Log in", LOGIN, GUEST},
    {"book", "BOOK_FLIGHT", "Book a ticket", BOOK, CUSTOMER},
    {"tickets", "LIST_TICKETS", "My tickets", LIST, CUSTOMER},
    {"ticket", "GET_TICKET", "View ticket details", GET, CUSTOMER},
    {"print", "PRINT_TICKET", "Print ticket", PRINT, CUSTOMER},
    {"change", "CHANGE_TICKET", "Change ticket", CHANGE, CUSTOMER},
    {"cancel", "CANCEL_TICKET", "Cancel ticket", CANCEL, CUSTOMER},
    {"notifications", "GET_NOTIFICATIONS", "View notifications", INBOX, CUSTOMER},
    {"admin", "ADMIN_UPDATE_FLIGHT", "Update a flight", UPDATE, ADMIN},
    {"logout", "LOGOUT", "Log out and exit", LOGOUT, CUSTOMER | ADMIN}
};

typedef struct {
    Socket socket;
    Mutex lock;
    bool running, pending, completed, success, choices_only;
    MenuRole role;
    char id[33], session[49], expected_type[40], date[TIMESTAMP_SIZE];
    const Command *command;
    RecentResults recent;
} Client;

static void clear_suggestions(Suggestions *list)
{
    free(list->items);
    *list = (Suggestions){0};
}

static void remember_rows(Suggestions *list, const Json *doc, int rows, bool flights)
{
    clear_suggestions(list);
    size_t count = 0;
    for (int row = json_first(doc, rows); row != JSON_NONE; row = json_next(doc, row)) ++count;
    if (!count) return;
    list->items = calloc(count, sizeof(*list->items));
    if (!list->items) return;
    for (int row = json_first(doc, rows); row != JSON_NONE; row = json_next(doc, row)) {
        const char *id = json_text_field(doc, row, flights ? "flightId" : "ticketCode");
        if (!id || strlen(id) >= sizeof(list->items[0].id)) continue;
        Suggestion *item = &list->items[list->count++];
        strcpy(item->id, id);
        if (flights) {
            const char *origin = json_text_field(doc, row, "origin"), *dest = json_text_field(doc, row, "destination");
            const char *dep = json_text_field(doc, row, "departAt"), *number = json_text_field(doc, row, "flightNo");
            if (origin && dest && dep && number)
                snprintf(item->description, sizeof(item->description), "%s  %s to %s  %s", number, origin, dest, dep);
        } else {
            const char *seat = json_text_field(doc, row, "seatClass");
            const char *status = json_text_field(doc, row, "status");
            long long paid;
            if (seat && status && json_integer(doc, json_get(doc, row, "totalPaid"), &paid))
                snprintf(item->description, sizeof(item->description), "%s  %s  %lld VND", status, seat, paid);
        }
    }
}

/* Only a reply to the foreground request updates its choices. An unsolicited notification never does. */
static void remember_results(RecentResults *recent, Action action, const Json *doc, int data)
{
    if (action == SEARCH) {
        remember_rows(&recent->outbound, doc, json_get(doc, data, "outbound"), true);
    } else if (action == LIST) {
        remember_rows(&recent->tickets, doc, json_get(doc, data, "tickets"), false);
    } else if (action == BOOK) {
        const char *code = json_text_field(doc, data, "ticketCode");
        Suggestions *list = &recent->tickets;
        if (!code || strlen(code) >= sizeof(list->items[0].id)) return;
        Suggestion *items = realloc(list->items, (list->count + 1) * sizeof(*items));
        if (!items) return;
        list->items = items;
        Suggestion *item = &list->items[list->count++];
        strcpy(item->id, code);
        snprintf(item->description, sizeof(item->description), "New ticket");
    }
}

static bool show_ticket(const Json *doc, int lines)
{
    if (json_type(doc, lines) != JSON_ARRAY || json_first(doc, lines) == JSON_NONE) return false;
    for (int line = json_first(doc, lines); line != JSON_NONE; line = json_next(doc, line))
        if (!json_text(doc, line)) return false;

    for (int line = json_first(doc, lines); line != JSON_NONE; line = json_next(doc, line))
        puts(json_text(doc, line));
    return true;
}

static void show_flights(const Json *doc, int rows)
{
    if (rows == JSON_NONE) return;
    puts("\nOutbound flights");
    if (json_first(doc, rows) == JSON_NONE) {
        puts("  No matching flights. Try another date, cabin or passenger count.");
        return;
    }
    for (int row = json_first(doc, rows); row != JSON_NONE; row = json_next(doc, row)) {
        long long price, seats;
        const char *id = json_text_field(doc, row, "flightId"), *depart = json_text_field(doc, row, "departAt");
        const char *cabin = json_text_field(doc, row, "seatClass");
        if (id && depart && cabin && json_integer(doc, json_get(doc, row, "price"), &price) &&
            json_integer(doc, json_get(doc, row, "seatsLeft"), &seats))
            printf("  %s  |  %.16s  |  %s  |  %lld VND  |  %lld seats\n", id, depart, cabin, price, seats);
    }
}

static bool show_ticket_error(const Json *doc, int data)
{
    long long fare, balance, shortfall;
    if (json_integer(doc, json_get(doc, data, "required"), &fare) &&
        json_integer(doc, json_get(doc, data, "balance"), &balance) &&
        json_integer(doc, json_get(doc, data, "shortfall"), &shortfall)) {
        printf("Fare: %lld VND. Balance: %lld VND. Short by %lld VND.\n", fare, balance, shortfall);
        return true;
    }
    int legs = json_get(doc, data, "unavailableLegs");
    if (json_type(doc, legs) != JSON_ARRAY) return false;
    for (int leg = json_first(doc, legs); leg != JSON_NONE; leg = json_next(doc, leg)) {
        long long requested, left;
        const char *kind = json_text_field(doc, leg, "legType"), *id = json_text_field(doc, leg, "flightId");
        const char *cabin = json_text_field(doc, leg, "seatClass"), *reason = json_text_field(doc, leg, "reason");
        if (!kind || !id || !cabin || !reason || !json_integer(doc, json_get(doc, leg, "requested"), &requested) ||
            !json_integer(doc, json_get(doc, leg, "seatsLeft"), &left)) return false;
        printf("%s %s (%s): %s. Requested %lld, available %lld.\n", kind, id, cabin, reason, requested, left);
    }
    return true;
}

static bool show_ticket_list(const Json *doc, int rows)
{
    if (json_type(doc, rows) != JSON_ARRAY) return false;
    puts("My tickets");
    if (json_first(doc, rows) == JSON_NONE) puts("This account has no saved tickets.");
    for (int row = json_first(doc, rows); row != JSON_NONE; row = json_next(doc, row)) {
        const char *ticket = json_text_field(doc, row, "ticketCode");
        const char *status = json_text_field(doc, row, "status"), *seat = json_text_field(doc, row, "seatClass");
        long long paid;
        if (!ticket || !status || !seat || !json_integer(doc, json_get(doc, row, "totalPaid"), &paid))
            return false;
        printf("  Ticket code: %s | Status: %s | %s | %lld VND\n", ticket, status, seat, paid);
    }
    return true;
}

static bool render_response(Client *client, const Json *doc, int data, const char *code, bool push)
{
    if (!push && client->success && client->choices_only) {
        puts(json_first(doc, json_get(doc, data, "tickets")) == JSON_NONE ?
             "This account has no saved tickets." : "Could not load your tickets.");
        return true;
    }
    if (!push && client->success && client->command->action == SEARCH) {
        show_flights(doc, json_get(doc, data, "outbound"));
        if (!client->recent.outbound.count)
            show_demo_hint();
        return true;
    }
    if (!push && client->success) {
        if (client->command->action == LIST) return show_ticket_list(doc, json_get(doc, data, "tickets"));
        int lines = json_get(doc, data, "lines");
        if (client->command->action == PRINT) return show_ticket(doc, lines);
        if (client->command->action == BOOK && lines != JSON_NONE && show_ticket(doc, lines)) {
            long long balance;
            if (json_integer(doc, json_get(doc, data, "balanceAfter"), &balance))
                printf("Remaining balance: %lld VND\n", balance);
            return true;
        }
    }
    Buffer output = {0};
    if (!push && !client->success) {
        const char *message = json_text_field(doc, 0, "message");
        puts(message ? message : code);
        if (show_ticket_error(doc, data)) return true;
        if (json_first(doc, data) == JSON_NONE) return true;
    } else if (!push) {
        buffer_string(&output, code);
        const char *message = json_text_field(doc, 0, "message");
        if (message) {
            buffer_add(&output, " ");
            buffer_string(&output, message);
        }
        buffer_add(&output, "\n");
    }
    buffer_pretty(&output, doc, data, 0);
    if (!output.failed) puts(output.text);
    else fputs("The response is too large to format in the terminal.\n", stderr);
    buffer_free(&output);
    return true;
}

static bool display_message(Client *client, const Json *doc)
{
    const char *type = json_text_field(doc, 0, "type");
    const char *date = json_text_field(doc, 0, "date");
    int id_token = json_get(doc, 0, "id"), session_token = json_get(doc, 0, "sessionId");
    int code_token = json_get(doc, 0, "code"), data = json_get(doc, 0, "data");
    const char *id = json_text(doc, id_token), *session = json_text(doc, session_token);
    const char *code = json_text(doc, code_token);
    long long epoch;
    if (!type || !time_timestamp(date, &epoch) || json_type(doc, data) != JSON_OBJECT) return false;
    bool push = strcmp(type, "NOTIFY") == 0;
    if (push) {
        if (json_type(doc, id_token) != JSON_NULL || json_type(doc, code_token) != JSON_MISSING ||
            !session || strcmp(session, client->session)) return false;
    } else {
        if (!client->pending || !id || strcmp(id, client->id) || strcmp(type, client->expected_type) ||
            strcmp(date, client->date) || !code) return false;
        bool success = strcmp(code, "OK") == 0;
        bool login = client->command->action == LOGIN || client->command->action == REGISTER;
        if (login && success) {
            const char *role = json_text_field(doc, data, "role");
            if (!role || (strcmp(role, "ADMIN") && strcmp(role, "USER"))) return false;
            if (!session || strlen(session) != sizeof(client->session) - 1) return false;
            memcpy(client->session, session, sizeof(client->session));
            client->role = strcmp(role, "ADMIN") == 0 ? ADMIN : CUSTOMER;
        } else if (*client->session ? (!session || strcmp(session, client->session))
                                   : json_type(doc, session_token) != JSON_NULL) return false;
        client->success = success;
        if (success) remember_results(&client->recent, client->command->action, doc, data);
        client->completed = true;
        client->pending = false;
        if (success && client->choices_only && client->recent.tickets.count) return true;
    }
    static const char divider[] = "------------------";
    printf("\n%s\n%s\n", divider, push ? "Server notification" : "Server response");
    bool valid = render_response(client, doc, data, code, push);
    puts(divider);
    fflush(stdout);
    return valid;
}

static void *receive_messages(void *argument)
{
    Client *client = argument;
    LineReader reader = {0};
    for (;;) {
        mutex_lock(&client->lock);
        bool running = client->running;
        mutex_unlock(&client->lock);
        if (!running) break;
        LineResult result = net_line(client->socket, &reader, 500);
        if (result == LINE_AGAIN && (!reader.started || monotonic_ms() - reader.started <= 15000)) continue;
        if (result != LINE_READY) break;
        Json doc;
        bool parsed = json_parse(&doc, reader.line.text, reader.line.length);
        mutex_lock(&client->lock);
        bool valid = parsed && display_message(client, &doc);
        mutex_unlock(&client->lock);
        json_free(&doc);
        if (!valid) {
            fputs("Invalid response from the server.\n", stderr);
            net_shutdown(client->socket);
            break;
        }
        net_line_clear(&reader);
    }
    buffer_free(&reader.line);
    mutex_lock(&client->lock);
    client->running = false;
    mutex_unlock(&client->lock);
    return NULL;
}

typedef enum { REPLIED, LOCAL_ERROR, DISCONNECTED_BEFORE_SEND, REPLY_UNKNOWN } RequestResult;

static RequestResult send_request(Client *client, const Command *command, const char *data, bool choices_only)
{
    mutex_lock(&client->lock);
    if (!client->running) {
        mutex_unlock(&client->lock);
        return DISCONNECTED_BEFORE_SEND;
    }
    if (!random_hex(client->id, 16)) {
        mutex_unlock(&client->lock);
        fputs("Could not create a request ID. Please try again.\n", stderr);
        return LOCAL_ERROR;
    }
    client->pending = true;
    client->completed = false;
    client->command = command;
    client->choices_only = choices_only;
    time_format(time_now(), client->date);
    snprintf(client->expected_type, sizeof(client->expected_type), "%s_RESP", command->type);
    Buffer frame = {0};
    buffer_envelope(&frame, command->type, client->id, *client->session ? client->session : NULL, client->date);
    buffer_member(&frame, "data");
    buffer_add(&frame, data);
    buffer_add(&frame, "}\n");
    mutex_unlock(&client->lock);
    if (frame.failed) {
        buffer_free(&frame);
        mutex_lock(&client->lock);
        client->pending = false;
        mutex_unlock(&client->lock);
        fputs("Could not encode the request.\n", stderr);
        return LOCAL_ERROR;
    }
    bool sent = net_send(client->socket, frame.text, frame.length);
    buffer_free(&frame);
    if (!sent) return REPLY_UNKNOWN;

    long long until = monotonic_ms() + 15000;
    while (monotonic_ms() < until) {
        mutex_lock(&client->lock);
        bool completed = client->completed, running = client->running;
        mutex_unlock(&client->lock);
        if (completed) return REPLIED;
        if (!running) return REPLY_UNKNOWN;
        sleep_ms(20);
    }
    return REPLY_UNKNOWN;
}

static bool connect_client(Client *client, Thread *receiver, const char *address, const char *port)
{
    client->socket = net_connect(address, port);
    if (client->socket == BAD_SOCKET) {
        fprintf(stderr, "Could not connect to %s:%s.\n", address, port);
        return false;
    }
    client->running = true;
    if (!thread_start(receiver, receive_messages, client)) {
        fputs("Could not start the socket receiver.\n", stderr);
        net_close(client->socket);
        client->socket = BAD_SOCKET;
        client->running = false;
        return false;
    }
    return true;
}

static void disconnect_client(Client *client, Thread *receiver)
{
    if (client->socket == BAD_SOCKET) return;
    mutex_lock(&client->lock);
    client->running = false;
    mutex_unlock(&client->lock);
    net_shutdown(client->socket);
    thread_join(*receiver);
    net_close(client->socket);
    client->socket = BAD_SOCKET;
    client->pending = client->completed = client->success = false;
    client->role = GUEST;
    client->session[0] = '\0';
    clear_suggestions(&client->recent.outbound);
    clear_suggestions(&client->recent.tickets);
}

static size_t show_menu(MenuRole role, const Command **choices)
{
    const char *title = role == GUEST ? "Guest" : role == ADMIN ? "Admin" : "Customer";
    static const char border[] = "+----------------------------------+";
    char row[64];
    snprintf(row, sizeof(row), "Flight Ticket | %s menu", title);
    putchar('\n');
    puts(border);
    printf("| %-32s |\n", row);
    puts(border);
    size_t count = 0;
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i) {
        if (commands[i].roles & role) {
            choices[count++] = &commands[i];
            snprintf(row, sizeof(row), "%2zu. %s", count, commands[i].label);
            printf("| %-32s |\n", row);
        }
    }
    printf("| %-32s |\n", " 0. Exit");
    puts(border);
    puts("Press Esc at any prompt to go back one step.");
    return count;
}

static const Command *lookup(const char *text, const Command **choices, size_t count)
{
    if (strcmp(text, "bookings") == 0) text = "tickets";
    else if (strcmp(text, "booking") == 0) text = "ticket";
    char *end;
    long number = strtol(text, &end, 10);
    if (*end == '\0' && number >= 1 && (unsigned long)number <= count) return choices[number - 1];
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i)
        if (strcmp(text, commands[i].command) == 0) return &commands[i];
    return NULL;
}

static RequestResult run_command(Client *client, const Command *command, Thread *receiver,
                                 const char *address, const char *port)
{
    if (command->action == GET && client->role == CUSTOMER) {
        const Command *list = lookup("tickets", NULL, 0);
        RequestResult result = send_request(client, list, "{}", true);
        if (result != REPLIED || !client->success || !client->recent.tickets.count) return result;
    }

    Buffer body = {0};
    buffer_add(&body, "{");
    bool ready = fill_request(command->action, &body, &client->recent);
    buffer_add(&body, "}");
    RequestResult result = LOCAL_ERROR;
    if (body.failed) fputs("Could not encode the request.\n", stderr);
    else if (ready) {
        result = send_request(client, command, body.text, false);
        if (result == DISCONNECTED_BEFORE_SEND && client->role == GUEST) {
            disconnect_client(client, receiver);
            if (connect_client(client, receiver, address, port))
                result = send_request(client, command, body.text, false);
        }
    }
    buffer_free(&body);
    return result;
}

int main(int argc, char **argv)
{
    if (argc > 3) {
        fprintf(stderr, "Usage: %s [server-address [port]]\n", argv[0]);
        return 2;
    }
    const char *address = argc > 1 ? argv[1] : "127.0.0.1";
    const char *port = argc > 2 ? argv[2] : "9000";
    if (!net_start()) { fputs("Could not initialize sockets.\n", stderr); return 1; }
    Client client = {.socket = BAD_SOCKET, .lock = MUTEX_INIT, .role = GUEST};
    Thread receiver;
    if (!connect_client(&client, &receiver, address, port)) {
        net_stop();
        return 1;
    }
#ifdef _WIN32
    UINT input_page = GetConsoleCP(), output_page = GetConsoleOutputCP();
    SetConsoleCP(CP_UTF8);
    SetConsoleOutputCP(CP_UTF8);
#endif
    printf("Connected to %s:%s\n", address, port);
    char input[80];
    for (;;) {
        const Command *choices[sizeof(commands) / sizeof(commands[0])];
        mutex_lock(&client.lock);
        size_t count = show_menu(client.role, choices);
        mutex_unlock(&client.lock);
        InputResult selection = input_text("Choose an option: ", input, sizeof(input));
        if (selection == INPUT_END) break;
        if (selection == INPUT_BACK) continue;
        if (!*input || strcmp(input, "help") == 0) continue;
        if (strcmp(input, "0") == 0 || strcmp(input, "quit") == 0) break;
        const Command *command = lookup(input, choices, count);
        if (!command) { fprintf(stderr, "Choose a number from 0 to %zu.\n", count); continue; }
        mutex_lock(&client.lock);
        bool running = client.running;
        mutex_unlock(&client.lock);
        if (!running) {
            bool signed_in = client.role != GUEST;
            disconnect_client(&client, &receiver);
            if (signed_in) { puts("Your connection ended. Please log in again."); continue; }
            if (!connect_client(&client, &receiver, address, port)) continue;
        }
        RequestResult result = run_command(&client, command, &receiver, address, port);
        if (result == REPLIED && command->action == LOGOUT && client.success) break;
        if (result == DISCONNECTED_BEFORE_SEND || result == REPLY_UNKNOWN) {
            if (result == REPLY_UNKNOWN)
                fprintf(stderr, "No reply received for request %s. Its outcome is unknown.\n", client.id);
            else puts("The connection closed before the request was sent.");
            if (client.role != GUEST) puts("Please log in again.");
            disconnect_client(&client, &receiver);
        }
    }
    disconnect_client(&client, &receiver);
    net_stop();
#ifdef _WIN32
    if (input_page) SetConsoleCP(input_page);
    if (output_page) SetConsoleOutputCP(output_page);
#endif
    return 0;
}
