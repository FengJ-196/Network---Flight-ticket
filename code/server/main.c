#include "handlers.h"
#include "mail.h"
#include "timeutil.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_CONNECTIONS = 64, FRAME_DEADLINE_MS = 15000, IDLE_DEADLINE_MS = 600000 };

typedef struct {
    Socket socket;
    unsigned long number;
    Session session;
} Connection;

static Store database = {.lock = MUTEX_INIT};
static Mutex connections_lock = MUTEX_INIT;
static Mutex log_lock = MUTEX_INIT;
static unsigned connection_count;
static unsigned long next_connection;

static void log_event(const Connection *connection, const char *direction, const char *type,
                      const char *code, size_t bytes)
{
    char date[TIMESTAMP_SIZE];
    time_format(time_now(), date);
    mutex_lock(&log_lock);
    fprintf(stdout, "%s conn=%lu %s type=%s code=%s bytes=%zu\n", date, connection->number, direction,
            type ? type : "-", code ? code : "-", bytes);
    fflush(stdout);
    mutex_unlock(&log_lock);
}

static bool send_frame(Connection *connection, const char *type, const char *code, const Buffer *frame)
{
    bool sent = !frame->failed && net_send(connection->socket, frame->text, frame->length) &&
                net_send(connection->socket, "\n", 1);
    log_event(connection, sent ? "TX" : "TX_FAILURE", type, code, frame->length);
    return sent;
}

static bool valid_label(const char *value, size_t maximum)
{
    if (!value || !*value || strlen(value) > maximum) return false;
    for (const unsigned char *p = (const unsigned char *)value; *p; ++p) {
        if (*p < 0x20 || *p == 0x7f) return false;
    }
    return true;
}

static bool respond(Connection *connection, const char *type, const char *id, const char *session,
                    const char *date, const Reply *reply)
{
    char response_type[TYPE_SIZE + sizeof("_RESP")], timestamp[TIMESTAMP_SIZE];
    if (type) snprintf(response_type, sizeof(response_type), "%s_RESP", type);
    else memcpy(response_type, "ERROR_RESP", sizeof("ERROR_RESP"));
    if (!date) {
        time_format(time_now(), timestamp);
        date = timestamp;
    }
    Buffer frame = {0};
    buffer_add(&frame, "{\"type\":");
    buffer_string(&frame, response_type);
    buffer_add(&frame, ",\"id\":");
    buffer_string(&frame, id);
    buffer_add(&frame, ",\"sessionId\":");
    buffer_string(&frame, session);
    buffer_add(&frame, ",\"date\":");
    buffer_string(&frame, date);
    buffer_add(&frame, ",\"code\":");
    buffer_string(&frame, reply->code);
    if (reply->message) {
        buffer_add(&frame, ",\"message\":");
        buffer_string(&frame, reply->message);
    }
    buffer_add(&frame, ",\"data\":");
    if (reply->field) {
        buffer_add(&frame, "{\"field\":");
        buffer_string(&frame, reply->field);
        buffer_add(&frame, "}");
    } else buffer_add(&frame, reply->data.text ? reply->data.text : "{}");
    buffer_add(&frame, "}");
    bool sent = send_frame(connection, response_type, reply->code, &frame);
    buffer_free(&frame);
    return sent;
}

static const char *bad_envelope(const Json *doc, const char *type, const char *id, int session_field,
                                const char *session_id, const char *date, int data)
{
    long long epoch;
    if (!command_name(type)) return "type";
    if (!valid_label(id, ID_SIZE - 1)) return "id";
    if (json_type(doc, session_field) != JSON_NULL && !valid_label(session_id, SESSION_SIZE - 1)) return "sessionId";
    if (!valid_label(date, 40) || !time_timestamp(date, &epoch)) return "date";
    if (json_type(doc, data) != JSON_OBJECT) return "data";
    for (int field = json_first(doc, 0); field != JSON_NONE; field = json_next(doc, field)) {
        if (field == session_field || field == data) continue;
        const char *key = json_key(doc, field);
        if (strcmp(key, "type") && strcmp(key, "id") && strcmp(key, "date")) return "envelope";
    }
    return NULL;
}

static bool process_line(Connection *connection, const Buffer *line)
{
    Json doc;
    if (!json_parse(&doc, line->text, line->length)) {
        json_free(&doc);
        Reply reply = {.code = "E_BAD_JSON", .message = "Malformed JSON or invalid UTF-8."};
        log_event(connection, "RX", NULL, reply.code, line->length);
        return respond(connection, NULL, NULL, NULL, NULL, &reply);
    }
    const char *type = json_text(&doc, json_get(&doc, 0, "type"));
    const char *id = json_text(&doc, json_get(&doc, 0, "id"));
    int session_field = json_get(&doc, 0, "sessionId");
    const char *session_id = json_text(&doc, session_field);
    const char *date = json_text(&doc, json_get(&doc, 0, "date"));
    int data = json_get(&doc, 0, "data");
    Reply reply = {.code = "OK"};
    const char *error_field = bad_envelope(&doc, type, id, session_field, session_id, date, data);
    if (error_field) {
        reply.code = "E_VALIDATION";
        reply.message = "Missing or invalid envelope field.";
        reply.field = error_field;
        long long epoch;
        if (!command_name(type)) type = NULL;
        if (!valid_label(id, ID_SIZE - 1)) id = NULL;
        if (!valid_label(session_id, SESSION_SIZE - 1)) session_id = NULL;
        if (!valid_label(date, 40) || !time_timestamp(date, &epoch)) date = NULL;
    }
    log_event(connection, "RX", type, error_field ? reply.code : NULL, line->length);
    if (!error_field)
        session_id = handle_request(&database, &connection->session, &doc, type, id, session_id, data, &reply);
    bool sent = respond(connection, type, id, session_id, date, &reply);
    buffer_free(&reply.data);
    json_free(&doc);
    return sent && !reply.close;
}

