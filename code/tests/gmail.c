#include "test.h"
#include "gmail.h"
#include "sha256.h"

#define ID "offline.apps.googleusercontent.com"
#define SCOPE "https://www.googleapis.com/auth/gmail.send"
#define TICKET "T-0123456789abcdef"
static const char *const desktop = "{\"installed\":{\"client_id\":\"" ID "\",\"client_secret\":\"fixture\"}}";
static const char *const legacy = "{\"clientId\":\"" ID "\",\"sender\":\"sender@example.invalid\",\"refreshToken\":\"saved+token\"}";

static Buffer decode64(const char *input)
{
    const char *alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    Buffer out = {0};
    unsigned bits = 0, left = 0;
    for (; *input; ++input) {
        const char *p = strchr(alphabet, *input);
        CHECK(p);
        bits = (bits << 6) | (unsigned)(p - alphabet);
        left += 6;
        if (left >= 8) {
            left -= 8;
            char byte = (char)(bits >> left);
            buffer_bytes(&out, &byte, 1);
        }
    }
    CHECK(!out.failed);
    return out;
}
static void parameter(const char *text, const char *key, char *out, size_t capacity)
{
    const char *p = strstr(text,key);
    CHECK(p);
    p += strlen(key);
    size_t n = strcspn(p, "&\r\n ");
    CHECK(n && n < capacity);
    memcpy(out, p, n);
    out[n] = 0;
}

/* The test executable links this function in place of the production HTTPS transport. */
int gmail_request(GoogleEndpoint endpoint, const char *bearer, const char *body, Buffer *response)
{
    const char *mode = getenv("FLIGHT_TEST_RESPONSE");
    if (!mode) mode = "success";
    if (endpoint == GOOGLE_TOKEN) {
        CHECK(!bearer && strstr(body,"client_id=" ID) && strstr(body,"client_secret=fixture"));
        if (strstr(body,"grant_type=authorization_code")) {
            char verifier[128], challenge[128];
            unsigned char expected[32];
            Buffer log = read_text("authorize.out");
            parameter(body,"code_verifier=",verifier,sizeof(verifier));
            CHECK(strstr(body,"code=fixture%2Bcode") && strstr(body,"redirect_uri=http%3A%2F%2F127.0.0.1"));
            parameter(log.text,"code_challenge=",challenge,sizeof(challenge));
            CHECK(strstr(log.text,"code_challenge_method=S256"));
            Buffer digest = decode64(challenge);
            CHECK(strlen(verifier) >= 43 && sha256_bytes(verifier,strlen(verifier),expected));
            CHECK(digest.length == 32 && !memcmp(digest.text,expected,32));
            buffer_free(&digest); buffer_free(&log);
            buffer_format(response,"{\"token_type\":\"Bearer\",\"access_token\":\"access\",\"refresh_token\":\"fresh\","
                "\"scope\":\"%s\"}",!strcmp(mode,"scope") ? "openid" : SCOPE);
        } else {
            CHECK(strstr(body,"grant_type=refresh_token") && strstr(body,"refresh_token=saved%2Btoken"));
            if (!strcmp(mode,"revoked")) return 400;
            buffer_add(response,"{\"token_type\":\"Bearer\",\"access_token\":\"access\"}");
        }
        return 200;
    }
    CHECK(bearer && !strcmp(bearer,"access"));
    if (endpoint == GOOGLE_IDENTITY) {
        CHECK(!body);
        buffer_format(response,"{\"email\":\"sender@example.invalid\",\"email_verified\":%s}",
                      !strcmp(mode,"unverified") ? "false" : "true");
        return 200;
    }
    CHECK(endpoint == GOOGLE_SEND);
    Json job;
    CHECK(json_parse(&job,body,strlen(body)));
    const char *raw = json_text_field(&job,0,"raw");
    CHECK(raw);
    Buffer decoded = decode64(raw);
    CHECK(strstr(decoded.text,"From: sender@example.invalid\r\n"));
    if (!getenv("FLIGHT_TEST_WORKER")) {
        CHECK(strstr(decoded.text,"To: traveler@example.invalid\r\n"));
        CHECK(strstr(decoded.text,"Subject: Your flight ticket " TICKET "\r\n"));
        CHECK(strstr(decoded.text,"\r\n\r\nTicket code: " TICKET "\r\n"));
    }
    buffer_free(&decoded); json_free(&job);
    if (!strcmp(mode,"timeout")) return 0;
    if (!strcmp(mode,"quota")) { buffer_add(response,"{\"error\":{\"errors\":[{\"reason\":\"rateLimitExceeded\"}]}}"); return 403; }
    if (!strcmp(mode,"denied")) return 403;
    buffer_add(response,!strcmp(mode,"missing-id") ? "{}" : "{\"id\":\"offline-id\"}");
    return 200;
}

