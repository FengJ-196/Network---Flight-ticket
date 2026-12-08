#include "gmail.h"
#include "net.h"
#include "crypto.h"
#include "sha256.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <shellapi.h>
#define same_case _stricmp
#else
#include <strings.h>
#include <unistd.h>
#include <sys/select.h>
#include <sys/wait.h>
#define same_case strcasecmp
#endif
#define SEND_SCOPE "https://www.googleapis.com/auth/gmail.send"
#ifndef GMAIL_AUTH_TIMEOUT_MS
#define GMAIL_AUTH_TIMEOUT_MS 300000
#endif
#define OK_HTTP(code) ((code) >= 200 && (code) < 300)

typedef struct { Buffer data; Json doc; } Document;
typedef struct { const char *id, *secret; } Client;
static const char *field(Document *d, int object, const char *key)
{
    const char *s = json_text_field(&d->doc, object, key);
    return s ? s : "";
}

static void release(Document *d)
{
    json_free(&d->doc);
    buffer_free(&d->data);
}

static bool parse(Document *d)
{
    const char *text = d->data.text;
    if (d->data.failed || !text) return false;
    size_t length = d->data.length;
    if (length >= 3 && !memcmp(text, "\xef\xbb\xbf", 3)) { text += 3; length -= 3; }
    return json_parse(&d->doc, text, length) && json_type(&d->doc, 0) == JSON_OBJECT;
}

static bool read_stream(FILE *f, Document *d, size_t limit)
{
    char chunk[2048];
    size_t n;
    while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0) {
        if (n > limit - d->data.length) return false;
        buffer_bytes(&d->data, chunk, n);
        if (d->data.failed) return false;
    }
    return !ferror(f) && parse(d);
}

#ifdef _WIN32
static wchar_t *wide_path(const char *path)
{
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    wchar_t *result = length ? calloc(length, sizeof(*result)) : NULL;
    if (result) MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, result, length);
    return result;
}
static FILE *read_file(const char *path)
{
    wchar_t *name = wide_path(path);
    FILE *file = name ? _wfopen(name, L"rb") : NULL;
    free(name);
    return file;
}
static void env_path(Buffer *out, const wchar_t *key)
{
    const wchar_t *value = _wgetenv(key);
    if (!value || !*value) return;
    int n = WideCharToMultiByte(CP_UTF8, 0, value, -1, NULL, 0, NULL, NULL);
    char *copy = n ? malloc(n) : NULL;
    if (copy && WideCharToMultiByte(CP_UTF8, 0, value, -1, copy, n, NULL, NULL)) buffer_add(out, copy);
    else out->failed = true;
    free(copy);
}
#else
static FILE *read_file(const char *path) { return fopen(path, "rb"); }
#endif

static Buffer profile_path(void)
{
    Buffer path = {0};
#ifdef _WIN32
    env_path(&path, L"FLIGHT_GMAIL_PROFILE");
    if (path.length || path.failed) return path;
    env_path(&path, L"LOCALAPPDATA");
    if (!path.length) {
        env_path(&path, L"USERPROFILE");
        if (path.length) buffer_add(&path, "/AppData/Local");
    }
#else
    const char *custom = getenv("FLIGHT_GMAIL_PROFILE"), *root = getenv("XDG_CONFIG_HOME");
    if (custom && *custom) { buffer_add(&path, custom); return path; }
    if (root && *root) buffer_add(&path, root);
    else if ((root = getenv("HOME")) && *root) buffer_format(&path, "%s/.config", root);
#endif
    if (path.length) buffer_add(&path, "/FlightTicket/gmail-oauth.json");
    else path.failed = true;
    return path;
}

bool gmail_configured(void)
{
    Buffer path = profile_path();
    FILE *f = path.failed ? NULL : read_file(path.text);
    bool exists = f != NULL;
    if (f) fclose(f);
    buffer_free(&path);
    return exists;
}

static bool load(const char *path, Document *d)
{
    FILE *f = read_file(path);
    if (!f) return false;
    bool ok = read_stream(f, d, FRAME_MAX);
    fclose(f);
    return ok;
}

static bool address(const char *s)
{
    const char *at = strchr(s, '@');
    if (!at || at == s || at - s > 64 || strlen(s) > 254) return false;
    for (const char *p = s; p < at; ++p)
        if (!isalnum((unsigned char)*p) && !strchr("._+-", *p)) return false;
    const char *dot = strrchr(at + 1, '.');
    if (!dot || dot == at + 1 || strlen(dot + 1) < 2) return false;
    for (const char *p = at + 1; *p; ++p)
        if (!isalnum((unsigned char)*p) && *p != '.' && *p != '-') return false;
    for (const char *p = dot + 1; *p; ++p) if (!isalpha((unsigned char)*p)) return false;
    return true;
}

