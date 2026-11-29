#include "crypto.h"
#include "net.h"
#include "timeutil.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <termios.h>
#include <unistd.h>
#endif

typedef enum {
    REGISTER, LOGIN, LOGOUT, SEARCH, COMPARE, BOOK, LIST, GET, CANCEL, CHANGE, PRINT, UPDATE, INBOX
} Action;

typedef struct {
    const char *command, *type;
    Action action;
} Command;

static const Command commands[] = {
    {"register", "REGISTER", REGISTER}, {"login", "LOGIN", LOGIN}, {"logout", "LOGOUT", LOGOUT},
    {"search", "SEARCH_FLIGHTS", SEARCH}, {"compare", "COMPARE_FLIGHTS", COMPARE},
    {"book", "BOOK_FLIGHT", BOOK}, {"bookings", "LIST_BOOKINGS", LIST}, {"booking", "GET_BOOKING", GET},
    {"cancel", "CANCEL_BOOKING", CANCEL}, {"change", "CHANGE_BOOKING", CHANGE}, {"print", "PRINT_TICKET", PRINT},
    {"admin", "ADMIN_UPDATE_FLIGHT", UPDATE}, {"notifications", "GET_NOTIFICATIONS", INBOX}
};

typedef struct {
    Socket socket;
    Mutex lock;
    bool running, pending, completed, success;
    char id[33], session[49], expected_type[40], date[TIMESTAMP_SIZE];
    const Command *command;
} Client;

static void show_commands(void)
{
    puts("register | login | logout | search | compare | book | bookings | booking\n"
         "cancel | change | print | notifications | admin | help | quit");
}

static bool read_input(const char *label, char *value, int capacity)
{
    fputs(label, stdout);
    fflush(stdout);
    if (!fgets(value, capacity, stdin)) return false;
    size_t length = strlen(value);
    if (length && value[length - 1] == '\n') value[--length] = '\0';
    else if (!feof(stdin)) {
        int c;
        while ((c = getchar()) != '\n' && c != EOF) {}
        fputs("Input is too long.\n", stderr);
        return false;
    }
    if (length && value[length - 1] == '\r') value[length - 1] = '\0';
    return true;
}

static bool read_password(char *password, int capacity)
{
#ifdef _WIN32
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode;
    bool hidden = GetConsoleMode(input, &mode) && SetConsoleMode(input, mode & ~ENABLE_ECHO_INPUT);
#else
    struct termios mode;
    bool hidden = false;
    if (tcgetattr(STDIN_FILENO, &mode) == 0) {
        struct termios quiet = mode;
        quiet.c_lflag &= (tcflag_t)~ECHO;
        hidden = tcsetattr(STDIN_FILENO, TCSANOW, &quiet) == 0;
    }
#endif
    bool read = read_input("Password: ", password, capacity);
    if (hidden) {
#ifdef _WIN32
        SetConsoleMode(input, mode);
#else
        tcsetattr(STDIN_FILENO, TCSANOW, &mode);
#endif
        puts("");
    }
    return read;
}

static bool read_count(const char *prompt, int min, int max, int *result)
{
    char answer[32], *end;
    if (!read_input(prompt, answer, sizeof(answer))) return false;
    errno = 0;
    long count = strtol(answer, &end, 10);
    if (errno || end == answer || *end || count < min || count > max) {
        fprintf(stderr, "Enter a whole number from %d to %d.\n", min, max);
        return false;
    }
    *result = (int)count;
    return true;
}

static bool confirm(const char *label)
{
    char answer[16];
    return read_input(label, answer, sizeof(answer)) && (strcmp(answer, "y") == 0 || strcmp(answer, "Y") == 0);
}

static void member(Buffer *object, const char *key)
{
    if (object->length && object->text[object->length - 1] != '{') buffer_add(object, ",");
    buffer_string(object, key);
    buffer_add(object, ":");
}

static void string_member(Buffer *object, const char *key, const char *value)
{
    member(object, key);
    buffer_string(object, value);
}

