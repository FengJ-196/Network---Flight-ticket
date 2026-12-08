#include "handlers.h"
#include "demo.h"
#include "gmail.h"
#include "mail.h"
#include "protocol.h"
#include "timeutil.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_CONNECTIONS = 64, FRAME_DEADLINE_MS = 15000, IDLE_DEADLINE_MS = 600000 };

typedef struct {
    Socket socket;
    char client_address[NET_ENDPOINT_SIZE], server_address[NET_ENDPOINT_SIZE];
    Session session;
} Connection;

static Store database = {.lock = MUTEX_INIT};
static Mutex connections_lock = MUTEX_INIT;
static Mutex log_lock = MUTEX_INIT;
static FILE *traffic_log;
static unsigned connection_count;

typedef enum { RECEIVED, SENT, SEND_FAILED, FRAME_TOO_LONG, CONNECTED, TIMED_OUT, DISCONNECTED } TrafficEvent;

static const char *traffic_heading(TrafficEvent event, const char *type)
{
    if (event == RECEIVED || event == FRAME_TOO_LONG) return "REQUEST RECEIVED";
    bool notification = type && !strcmp(type, "NOTIFY");
    if (event == SENT) return notification ? "NOTIFICATION SENT" : "RESPONSE SENT";
    if (event == SEND_FAILED) return notification ? "NOTIFICATION SEND FAILED" : "RESPONSE SEND FAILED";
    return NULL;
}

static void log_event(const Connection *connection, TrafficEvent event, const char *type,
                      const char *code, size_t bytes, const Json *body)
{
    char date[TIMESTAMP_SIZE];
    time_format(time_now(), date);
    Buffer pretty = {0}, compact = {0};
    if (body) {
        buffer_log_json(&compact, body, false);
        buffer_log_json(&pretty, body, true);
    }
    static const char *const labels[] = {
        [RECEIVED] = "", [SENT] = "", [SEND_FAILED] = " SEND_FAILED", [FRAME_TOO_LONG] = " FRAME_TOO_LONG",
        [CONNECTED] = " CONNECT", [TIMED_OUT] = " TIMEOUT", [DISCONNECTED] = " DISCONNECT"
    };
    bool sending = event == SENT || event == SEND_FAILED;
    bool receiving = event == RECEIVED || event == FRAME_TOO_LONG;
    char metadata[320];
    snprintf(metadata, sizeof(metadata), "%s <%s> %s %s <%s> %s%s type=%s code=%s bytes=%zu",
             date, sending ? "server" : "client", sending ? connection->server_address : connection->client_address,
             sending || receiving ? "->" : "<->", sending ? "client" : "server",
             sending ? connection->client_address : connection->server_address, labels[event],
             type ? type : "-", code ? code : "-", bytes);
    const char *heading = traffic_heading(event, type);

    mutex_lock(&log_lock);
    if (heading) printf("\n----------------------\n%s\n", heading);
    puts(metadata);
    if (body) puts(!pretty.failed ? pretty.text : !compact.failed ? compact.text : "[payload unavailable]");
    if (heading) puts("----------------------");
    fflush(stdout);

    fputs(metadata, traffic_log);
    if (body && !compact.failed) {
        fputs(" message=", traffic_log);
        fputs(compact.text, traffic_log);
    }
    fputc('\n', traffic_log);
    if (fflush(traffic_log) != 0 || ferror(traffic_log)) {
        perror("Could not write flight.log");
        clearerr(traffic_log);
    }
    mutex_unlock(&log_lock);
    buffer_free(&pretty);
    buffer_free(&compact);
}

