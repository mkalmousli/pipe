// Fetch two public HTTPS resources using the system trust store, plus the PEM file given as argument.
#include "../core/net/http.h"
#include <stdio.h>

int main(int argc, char **argv)
{
    Http *h = http_new(argc > 1 ? argv[1] : NULL);
    if (!h) return 1;
    const char *const urls[] = {
        "https://www.google.com/generate_204",
        "https://i.ytimg.com/vi/aqz-KE-bpKQ/hqdefault.jpg"
    };
    int result = 0;
    for (int i = 0; i < COUNT(urls); i++) {
        HttpRequest req = {.url = urls[i], .timeout_ms = 5000, .max_body = 2 * 1024 * 1024};
        HttpResponse res;
        HttpError e = http_fetch(h, &req, &res);
        bool jpeg = res.body.n >= 2 && (u8)res.body.p[0] == 0xff && (u8)res.body.p[1] == 0xd8;
        bool valid = !e && (i == 0 ? res.status == 204 && !res.body.n : res.status == 200 && jpeg);
        printf("Endpoint %d: %s, status %d, %zu bytes\n", i + 1, http_error_text(e), res.status, res.body.n);
        if (!valid) result = 1;
        buf_free(&res.body);
    }
    http_free(h);
    return result;
}