static bool ask(Buffer *object, const char *key, const char *prompt, bool optional)
{
    char answer[512];
    if (!read_input(prompt, answer, sizeof(answer))) return false;
    if (!*answer && optional) return true;
    if (!*answer) { fputs("A value is required.\n", stderr); return false; }
    string_member(object, key, answer);
    return !object->failed;
}

static bool ask_class(Buffer *object, bool required)
{
    char value[32];
    if (!read_input("Seat class [ECONOMY, PREMIUM_ECONOMY, BUSINESS] (Enter for ECONOMY): ", value, sizeof(value)))
        return false;
    if (*value || required) string_member(object, "seatClass", *value ? value : "ECONOMY");
    return !object->failed;
}

static bool credentials(Buffer *object, bool register_user)
{
    if (!ask(object, "username", "Username: ", false)) return false;
    char password[160];
    if (!read_password(password, sizeof(password)) || !*password) return false;
    string_member(object, "password", password);
    return !register_user || ask(object, "email", "Email for your e-ticket: ", false);
}

static bool trip_search(Buffer *object)
{
    int passengers;
    if (!ask(object, "origin", "Origin airport (e.g. HAN): ", false) ||
        !ask(object, "destination", "Destination airport (e.g. SGN): ", false) ||
        !ask(object, "departDate", "Departure date (YYYY-MM-DD): ", false) ||
        !ask(object, "returnDate", "Return date (Enter for one way): ", true) ||
        !read_count("Passengers: ", 1, 1000, &passengers) || !ask_class(object, false)) return false;
    member(object, "passengers");
    buffer_format(object, "%d", passengers);
    return !object->failed;
}

static bool trip_compare(Buffer *object)
{
    int count;
    if (!ask_class(object, false) || !read_count("Number of flights to compare [2-5]: ", 2, 5, &count)) return false;
    member(object, "flightIds");
    buffer_add(object, "[");
    for (int i = 0; i < count; ++i) {
        char id[80];
        if (!read_input("Flight ID: ", id, sizeof(id)) || !*id) return false;
        if (i) buffer_add(object, ",");
        buffer_string(object, id);
    }
    buffer_add(object, "]");
    return !object->failed;
}

static bool trip_book(Buffer *object)
{
    int count;
    if (!ask(object, "outboundFlightId", "Outbound flight ID: ", false) ||
        !ask(object, "returnFlightId", "Return flight ID (Enter for one way): ", true) ||
        !ask_class(object, true) || !read_count("Passengers [1-9]: ", 1, 9, &count)) return false;
    member(object, "passengers");
    buffer_add(object, "[");
    for (int i = 0; i < count; ++i) {
        printf("Passenger %d\n", i + 1);
        buffer_add(object, i ? ",{": "{");
        if (!ask(object, "fullName", "Full name: ", false) ||
            !ask(object, "dob", "Date of birth (YYYY-MM-DD): ", false) ||
            !ask(object, "idNumber", "Identity number: ", false)) return false;
        buffer_add(object, "}");
    }
    buffer_add(object, "]");
    return !object->failed && confirm("Buy these tickets using your balance? [y/N]: ");
}

static bool update_flight(Buffer *object)
{
    char action[24];
    if (!ask(object, "flightId", "Flight ID: ", false) ||
        !read_input("Action [DELAY, RESCHEDULE, CANCEL]: ", action, sizeof(action))) return false;
    string_member(object, "action", action);
    if (strcmp(action, "DELAY") == 0) {
        int delay;
        if (!read_count("Delay in minutes: ", 1, 10080, &delay)) return false;
        member(object, "delayMinutes");
        buffer_format(object, "%d", delay);
    } else if (strcmp(action, "RESCHEDULE") == 0) {
        if (!ask(object, "newDepartAt", "Departure (YYYY-MM-DDTHH:MM:SS+07:00): ", false) ||
            !ask(object, "newArriveAt", "Arrival (YYYY-MM-DDTHH:MM:SS+07:00): ", false)) return false;
    } else if (strcmp(action, "CANCEL") != 0) {
        fputs("Enter DELAY, RESCHEDULE, or CANCEL.\n", stderr);
        return false;
    }
    return ask(object, "reason", "Reason (optional): ", true) && confirm("Apply flight update? [y/N]: ");
}