static bool send_frame(Connection *connection, const char *type, const char *code, const Buffer *frame)
{
    bool sent = !frame->failed && net_send(connection->socket, frame->text, frame->length) &&
                net_send(connection->socket, "\n", 1);
    Json doc = {0};
    bool parsed = !frame->failed && json_parse(&doc, frame->text, frame->length);
    log_event(connection, sent ? SENT : SEND_FAILED, type, code, frame->length, parsed ? &doc : NULL);
    json_free(&doc);
    return sent;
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
    buffer_envelope(&frame, response_type, id, session, date);
    buffer_string_member(&frame, "code", reply->code);
    if (reply->message) buffer_string_member(&frame, "message", reply->message);
    buffer_member(&frame, "data");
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
    if (!protocol_text(id, 1, ID_SIZE - 1)) return "id";
    if (json_type(doc, session_field) != JSON_NULL && !protocol_text(session_id, 1, SESSION_SIZE - 1)) return "sessionId";
    if (!protocol_text(date, 1, 40) || !time_timestamp(date, &epoch)) return "date";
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
        log_event(connection, RECEIVED, NULL, reply.code, line->length, NULL);
        return respond(connection, NULL, NULL, NULL, NULL, &reply);
    }
    const char *type = json_text_field(&doc, 0, "type");
    const char *id = json_text_field(&doc, 0, "id");
    int session_field = json_get(&doc, 0, "sessionId");
    const char *session_id = json_text(&doc, session_field);
    const char *date = json_text_field(&doc, 0, "date");
    int data = json_get(&doc, 0, "data");
    Reply reply = {.code = "OK"};
    const char *error_field = bad_envelope(&doc, type, id, session_field, session_id, date, data);
    if (error_field) {
        reply.code = "E_VALIDATION";
        reply.message = "Missing or invalid envelope field.";
        reply.field = error_field;
        long long epoch;
        if (!command_name(type)) type = NULL;
        if (!protocol_text(id, 1, ID_SIZE - 1)) id = NULL;
        if (!protocol_text(session_id, 1, SESSION_SIZE - 1)) session_id = NULL;
        if (!protocol_text(date, 1, 40) || !time_timestamp(date, &epoch)) date = NULL;
    }
    log_event(connection, RECEIVED, type, error_field ? reply.code : NULL, line->length, &doc);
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
    log_event(connection, CONNECTED, NULL, NULL, 0, NULL);
    for (;;) {
        long long now = monotonic_ms();
        if ((reader.started && now - reader.started > FRAME_DEADLINE_MS) || now - activity > IDLE_DEADLINE_MS) {
            log_event(connection, TIMED_OUT, NULL, NULL, reader.line.length, NULL);
            break;
        }
        LineResult result = net_line(connection->socket, &reader, 250);
        if (result == LINE_READY) {
            if (monotonic_ms() - reader.started > FRAME_DEADLINE_MS) {
                log_event(connection, TIMED_OUT, NULL, NULL, reader.line.length, NULL);
                break;
            }
            if (!process_line(connection, &reader.line)) break;
            net_line_clear(&reader);
            activity = monotonic_ms();
        } else if (result == LINE_TOO_LONG) {
            Reply reply = {.code = "E_VALIDATION", .message = "Message exceeds the maximum frame size.", .field = "frame"};
            log_event(connection, FRAME_TOO_LONG, NULL, reply.code, reader.line.length, NULL);
            respond(connection, NULL, NULL, NULL, NULL, &reply);
            break;
        } else if (result != LINE_AGAIN) break;
        if (!push_notifications(connection)) break;
    }
    log_event(connection, DISCONNECTED, NULL, NULL, 0, NULL);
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
        net_endpoint(socket, true, connection->client_address);
        net_endpoint(socket, false, connection->server_address);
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
    if (argc >= 2 && !strncmp(argv[1], "--gmail-", 8)) return gmail_command(argc, argv);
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
    traffic_log = fopen("flight.log", "ab");
    if (!traffic_log) {
        perror("Could not open flight.log");
        net_close(listener);
        net_stop();
        return 1;
    }
    if (!store_open(&database, path)) {
        fclose(traffic_log);
        net_close(listener);
        net_stop();
        return 1;
    }
    printf("Flight server listening on %s:%s\n", address, port);
    puts("Traffic log: flight.log (server working directory)");
    printf("Demo timetable: %s through %s, %zu passenger airports.\n",
           DEMO_START, DEMO_END, AIRPORT_COUNT);
    Statement *row = store_query(&database, "SELECT min(depart) FROM flights WHERE origin='HAN' AND destination='SGN' AND depart>? "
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
