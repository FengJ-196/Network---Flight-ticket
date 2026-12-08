#include "gmail.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const hosts[] = {"oauth2.googleapis.com", "openidconnect.googleapis.com", "gmail.googleapis.com"};
static const char *const paths[] = {"/token", "/v1/userinfo", "/gmail/v1/users/me/messages/send"};

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
static wchar_t *wide(const char *text)
{
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, NULL, 0);
    wchar_t *copy = length ? calloc(length, sizeof(*copy)) : NULL;
    if (copy) MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, copy, length);
    return copy;
}
#else
#include <curl/curl.h>
static size_t receive(char *bytes, size_t size, size_t count, void *target)
{
    Buffer *out = target;
    size_t n = size * count;
    if (n > FRAME_MAX - out->length) return 0;
    buffer_bytes(out, bytes, n);
    return out->failed ? 0 : n;
}
#endif

int gmail_request(GoogleEndpoint endpoint, const char *bearer, const char *body, Buffer *response)
{
    if (bearer && strpbrk(bearer, "\r\n")) return 0;
    const char *type = endpoint == GOOGLE_TOKEN ? "Content-Type: application/x-www-form-urlencoded" : "Content-Type: application/json";
    Buffer auth = {0};
    if (bearer) buffer_format(&auth, "Authorization: Bearer %s", bearer);
    int status = 0;
#ifdef _WIN32
    wchar_t *host = wide(hosts[endpoint]), *path = wide(paths[endpoint]);
    HINTERNET session = WinHttpOpen(L"FlightTicket", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0);
    HINTERNET conn = session && host ? WinHttpConnect(session, host, INTERNET_DEFAULT_HTTPS_PORT, 0) : NULL;
    HINTERNET req = conn && path ? WinHttpOpenRequest(conn, body ? L"POST" : L"GET", path, NULL, NULL, NULL, WINHTTP_FLAG_SECURE) : NULL;
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER, code = 0, length = sizeof(code);
    wchar_t *authorization = auth.text ? wide(auth.text) : NULL, *content_type = wide(type);
    DWORD bytes = body ? (DWORD)strlen(body) : 0;
    if (!auth.failed && req && WinHttpSetTimeouts(req, 12000, 12000, 12000, 12000) &&
        WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy)) &&
        (!bearer || (authorization && WinHttpAddRequestHeaders(req, authorization, -1L, WINHTTP_ADDREQ_FLAG_ADD))) &&
        (!body || (content_type && WinHttpAddRequestHeaders(req, content_type, -1L, WINHTTP_ADDREQ_FLAG_ADD))) &&
        WinHttpSendRequest(req, NULL, 0, (void *)body, bytes, bytes, 0) && WinHttpReceiveResponse(req, NULL) &&
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &code, &length, NULL)) {
        char chunk[4096];
        DWORD n;
        while (WinHttpReadData(req, chunk, sizeof(chunk), &n)) {
            if (!n) { status = (int)code; break; }
            if (n > FRAME_MAX - response->length) break;
            buffer_bytes(response, chunk, n);
            if (response->failed) break;
        }
    }
    free(host); free(path); free(authorization); free(content_type);
    if (req) WinHttpCloseHandle(req);
    if (conn) WinHttpCloseHandle(conn);
    if (session) WinHttpCloseHandle(session);
#else
    char url[160];
    snprintf(url, sizeof(url), "https://%s%s", hosts[endpoint], paths[endpoint]);
    CURL *curl = curl_easy_init();
    struct curl_slist *headers = curl_slist_append(NULL, type);
    bool ok = curl && headers && !auth.failed;
    if (ok && bearer) {
        struct curl_slist *next = curl_slist_append(headers, auth.text);
        if (next) headers = next;
        else ok = false;
    }
    if (ok && curl_easy_setopt(curl, CURLOPT_URL, url) == CURLE_OK &&
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers) == CURLE_OK &&
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L) == CURLE_OK &&
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 12L) == CURLE_OK &&
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, receive) == CURLE_OK &&
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, response) == CURLE_OK &&
        (!body || curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body) == CURLE_OK) &&
        curl_easy_perform(curl) == CURLE_OK) {
        long code = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
        status = (int)code;
    }
    curl_slist_free_all(headers);
    if (curl) curl_easy_cleanup(curl);
#endif
    buffer_free(&auth);
    return status;
}