static bool client_from(Document *doc, const char *key, Client *client)
{
    int object = json_get(&doc->doc, 0, key);
    client->id = field(doc, object, "client_id");
    client->secret = field(doc, object, "client_secret");
    size_t prefix = strspn(client->id, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_");
    return prefix && !strcmp(client->id + prefix, ".apps.googleusercontent.com") && *client->secret;
}

static void form_field(Buffer *body, const char *key, const char *value)
{
    if (body->length) buffer_add(body, "&");
    buffer_format(body, "%s=", key);
    for (const unsigned char *p = (const unsigned char *)value; *p; ++p) {
        if (isalnum(*p) || strchr("-_.~", *p)) buffer_bytes(body, (const char *)p, 1);
        else buffer_format(body, "%%%02X", *p);
    }
}

static void base64url(Buffer *result, const unsigned char *bytes, size_t length)
{
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    unsigned bits = 0, n = 0;
    for (size_t i = 0; i < length; ++i) {
        bits = (bits << 8) | bytes[i];
        n += 8;
        while (n >= 6) {
            n -= 6;
            buffer_bytes(result, alphabet + ((bits >> n) & 63), 1);
        }
    }
    if (n) buffer_bytes(result, alphabet + ((bits << (6 - n)) & 63), 1);
}

static Delivery fetch_token(Client client, Buffer *form, Document *token)
{
    form_field(form, "client_id", client.id);
    form_field(form, "client_secret", client.secret);
    int status = form->failed ? 0 : gmail_request(GOOGLE_TOKEN, NULL, form->text, &token->data);
    if (status == 400 || status == 401 || status == 403) return MAIL_AUTH_NEEDED;
    if (!OK_HTTP(status) || !parse(token) || same_case(field(token, 0, "token_type"), "bearer")) return MAIL_RETRY;
    const char *access = field(token, 0, "access_token");
    return *access && !strpbrk(access, "\r\n") ? MAIL_SENT : MAIL_RETRY;
}

static bool throttled(Document *result)
{
    int err = json_get(&result->doc, 0, "error");
    const char *keys[] = {"errors", "details"};
    for (size_t k = 0; k < 2; ++k) {
        int list = json_get(&result->doc, err, keys[k]);
        for (int i = json_first(&result->doc, list); i != JSON_NONE; i = json_next(&result->doc, i)) {
            const char *s = field(result, i, "reason");
            char lower[128];
            size_t len = strlen(s);
            if (len >= sizeof(lower)) continue;
            for (size_t j = 0; j <= len; ++j) lower[j] = (char)tolower((unsigned char)s[j]);
            if (strstr(lower, "ratelimit") || strstr(lower, "rate_limit") || strstr(lower, "dailylimit") ||
                strstr(lower, "daily_limit") || strstr(lower, "quota")) return true;
        }
    }
    return false;
}

Delivery gmail_send(const char *recipient, const char *ticket)
{
    if (!recipient || !ticket || !address(recipient) || strlen(ticket) != 18 ||
        strncmp(ticket, "T-", 2) || strspn(ticket+2, "0123456789abcdef") != 16) return MAIL_RETRY;
    Buffer path = profile_path(), form = {0}, message = {0}, payload = {0};
    Document profile = {0}, token = {0}, reply = {0};
    Client client;
    Delivery result = MAIL_AUTH_NEEDED;
    if (path.failed || !load(path.text, &profile) || !client_from(&profile, "client", &client)) goto done;
    const char *sender = field(&profile, 0, "sender"), *refresh = field(&profile, 0, "refreshToken");
    if (!address(sender) || !*refresh) goto done;
    form_field(&form, "grant_type", "refresh_token");
    form_field(&form, "refresh_token", refresh);
    result = fetch_token(client, &form, &token);
    if (result != MAIL_SENT) goto done;
    char date[64];
    time_t now = time(NULL);
    struct tm utc;
#ifdef _WIN32
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    strftime(date, sizeof(date), "%a, %d %b %Y %H:%M:%S +0000", &utc);
    buffer_format(&message, "From: %s\r\nTo: %s\r\nDate: %s\r\nSubject: Your flight ticket %s\r\n"
                  "MIME-Version: 1.0\r\nContent-Type: text/plain; charset=UTF-8\r\n\r\nTicket code: %s\r\n",
                  sender, recipient, date, ticket, ticket);
    buffer_add(&payload, "{\"raw\":\"");
    if (!message.failed) base64url(&payload, (const unsigned char *)message.text, message.length);
    buffer_add(&payload, "\"}");
    int status = message.failed || payload.failed ? 0 :
        gmail_request(GOOGLE_SEND, field(&token, 0, "access_token"), payload.text, &reply.data);
    bool valid = parse(&reply);
    if (status == 401 || (status == 403 && !(valid && throttled(&reply)))) result = MAIL_AUTH_NEEDED;
    else result = OK_HTTP(status) && valid && *field(&reply, 0, "id") ? MAIL_SENT : MAIL_RETRY;
done:
    buffer_free(&path); buffer_free(&form); buffer_free(&message); buffer_free(&payload);
    release(&profile); release(&token); release(&reply);
    return result;
}

/* Write beside the destination, then publish atomically. Migration must never replace an existing profile. */
static bool write_private(const char *path, const char *bytes, size_t length, bool replace)
{
    Buffer temp = {0};
    char suffix[33];
    if (!random_hex(suffix, 16)) return false;
    buffer_format(&temp, "%s.%s", path, suffix);
    if (temp.failed) { buffer_free(&temp); return false; }
    bool ok = false;
#ifdef _WIN32
    wchar_t *name = wide_path(path), *tmp = wide_path(temp.text);
    if (name && tmp) {
        for (wchar_t *p = name + 1; *p; ++p) {
            if ((*p == L'/' || *p == L'\\') && p[-1] != L':') {
                wchar_t old = *p; *p = 0; _wmkdir(name); *p = old;
            }
        }
        HANDLE f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            DWORD n;
            ok = WriteFile(f, bytes, (DWORD)length, &n, NULL) && n == length && FlushFileBuffers(f);
            if (!CloseHandle(f)) ok = false;
            if (ok) ok = MoveFileExW(tmp, name, MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0));
            if (!ok) DeleteFileW(tmp);
        }
    }
    free(name); free(tmp);