static bool push_notifications(Connection *connection)
{
    if (!connection->session.user || connection->session.admin) return true;
    for (int i = 0; i < 8; ++i) {
        Buffer frame = {0};
        notifications_after(&database, &connection->session, &frame);
        bool available = frame.length != 0;
        bool sent = !frame.failed && (!available || send_frame(connection, "NOTIFY", NULL, &frame));
        buffer_free(&frame);
        if (!sent) return false;
        if (!available) break;
    }
    return true;
}

static void *serve_connection(void *argument)
{
    Connection *connection = argument;
    LineReader reader = {0};
    long long activity = monotonic_ms();
    log_event(connection, "CONNECT", NULL, NULL, 0);
    for (;;) {
        long long now = monotonic_ms();
        if ((reader.started && now - reader.started > FRAME_DEADLINE_MS) || now - activity > IDLE_DEADLINE_MS) {
            log_event(connection, "TIMEOUT", NULL, NULL, reader.line.length);
            break;
        }
        LineResult result = net_line(connection->socket, &reader, 250);
        if (result == LINE_READY) {
            if (monotonic_ms() - reader.started > FRAME_DEADLINE_MS) {
                log_event(connection, "TIMEOUT", NULL, NULL, reader.line.length);
                break;
            }
            if (!process_line(connection, &reader.line)) break;
            net_line_clear(&reader);
            activity = monotonic_ms();
        } else if (result == LINE_TOO_LONG) {
            Reply reply = {.code = "E_VALIDATION", .message = "Message exceeds the maximum frame size.", .field = "frame"};
            log_event(connection, "RX", NULL, reply.code, reader.line.length);
            respond(connection, NULL, NULL, NULL, NULL, &reply);
            break;
        } else if (result != LINE_AGAIN) break;
        if (!push_notifications(connection)) break;
    }
    log_event(connection, "DISCONNECT", NULL, NULL, 0);
    buffer_free(&reader.line);
    net_close(connection->socket);
    free(connection);
    mutex_lock(&connections_lock);
    --connection_count;
    mutex_unlock(&connections_lock);
    return NULL;
}

static void accept_client(Socket socket)
{
    mutex_lock(&connections_lock);
    if (connection_count == MAX_CONNECTIONS) {
        mutex_unlock(&connections_lock);
        net_close(socket);
        return;
    }
    Connection *connection = calloc(1, sizeof(*connection));
    if (connection) {
        connection->number = ++next_connection;
        connection->socket = socket;
        Thread thread;
        ++connection_count;
        if (thread_start(&thread, serve_connection, connection)) {
            thread_detach(thread);
            mutex_unlock(&connections_lock);
            return;
        }
        --connection_count;
        free(connection);
    }
    mutex_unlock(&connections_lock);
    net_close(socket);
}

int main(int argc, char **argv)
{
    if (argc >= 2 && strcmp(argv[1], "--init-db") == 0) {
        if (argc != 3) {
            fprintf(stderr, "Usage: %s --init-db database\n", argv[0]);
            return 2;
        }
        if (!store_open(&database, argv[2])) return 1;
        store_close(&database);
        printf("Database initialized: %s\n", argv[2]);
        return 0;
    }
    if (argc > 4) {
        fprintf(stderr, "Usage: %s [bind-address [port [database]]]\n", argv[0]);
        return 2;
    }
    const char *address = argc > 1 ? argv[1] : "127.0.0.1";
    const char *port = argc > 2 ? argv[2] : "9000";
    const char *path = argc > 3 ? argv[3] : "flight.db";
    if (!net_start()) { fputs("Could not initialize sockets.\n", stderr); return 1; }
    Socket listener = net_listen(address, port);
    if (listener == BAD_SOCKET) {
        fprintf(stderr, "Could not listen on %s:%s.\n", address, port);
        net_stop();
        return 1;
    }
    if (!store_open(&database, path)) {
        net_close(listener);
        net_stop();
        return 1;
    }
    printf("Flight server listening on %s:%s\n", address, port);
    Statement *row = store_query(&database, "SELECT min(depart) FROM flights WHERE origin='HAN' AND depart>? "
                                "AND status<>'CANCELLED'", "t", time_now());
    if (store_row(&database, row) && store_int(row, 0)) {
        char date[TIMESTAMP_SIZE];
        time_format(store_int(row, 0), date);
        printf("First available demo route date for HAN to SGN: %.10s\n", date);
    }
    store_end(&database, row);
    fflush(stdout);
    mail_start(&database);
    for (;;) {
        Socket socket = net_accept(listener);
        if (socket != BAD_SOCKET) accept_client(socket);
        else sleep_ms(100);
    }
}