static bool payload(Action action, Buffer *object)
{
    switch (action) {
    case REGISTER: return credentials(object, true);
    case LOGIN: return credentials(object, false);
    case SEARCH: return trip_search(object);
    case COMPARE: return trip_compare(object);
    case BOOK: return trip_book(object);
    case LIST: return ask(object, "status", "Status [TICKETED, CANCELLED, FLIGHT_CANCELLED] (optional): ", true);
    case GET:
    case PRINT: return ask(object, "bookingCode", "Booking code: ", false);
    case CANCEL: return ask(object, "bookingCode", "Booking code: ", false) && confirm("Cancel booking? [y/N]: ");
    case CHANGE:
        return ask(object, "bookingCode", "Booking code: ", false) &&
               ask(object, "legType", "Leg [OUTBOUND, RETURN]: ", false) &&
               ask(object, "newFlightId", "Replacement flight ID: ", false) &&
               confirm("Confirm the flight change? [y/N]: ");
    case UPDATE: return update_flight(object);
    case LOGOUT:
    case INBOX: return true;
    }
    return false;
}

static const char *field_text(const Json *doc, int object, const char *key)
{
    return json_text(doc, json_get(doc, object, key));
}

static void pretty(Buffer *out, const Json *doc, int token, int depth)
{
    JsonType type = json_type(doc, token);
    if (type != JSON_OBJECT && type != JSON_ARRAY) {
        buffer_token(out, doc, token);
        return;
    }
    buffer_add(out, type == JSON_OBJECT ? "{" : "[");
    bool first = true;
    for (int child = json_first(doc, token); child != JSON_NONE; child = json_next(doc, child)) {
        if (!first) buffer_add(out, ",");
        first = false;
        buffer_format(out, "\n%*s", (depth + 1) * 2, "");
        if (type == JSON_OBJECT) {
            buffer_string(out, json_key(doc, child));
            buffer_add(out, ": ");
        }
        pretty(out, doc, child, depth + 1);
    }
    if (!first) buffer_format(out, "\n%*s", depth * 2, "");
    buffer_add(out, type == JSON_OBJECT ? "}" : "]");
}

static void save_ticket(const Json *doc, int data)
{
    const char *filename = field_text(doc, data, "filename");
    int lines = json_get(doc, data, "lines");
    if (!filename || strlen(filename) != 23 || strncmp(filename, "BK-", 3) || strcmp(filename + 19, ".txt") ||
        strspn(filename + 3, "0123456789abcdef") != 16 || json_type(doc, lines) != JSON_ARRAY) {
        fputs("The server supplied an invalid ticket file.\n", stderr);
        return;
    }
    for (int line = json_first(doc, lines); line != JSON_NONE; line = json_next(doc, line)) {
        if (!json_text(doc, line)) { fputs("The ticket has an invalid text line.\n", stderr); return; }
    }
    int copy = 0;
    char local[40];
    FILE *file;
    do {
        if (copy == 0) snprintf(local, sizeof(local), "%s", filename);
        else snprintf(local, sizeof(local), "%.19s-%d.txt", filename, copy);
        file = fopen(local, "wbx");
        ++copy;
    } while (!file && errno == EEXIST && copy <= 999);
    if (!file) { perror("Could not save ticket"); return; }
    for (int line = json_first(doc, lines); line != JSON_NONE; line = json_next(doc, line))
        fprintf(file, "%s\n", json_text(doc, line));
    bool saved = !ferror(file);
    if (fclose(file) != 0) saved = false;
    if (saved) printf("Saved %s\n", local);
    else {
        remove(local);
        fputs("Could not write the ticket file.\n", stderr);
    }
}