#else
    for (char *p = temp.text + 1; *p; ++p) if (*p == '/') {
        *p = 0; mkdir(temp.text, 0700); *p = '/';
    }
    int fd = open(temp.text, O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (fd >= 0) {
        FILE *f = fdopen(fd, "wb");
        if (f) {
            ok = fwrite(bytes, 1, length, f) == length;
            if (fclose(f)) ok = false;
        } else close(fd);
        if (ok) ok = (replace ? rename(temp.text, path) : link(temp.text, path)) == 0;
        unlink(temp.text);
    }
#endif
    buffer_free(&temp);
    return ok;
}

static bool save_profile(const char *path, Client client, const char *sender, const char *refresh, bool replace)
{
    if (!address(sender) || !*refresh) return false;
    Buffer record = {0};
    buffer_add(&record, "{\"client\":{");
    buffer_string_member(&record, "client_id", client.id);
    buffer_string_member(&record, "client_secret", client.secret);
    buffer_add(&record, "}");
    buffer_string_member(&record, "sender", sender);
    buffer_string_member(&record, "refreshToken", refresh);
    buffer_add(&record, "}\n");
    bool saved = !record.failed && write_private(path, record.text, record.length, replace);
    buffer_free(&record);
    return saved;
}

static int migrate_profile(const char *path)
{
    Document config = {0}, legacy = {0};
    Client client;
    bool ok = load("google-oauth-client.json", &config) && client_from(&config, "installed", &client) &&
        load("gmail-oauth-token.json", &legacy) && !strcmp(field(&legacy, 0, "clientId"), client.id) &&
        save_profile(path, client, field(&legacy, 0, "sender"), field(&legacy, 0, "refreshToken"), false);
    release(&config); release(&legacy);
    return ok ? 0 : 2;
}

static bool decode(char *value)
{
    char *out = value;
    for (char *p = value; *p; ++p) {
        if (*p == '%') {
            if (!isxdigit((unsigned char)p[1]) || !isxdigit((unsigned char)p[2])) return false;
            char pair[3] = {p[1], p[2], 0};
            unsigned char c = (unsigned char)strtoul(pair, NULL, 16);
            if (c < 32 || c == 127) return false;
            *out++ = (char)c;
            p += 2;
        } else *out++ = *p == '+' ? ' ' : *p;
    }
    *out = 0;
    return true;
}