static void callback_request(const char *port_number, const char *state, const char *tail, const char *status)
{
    Socket sock = net_connect("127.0.0.1", port_number);
    CHECK(sock != BAD_SOCKET);
    char request[1024];
    format(request,sizeof(request),"GET /?state=%s&%s HTTP/1.1\r\nHost: 127.0.0.1:%s\r\n\r\n",state,tail,port_number);
    CHECK(net_send(sock,request,strlen(request)));
    LineReader reader = {0};
    CHECK(net_line(sock,&reader,5000) == LINE_READY && strstr(reader.line.text,status));
    buffer_free(&reader.line); net_close(sock);
}
static void consent(const char *mode, bool success)
{
    env("FLIGHT_TEST_RESPONSE", mode);
    const char *args[] = {self_path,"--gmail-authorize","google-oauth-client.json",NULL};
    remove("authorize.out");
    Child child = launch(args,NULL,"authorize.out","authorize.err");
    char state[128] = "", number[8] = "";
    long long deadline = monotonic_ms()+4000;
    while (!*state && monotonic_ms() < deadline) {
        FILE *started = fopen("authorize.out","rb");
        if (started) {
            fclose(started);
            Buffer log = read_text("authorize.out");
            if (strstr(log.text,"&state=")) {
                parameter(log.text,"&state=",state,sizeof(state));
                const char *p = strstr(log.text,"127.0.0.1%3A");
                CHECK(p);
                p += strlen("127.0.0.1%3A");
                size_t n = strspn(p,"0123456789");
                CHECK(n && n < sizeof(number));
                memcpy(number,p,n);
            }
            buffer_free(&log);
        }
        sleep_ms(20);
    }
    CHECK(*state && *number);
    if (strcmp(mode,"auth-timeout")) {
        callback_request(number,"incorrect-state","code=unused","400");
        callback_request(number,state,!strcmp(mode,"decline") ? "error=access_denied" : "code=fixture%2Bcode",
                         success ? "200" : "400");
    }
    CHECK((finish(child,9000) == 0) == success);
}
static void worker(const char *mode, const char *expected)
{
    env("FLIGHT_TEST_WORKER","1"); env("FLIGHT_TEST_RESPONSE",mode);
    db_open("test.db");
    sql("UPDATE mail_jobs SET status='SENDING',attempts=0,next_attempt=0 WHERE ticket_code IN "
        "(SELECT code FROM tickets WHERE status='TICKETED')");
    const char *args[] = {self_path,"--mail-worker",NULL};
    remove("worker.err");
    server_child = launch(args,NULL,"worker.out","worker.err");
    long long deadline = monotonic_ms()+6000;
    bool logged = false;
    while (!logged && monotonic_ms() < deadline) {
        FILE *f = fopen("worker.err","rb");
        if (f) {
            fclose(f);
            Buffer log = read_text("worker.err");
            logged = strstr(log.text,"result=") != NULL;
            buffer_free(&log);
        }
        if (!logged) sleep_ms(30);
    }
    CHECK(logged);
    stop_server();
    expect_sql("SELECT status||':'||attempts FROM mail_jobs WHERE ticket_code IN (SELECT code FROM tickets WHERE status='TICKETED')",expected);
    expect_sql("SELECT status FROM mail_jobs WHERE ticket_code IN (SELECT code FROM tickets WHERE status='CANCELLED')","CANCELLED");
    if (!strcmp(mode,"quota")) expect_sql("SELECT count(*) FROM mail_jobs WHERE next_attempt>0","1");
    db_close();
    env("FLIGHT_TEST_WORKER","");
}

void run_gmail(void)
{
    env("FLIGHT_GMAIL_PROFILE","test-profile.json");
    CHECK(!gmail_configured());
    write_text("google-oauth-client.json",desktop);
    write_text("gmail-oauth-token.json",legacy);
    const char *migrate[] = {self_path,"--gmail-migrate",NULL};
    CHECK(!finish(launch(migrate,NULL,"migrate.out","migrate.err"),5000) && gmail_configured());
    Buffer original = read_text("test-profile.json");
    CHECK(finish(launch(migrate,NULL,"migrate.out","migrate.err"),5000) == 2);
    const char *modes[] = {"success","quota","timeout","missing-id","denied","revoked"};
    Delivery results[] = {MAIL_SENT,MAIL_RETRY,MAIL_RETRY,MAIL_RETRY,MAIL_AUTH_NEEDED,MAIL_AUTH_NEEDED};
    for (size_t i = 0; i < sizeof(results)/sizeof(*results); ++i) {
        env("FLIGHT_TEST_RESPONSE",modes[i]);
        CHECK(gmail_send("traveler@example.invalid",TICKET) == results[i]);
    }
    CHECK(gmail_send("bad\r\naddress@example.invalid",TICKET) == MAIL_RETRY);
    env("FLIGHT_TEST_RESPONSE","success");
    write_text("gmail.in","{\"recipient\":\"traveler@example.invalid\",\"ticketCode\":\"" TICKET "\"}");
    const char *send[] = {self_path,"--gmail-send",NULL};
    CHECK(!finish(launch(send,"gmail.in","send.out","send.err"),5000));
    worker("success","SENT:1");
    worker("quota","FAILED:1");
    worker("revoked","QUEUED:0");
    const char *errors[] = {"scope","unverified","decline","auth-timeout"};
    for (size_t i = 0; i < 4; ++i) {
        consent(errors[i],false);
        Buffer after = read_text("test-profile.json");
        CHECK(!strcmp(after.text,original.text)); buffer_free(&after);
    }
    consent("success",true);
    Buffer saved = read_text("test-profile.json");
    CHECK(strstr(saved.text,"\"refreshToken\":\"fresh\"") && strstr(saved.text,"sender@example.invalid"));
    buffer_free(&saved); buffer_free(&original);
    puts("Passed offline Gmail consent, profile migration, refresh, delivery and queue behavior.");
}