static bool display_message(Client *client, const Json *doc)
{
    const char *type = field_text(doc, 0, "type");
    const char *date = field_text(doc, 0, "date");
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
            if (!session || strlen(session) != sizeof(client->session) - 1) return false;
            memcpy(client->session, session, sizeof(client->session));
        } else if (*client->session ? (!session || strcmp(session, client->session))
                                   : json_type(doc, session_token) != JSON_NULL) return false;
        client->success = success;
        client->completed = true;
        client->pending = false;
    }
    Buffer output = {0};
    if (push) buffer_add(&output, "\nFlight notification\n");
    else {
        buffer_string(&output, code);
        const char *message = field_text(doc, 0, "message");
        if (message) {
            buffer_add(&output, " ");
            buffer_string(&output, message);
        }
        buffer_add(&output, "\n");
    }
    pretty(&output, doc, data, 0);
    if (!output.failed) puts(output.text);
    else fputs("The response is too large to format in the terminal.\n", stderr);
    buffer_free(&output);
    if (!push && client->success && client->command->action == PRINT) save_ticket(doc, data);
    return true;
}

static void *receive_messages(void *argument)
{
    Client *client = argument;
    LineReader reader = {0};
    for (;;) {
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

static bool send_request(Client *client, const Command *command, const Buffer *data)
{
    mutex_lock(&client->lock);
    if (!client->running || !random_hex(client->id, 16)) {
        mutex_unlock(&client->lock);
        return false;
    }
    client->pending = true;
    client->completed = false;
    client->command = command;
    time_format(time_now(), client->date);
    snprintf(client->expected_type, sizeof(client->expected_type), "%s_RESP", command->type);
    Buffer frame = {0};
    buffer_add(&frame, "{");
    string_member(&frame, "type", command->type);
    string_member(&frame, "id", client->id);
    string_member(&frame, "sessionId", *client->session ? client->session : NULL);
    string_member(&frame, "date", client->date);
    member(&frame, "data");
    buffer_add(&frame, data->text);
    buffer_add(&frame, "}\n");
    mutex_unlock(&client->lock);
    bool sent = !frame.failed && net_send(client->socket, frame.text, frame.length);
    buffer_free(&frame);
    if (!sent) return false;

    long long until = monotonic_ms() + 15000;
    while (monotonic_ms() < until) {
        mutex_lock(&client->lock);
        bool completed = client->completed, running = client->running;
        mutex_unlock(&client->lock);
        if (completed) return true;
        if (!running) return false;
        sleep_ms(20);
    }
    return false;
}

static const Command *lookup(const char *text)
{
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i) {
        if (strcmp(text, commands[i].command) == 0) return &commands[i];
    }
    return NULL;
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
    Client client = {.socket = net_connect(address, port), .lock = MUTEX_INIT, .running = true};
    if (client.socket == BAD_SOCKET) {
        fprintf(stderr, "Could not connect to %s:%s.\n", address, port);
        net_stop();
        return 1;
    }
    Thread receiver;
    if (!thread_start(&receiver, receive_messages, &client)) {
        fputs("Could not start the socket receiver.\n", stderr);
        net_close(client.socket);
        net_stop();
        return 1;
    }
#ifdef _WIN32
    UINT input_page = GetConsoleCP(), output_page = GetConsoleOutputCP();
    SetConsoleCP(CP_UTF8);
    SetConsoleOutputCP(CP_UTF8);
#endif
    printf("Connected to %s:%s\n", address, port);
    show_commands();
    char input[80];
    int status = 0;
    while (read_input("flight> ", input, sizeof(input))) {
        if (!*input) continue;
        if (strcmp(input, "quit") == 0) break;
        if (strcmp(input, "help") == 0) { show_commands(); continue; }
        const Command *command = lookup(input);
        if (!command) { fputs("Unknown command. Enter help for the command list.\n", stderr); continue; }
        Buffer body = {0};
        buffer_add(&body, "{");
        bool ready = payload(command->action, &body);
        buffer_add(&body, "}");
        if (body.failed) fputs("Could not encode the request.\n", stderr);
        bool send = ready && !body.failed;
        bool completed = !send || send_request(&client, command, &body);
        buffer_free(&body);
        if (!completed) {
            fprintf(stderr, "No reply received. Last request ID: %s\n", client.id);
            status = 1;
            break;
        }
        if (send && command->action == LOGOUT && client.success) break;
    }
    net_shutdown(client.socket);
    thread_join(receiver);
    net_close(client.socket);
    net_stop();
#ifdef _WIN32
    if (input_page) SetConsoleCP(input_page);
    if (output_page) SetConsoleOutputCP(output_page);
#endif
    return status;
}