static bool has_scope(const char *scopes)
{
    size_t n = strlen(SEND_SCOPE);
    while (*scopes) {
        scopes += strspn(scopes, " \t");
        size_t len = strcspn(scopes, " \t");
        if (len == n && !strncmp(scopes, SEND_SCOPE, n)) return true;
        scopes += len;
    }
    return false;
}

/* Return 0 for unrelated/invalid HTTP requests, -1 for a declined grant, 1 for a code. */
static int callback(Socket peer, const char *host, const char *state, Buffer *code, Buffer *scope)
{
    LineReader reader = {0};
    Buffer query = {0};
    bool valid_host = false, ended = false;
    long long until = monotonic_ms() + 2000;
    for (int line = 0; line < 64; ++line) {
        int left = (int)(until - monotonic_ms());
        if (left <= 0 || net_line(peer, &reader, left) != LINE_READY || reader.line.length > 8192) break;
        char *text = reader.line.text;
        text[strcspn(text, "\r")] = 0;
        if (!line) {
            if (strncmp(text, "GET /?", 6)) break;
            char *end = strchr(text + 6, ' ');
            if (!end || strncmp(end, " HTTP/1.", 8)) break;
            *end = 0;
            buffer_add(&query, text + 6);
        } else if (!*text) { ended = true; break; }
        else {
            char *colon = strchr(text, ':');
            if (colon) {
                *colon++ = 0;
                if (!same_case(text, "Host")) {
                    if (valid_host || strcmp(colon + strspn(colon, " \t"), host)) break;
                    valid_host = true;
                }
            }
        }
        net_line_clear(&reader);
    }
    bool matched = false, denied = false, valid = valid_host && ended && !query.failed && query.text;
    char *p = query.text;
    while (valid && p && *p) {
        char *next = strchr(p, '&');
        if (next) *next++ = 0;
        char *v = strchr(p, '=');
        if (!v) { valid = false; break; }
        *v++ = 0;
        if (!decode(p) || !decode(v)) { valid = false; break; }
        if (!strcmp(p, "state")) {
            if (matched || strcmp(v, state)) valid = false;
            else matched = true;
        } else if (!strcmp(p, "code")) {
            if (code->text) valid = false;
            else buffer_add(code, v);
        } else if (!strcmp(p, "scope")) buffer_add(scope, v);
        else if (!strcmp(p, "error")) denied = true;
        p = next;
    }
    buffer_free(&query);
    buffer_free(&reader.line);
    if (!valid || !matched || scope->failed || code->failed) return 0;
    return denied || !code->length ? -1 : 1;
}

static void browser_open(const char *url)
{
#ifdef _WIN32
    if ((INT_PTR)ShellExecuteA(NULL, "open", url, NULL, NULL, SW_SHOWNORMAL) <= 32)
        fputs("Open the printed authorization URL in your browser.\n", stderr);
#else
    pid_t child = fork();
    if (child == 0) {
#ifdef __APPLE__
        execlp("open", "open", url, (char *)NULL);
#else
        execlp("xdg-open", "xdg-open", url, (char *)NULL);
#endif
        _exit(1);
    }
#endif
}

static int finish_authorize(const char *path, Client client, const char *redirect, const char *verifier,
                            const char *code, const char *scope)
{
    Buffer form = {0}, verified = {0};
    Document token = {0}, identity = {0};
    form_field(&form, "grant_type", "authorization_code");
    form_field(&form, "code", code);
    form_field(&form, "code_verifier", verifier);
    form_field(&form, "redirect_uri", redirect);
    Delivery result = fetch_token(client, &form, &token);
    const char *granted = json_text_field(&token.doc, 0, "scope");
    if (result == MAIL_SENT) {
        result = MAIL_AUTH_NEEDED;
        if (has_scope(granted ? granted : scope) && *field(&token, 0, "refresh_token")) {
            int status = gmail_request(GOOGLE_IDENTITY, field(&token, 0, "access_token"), NULL, &identity.data);
            if (OK_HTTP(status) && parse(&identity)) {
                int flag = json_get(&identity.doc, 0, "email_verified");
                if (json_type(&identity.doc, flag) == JSON_BOOL) buffer_token(&verified, &identity.doc, flag);
                if (verified.text && !strcmp(verified.text, "true") &&
                    save_profile(path, client, field(&identity, 0, "email"), field(&token, 0, "refresh_token"), true))
                    result = MAIL_SENT;
            }
        }
    }
    release(&identity); release(&token); buffer_free(&verified); buffer_free(&form);
    return result;
}

static int authorize(const char *path, const char *file, bool open_link)
{
    Document config = {0};
    Buffer challenge = {0}, params = {0}, url = {0};
    char state[65], verifier[65], endpoint[NET_ENDPOINT_SIZE], redirect[64];
    unsigned char digest[32];
    Client client;
    int result = MAIL_AUTH_NEEDED;
    Socket listener = BAD_SOCKET;
    if (!load(file ? file : path, &config) || !client_from(&config, file ? "installed" : "client", &client) ||
        !random_hex(state, 32) || !random_hex(verifier, 32) || !sha256_bytes(verifier, strlen(verifier), digest)) goto done;
    listener = net_listen("127.0.0.1", "0");
    if (listener == BAD_SOCKET) goto done;
    net_endpoint(listener, false, endpoint);
    snprintf(redirect, sizeof(redirect), "http://%s/", endpoint);
    base64url(&challenge, digest, sizeof(digest));
    if (challenge.failed) goto done;
    form_field(&params, "client_id", client.id);
    form_field(&params, "redirect_uri", redirect);
    form_field(&params, "response_type", "code");
    form_field(&params, "scope", "openid email " SEND_SCOPE);
    form_field(&params, "access_type", "offline");
    form_field(&params, "prompt", "consent select_account");
    form_field(&params, "code_challenge", challenge.text);
    form_field(&params, "code_challenge_method", "S256");
    form_field(&params, "state", state);
    if (params.failed) goto done;
    buffer_format(&url, "https://accounts.google.com/o/oauth2/v2/auth?%s", params.text);
    if (url.failed) goto done;
    puts("Open this authorization URL within five minutes:");
    puts(url.text);
    fflush(stdout);
    if (open_link) browser_open(url.text);
    long long end = monotonic_ms() + GMAIL_AUTH_TIMEOUT_MS;
    while (monotonic_ms() < end) {
        int left = (int)(end - monotonic_ms());
        if (left <= 0 || net_wait_readable(listener, left) <= 0) break;
        Socket peer = net_accept(listener);
        if (peer == BAD_SOCKET) break;
        Buffer code = {0}, scope = {0};
        int received = callback(peer, endpoint, state, &code, &scope);
        if (received == 1)
            result = finish_authorize(path, client, redirect, verifier, code.text, scope.text ? scope.text : "");
        const char *response = result == 0 ?
            "HTTP/1.1 200 OK\r\nCache-Control: no-store\r\nConnection: close\r\n\r\nAuthorization saved." :
            "HTTP/1.1 400 Bad Request\r\nCache-Control: no-store\r\nConnection: close\r\n\r\nAuthorization incomplete.";
        net_send(peer, response, strlen(response));
        net_close(peer);
        buffer_free(&code); buffer_free(&scope);
        if (received) break;
    }
done:
    if (listener != BAD_SOCKET) net_close(listener);
    release(&config); buffer_free(&challenge); buffer_free(&params); buffer_free(&url);
    return result;
}

int gmail_command(int argc, char **argv)
{
    Buffer path = profile_path();
    int result = 2;
    if (!path.failed && !strcmp(argv[1], "--gmail-migrate") && argc == 2) result = migrate_profile(path.text);
    else if (!strcmp(argv[1], "--gmail-send") && argc == 2) {
        Document job = {0};
        result = read_stream(stdin, &job, 2048) ?
            gmail_send(field(&job, 0, "recipient"), field(&job, 0, "ticketCode")) : MAIL_RETRY;
        release(&job);
    } else if (!path.failed && !strcmp(argv[1], "--gmail-authorize")) {
        const char *file = NULL;
        bool open_link = false, valid = true;
        for (int i = 2; i < argc; ++i) {
            if (!strcmp(argv[i], "--open")) open_link = true;
            else if (!file) file = argv[i];
            else valid = false;
        }
        if (valid && net_start()) {
            result = authorize(path.text, file, open_link);
            net_stop();
        }
    } else fputs("Usage: flight_server --gmail-authorize [client.json] [--open] | --gmail-migrate | --gmail-send\n", stderr);
    buffer_free(&path);
    if (result) fputs("Gmail operation failed. Check the profile, Google authorization and network availability.\n", stderr);
    else puts("Gmail operation completed.");
    return result;
}
